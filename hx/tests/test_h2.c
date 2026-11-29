#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <time.h>
#include "../src/ng.h"
#include <unistd.h>

#include "../include/hx.h"

#define CERT "build/hx/tls-cert.pem"
#define KEY "build/hx/tls-key.pem"

static int failures;

#define CHECK(cond)                                                  \
    do {                                                             \
        if (!(cond)) {                                               \
            printf("FAILED %s:%d: %s\n", __func__, __LINE__, #cond); \
            failures++;                                              \
        }                                                            \
    } while (0)

static int server_port;
static SSL_CTX *server_ctx;
static int server_connections;
static int serving;
static __thread int32_t hang_up;
static __thread bool drain;
static int refuse_next_connection;
static int die_next;
static uint32_t max_streams;
static __thread bool refusing;

typedef struct {
    char path[64];
    const char *body;
    size_t len, at;
    size_t received;
    char text[32];
    char te[32];
} stream;

static nghttp2_ssize send_body(nghttp2_session *ng, int32_t id, uint8_t *buf, size_t len, uint32_t *flags,
                               nghttp2_data_source *source, void *user) {
    stream *s = source->ptr;
    size_t n = s->len - s->at < len ? s->len - s->at : len;
    memcpy(buf, s->body + s->at, n);
    s->at += n;
    if (s->at == s->len) {
        *flags |= NGHTTP2_DATA_FLAG_EOF;
    }
    return (nghttp2_ssize)n;
}

static int begin_headers(nghttp2_session *ng, const nghttp2_frame *frame, void *user) {
    if (frame->hd.type == NGHTTP2_HEADERS) {
        nghttp2_session_set_stream_user_data(ng, frame->hd.stream_id, calloc(1, sizeof(stream)));
    }
    return 0;
}

static int on_header(nghttp2_session *ng, const nghttp2_frame *frame, const uint8_t *name, size_t namelen,
                     const uint8_t *value, size_t valuelen, uint8_t flags, void *user) {
    stream *s = nghttp2_session_get_stream_user_data(ng, frame->hd.stream_id);
    if (s != NULL && namelen == 5 && memcmp(name, ":path", 5) == 0 && valuelen < sizeof(s->path)) {
        memcpy(s->path, value, valuelen);
    }
    if (s != NULL && namelen == 2 && memcmp(name, "te", 2) == 0 && valuelen < sizeof(s->te)) {
        memcpy(s->te, value, valuelen);
    }
    return 0;
}

static int on_frame(nghttp2_session *ng, const nghttp2_frame *frame, void *user) {
    stream *s = nghttp2_session_get_stream_user_data(ng, frame->hd.stream_id);
    if (s != NULL && frame->hd.type == NGHTTP2_HEADERS && strcmp(s->path, "/refuse") == 0 &&
        (refusing || __atomic_exchange_n(&refuse_next_connection, 0, __ATOMIC_SEQ_CST))) {
        refusing = true;
        nghttp2_submit_rst_stream(ng, NGHTTP2_FLAG_NONE, frame->hd.stream_id, NGHTTP2_REFUSED_STREAM);
        return 0;
    }
    if (s != NULL && frame->hd.type == NGHTTP2_HEADERS && strcmp(s->path, "/die") == 0 &&
        __atomic_exchange_n(&die_next, 0, __ATOMIC_SEQ_CST)) {
        hang_up = frame->hd.stream_id;
        return 0;
    }
    if (s != NULL && frame->hd.type == NGHTTP2_HEADERS && strcmp(s->path, "/h1-only") == 0) {
        nghttp2_submit_rst_stream(ng, NGHTTP2_FLAG_NONE, frame->hd.stream_id, NGHTTP2_HTTP_1_1_REQUIRED);
        return 0;
    }
    if (s != NULL && frame->hd.type == NGHTTP2_HEADERS && strcmp(s->path, "/h1-goaway") == 0) {
        nghttp2_submit_goaway(ng, NGHTTP2_FLAG_NONE, 0, NGHTTP2_HTTP_1_1_REQUIRED, NULL, 0);
        drain = true;
        return 0;
    }
    if (s != NULL && frame->hd.type == NGHTTP2_HEADERS && strcmp(s->path, "/hang-up") == 0) {
        nghttp2_nv status = {(uint8_t *)":status", (uint8_t *)"200", 7, 3, 0};
        nghttp2_submit_headers(ng, NGHTTP2_FLAG_NONE, frame->hd.stream_id, NULL, &status, 1, NULL);
        hang_up = frame->hd.stream_id;
        return 0;
    }
    if (s != NULL && frame->hd.type == NGHTTP2_HEADERS && strcmp(s->path, "/cut") == 0) {
        nghttp2_nv status = {(uint8_t *)":status", (uint8_t *)"200", 7, 3, 0};
        nghttp2_submit_headers(ng, NGHTTP2_FLAG_NONE, frame->hd.stream_id, NULL, &status, 1, NULL);
        return 0;
    }
    if (s != NULL && frame->hd.type == NGHTTP2_HEADERS && strcmp(s->path, "/early") == 0) {
        s->body = "too big";
        s->len = 7;
        nghttp2_nv status = {(uint8_t *)":status", (uint8_t *)"413", 7, 3, 0};
        nghttp2_data_provider2 body = {.source.ptr = s, .read_callback = send_body};
        nghttp2_submit_response2(ng, frame->hd.stream_id, &status, 1, &body);
        return 0;
    }
    if (s == NULL || !(frame->hd.flags & NGHTTP2_FLAG_END_STREAM)) {
        return 0;
    }
    if (strcmp(s->path, "/many-headers") == 0) {
        static char value[1001];
        static nghttp2_nv many[401];
        memset(value, 'a', 1000);
        many[0] = (nghttp2_nv){(uint8_t *)":status", (uint8_t *)"200", 7, 3, 0};
        for (int i = 1; i < 401; i++) {
            many[i] = (nghttp2_nv){(uint8_t *)"x-a", (uint8_t *)value, 3, 1000, 0};
        }
        nghttp2_submit_response2(ng, frame->hd.stream_id, many, 401, NULL);
        return 0;
    }
    static char big[100000];
    static char huge[2 << 20];
    memset(big, 'x', sizeof(big));
    if (strcmp(s->path, "/big") == 0) {
        s->body = big;
        s->len = sizeof(big);
    } else if (strcmp(s->path, "/huge") == 0) {
        s->body = huge;
        s->len = sizeof(huge);
    } else if (strcmp(s->path, "/count") == 0) {
        s->len = (size_t)snprintf(s->text, sizeof(s->text), "%zu", s->received);
        s->body = s->text;
    } else if (strcmp(s->path, "/te") == 0) {
        s->body = s->te;
        s->len = strlen(s->te);
    } else {
        s->body = "ok";
        s->len = 2;
    }
    nghttp2_nv status = {(uint8_t *)":status", (uint8_t *)"200", 7, 3, 0};
    nghttp2_data_provider2 body = {.source.ptr = s, .read_callback = send_body};
    nghttp2_submit_response2(ng, frame->hd.stream_id, &status, 1, &body);
    return 0;
}

static int on_sent(nghttp2_session *ng, const nghttp2_frame *frame, void *user) {
    stream *s = nghttp2_session_get_stream_user_data(ng, frame->hd.stream_id);
    if (s != NULL && frame->hd.type == NGHTTP2_HEADERS && strcmp(s->path, "/cut") == 0) {
        nghttp2_submit_rst_stream(ng, NGHTTP2_FLAG_NONE, frame->hd.stream_id, NGHTTP2_NO_ERROR);
    }
    if (s != NULL && frame->hd.type == NGHTTP2_DATA && (frame->hd.flags & NGHTTP2_FLAG_END_STREAM) &&
        strcmp(s->path, "/early") == 0) {
        nghttp2_submit_rst_stream(ng, NGHTTP2_FLAG_NONE, frame->hd.stream_id, NGHTTP2_NO_ERROR);
    }
    return 0;
}

static int on_data(nghttp2_session *ng, uint8_t flags, int32_t id, const uint8_t *data, size_t len, void *user) {
    stream *s = nghttp2_session_get_stream_user_data(ng, id);
    if (s != NULL) {
        s->received += len;
    }
    return 0;
}

static int on_close(nghttp2_session *ng, int32_t id, uint32_t code, void *user) {
    free(nghttp2_session_get_stream_user_data(ng, id));
    return 0;
}

static int choose_h2(SSL *ssl, const unsigned char **out, unsigned char *outlen, const unsigned char *in,
                     unsigned int inlen, void *arg) {
    for (unsigned int i = 0; i < inlen; i += 1 + in[i]) {
        if (in[i] == 2 && memcmp(in + i + 1, "h2", 2) == 0) {
            *out = in + i + 1;
            *outlen = 2;
            return SSL_TLSEXT_ERR_OK;
        }
    }
    return SSL_TLSEXT_ERR_NOACK;
}

static void *serve_one(void *arg) {
    int fd = (int)(intptr_t)arg;
    SSL *ssl = SSL_new(server_ctx);
    SSL_set_fd(ssl, fd);
    nghttp2_session_callbacks *cb;
    nghttp2_session_callbacks_new(&cb);
    nghttp2_session_callbacks_set_on_begin_headers_callback(cb, begin_headers);
    nghttp2_session_callbacks_set_on_header_callback(cb, on_header);
    nghttp2_session_callbacks_set_on_frame_recv_callback(cb, on_frame);
    nghttp2_session_callbacks_set_on_stream_close_callback(cb, on_close);
    nghttp2_session_callbacks_set_on_data_chunk_recv_callback(cb, on_data);
    nghttp2_session_callbacks_set_on_frame_send_callback(cb, on_sent);
    nghttp2_session *ng;
    nghttp2_option *option;
    nghttp2_option_new(&option);
    nghttp2_option_set_max_send_header_block_length(option, 1 << 20);
    nghttp2_session_server_new2(&ng, cb, NULL, option);
    nghttp2_option_del(option);
    nghttp2_session_callbacks_del(cb);
    nghttp2_settings_entry limit = {NGHTTP2_SETTINGS_MAX_CONCURRENT_STREAMS,
                                    __atomic_load_n(&max_streams, __ATOMIC_SEQ_CST)};
    nghttp2_submit_settings(ng, NGHTTP2_FLAG_NONE, &limit, limit.value > 0 ? 1 : 0);
    refusing = false;
    const unsigned char *alpn = NULL;
    unsigned int alpn_len = 0;
    if (SSL_accept(ssl) == 1) {
        SSL_get0_alpn_selected(ssl, &alpn, &alpn_len);
    }
    if (alpn != NULL && alpn_len == 0) {
        alpn = NULL;
    }
    if (alpn == NULL && SSL_is_init_finished(ssl)) {
        __atomic_add_fetch(&server_connections, 1, __ATOMIC_SEQ_CST);
        char buf[16384];
        size_t got = 0;
        int n;
        while (got < sizeof(buf) - 1 && (n = SSL_read(ssl, buf + got, (int)(sizeof(buf) - 1 - got))) > 0) {
            got += (size_t)n;
            buf[got] = '\0';
            if (strstr(buf, "\r\n\r\n") != NULL) {
                const char *reply = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nh1";
                SSL_write(ssl, reply, (int)strlen(reply));
                break;
            }
        }
    } else if (alpn != NULL) {
        __atomic_add_fetch(&server_connections, 1, __ATOMIC_SEQ_CST);
        for (;;) {
            const uint8_t *data;
            nghttp2_ssize n;
            while ((n = nghttp2_session_mem_send2(ng, &data)) > 0) {
                SSL_write(ssl, data, (int)n);
            }
            if (hang_up != 0) {
                free(nghttp2_session_get_stream_user_data(ng, hang_up));
                nghttp2_session_set_stream_user_data(ng, hang_up, NULL);
                hang_up = 0;
                break;
            }
            if (!nghttp2_session_want_read(ng) && !nghttp2_session_want_write(ng)) {
                break;
            }
            char buf[16384];
            int got = SSL_read(ssl, buf, sizeof(buf));
            if (got <= 0 || nghttp2_session_mem_recv2(ng, (const uint8_t *)buf, (size_t)got) < 0) {
                break;
            }
        }
    }
    if (drain) {
        drain = false;
        SSL_shutdown(ssl);
        shutdown(fd, SHUT_WR);
        char rest[4096];
        while (read(fd, rest, sizeof(rest)) > 0) {
        }
    }
    nghttp2_session_del(ng);
    SSL_free(ssl);
    close(fd);
    __atomic_sub_fetch(&serving, 1, __ATOMIC_SEQ_CST);
    return NULL;
}

static void *server(void *arg) {
    int listener = (int)(intptr_t)arg;
    for (;;) {
        int fd = accept(listener, NULL, NULL);
        if (fd < 0) {
            return NULL;
        }
        pthread_t t;
        __atomic_add_fetch(&serving, 1, __ATOMIC_SEQ_CST);
        pthread_create(&t, NULL, serve_one, (void *)(intptr_t)fd);
        pthread_detach(t);
    }
}

static void start_server(void) {
    server_ctx = SSL_CTX_new(TLS_server_method());
    if (SSL_CTX_use_certificate_chain_file(server_ctx, CERT) != 1 ||
        SSL_CTX_use_PrivateKey_file(server_ctx, KEY, SSL_FILETYPE_PEM) != 1) {
        printf("can't load %s and %s\n", CERT, KEY);
        exit(1);
    }
    SSL_CTX_set_alpn_select_cb(server_ctx, choose_h2, NULL);
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    bind(listener, (struct sockaddr *)&addr, sizeof(addr));
    listen(listener, 64);
    socklen_t len = sizeof(addr);
    getsockname(listener, (struct sockaddr *)&addr, &len);
    server_port = ntohs(addr.sin_port);
    pthread_t t;
    pthread_create(&t, NULL, server, (void *)(intptr_t)listener);
    pthread_detach(t);
}

typedef struct {
    int epoll;
    int64_t deadline;
} loop;

static int64_t clock_ns(void *ctx) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void watch(void *ctx, hx_socket s, int events) {
    loop *l = ctx;
    struct epoll_event ev = {.events = (events & HX_READ ? EPOLLIN : 0) | (events & HX_WRITE ? EPOLLOUT : 0),
                             .data.fd = s};
    if (events == 0) {
        epoll_ctl(l->epoll, EPOLL_CTL_DEL, s, NULL);
    } else if (epoll_ctl(l->epoll, EPOLL_CTL_MOD, s, &ev) == -1 && errno == ENOENT) {
        epoll_ctl(l->epoll, EPOLL_CTL_ADD, s, &ev);
    }
}

static void set_timer(void *ctx, int64_t deadline) { ((loop *)ctx)->deadline = deadline; }

typedef struct {
    hx_req *req;
    size_t to_send;
    size_t piece;
    int send_ready;
    int status;
    char body[16];
    size_t body_len;
    size_t body_total;
    int done;
    hx_event last;
} outcome;

static loop the_loop;

static hx_client *client(size_t read_size) {
    the_loop = (loop){.epoll = epoll_create1(0)};
    hx_config cfg = {.max_idle = 8, .read_size = read_size};
    return hx_client_new(&cfg, (hx_io){watch, set_timer, clock_ns, &the_loop, NULL});
}

static void run(hx_client *c, int wanted, int max_ms) {
    int64_t end = clock_ns(NULL) + (int64_t)max_ms * 1000000;
    int done = 0;
    while (done < wanted && clock_ns(NULL) < end) {
        hx_event events[16];
        int count;
        while ((count = hx_client_events(c, events, 16)) > 0) {
            for (int i = 0; i < count; i++) {
                outcome *mine = events[i].user;
                if (events[i].type == HX_EV_HEADERS) {
                    mine->status = events[i].status;
                } else if (events[i].type == HX_EV_BODY) {
                    size_t room = sizeof(mine->body) - mine->body_len;
                    size_t n = events[i].len < room ? events[i].len : room;
                    memcpy(mine->body + mine->body_len, events[i].data, n);
                    mine->body_len += n;
                    mine->body_total += events[i].len;
                } else if (events[i].type == HX_EV_SEND_READY) {
                    static char piece[4096];
                    mine->send_ready++;
                    size_t n = mine->to_send < mine->piece ? mine->to_send : mine->piece;
                    mine->to_send -= n;
                    if (n > 0) {
                        hx_request_send(mine->req, piece, n);
                    } else {
                        hx_request_end_body(mine->req);
                    }
                } else if (events[i].type == HX_EV_DONE) {
                    mine->done++;
                    mine->last = events[i];
                    done++;
                }
            }
        }
        if (done >= wanted) {
            break;
        }
        struct epoll_event ready[16];
        int n = epoll_wait(the_loop.epoll, ready, 16, 10);
        for (int i = 0; i < n; i++) {
            hx_client_on_socket(c, ready[i].data.fd,
                                (ready[i].events & (EPOLLIN | EPOLLHUP | EPOLLERR) ? HX_READ : 0) |
                                    (ready[i].events & EPOLLOUT ? HX_WRITE : 0));
        }
        if (the_loop.deadline > 0 && clock_ns(NULL) >= the_loop.deadline) {
            the_loop.deadline = 0;
            hx_client_on_timer(c);
        }
    }
}

static hx_request get(const char *target) {
    static char authority[32];
    snprintf(authority, sizeof(authority), "127.0.0.1:%d", server_port);
    return (hx_request){.method = "GET",
                        .host = "127.0.0.1",
                        .port = (uint16_t)server_port,
                        .authority = authority,
                        .target = target,
                        .tls = true,
                        .verify = true,
                        .ca_file = CERT,
                        .http = HX_HTTP2};
}

static outcome fetch(hx_client *c, hx_request r) {
    outcome o = {0};
    hx_request_start(c, &r, &o);
    run(c, 1, 3000);
    return o;
}

static outcome upload_to(hx_client *c, const char *target, int64_t size, size_t total, size_t piece) {
    hx_request r = get(target);
    r.method = "POST";
    r.upload = true;
    r.upload_size = size;
    outcome o = {.to_send = total, .piece = piece};
    o.req = hx_request_start(c, &r, &o);
    run(c, 1, 3000);
    return o;
}

static outcome upload(hx_client *c, int64_t size, size_t total, size_t piece) {
    return upload_to(c, "/count", size, total, piece);
}

static void finish_client(hx_client *c) {
    hx_client_free(c);
    close(the_loop.epoll);
}

static void test_a_request_offering_h2_uses_it(void) {
    hx_client *c = client(0);
    outcome o = fetch(c, get("/"));
    CHECK(o.last.error == HX_OK && o.last.version == 20 && o.status == 200);
    CHECK(o.body_len == 2 && memcmp(o.body, "ok", 2) == 0);
    finish_client(c);
}

static void test_requests_started_together_share_one_connection(void) {
    hx_client *c = client(0);
    int before = __atomic_load_n(&server_connections, __ATOMIC_SEQ_CST);
    outcome o[3] = {0};
    hx_request r = get("/");
    for (int i = 0; i < 3; i++) {
        hx_request_start(c, &r, &o[i]);
    }
    run(c, 3, 3000);
    CHECK(o[0].last.error == HX_OK && o[1].last.error == HX_OK && o[2].last.error == HX_OK);
    CHECK(o[0].last.connection_id == o[1].last.connection_id && o[1].last.connection_id == o[2].last.connection_id);
    CHECK(__atomic_load_n(&server_connections, __ATOMIC_SEQ_CST) == before + 1);
    finish_client(c);
}

static void test_refused_requests_retry_together_on_one_new_connection(void) {
    hx_client *c = client(0);
    int before = __atomic_load_n(&server_connections, __ATOMIC_SEQ_CST);
    __atomic_store_n(&refuse_next_connection, 1, __ATOMIC_SEQ_CST);
    outcome o[3] = {0};
    hx_request r = get("/refuse");
    for (int i = 0; i < 3; i++) {
        hx_request_start(c, &r, &o[i]);
    }
    run(c, 3, 3000);
    CHECK(o[0].last.error == HX_OK && o[1].last.error == HX_OK && o[2].last.error == HX_OK);
    CHECK(o[0].last.connection_id == o[1].last.connection_id && o[1].last.connection_id == o[2].last.connection_id);
    CHECK(__atomic_load_n(&server_connections, __ATOMIC_SEQ_CST) == before + 2);
    finish_client(c);
}

static int connections_for_five_over_a_limit_of_two(bool overflow_connect) {
    __atomic_store_n(&max_streams, 2, __ATOMIC_SEQ_CST);
    hx_client *c = client(0);
    int before = __atomic_load_n(&server_connections, __ATOMIC_SEQ_CST);
    fetch(c, get("/"));
    outcome o[5] = {0};
    hx_request r = get("/");
    r.overflow_connect = overflow_connect;
    for (int i = 0; i < 5; i++) {
        hx_request_start(c, &r, &o[i]);
    }
    run(c, 5, 3000);
    for (int i = 0; i < 5; i++) {
        CHECK(o[i].last.error == HX_OK && o[i].status == 200);
    }
    finish_client(c);
    __atomic_store_n(&max_streams, 0, __ATOMIC_SEQ_CST);
    return __atomic_load_n(&server_connections, __ATOMIC_SEQ_CST) - before;
}

static void test_requests_over_the_stream_limit_wait_for_the_connection(void) {
    CHECK(connections_for_five_over_a_limit_of_two(false) == 1);
}

static void test_requests_over_the_stream_limit_may_open_another_connection(void) {
    CHECK(connections_for_five_over_a_limit_of_two(true) > 1);
}

static void test_the_next_request_reuses_the_connection(void) {
    hx_client *c = client(0);
    outcome first = fetch(c, get("/"));
    outcome second = fetch(c, get("/"));
    CHECK(second.last.error == HX_OK && second.last.reused);
    CHECK(second.last.connection_id == first.last.connection_id);
    finish_client(c);
}

static void test_a_body_bigger_than_the_read_buffer_arrives_whole(void) {
    hx_client *c = client(1024);
    outcome o = fetch(c, get("/big"));
    CHECK(o.last.error == HX_OK && o.body_total == 100000);
    finish_client(c);
}

static void test_cancelling_one_stream_leaves_the_others(void) {
    hx_client *c = client(0);
    outcome a = {0}, b = {0};
    hx_request r = get("/");
    hx_req *qa = hx_request_start(c, &r, &a);
    hx_request_start(c, &r, &b);
    hx_request_cancel(qa);
    run(c, 2, 3000);
    outcome next = fetch(c, get("/"));
    CHECK(a.last.error == HX_ERR_CANCELLED && b.last.error == HX_OK);
    CHECK(next.last.error == HX_OK && next.last.connection_id == b.last.connection_id);
    finish_client(c);
}

static void test_freeing_the_client_with_requests_waiting_is_safe(void) {
    hx_client *c = client(0);
    outcome a = {0}, b = {0};
    hx_request r = get("/");
    hx_request_start(c, &r, &a);
    hx_request_start(c, &r, &b);
    finish_client(c);
    CHECK(b.done == 0);
}

static void test_freeing_the_client_with_streams_open_is_safe(void) {
    hx_client *c = client(0);
    fetch(c, get("/"));
    outcome a = {0}, b = {0};
    hx_request r = get("/big");
    hx_request_start(c, &r, &a);
    hx_request_start(c, &r, &b);
    finish_client(c);
    CHECK(b.done == 0);
}

static void test_an_upload_of_unknown_size_goes_over_h2(void) {
    hx_client *c = client(0);
    outcome o = upload(c, -1, 100000, 4096);
    CHECK(o.last.error == HX_OK && o.last.version == 20 && o.status == 200);
    CHECK(o.body_len == 6 && memcmp(o.body, "100000", 6) == 0);
    finish_client(c);
}

static void test_an_upload_of_known_size_goes_over_h2(void) {
    hx_client *c = client(0);
    outcome o = upload(c, 5000, 5000, 1000);
    CHECK(o.last.error == HX_OK && o.last.version == 20);
    CHECK(o.body_len == 4 && memcmp(o.body, "5000", 4) == 0);
    finish_client(c);
}

static void test_an_empty_upload_goes_over_h2(void) {
    hx_client *c = client(0);
    outcome o = upload(c, -1, 0, 1000);
    CHECK(o.last.error == HX_OK && o.last.version == 20);
    CHECK(o.body_len == 1 && o.body[0] == '0');
    finish_client(c);
}

static void test_an_upload_asks_for_each_piece(void) {
    hx_client *c = client(0);
    outcome o = upload(c, -1, 10000, 1000);
    CHECK(o.last.error == HX_OK && o.send_ready == 11);
    finish_client(c);
}

static void test_an_upload_shares_the_connection_with_other_requests(void) {
    hx_client *c = client(0);
    int before = __atomic_load_n(&server_connections, __ATOMIC_SEQ_CST);
    outcome a = fetch(c, get("/"));
    outcome b = upload(c, -1, 3000, 1000);
    CHECK(a.last.error == HX_OK && b.last.error == HX_OK && b.last.reused);
    CHECK(__atomic_load_n(&server_connections, __ATOMIC_SEQ_CST) == before + 1);
    finish_client(c);
}

static void test_a_server_hanging_up_mid_upload_fails_the_request(void) {
    hx_client *c = client(0);
    outcome o = upload_to(c, "/hang-up", -1, 1000000, 4096);
    CHECK(o.done == 1 && (o.last.error == HX_ERR_RECEIVE || o.last.error == HX_ERR_SEND));
    finish_client(c);
}

static void test_a_reply_before_the_upload_ends_is_delivered(void) {
    hx_client *c = client(0);
    outcome o = upload_to(c, "/early", -1, 1000000, 4096);
    CHECK(o.done == 1 && o.last.error == HX_OK && o.status == 413);
    finish_client(c);
}

static void test_the_connection_is_used_again_after_an_early_reply(void) {
    hx_client *c = client(0);
    upload_to(c, "/early", -1, 1000000, 4096);
    int before = server_connections;
    outcome o = fetch(c, get("/"));
    CHECK(o.status == 200 && server_connections == before);
    finish_client(c);
}

static void test_a_request_on_a_reused_connection_that_dies_is_retried(void) {
    hx_client *c = client(0);
    fetch(c, get("/"));
    __atomic_store_n(&die_next, 1, __ATOMIC_SEQ_CST);
    outcome o = fetch(c, get("/die"));
    CHECK(o.done == 1 && o.last.error == HX_OK && o.status == 200);
    finish_client(c);
}

static void test_a_stream_reset_asking_for_http_1_1_is_sent_again_over_it(void) {
    hx_client *c = client(0);
    outcome o = fetch(c, get("/h1-only"));
    CHECK(o.done == 1 && o.last.error == HX_OK && o.last.version == 11 && memcmp(o.body, "h1", 2) == 0);
    finish_client(c);
}

static void test_a_goaway_asking_for_http_1_1_sends_the_request_again_over_it(void) {
    hx_client *c = client(0);
    outcome o = fetch(c, get("/h1-goaway"));
    CHECK(o.done == 1 && o.last.error == HX_OK && o.last.version == 11 && memcmp(o.body, "h1", 2) == 0);
    finish_client(c);
}

static void test_te_trailers_is_sent_in_lower_case(void) {
    hx_client *c = client(0);
    const char *headers[] = {"TE: Trailers"};
    hx_request r = get("/te");
    r.headers = headers;
    r.header_count = 1;
    outcome o = fetch(c, r);
    CHECK(o.body_len == 8 && memcmp(o.body, "trailers", 8) == 0);
    finish_client(c);
}

static void test_a_head_over_the_limit_is_an_error(void) {
    hx_client *c = client(0);
    outcome o = fetch(c, get("/many-headers"));
    CHECK(o.done == 1 && o.last.error == HX_ERR_PROTOCOL);
    finish_client(c);
}

static void test_cancelled_paused_streams_give_back_the_connection_window(void) {
    hx_client *c = client(0);
    hx_request r = get("/huge");
    for (int i = 0; i < 70; i++) {
        outcome o = {0};
        hx_req *q = hx_request_start(c, &r, &o);
        hx_request_pause(q, true);
        for (int64_t end = clock_ns(NULL) + 2000000000; o.body_total < (1 << 20) && clock_ns(NULL) < end;) {
            run(c, 1, 10);
        }
        hx_request_cancel(q);
        run(c, 1, 100);
    }
    outcome last = fetch(c, r);
    CHECK(last.done == 1 && last.last.error == HX_OK && last.body_total == 2 << 20);
    finish_client(c);
}

static void test_a_reset_with_no_error_before_the_end_is_an_error(void) {
    hx_client *c = client(0);
    outcome o = fetch(c, get("/cut"));
    CHECK(o.status == 200 && o.done == 1 && o.last.error != HX_OK);
    finish_client(c);
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    start_server();
    test_a_request_offering_h2_uses_it();
    test_requests_started_together_share_one_connection();
    test_refused_requests_retry_together_on_one_new_connection();
    test_the_next_request_reuses_the_connection();
    test_requests_over_the_stream_limit_wait_for_the_connection();
    test_requests_over_the_stream_limit_may_open_another_connection();
    test_a_body_bigger_than_the_read_buffer_arrives_whole();
    test_cancelling_one_stream_leaves_the_others();
    test_freeing_the_client_with_requests_waiting_is_safe();
    test_freeing_the_client_with_streams_open_is_safe();
    test_an_upload_of_unknown_size_goes_over_h2();
    test_an_upload_of_known_size_goes_over_h2();
    test_an_empty_upload_goes_over_h2();
    test_an_upload_asks_for_each_piece();
    test_an_upload_shares_the_connection_with_other_requests();
    test_a_server_hanging_up_mid_upload_fails_the_request();
    test_a_reply_before_the_upload_ends_is_delivered();
    test_the_connection_is_used_again_after_an_early_reply();
    test_a_head_over_the_limit_is_an_error();
    test_te_trailers_is_sent_in_lower_case();
    test_a_stream_reset_asking_for_http_1_1_is_sent_again_over_it();
    test_a_goaway_asking_for_http_1_1_sends_the_request_again_over_it();
    test_a_request_on_a_reused_connection_that_dies_is_retried();
    test_cancelled_paused_streams_give_back_the_connection_window();
    test_a_reset_with_no_error_before_the_end_is_an_error();
    int64_t end = clock_ns(NULL) + 3000000000;
    while (__atomic_load_n(&serving, __ATOMIC_SEQ_CST) > 0 && clock_ns(NULL) < end) {
        usleep(1000);
    }
    printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures != 0;
}
