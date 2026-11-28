#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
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

#undef malloc
#undef calloc
#undef realloc
#undef strdup

static atomic_long allocations;
static atomic_long fail_at;
static atomic_bool failed;

static bool fail_now(const char *file) {
    if (strstr(file, "/src/") == NULL) {
        return false;
    }
    long n = atomic_fetch_add(&allocations, 1) + 1;
    if (n != atomic_load(&fail_at)) {
        return false;
    }
    atomic_store(&failed, true);
    return true;
}

void *hx_torture_malloc(size_t n, const char *file) { return fail_now(file) ? NULL : malloc(n); }

void *hx_torture_calloc(size_t n, size_t size, const char *file) { return fail_now(file) ? NULL : calloc(n, size); }

void *hx_torture_realloc(void *p, size_t n, const char *file) { return fail_now(file) ? NULL : realloc(p, n); }

char *hx_torture_strdup(const char *s, const char *file) { return fail_now(file) ? NULL : strdup(s); }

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

static void *server(void *arg) {
    int listener = (int)(intptr_t)arg;
    for (;;) {
        int fd = accept(listener, NULL, NULL);
        if (fd < 0) {
            return NULL;
        }
        pthread_t t;
        pthread_create(&t, NULL, serve_one, (void *)(intptr_t)fd);
        pthread_detach(t);
    }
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

static hx_req *start(hx_client *c, const hx_request *r, outcome *o) {
    hx_req *q = hx_request_start(c, r, o);
    o->started = q != NULL;
    return q;
}

static const char *problem;

static bool settled(const outcome *o, int n, const char *body) {
    bool clean = !atomic_load(&failed);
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
        if (o[i].error == HX_OK &&
            (o[i].status != 200 || o[i].body_len != strlen(body) || memcmp(o[i].body, body, o[i].body_len) != 0)) {
            problem = "a request succeeded with the wrong response";
            return false;
        }
        if (clean && o[i].error != HX_OK) {
            problem = "a request failed without an allocation failing";
            return false;
        }
    }
    return true;
}

static bool one_request(const hx_request *r, const char *body) {
    hx_client *c = new_client();
    if (c == NULL) {
        problem = "the client was not made";
        return atomic_load(&failed);
    }
    outcome o = {0};
    start(c, r, &o);
    run(c, &o, 1, 2000);
    bool ok = settled(&o, 1, body);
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
    hx_client *c = new_client();
    if (c == NULL) {
        return atomic_load(&failed);
    }
    outcome o[2] = {{0}};
    hx_request r = get("/");
    start(c, &r, &o[0]);
    run(c, o, 1, 2000);
    start(c, &r, &o[1]);
    run(c, o, 2, 2000);
    bool ok = settled(o, 2, "ok");
    free_client(c);
    return ok;
}

static bool several_at_once(void) {
    hx_client *c = new_client();
    if (c == NULL) {
        return atomic_load(&failed);
    }
    outcome o[4] = {{0}};
    hx_request r = get("/");
    for (int i = 0; i < 4; i++) {
        start(c, &r, &o[i]);
    }
    run(c, o, 4, 2000);
    bool ok = settled(o, 4, "ok");
    free_client(c);
    return ok;
}

static bool a_chunked_upload(void) {
    hx_client *c = new_client();
    if (c == NULL) {
        return atomic_load(&failed);
    }
    outcome o = {0};
    hx_request r = get("/echo");
    r.method = "POST";
    r.upload = true;
    r.upload_size = -1;
    hx_req *q = start(c, &r, &o);
    if (q != NULL) {
        hx_request_send(q, "hel", 3);
        hx_request_send(q, "lo", 2);
        hx_request_end_body(q);
    }
    run(c, &o, 1, 2000);
    bool ok = settled(&o, 1, "3\r\nhel\r\n2\r\nlo\r\n0\r\n\r\n");
    free_client(c);
    return ok;
}

static bool a_cancel(void) {
    hx_client *c = new_client();
    if (c == NULL) {
        return atomic_load(&failed);
    }
    outcome o = {0};
    hx_request r = get("/hang");
    hx_req *q = start(c, &r, &o);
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

static void torture(const char *name, bool (*scenario)(void)) {
    atomic_store(&fail_at, 0);
    atomic_store(&allocations, 0);
    atomic_store(&failed, false);
    problem = NULL;
    if (!scenario()) {
        printf("FAILED %s without failures: %s\n", name, problem ? problem : "?");
        failures++;
        return;
    }
    long total = atomic_load(&allocations);
    for (long n = 1; n <= total; n++) {
        atomic_store(&allocations, 0);
        atomic_store(&fail_at, n);
        atomic_store(&failed, false);
        problem = NULL;
        if (!scenario()) {
            printf("FAILED %s, allocation %ld of %ld failing: %s\n", name, n, total, problem ? problem : "?");
            failures++;
        }
        if (__lsan_do_recoverable_leak_check()) {
            printf("FAILED %s, allocation %ld of %ld failing: a leak\n", name, n, total);
            failures++;
        }
    }
    atomic_store(&fail_at, 0);
    printf("%s: %ld allocations, each failed in turn\n", name, total);
}

int main(void) {
    start_server();
    torture("a GET", a_get);
    torture("a lookup", a_lookup);
    torture("a chunked response", a_chunked_response);
    torture("a decoded body", a_decoded_body);
    torture("a body", a_body);
    torture("a reused connection", reuse);
    torture("several requests at once", several_at_once);
    torture("a chunked upload", a_chunked_upload);
    torture("a cancel", a_cancel);
    printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures != 0;
}
