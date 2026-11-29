#ifndef HX_TORTURE_H
#define HX_TORTURE_H

#include <netdb.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <unistd.h>

void *hx_torture_malloc(size_t n, const char *file);
void *hx_torture_calloc(size_t n, size_t size, const char *file);
void *hx_torture_realloc(void *p, size_t n, const char *file);
char *hx_torture_strdup(const char *s, const char *file);
int hx_torture_socket(int domain, int type, int protocol, const char *file);
int hx_torture_connect(int fd, const struct sockaddr *sa, socklen_t len, const char *file);
int hx_torture_setsockopt(int fd, int level, int name, const void *value, socklen_t len, const char *file);
int hx_torture_getsockopt(int fd, int level, int name, void *value, socklen_t *len, const char *file);
int hx_torture_getsockname(int fd, struct sockaddr *sa, socklen_t *len, const char *file);
int hx_torture_getpeername(int fd, struct sockaddr *sa, socklen_t *len, const char *file);
ssize_t hx_torture_send(int fd, const void *buf, size_t len, int flags, const char *file);
ssize_t hx_torture_recv(int fd, void *buf, size_t len, int flags, const char *file);
ssize_t hx_torture_read(int fd, void *buf, size_t len, const char *file);
int hx_torture_pipe(int fds[2], const char *file);
int hx_torture_poll(struct pollfd *fds, nfds_t n, int timeout, const char *file);
int hx_torture_getaddrinfo(const char *host, const char *port, const struct addrinfo *hints, struct addrinfo **res,
                           const char *file);
ssize_t hx_torture_getrandom(void *buf, size_t len, unsigned flags, const char *file);

#undef malloc
#undef calloc
#undef realloc
#undef strdup
#define malloc(n) hx_torture_malloc(n, __FILE__)
#define calloc(n, size) hx_torture_calloc(n, size, __FILE__)
#define realloc(p, n) hx_torture_realloc(p, n, __FILE__)
#define strdup(s) hx_torture_strdup(s, __FILE__)
#define socket(d, t, p) hx_torture_socket(d, t, p, __FILE__)
#define connect(fd, sa, len) hx_torture_connect(fd, sa, len, __FILE__)
#define setsockopt(fd, l, n, v, len) hx_torture_setsockopt(fd, l, n, v, len, __FILE__)
#define getsockopt(fd, l, n, v, len) hx_torture_getsockopt(fd, l, n, v, len, __FILE__)
#define getsockname(fd, sa, len) hx_torture_getsockname(fd, sa, len, __FILE__)
#define getpeername(fd, sa, len) hx_torture_getpeername(fd, sa, len, __FILE__)
#define send(fd, b, len, f) hx_torture_send(fd, b, len, f, __FILE__)
#define recv(fd, b, len, f) hx_torture_recv(fd, b, len, f, __FILE__)
#define read(fd, b, len) hx_torture_read(fd, b, len, __FILE__)
#define pipe(fds) hx_torture_pipe(fds, __FILE__)
#define poll(fds, n, t) hx_torture_poll(fds, n, t, __FILE__)
#define getaddrinfo(h, p, hints, res) hx_torture_getaddrinfo(h, p, hints, res, __FILE__)
#define getrandom(b, len, f) hx_torture_getrandom(b, len, f, __FILE__)

#endif
