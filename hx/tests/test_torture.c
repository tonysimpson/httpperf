#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <openssl/ssl.h>
#include <pthread.h>
#include <signal.h>
#include <sanitizer/lsan_interface.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "../include/hx.h"
#include "../src/ng.h"
#include "h3_server.h"

#undef malloc
#undef calloc
#undef realloc
#undef strdup
#undef socket
#undef connect
#undef setsockopt
#undef getsockopt
#undef getsockname
#undef getpeername
#undef send
#undef recv
#undef read
#undef pipe
#undef poll
#undef getaddrinfo
#undef getrandom

enum fault_class { ALLOCATION, SYSTEM_CALL, TLS_CALL, LIBRARY_CALL, SHORT_IO, WOULD_BLOCK };

static atomic_int testing;
static atomic_long calls;
static atomic_long fail_at;
static atomic_bool failed;
static atomic_bool persistent;

static bool fail_now(enum fault_class class, const char *file) {
    if ((int)class != atomic_load(&testing) || strstr(file, "/src/") == NULL) {
        return false;
    }
    long n = atomic_fetch_add(&calls, 1) + 1;
    long at = atomic_load(&fail_at);
    if (at == 0 || (atomic_load(&persistent) ? n < at : n != at)) {
        return false;
    }
    atomic_store(&failed, true);
    return true;
}

static const char *failed_call;

static bool fail_call(const char *name, const char *file, int error) {
    if (!fail_now(SYSTEM_CALL, file)) {
        return false;
    }
    failed_call = failed_call ? failed_call : name;
    errno = error;
    return true;
}

int hx_torture_tls_fails(const char *name, const char *file) {
    if (!fail_now(TLS_CALL, file)) {
        return 0;
    }
    failed_call = failed_call ? failed_call : name;
    return 1;
}

int hx_torture_library_fails(const char *name, const char *file) {
    if (!fail_now(LIBRARY_CALL, file)) {
        return 0;
    }
    failed_call = failed_call ? failed_call : name;
    return 1;
}

void hx_torture_tls_io(const char *name, SSL *ssl, const char *file) {
    if (hx_torture_tls_fails(name, file)) {
        shutdown(SSL_get_fd(ssl), SHUT_RDWR);
    }
}

void *hx_torture_malloc(size_t n, const char *file) { return fail_now(ALLOCATION, file) ? NULL : malloc(n); }

void *hx_torture_calloc(size_t n, size_t size, const char *file) {
    return fail_now(ALLOCATION, file) ? NULL : calloc(n, size);
}

void *hx_torture_realloc(void *p, size_t n, const char *file) {
    return fail_now(ALLOCATION, file) ? NULL : realloc(p, n);
}

char *hx_torture_strdup(const char *s, const char *file) { return fail_now(ALLOCATION, file) ? NULL : strdup(s); }

int hx_torture_socket(int domain, int type, int protocol, const char *file) {
    return fail_call("socket", file, EMFILE) ? -1 : socket(domain, type, protocol);
}

int hx_torture_connect(int fd, const struct sockaddr *sa, socklen_t len, const char *file) {
    return fail_call("connect", file, ENETUNREACH) ? -1 : connect(fd, sa, len);
}

int hx_torture_setsockopt(int fd, int level, int name, const void *value, socklen_t len, const char *file) {
    return fail_call("setsockopt", file, ENOPROTOOPT) ? -1 : setsockopt(fd, level, name, value, len);
}

int hx_torture_getsockopt(int fd, int level, int name, void *value, socklen_t *len, const char *file) {
    return fail_call("getsockopt", file, ENOBUFS) ? -1 : getsockopt(fd, level, name, value, len);
}

int hx_torture_getsockname(int fd, struct sockaddr *sa, socklen_t *len, const char *file) {
    return fail_call("getsockname", file, ENOBUFS) ? -1 : getsockname(fd, sa, len);
}

int hx_torture_getpeername(int fd, struct sockaddr *sa, socklen_t *len, const char *file) {
    return fail_call("getpeername", file, ENOTCONN) ? -1 : getpeername(fd, sa, len);
}

static bool reset(const char *name, int fd, const char *file) {
    if (!fail_call(name, file, ECONNRESET)) {
        return false;
    }
    int type = 0;
    socklen_t len = sizeof(type);
    getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &len);
    if (type == SOCK_DGRAM) {
        errno = ECONNREFUSED;
    } else {
        shutdown(fd, SHUT_RDWR);
        errno = ECONNRESET;
    }
    return true;
}

static bool benign(enum fault_class class, const char *name, const char *file) {
    if (!fail_now(class, file)) {
        return false;
    }
    failed_call = failed_call ? failed_call : name;
    return true;
}

static bool datagram(int fd) {
    int type = 0;
    socklen_t len = sizeof(type);
    getsockopt(fd, SOL_SOCKET, SO_TYPE, &type, &len);
    return type == SOCK_DGRAM;
}

ssize_t hx_torture_send(int fd, const void *buf, size_t len, int flags, const char *file) {
    if (reset("send", fd, file)) {
        return -1;
    }
    if (benign(SHORT_IO, "send", file)) {
        if (datagram(fd)) {
            return (ssize_t)len;
        }
        len = len > 1 ? len / 2 : len;
    }
    if (benign(WOULD_BLOCK, "send", file)) {
        errno = EAGAIN;
        return -1;
    }
    return send(fd, buf, len, flags);
}

ssize_t hx_torture_recv(int fd, void *buf, size_t len, int flags, const char *file) {
    if (reset("recv", fd, file)) {
        return -1;
    }
    if (benign(SHORT_IO, "recv", file)) {
        if (datagram(fd)) {
            if (recv(fd, buf, len, flags) >= 0) {
                errno = EAGAIN;
            }
            return -1;
        }
        len = len > 1 ? 1 : len;
    }
    if (benign(WOULD_BLOCK, "recv", file)) {
        errno = EAGAIN;
        return -1;
    }
    return recv(fd, buf, len, flags);
}

int hx_torture_tls_length(const char *name, int n, const char *file) {
    if (n > 1 && benign(SHORT_IO, name, file)) {
        return strcmp(name, "SSL_read") == 0 ? 1 : n / 2;
    }
    return n;
}

ssize_t hx_torture_read(int fd, void *buf, size_t len, const char *file) {
    return fail_call("read", file, EAGAIN) ? -1 : read(fd, buf, len);
}

int hx_torture_pipe(int fds[2], const char *file) { return fail_call("pipe", file, EMFILE) ? -1 : pipe(fds); }

int hx_torture_poll(struct pollfd *fds, nfds_t n, int timeout, const char *file) {
    return fail_call("poll", file, ENOMEM) ? -1 : poll(fds, n, timeout);
}

int hx_torture_getaddrinfo(const char *host, const char *port, const struct addrinfo *hints, struct addrinfo **res,
                           const char *file) {
    return fail_call("getaddrinfo", file, 0) ? EAI_AGAIN : getaddrinfo(host, port, hints, res);
}

ssize_t hx_torture_getrandom(void *buf, size_t len, unsigned flags, const char *file) {
    return fail_call("getrandom", file, EAGAIN) ? -1 : getrandom(buf, len, flags);
}

const char *__lsan_default_suppressions(void) { return "leak:serve_tls\nleak:h2_begin\nleak:h3_server.c\n"; }

static int failures;

static int server_port;

static void reply(int fd, const char *r, size_t len) { send(fd, r, len, MSG_NOSIGNAL); }

static void echo(int fd, char *buf, size_t len) {
    for (;;) {
        char *end = strstr(buf, "\r\n\r\n");
        const char *cl = strstr(buf, "Content-Length: ");
        if (end != NULL) {
            size_t body = (size_t)(end + 4 - buf);
            if (cl != NULL && cl < end ? len >= body + (size_t)atol(cl + 16)
                                       : len >= body + 5 && memcmp(buf + len - 5, "0\r\n\r\n", 5) == 0) {
                char head[64];
                int n = snprintf(head, sizeof(head), "HTTP/1.1 200 OK\r\nContent-Length: %zu\r\n\r\n", len - body);
                reply(fd, head, (size_t)n);
                reply(fd, buf + body, len - body);
                return;
            }
        }
        ssize_t n = recv(fd, buf + len, 4095 - len, 0);
        if (n <= 0) {
            return;
        }
        len += (size_t)n;
        buf[len] = '\0';
    }
}

static void *serve_one(void *arg) {
    int fd = (int)(intptr_t)arg;
    char buf[4096];
    ssize_t n;
    while ((n = recv(fd, buf, sizeof(buf) - 1, 0)) > 0) {
        buf[n] = '\0';
        if (strstr(buf, " /hang ") != NULL) {
            continue;
        }
        if (strstr(buf, " /echo ") != NULL) {
            echo(fd, buf, (size_t)n);
            continue;
        }
        if (strstr(buf, " /gzip ") != NULL) {
            static const char r[] = "HTTP/1.1 200 OK\r\nContent-Encoding: gzip\r\nContent-Length: 25\r\n\r\n"
                                    "\x1f\x8b\x08\x00\x00\x00\x00\x00\x02\xff\xcb\x48\xcd\xc9\xc9\x07\x00\x86"
                                    "\xa6\x10\x36\x05\x00\x00\x00";
            reply(fd, r, sizeof(r) - 1);
            continue;
        }
        if (strstr(buf, " /chunked ") != NULL) {
            static const char r[] =
                "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n2\r\nhe\r\n3\r\nllo\r\n0\r\n\r\n";
            reply(fd, r, sizeof(r) - 1);
            continue;
        }
        static const char r[] = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok";
        reply(fd, r, sizeof(r) - 1);
    }
    close(fd);
    return NULL;
}

static int socks_port;

static bool read_all(int fd, unsigned char *buf, size_t len) {
    for (size_t got = 0; got < len;) {
        ssize_t n = recv(fd, buf + got, len - got, 0);
        if (n <= 0) {
            return false;
        }
        got += (size_t)n;
    }
    return true;
}

static bool socks_handshake(int fd) {
    unsigned char b[300];
    if (!read_all(fd, b, 2) || !read_all(fd, b + 2, b[1])) {
        return false;
    }
    bool login = memchr(b + 2, 2, b[1]) != NULL;
    reply(fd, login ? "\x05\x02" : "\x05\x00", 2);
    if (login && (!read_all(fd, b, 2) || !read_all(fd, b + 2, b[1] + 1u) || !read_all(fd, b + 3 + b[1], b[2 + b[1]]))) {
        return false;
    }
    if (login) {
        reply(fd, "\x01\x00", 2);
    }
    if (!read_all(fd, b, 4)) {
        return false;
    }
    size_t rest = b[3] == 1 ? 6 : b[3] == 4 ? 18 : 0;
    if (b[3] == 3 && read_all(fd, b + 4, 1)) {
        rest = b[4] + 2u;
    }
    if (rest == 0 || !read_all(fd, b + 5, rest)) {
        return false;
    }
    reply(fd, "\x05\x00\x00\x01\x7f\x00\x00\x01\x00\x00", 10);
    return true;
}

static void *serve_socks(void *arg) {
    int fd = (int)(intptr_t)arg;
    if (!socks_handshake(fd)) {
        close(fd);
        return NULL;
    }
    return serve_one(arg);
}

static void accept_loop(int listener, void *(*handler)(void *)) {
    for (;;) {
        int fd = accept(listener, NULL, NULL);
        if (fd < 0) {
            return;
        }
        pthread_t t;
        pthread_create(&t, NULL, handler, (void *)(intptr_t)fd);
        pthread_detach(t);
    }
}

static void *server(void *arg) {
    accept_loop((int)(intptr_t)arg, serve_one);
    return NULL;
}

static void *socks_server(void *arg) {
    accept_loop((int)(intptr_t)arg, serve_socks);
    return NULL;
}

static int listen_with_port(int *port) {
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    bind(listener, (struct sockaddr *)&addr, sizeof(addr));
    listen(listener, 64);
    socklen_t len = sizeof(addr);
    getsockname(listener, (struct sockaddr *)&addr, &len);
    *port = ntohs(addr.sin_port);
    return listener;
}

static void start_socks_server(void) {
    int listener = listen_with_port(&socks_port);
    pthread_t t;
    pthread_create(&t, NULL, socks_server, (void *)(intptr_t)listener);
    pthread_detach(t);
}

static void start_server(void) {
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

#define CERT "build/hx/tls-cert.pem"
#define KEY "build/hx/tls-key.pem"

static int tls_port, h2_port, h3_port;
static SSL_CTX *tls_ctx, *h2_ctx;

static void tls_reply(SSL *ssl, const char *r) { SSL_write(ssl, r, (int)strlen(r)); }

static void serve_h1(SSL *ssl) {
    char buf[4096];
    size_t len = 0;
    int n;
    while ((n = SSL_read(ssl, buf + len, (int)(sizeof(buf) - 1 - len))) > 0) {
        len += (size_t)n;
        buf[len] = '\0';
        if (strstr(buf, "\r\n\r\n") != NULL) {
            tls_reply(ssl, "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
            len = 0;
        }
    }
}

typedef struct {
    char path[64];
} h2_stream;

static nghttp2_ssize h2_body(nghttp2_session *ng, int32_t id, uint8_t *buf, size_t len, uint32_t *flags,
                             nghttp2_data_source *source, void *user) {
    memcpy(buf, "ok", 2);
    *flags |= NGHTTP2_DATA_FLAG_EOF;
    return 2;
}

static int h2_begin(nghttp2_session *ng, const nghttp2_frame *frame, void *user) {
    if (frame->hd.type == NGHTTP2_HEADERS) {
        nghttp2_session_set_stream_user_data(ng, frame->hd.stream_id, calloc(1, sizeof(h2_stream)));
    }
    return 0;
}

static int h2_header(nghttp2_session *ng, const nghttp2_frame *frame, const uint8_t *name, size_t namelen,
                     const uint8_t *value, size_t valuelen, uint8_t flags, void *user) {
    h2_stream *s = nghttp2_session_get_stream_user_data(ng, frame->hd.stream_id);
    if (s != NULL && namelen == 5 && memcmp(name, ":path", 5) == 0 && valuelen < sizeof(s->path)) {
        memcpy(s->path, value, valuelen);
    }
    return 0;
}

static int h2_frame(nghttp2_session *ng, const nghttp2_frame *frame, void *user) {
    h2_stream *s = nghttp2_session_get_stream_user_data(ng, frame->hd.stream_id);
    if (s == NULL || !(frame->hd.flags & NGHTTP2_FLAG_END_STREAM) || strcmp(s->path, "/hang") == 0) {
        return 0;
    }
    nghttp2_nv status = {(uint8_t *)":status", (uint8_t *)"200", 7, 3, 0};
    nghttp2_data_provider2 body = {.read_callback = h2_body};
    nghttp2_submit_response2(ng, frame->hd.stream_id, &status, 1, &body);
    return 0;
}

static int h2_close(nghttp2_session *ng, int32_t id, uint32_t code, void *user) {
    free(nghttp2_session_get_stream_user_data(ng, id));
    return 0;
}

static void serve_h2(SSL *ssl) {
    nghttp2_session_callbacks *cb;
    nghttp2_session_callbacks_new(&cb);
    nghttp2_session_callbacks_set_on_begin_headers_callback(cb, h2_begin);
    nghttp2_session_callbacks_set_on_header_callback(cb, h2_header);
    nghttp2_session_callbacks_set_on_frame_recv_callback(cb, h2_frame);
    nghttp2_session_callbacks_set_on_stream_close_callback(cb, h2_close);
    nghttp2_session *ng;
    nghttp2_session_server_new(&ng, cb, NULL);
    nghttp2_session_callbacks_del(cb);
    nghttp2_submit_settings(ng, NGHTTP2_FLAG_NONE, NULL, 0);
    for (;;) {
        const uint8_t *data;
        nghttp2_ssize n;
        while ((n = nghttp2_session_mem_send2(ng, &data)) > 0) {
            SSL_write(ssl, data, (int)n);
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
    nghttp2_session_del(ng);
}

static void *serve_tls(void *arg) {
    int fd = (int)(intptr_t)arg;
    int port = 0;
    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);
    if (getsockname(fd, (struct sockaddr *)&addr, &len) == 0) {
        port = ntohs(addr.sin_port);
    }
    SSL *ssl = SSL_new(port == h2_port ? h2_ctx : tls_ctx);
    SSL_set_fd(ssl, fd);
    if (SSL_accept(ssl) == 1) {
        if (port == h2_port) {
            serve_h2(ssl);
        } else {
            serve_h1(ssl);
        }
    }
    SSL_free(ssl);
    close(fd);
    return NULL;
}

static void *tls_server(void *arg) {
    int listener = (int)(intptr_t)arg;
    for (;;) {
        int fd = accept(listener, NULL, NULL);
        if (fd < 0) {
            return NULL;
        }
        pthread_t t;
        pthread_create(&t, NULL, serve_tls, (void *)(intptr_t)fd);
        pthread_detach(t);
    }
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

static SSL_CTX *server_ctx(void) {
    SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
    if (SSL_CTX_use_certificate_chain_file(ctx, CERT) != 1 ||
        SSL_CTX_use_PrivateKey_file(ctx, KEY, SSL_FILETYPE_PEM) != 1) {
        printf("can't load %s and %s\n", CERT, KEY);
        exit(1);
    }
    return ctx;
}

static int listen_on_loopback(void) {
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    bind(listener, (struct sockaddr *)&addr, sizeof(addr));
    listen(listener, 64);
    socklen_t len = sizeof(addr);
    getsockname(listener, (struct sockaddr *)&addr, &len);
    pthread_t t;
    pthread_create(&t, NULL, tls_server, (void *)(intptr_t)listener);
    pthread_detach(t);
    return ntohs(addr.sin_port);
}

static void start_tls_servers(void) {
    tls_ctx = server_ctx();
    h2_ctx = server_ctx();
    SSL_CTX_set_alpn_select_cb(h2_ctx, choose_h2, NULL);
    tls_port = listen_on_loopback();
    h2_port = listen_on_loopback();
}

typedef struct {
    int epoll;
    int64_t deadline;
} loop;

static loop the_loop;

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
    bool started;
    int status;
    char body[64];
    size_t body_len;
    int done;
    hx_error error;
    int version;
} outcome;

static int pending(const outcome *o, int n) {
    int waiting = 0;
    for (int i = 0; i < n; i++) {
        waiting += o[i].started && o[i].done == 0;
    }
    return waiting;
}

static void run(hx_client *c, outcome *o, int n, int max_ms) {
    int64_t end = clock_ns(NULL) + (int64_t)max_ms * 1000000;
    while (clock_ns(NULL) < end) {
        hx_event events[16];
        int count;
        while ((count = hx_client_events(c, events, 16)) > 0) {
            for (int i = 0; i < count; i++) {
                outcome *mine = events[i].user;
                if (events[i].type == HX_EV_HEADERS) {
                    mine->status = events[i].status;
                } else if (events[i].type == HX_EV_BODY) {
                    size_t room = sizeof(mine->body) - mine->body_len;
                    size_t len = events[i].len < room ? events[i].len : room;
                    memcpy(mine->body + mine->body_len, events[i].data, len);
                    mine->body_len += len;
                } else if (events[i].type == HX_EV_DONE) {
                    mine->done++;
                    mine->error = events[i].error;
                    mine->version = events[i].version;
                }
            }
        }
        if (pending(o, n) == 0) {
            return;
        }
        int64_t t = clock_ns(NULL);
        int timeout = 10;
        if (the_loop.deadline > 0) {
            int64_t ms = (the_loop.deadline - t) / 1000000;
            timeout = ms < 0 ? 0 : ms < timeout ? (int)ms : timeout;
        }
        struct epoll_event ready[16];
        int ready_count = epoll_wait(the_loop.epoll, ready, 16, timeout);
        for (int i = 0; i < ready_count; i++) {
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

static hx_client *new_client(void) {
    the_loop = (loop){.epoll = epoll_create1(0)};
    hx_config cfg = {.max_idle = 8};
    return hx_client_new(&cfg, (hx_io){watch, set_timer, clock_ns, &the_loop, NULL});
}

static void free_client(hx_client *c) {
    hx_client_free(c);
    close(the_loop.epoll);
}

static hx_request get(const char *target) {
    static char authority[32];
    snprintf(authority, sizeof(authority), "127.0.0.1:%d", server_port);
    return (hx_request){
        .method = "GET", .host = "127.0.0.1", .port = (uint16_t)server_port, .authority = authority, .target = target};
}

static hx_request tls_get(const char *target, hx_http http) {
    static char authority[3][32];
    int port = http == HX_HTTP3 ? h3_port : http == HX_HTTP2 ? h2_port : tls_port;
    char *a = authority[http];
    snprintf(a, 32, "127.0.0.1:%d", port);
    return (hx_request){.method = "GET",
                        .host = "127.0.0.1",
                        .port = (uint16_t)port,
                        .authority = a,
                        .target = target,
                        .tls = true,
                        .verify = true,
                        .ca_file = CERT,
                        .http = http};
}

static hx_req *start(hx_client *c, const hx_request *r, outcome *o) {
    hx_req *q = hx_request_start(c, r, o);
    o->started = q != NULL;
    return q;
}

static const char *problem;

static bool settled(const outcome *o, int n, const char *body, int version) {
    bool clean = !atomic_load(&failed) || atomic_load(&testing) >= SHORT_IO;
    for (int i = 0; i < n; i++) {
        if (!o[i].started) {
            if (clean) {
                problem = "a request did not start";
                return false;
            }
            continue;
        }
        if (o[i].done != 1) {
            problem = o[i].done == 0 ? "a request never finished" : "a request finished more than once";
            return false;
        }
        if (o[i].error == HX_OK && (o[i].status != 200 || o[i].version != version || o[i].body_len != strlen(body) ||
                                    memcmp(o[i].body, body, o[i].body_len) != 0)) {
            problem = "a request succeeded with the wrong response";
            return false;
        }
        if (clean && o[i].error != HX_OK) {
            problem = "a request failed with nothing failing";
            return false;
        }
    }
    return true;
}

static int version_of(const hx_request *r) { return r->http == HX_HTTP3 ? 30 : r->http == HX_HTTP2 ? 20 : 11; }

static bool one_request(const hx_request *r, const char *body) {
    hx_client *c = new_client();
    if (c == NULL) {
        problem = "the client was not made";
        return atomic_load(&failed);
    }
    outcome o = {0};
    start(c, r, &o);
    run(c, &o, 1, 2000);
    bool ok = settled(&o, 1, body, version_of(r));
    free_client(c);
    return ok;
}

static bool one_after_another(const hx_request *r, bool fresh, const char *body) {
    hx_client *c = new_client();
    if (c == NULL) {
        return atomic_load(&failed);
    }
    outcome o[2] = {{0}};
    start(c, r, &o[0]);
    run(c, o, 1, 2000);
    hx_request second = *r;
    second.fresh_connection = fresh;
    start(c, &second, &o[1]);
    run(c, o, 2, 2000);
    bool ok = settled(o, 2, body, version_of(r));
    free_client(c);
    return ok;
}

static bool four_at_once(const hx_request *r, const char *body) {
    hx_client *c = new_client();
    if (c == NULL) {
        return atomic_load(&failed);
    }
    outcome o[4] = {{0}};
    for (int i = 0; i < 4; i++) {
        start(c, r, &o[i]);
    }
    run(c, o, 4, 2000);
    bool ok = settled(o, 4, body, version_of(r));
    free_client(c);
    return ok;
}

static bool streamed(const hx_request *r, const char *body) {
    hx_client *c = new_client();
    if (c == NULL) {
        return atomic_load(&failed);
    }
    outcome o = {0};
    hx_request up = *r;
    up.method = "POST";
    up.upload = true;
    up.upload_size = -1;
    hx_req *q = start(c, &up, &o);
    if (q != NULL) {
        hx_request_send(q, "hel", 3);
        hx_request_send(q, "lo", 2);
        hx_request_end_body(q);
    }
    run(c, &o, 1, 2000);
    bool ok = settled(&o, 1, body, version_of(r));
    free_client(c);
    return ok;
}

static bool cancelled(const hx_request *r) {
    hx_client *c = new_client();
    if (c == NULL) {
        return atomic_load(&failed);
    }
    outcome o = {0};
    hx_req *q = start(c, r, &o);
    run(c, &o, 1, 20);
    if (q != NULL && o.done == 0) {
        hx_request_cancel(q);
    }
    run(c, &o, 1, 2000);
    bool ok = !o.started || o.done == 1;
    if (!ok) {
        problem = "a cancelled request did not finish exactly once";
    }
    free_client(c);
    return ok;
}

static bool a_get(void) {
    hx_request r = get("/");
    return one_request(&r, "ok");
}

static bool a_lookup(void) {
    hx_request r = get("/");
    r.host = "localhost";
    return one_request(&r, "ok");
}

static bool a_socks5_get(void) {
    hx_request r = get("/");
    r.proxy_host = "127.0.0.1";
    r.proxy_port = (uint16_t)socks_port;
    r.proxy_type = HX_PROXY_SOCKS5H;
    return one_request(&r, "ok");
}

static bool a_socks5_lookup(void) {
    hx_request r = get("/");
    r.host = "localhost";
    r.proxy_host = "127.0.0.1";
    r.proxy_port = (uint16_t)socks_port;
    r.proxy_type = HX_PROXY_SOCKS5;
    return one_request(&r, "ok");
}

static bool a_socks5_login(void) {
    hx_request r = get("/");
    r.host = "localhost";
    r.proxy_host = "127.0.0.1";
    r.proxy_port = (uint16_t)socks_port;
    r.proxy_type = HX_PROXY_SOCKS5H;
    r.proxy_user = "user";
    r.proxy_password = "pw";
    return one_request(&r, "ok");
}

static bool a_chunked_response(void) {
    hx_request r = get("/chunked");
    return one_request(&r, "hello");
}

static bool a_decoded_body(void) {
    hx_request r = get("/gzip");
    r.decode = true;
    return one_request(&r, "hello");
}

static bool a_body(void) {
    hx_request r = get("/echo");
    r.method = "POST";
    r.body = "hello";
    r.body_len = 5;
    return one_request(&r, "hello");
}

static bool reuse(void) {
    hx_request r = get("/");
    return one_after_another(&r, false, "ok");
}

static bool several_at_once(void) {
    hx_request r = get("/");
    return four_at_once(&r, "ok");
}

static bool a_chunked_upload(void) {
    hx_request r = get("/echo");
    return streamed(&r, "3\r\nhel\r\n2\r\nlo\r\n0\r\n\r\n");
}

static bool a_cancel(void) {
    hx_request r = get("/hang");
    return cancelled(&r);
}

static bool a_tls_get(void) {
    hx_request r = tls_get("/", HX_HTTP1);
    return one_request(&r, "ok");
}

static bool a_resumed_tls_session(void) {
    hx_request r = tls_get("/", HX_HTTP1);
    return one_after_another(&r, true, "ok");
}

static bool an_h2_get(void) {
    hx_request r = tls_get("/", HX_HTTP2);
    return one_request(&r, "ok");
}

static bool an_h2_body(void) {
    hx_request r = tls_get("/", HX_HTTP2);
    r.method = "POST";
    r.body = "hello";
    r.body_len = 5;
    return one_request(&r, "ok");
}

static bool an_h2_reused_connection(void) {
    hx_request r = tls_get("/", HX_HTTP2);
    return one_after_another(&r, false, "ok");
}

static bool h2_streams_at_once(void) {
    hx_request r = tls_get("/", HX_HTTP2);
    return four_at_once(&r, "ok");
}

static bool an_h2_upload(void) {
    hx_request r = tls_get("/", HX_HTTP2);
    return streamed(&r, "ok");
}

static bool an_h2_cancel(void) {
    hx_request r = tls_get("/hang", HX_HTTP2);
    return cancelled(&r);
}

#ifdef HX_H3
static bool an_h3_get(void) {
    hx_request r = tls_get("/", HX_HTTP3);
    return one_request(&r, "ok");
}

static bool an_h3_body(void) {
    hx_request r = tls_get("/count", HX_HTTP3);
    r.method = "POST";
    r.body = "hello";
    r.body_len = 5;
    return one_request(&r, "5");
}

static bool an_h3_reused_connection(void) {
    hx_request r = tls_get("/", HX_HTTP3);
    return one_after_another(&r, false, "ok");
}

static bool a_resumed_h3_session(void) {
    hx_request r = tls_get("/", HX_HTTP3);
    return one_after_another(&r, true, "ok");
}

static bool h3_streams_at_once(void) {
    hx_request r = tls_get("/", HX_HTTP3);
    return four_at_once(&r, "ok");
}

static bool an_h3_upload(void) {
    hx_request r = tls_get("/count", HX_HTTP3);
    return streamed(&r, "5");
}

static bool an_h3_cancel(void) {
    hx_request r = tls_get("/slow", HX_HTTP3);
    return cancelled(&r);
}
#endif

static const char *class_names[] = {"allocation",   "system call",         "TLS call",
                                    "library call", "short read or write", "EAGAIN"};

static void torture_class(const char *name, bool (*scenario)(void), enum fault_class class, bool every_later) {
    atomic_store(&testing, class);
    atomic_store(&persistent, every_later);
    atomic_store(&fail_at, 0);
    atomic_store(&calls, 0);
    atomic_store(&failed, false);
    problem = NULL;
    if (!scenario()) {
        printf("FAILED %s without failures: %s\n", name, problem ? problem : "?");
        failures++;
        return;
    }
    long total = atomic_load(&calls);
    for (long n = 1; n <= total; n++) {
        atomic_store(&calls, 0);
        atomic_store(&fail_at, n);
        atomic_store(&failed, false);
        failed_call = NULL;
        problem = NULL;
        if (!scenario()) {
            printf("FAILED %s, %s %ld of %ld (%s)%s failing: %s\n", name, class_names[class], n, total,
                   class == ALLOCATION ? "malloc" : failed_call, every_later ? " and every later one" : "",
                   problem ? problem : "?");
            failures++;
        }
        if (__lsan_do_recoverable_leak_check()) {
            printf("FAILED %s, %s %ld of %ld%s failing: a leak\n", name, class_names[class], n, total,
                   every_later ? " and every later one" : "");
            failures++;
        }
    }
    atomic_store(&fail_at, 0);
    printf("%s: %s, %ld points, %s\n", name, class_names[class], total,
           every_later ? "each failed with every later one" : "each failed in turn");
}

static void torture(const char *name, bool (*scenario)(void)) {
    for (int every_later = 0; every_later <= 1; every_later++) {
        torture_class(name, scenario, ALLOCATION, every_later);
        torture_class(name, scenario, SYSTEM_CALL, every_later);
        torture_class(name, scenario, TLS_CALL, every_later);
        torture_class(name, scenario, LIBRARY_CALL, every_later);
    }
    torture_class(name, scenario, SHORT_IO, false);
    torture_class(name, scenario, WOULD_BLOCK, false);
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    start_server();
    start_socks_server();
    torture("a GET", a_get);
    torture("a lookup", a_lookup);
    torture("a SOCKS5 GET", a_socks5_get);
    torture("a SOCKS5 lookup", a_socks5_lookup);
    torture("a SOCKS5 login", a_socks5_login);
    torture("a chunked response", a_chunked_response);
    torture("a decoded body", a_decoded_body);
    torture("a body", a_body);
    torture("a reused connection", reuse);
    torture("several requests at once", several_at_once);
    torture("a chunked upload", a_chunked_upload);
    torture("a cancel", a_cancel);
    start_tls_servers();
    torture("a TLS GET", a_tls_get);
    torture("a resumed TLS session", a_resumed_tls_session);
    torture("an HTTP/2 GET", an_h2_get);
    torture("an HTTP/2 body", an_h2_body);
    torture("a reused HTTP/2 connection", an_h2_reused_connection);
    torture("HTTP/2 streams at once", h2_streams_at_once);
    torture("an HTTP/2 upload", an_h2_upload);
    torture("an HTTP/2 cancel", an_h2_cancel);
#ifdef HX_H3
    h3_port = h3_server_start(CERT, KEY);
    if (h3_port < 0) {
        printf("could not start the HTTP/3 server\n");
        return 1;
    }
    torture("an HTTP/3 GET", an_h3_get);
    torture("an HTTP/3 body", an_h3_body);
    torture("a reused HTTP/3 connection", an_h3_reused_connection);
    torture("a resumed HTTP/3 session", a_resumed_h3_session);
    torture("HTTP/3 streams at once", h3_streams_at_once);
    torture("an HTTP/3 upload", an_h3_upload);
    torture("an HTTP/3 cancel", an_h3_cancel);
    h3_server_stop();
#endif
    printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures != 0;
}
