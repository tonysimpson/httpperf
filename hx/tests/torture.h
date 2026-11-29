#ifndef HX_TORTURE_H
#define HX_TORTURE_H

#include <netdb.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509_vfy.h>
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
int hx_torture_tls_fails(const char *name, const char *file);
void hx_torture_tls_io(const char *name, SSL *ssl, const char *file);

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
#define SSL_CTX_new(m) (hx_torture_tls_fails("SSL_CTX_new", __FILE__) ? NULL : SSL_CTX_new(m))
#define SSL_new(ctx) (hx_torture_tls_fails("SSL_new", __FILE__) ? NULL : SSL_new(ctx))
#define SSL_set_fd(ssl, fd) (hx_torture_tls_fails("SSL_set_fd", __FILE__) ? 0 : SSL_set_fd(ssl, fd))
#define SSL_CTX_set_alpn_protos(ctx, p, n)                                                                       \
    (hx_torture_tls_fails("SSL_CTX_set_alpn_protos", __FILE__) ? 1 : SSL_CTX_set_alpn_protos(ctx, p, n))
#define SSL_set_alpn_protos(ssl, p, n)                                                                           \
    (hx_torture_tls_fails("SSL_set_alpn_protos", __FILE__) ? 1 : SSL_set_alpn_protos(ssl, p, n))
#define SSL_CTX_load_verify_locations(ctx, f, d)                                                                 \
    (hx_torture_tls_fails("SSL_CTX_load_verify_locations", __FILE__) ? 0 : SSL_CTX_load_verify_locations(ctx, f, d))
#define SSL_CTX_set_default_verify_paths(ctx)                                                                    \
    (hx_torture_tls_fails("SSL_CTX_set_default_verify_paths", __FILE__) ? 0 : SSL_CTX_set_default_verify_paths(ctx))
#define X509_VERIFY_PARAM_set1_host(p, h, n)                                                                     \
    (hx_torture_tls_fails("X509_VERIFY_PARAM_set1_host", __FILE__) ? 0 : X509_VERIFY_PARAM_set1_host(p, h, n))
#define X509_VERIFY_PARAM_set1_ip_asc(p, ip)                                                                     \
    (hx_torture_tls_fails("X509_VERIFY_PARAM_set1_ip_asc", __FILE__) ? 0 : X509_VERIFY_PARAM_set1_ip_asc(p, ip))
#define BIO_new_mem_buf(b, n) (hx_torture_tls_fails("BIO_new_mem_buf", __FILE__) ? NULL : BIO_new_mem_buf(b, n))
#define RAND_bytes(b, n) (hx_torture_tls_fails("RAND_bytes", __FILE__) ? 0 : RAND_bytes(b, n))
#define SSL_connect(ssl) (hx_torture_tls_io("SSL_connect", ssl, __FILE__), SSL_connect(ssl))
#define SSL_read(ssl, b, n) (hx_torture_tls_io("SSL_read", ssl, __FILE__), SSL_read(ssl, b, n))
#define SSL_write(ssl, b, n) (hx_torture_tls_io("SSL_write", ssl, __FILE__), SSL_write(ssl, b, n))
#define SSL_peek(ssl, b, n) (hx_torture_tls_io("SSL_peek", ssl, __FILE__), SSL_peek(ssl, b, n))

#endif
