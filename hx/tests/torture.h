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
#include <zlib.h>

#include "../src/ng.h"

#ifdef HX_H3
#include <nghttp3/nghttp3.h>
#include <ngtcp2/ngtcp2.h>
#include <ngtcp2/ngtcp2_crypto.h>
#ifdef HX_H3_OSSL
#include <ngtcp2/ngtcp2_crypto_ossl.h>
#else
#include <ngtcp2/ngtcp2_crypto_boringssl.h>
#endif
#endif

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
int hx_torture_tls_length(const char *name, int n, const char *file);
int hx_torture_library_fails(const char *name, const char *file);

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

#define HX_WRAP(fails, type, name, error, args, ...)                      \
    static inline type hx_torture_##name(const char *file, __VA_ARGS__) { \
        return fails(#name, file) ? (error) : name args;                  \
    }
#define HX_TLS(type, name, error, args, ...) HX_WRAP(hx_torture_tls_fails, type, name, error, args, __VA_ARGS__)
#define HX_LIB(type, name, error, args, ...) HX_WRAP(hx_torture_library_fails, type, name, error, args, __VA_ARGS__)

#ifdef OPENSSL_IS_BORINGSSL
typedef size_t hx_alpn_len;
typedef ossl_ssize_t hx_bio_len;
typedef uint8_t hx_rand_byte;
typedef size_t hx_rand_len;
#else
typedef unsigned int hx_alpn_len;
typedef int hx_bio_len;
typedef unsigned char hx_rand_byte;
typedef int hx_rand_len;
#endif

HX_TLS(SSL_CTX *, SSL_CTX_new, NULL, (m), const SSL_METHOD *m)
HX_TLS(SSL *, SSL_new, NULL, (ctx), SSL_CTX *ctx)
HX_TLS(int, SSL_set_fd, 0, (ssl, fd), SSL *ssl, int fd)
HX_TLS(int, SSL_CTX_set_alpn_protos, 1, (ctx, p, n), SSL_CTX *ctx, const unsigned char *p, hx_alpn_len n)
HX_TLS(int, SSL_set_alpn_protos, 1, (ssl, p, n), SSL *ssl, const unsigned char *p, hx_alpn_len n)
HX_TLS(int, SSL_CTX_load_verify_locations, 0, (ctx, f, d), SSL_CTX *ctx, const char *f, const char *d)
HX_TLS(int, SSL_CTX_set_default_verify_paths, 0, (ctx), SSL_CTX *ctx)
HX_TLS(int, X509_VERIFY_PARAM_set1_host, 0, (p, h, n), X509_VERIFY_PARAM *p, const char *h, size_t n)
HX_TLS(int, X509_VERIFY_PARAM_set1_ip_asc, 0, (p, ip), X509_VERIFY_PARAM *p, const char *ip)
HX_TLS(BIO *, BIO_new_mem_buf, NULL, (b, n), const void *b, hx_bio_len n)
HX_TLS(int, RAND_bytes, 0, (b, n), hx_rand_byte *b, hx_rand_len n)

static inline int hx_torture_SSL_connect(const char *file, SSL *ssl) {
    hx_torture_tls_io("SSL_connect", ssl, file);
    return SSL_connect(ssl);
}

static inline int hx_torture_SSL_read(const char *file, SSL *ssl, void *b, int n) {
    hx_torture_tls_io("SSL_read", ssl, file);
    return SSL_read(ssl, b, hx_torture_tls_length("SSL_read", n, file));
}

static inline int hx_torture_SSL_write(const char *file, SSL *ssl, const void *b, int n) {
    hx_torture_tls_io("SSL_write", ssl, file);
    return SSL_write(ssl, b, hx_torture_tls_length("SSL_write", n, file));
}

static inline int hx_torture_SSL_peek(const char *file, SSL *ssl, void *b, int n) {
    hx_torture_tls_io("SSL_peek", ssl, file);
    return SSL_peek(ssl, b, n);
}

HX_LIB(int, nghttp2_option_new, NGHTTP2_ERR_NOMEM, (o), nghttp2_option **o)
HX_LIB(int, nghttp2_session_callbacks_new, NGHTTP2_ERR_NOMEM, (cb), nghttp2_session_callbacks **cb)
HX_LIB(int, nghttp2_session_client_new2, NGHTTP2_ERR_NOMEM, (s, cb, u, o), nghttp2_session **s,
       const nghttp2_session_callbacks *cb, void *u, const nghttp2_option *o)
HX_LIB(int, nghttp2_submit_settings, NGHTTP2_ERR_NOMEM, (s, f, iv, n), nghttp2_session *s, uint8_t f,
       const nghttp2_settings_entry *iv, size_t n)
HX_LIB(int, nghttp2_session_consume, NGHTTP2_ERR_NOMEM, (s, id, n), nghttp2_session *s, int32_t id, size_t n)
HX_LIB(int, nghttp2_session_consume_connection, NGHTTP2_ERR_NOMEM, (s, n), nghttp2_session *s, size_t n)
HX_LIB(int, nghttp2_session_set_local_window_size, NGHTTP2_ERR_NOMEM, (s, f, id, w), nghttp2_session *s, uint8_t f,
       int32_t id, int32_t w)
HX_LIB(int, nghttp2_submit_rst_stream, NGHTTP2_ERR_NOMEM, (s, f, id, e), nghttp2_session *s, uint8_t f, int32_t id,
       uint32_t e)
HX_LIB(int, nghttp2_session_resume_data, NGHTTP2_ERR_INVALID_ARGUMENT, (s, id), nghttp2_session *s, int32_t id)
HX_LIB(int, nghttp2_session_set_stream_user_data, NGHTTP2_ERR_INVALID_ARGUMENT, (s, id, u), nghttp2_session *s,
       int32_t id, void *u)
#if NGHTTP2_VERSION_NUM < 0x013d00
HX_LIB(int32_t, nghttp2_submit_request, NGHTTP2_ERR_NOMEM, (s, p, nv, n, d, u), nghttp2_session *s,
       const nghttp2_priority_spec *p, const nghttp2_nv *nv, size_t n, const nghttp2_data_provider *d, void *u)
HX_LIB(ssize_t, nghttp2_session_mem_recv, NGHTTP2_ERR_NOMEM, (s, in, n), nghttp2_session *s, const uint8_t *in,
       size_t n)
HX_LIB(ssize_t, nghttp2_session_mem_send, NGHTTP2_ERR_NOMEM, (s, out), nghttp2_session *s, const uint8_t **out)
#else
HX_LIB(int32_t, nghttp2_submit_request2, NGHTTP2_ERR_NOMEM, (s, p, nv, n, d, u), nghttp2_session *s,
       const nghttp2_priority_spec *p, const nghttp2_nv *nv, size_t n, const nghttp2_data_provider2 *d, void *u)
HX_LIB(nghttp2_ssize, nghttp2_session_mem_recv2, NGHTTP2_ERR_NOMEM, (s, in, n), nghttp2_session *s, const uint8_t *in,
       size_t n)
HX_LIB(nghttp2_ssize, nghttp2_session_mem_send2, NGHTTP2_ERR_NOMEM, (s, out), nghttp2_session *s, const uint8_t **out)
#endif

HX_LIB(int, inflateInit2_, Z_MEM_ERROR, (z, w, v, n), z_streamp z, int w, const char *v, int n)
HX_LIB(int, inflate, Z_MEM_ERROR, (z, f), z_streamp z, int f)
HX_LIB(int, inflateReset, Z_STREAM_ERROR, (z), z_streamp z)

#ifdef HX_H3
HX_LIB(int, nghttp3_conn_client_new_versioned, NGHTTP3_ERR_NOMEM, (c, cv, cb, sv, s, m, u), nghttp3_conn **c, int cv,
       const nghttp3_callbacks *cb, int sv, const nghttp3_settings *s, const nghttp3_mem *m, void *u)
HX_LIB(int, nghttp3_conn_bind_control_stream, NGHTTP3_ERR_NOMEM, (c, id), nghttp3_conn *c, int64_t id)
HX_LIB(int, nghttp3_conn_bind_qpack_streams, NGHTTP3_ERR_NOMEM, (c, e, d), nghttp3_conn *c, int64_t e, int64_t d)
HX_LIB(int, nghttp3_conn_submit_request, NGHTTP3_ERR_NOMEM, (c, id, nv, n, dr, u), nghttp3_conn *c, int64_t id,
       const nghttp3_nv *nv, size_t n, const nghttp3_data_reader *dr, void *u)
HX_LIB(nghttp3_ssize, nghttp3_conn_read_stream2, NGHTTP3_ERR_NOMEM, (c, id, src, n, fin, ts), nghttp3_conn *c,
       int64_t id, const uint8_t *src, size_t n, int fin, nghttp3_tstamp ts)
HX_LIB(nghttp3_ssize, nghttp3_conn_writev_stream, NGHTTP3_ERR_NOMEM, (c, id, fin, v, n), nghttp3_conn *c, int64_t *id,
       int *fin, nghttp3_vec *v, size_t n)
HX_LIB(int, nghttp3_conn_add_write_offset, NGHTTP3_ERR_NOMEM, (c, id, n), nghttp3_conn *c, int64_t id, size_t n)
HX_LIB(int, nghttp3_conn_add_ack_offset, NGHTTP3_ERR_NOMEM, (c, id, n), nghttp3_conn *c, int64_t id, uint64_t n)
HX_LIB(int, nghttp3_conn_unblock_stream, NGHTTP3_ERR_NOMEM, (c, id), nghttp3_conn *c, int64_t id)
HX_LIB(int, nghttp3_conn_resume_stream, NGHTTP3_ERR_NOMEM, (c, id), nghttp3_conn *c, int64_t id)
HX_LIB(int, nghttp3_conn_close_stream, NGHTTP3_ERR_NOMEM, (c, id, e), nghttp3_conn *c, int64_t id, uint64_t e)
HX_LIB(int, nghttp3_conn_shutdown_stream_read, NGHTTP3_ERR_NOMEM, (c, id), nghttp3_conn *c, int64_t id)
HX_LIB(int, ngtcp2_conn_client_new_versioned, NGTCP2_ERR_NOMEM, (c, d, s, p, v, cv, cb, sv, st, tv, tp, m, u),
       ngtcp2_conn **c, const ngtcp2_cid *d, const ngtcp2_cid *s, const ngtcp2_path *p, uint32_t v, int cv,
       const ngtcp2_callbacks *cb, int sv, const ngtcp2_settings *st, int tv, const ngtcp2_transport_params *tp,
       const ngtcp2_mem *m, void *u)
HX_LIB(int, ngtcp2_conn_open_bidi_stream, NGTCP2_ERR_NOMEM, (c, id, u), ngtcp2_conn *c, int64_t *id, void *u)
HX_LIB(int, ngtcp2_conn_open_uni_stream, NGTCP2_ERR_NOMEM, (c, id, u), ngtcp2_conn *c, int64_t *id, void *u)
HX_LIB(ngtcp2_ssize, ngtcp2_conn_writev_stream_versioned, NGTCP2_ERR_NOMEM,
       (c, p, pv, pi, dest, n, written, f, id, v, vn, ts), ngtcp2_conn *c, ngtcp2_path *p, int pv, ngtcp2_pkt_info *pi,
       uint8_t *dest, size_t n, ngtcp2_ssize *written, uint32_t f, int64_t id, const ngtcp2_vec *v, size_t vn,
       ngtcp2_tstamp ts)
HX_LIB(int, ngtcp2_conn_read_pkt_versioned, NGTCP2_ERR_NOMEM, (c, p, pv, pi, pkt, n, ts), ngtcp2_conn *c,
       const ngtcp2_path *p, int pv, const ngtcp2_pkt_info *pi, const uint8_t *pkt, size_t n, ngtcp2_tstamp ts)
HX_LIB(ngtcp2_ssize, ngtcp2_conn_write_connection_close_versioned, NGTCP2_ERR_NOMEM, (c, p, pv, pi, dest, n, e, ts),
       ngtcp2_conn *c, ngtcp2_path *p, int pv, ngtcp2_pkt_info *pi, uint8_t *dest, size_t n, const ngtcp2_ccerr *e,
       ngtcp2_tstamp ts)
HX_LIB(int, ngtcp2_conn_handle_expiry, NGTCP2_ERR_IDLE_CLOSE, (c, ts), ngtcp2_conn *c, ngtcp2_tstamp ts)
HX_LIB(int, ngtcp2_conn_extend_max_stream_offset, NGTCP2_ERR_NOMEM, (c, id, n), ngtcp2_conn *c, int64_t id, uint64_t n)
HX_LIB(int, ngtcp2_conn_shutdown_stream, NGTCP2_ERR_NOMEM, (c, f, id, e), ngtcp2_conn *c, uint32_t f, int64_t id,
       uint64_t e)
HX_LIB(int, ngtcp2_conn_shutdown_stream_read, NGTCP2_ERR_NOMEM, (c, f, id, e), ngtcp2_conn *c, uint32_t f, int64_t id,
       uint64_t e)
HX_LIB(int, ngtcp2_conn_shutdown_stream_write, NGTCP2_ERR_NOMEM, (c, f, id, e), ngtcp2_conn *c, uint32_t f, int64_t id,
       uint64_t e)
#ifdef HX_H3_OSSL
HX_LIB(int, ngtcp2_crypto_ossl_ctx_new, -1, (c, ssl), ngtcp2_crypto_ossl_ctx **c, SSL *ssl)
HX_LIB(int, ngtcp2_crypto_ossl_configure_client_session, -1, (ssl), SSL *ssl)
#else
HX_LIB(int, ngtcp2_crypto_boringssl_configure_client_context, -1, (ctx), SSL_CTX *ctx)
#endif
#endif

#define HX_CALL(name, ...) hx_torture_##name(__FILE__, __VA_ARGS__)
#define SSL_CTX_new(...) HX_CALL(SSL_CTX_new, __VA_ARGS__)
#define SSL_new(...) HX_CALL(SSL_new, __VA_ARGS__)
#define SSL_set_fd(...) HX_CALL(SSL_set_fd, __VA_ARGS__)
#define SSL_CTX_set_alpn_protos(...) HX_CALL(SSL_CTX_set_alpn_protos, __VA_ARGS__)
#define SSL_set_alpn_protos(...) HX_CALL(SSL_set_alpn_protos, __VA_ARGS__)
#define SSL_CTX_load_verify_locations(...) HX_CALL(SSL_CTX_load_verify_locations, __VA_ARGS__)
#define SSL_CTX_set_default_verify_paths(...) HX_CALL(SSL_CTX_set_default_verify_paths, __VA_ARGS__)
#define X509_VERIFY_PARAM_set1_host(...) HX_CALL(X509_VERIFY_PARAM_set1_host, __VA_ARGS__)
#define X509_VERIFY_PARAM_set1_ip_asc(...) HX_CALL(X509_VERIFY_PARAM_set1_ip_asc, __VA_ARGS__)
#define BIO_new_mem_buf(...) HX_CALL(BIO_new_mem_buf, __VA_ARGS__)
#define RAND_bytes(...) HX_CALL(RAND_bytes, __VA_ARGS__)
#define SSL_connect(...) HX_CALL(SSL_connect, __VA_ARGS__)
#define SSL_read(...) HX_CALL(SSL_read, __VA_ARGS__)
#define SSL_write(...) HX_CALL(SSL_write, __VA_ARGS__)
#define SSL_peek(...) HX_CALL(SSL_peek, __VA_ARGS__)
#define nghttp2_option_new(...) HX_CALL(nghttp2_option_new, __VA_ARGS__)
#define nghttp2_session_callbacks_new(...) HX_CALL(nghttp2_session_callbacks_new, __VA_ARGS__)
#define nghttp2_session_client_new2(...) HX_CALL(nghttp2_session_client_new2, __VA_ARGS__)
#define nghttp2_submit_settings(...) HX_CALL(nghttp2_submit_settings, __VA_ARGS__)
#define nghttp2_session_consume(...) HX_CALL(nghttp2_session_consume, __VA_ARGS__)
#define nghttp2_session_consume_connection(...) HX_CALL(nghttp2_session_consume_connection, __VA_ARGS__)
#define nghttp2_session_set_local_window_size(...) HX_CALL(nghttp2_session_set_local_window_size, __VA_ARGS__)
#define nghttp2_submit_rst_stream(...) HX_CALL(nghttp2_submit_rst_stream, __VA_ARGS__)
#define nghttp2_session_resume_data(...) HX_CALL(nghttp2_session_resume_data, __VA_ARGS__)
#define nghttp2_session_set_stream_user_data(...) HX_CALL(nghttp2_session_set_stream_user_data, __VA_ARGS__)
#if NGHTTP2_VERSION_NUM < 0x013d00
#define nghttp2_submit_request(...) HX_CALL(nghttp2_submit_request, __VA_ARGS__)
#define nghttp2_session_mem_recv(...) HX_CALL(nghttp2_session_mem_recv, __VA_ARGS__)
#define nghttp2_session_mem_send(...) HX_CALL(nghttp2_session_mem_send, __VA_ARGS__)
#else
#define nghttp2_submit_request2(...) HX_CALL(nghttp2_submit_request2, __VA_ARGS__)
#define nghttp2_session_mem_recv2(...) HX_CALL(nghttp2_session_mem_recv2, __VA_ARGS__)
#define nghttp2_session_mem_send2(...) HX_CALL(nghttp2_session_mem_send2, __VA_ARGS__)
#endif
#define inflateInit2_(...) HX_CALL(inflateInit2_, __VA_ARGS__)
#define inflate(...) HX_CALL(inflate, __VA_ARGS__)
#define inflateReset(...) HX_CALL(inflateReset, __VA_ARGS__)
#ifdef HX_H3
#define nghttp3_conn_client_new_versioned(...) HX_CALL(nghttp3_conn_client_new_versioned, __VA_ARGS__)
#define nghttp3_conn_bind_control_stream(...) HX_CALL(nghttp3_conn_bind_control_stream, __VA_ARGS__)
#define nghttp3_conn_bind_qpack_streams(...) HX_CALL(nghttp3_conn_bind_qpack_streams, __VA_ARGS__)
#define nghttp3_conn_submit_request(...) HX_CALL(nghttp3_conn_submit_request, __VA_ARGS__)
#define nghttp3_conn_read_stream2(...) HX_CALL(nghttp3_conn_read_stream2, __VA_ARGS__)
#define nghttp3_conn_writev_stream(...) HX_CALL(nghttp3_conn_writev_stream, __VA_ARGS__)
#define nghttp3_conn_add_write_offset(...) HX_CALL(nghttp3_conn_add_write_offset, __VA_ARGS__)
#define nghttp3_conn_add_ack_offset(...) HX_CALL(nghttp3_conn_add_ack_offset, __VA_ARGS__)
#define nghttp3_conn_unblock_stream(...) HX_CALL(nghttp3_conn_unblock_stream, __VA_ARGS__)
#define nghttp3_conn_resume_stream(...) HX_CALL(nghttp3_conn_resume_stream, __VA_ARGS__)
#define nghttp3_conn_close_stream(...) HX_CALL(nghttp3_conn_close_stream, __VA_ARGS__)
#define nghttp3_conn_shutdown_stream_read(...) HX_CALL(nghttp3_conn_shutdown_stream_read, __VA_ARGS__)
#define ngtcp2_conn_client_new_versioned(...) HX_CALL(ngtcp2_conn_client_new_versioned, __VA_ARGS__)
#define ngtcp2_conn_open_bidi_stream(...) HX_CALL(ngtcp2_conn_open_bidi_stream, __VA_ARGS__)
#define ngtcp2_conn_open_uni_stream(...) HX_CALL(ngtcp2_conn_open_uni_stream, __VA_ARGS__)
#define ngtcp2_conn_writev_stream_versioned(...) HX_CALL(ngtcp2_conn_writev_stream_versioned, __VA_ARGS__)
#define ngtcp2_conn_read_pkt_versioned(...) HX_CALL(ngtcp2_conn_read_pkt_versioned, __VA_ARGS__)
#define ngtcp2_conn_write_connection_close_versioned(...) \
    HX_CALL(ngtcp2_conn_write_connection_close_versioned, __VA_ARGS__)
#define ngtcp2_conn_handle_expiry(...) HX_CALL(ngtcp2_conn_handle_expiry, __VA_ARGS__)
#define ngtcp2_conn_extend_max_stream_offset(...) HX_CALL(ngtcp2_conn_extend_max_stream_offset, __VA_ARGS__)
#define ngtcp2_conn_shutdown_stream(...) HX_CALL(ngtcp2_conn_shutdown_stream, __VA_ARGS__)
#define ngtcp2_conn_shutdown_stream_read(...) HX_CALL(ngtcp2_conn_shutdown_stream_read, __VA_ARGS__)
#define ngtcp2_conn_shutdown_stream_write(...) HX_CALL(ngtcp2_conn_shutdown_stream_write, __VA_ARGS__)
#ifdef HX_H3_OSSL
#define ngtcp2_crypto_ossl_ctx_new(...) HX_CALL(ngtcp2_crypto_ossl_ctx_new, __VA_ARGS__)
#define ngtcp2_crypto_ossl_configure_client_session(...) \
    HX_CALL(ngtcp2_crypto_ossl_configure_client_session, __VA_ARGS__)
#else
#define ngtcp2_crypto_boringssl_configure_client_context(...) \
    HX_CALL(ngtcp2_crypto_boringssl_configure_client_context, __VA_ARGS__)
#endif
#endif

#endif
