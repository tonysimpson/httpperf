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
#define HX_FAIL(name, error, call) (hx_torture_library_fails(#name, __FILE__) ? (error) : call)

#define nghttp2_option_new(...) HX_FAIL(nghttp2_option_new, NGHTTP2_ERR_NOMEM, nghttp2_option_new(__VA_ARGS__))
#define nghttp2_session_callbacks_new(...)                                                                       \
    HX_FAIL(nghttp2_session_callbacks_new, NGHTTP2_ERR_NOMEM, nghttp2_session_callbacks_new(__VA_ARGS__))
#define nghttp2_session_client_new2(...)                                                                         \
    HX_FAIL(nghttp2_session_client_new2, NGHTTP2_ERR_NOMEM, nghttp2_session_client_new2(__VA_ARGS__))
#define nghttp2_submit_settings(...)                                                                             \
    HX_FAIL(nghttp2_submit_settings, NGHTTP2_ERR_NOMEM, nghttp2_submit_settings(__VA_ARGS__))
#define nghttp2_session_consume(...)                                                                             \
    HX_FAIL(nghttp2_session_consume, NGHTTP2_ERR_NOMEM, nghttp2_session_consume(__VA_ARGS__))
#define nghttp2_session_consume_connection(...)                                                                  \
    HX_FAIL(nghttp2_session_consume_connection, NGHTTP2_ERR_NOMEM, nghttp2_session_consume_connection(__VA_ARGS__))
#define nghttp2_session_set_local_window_size(...)                                                               \
    HX_FAIL(nghttp2_session_set_local_window_size, NGHTTP2_ERR_NOMEM,                                            \
            nghttp2_session_set_local_window_size(__VA_ARGS__))
#define nghttp2_submit_rst_stream(...)                                                                           \
    HX_FAIL(nghttp2_submit_rst_stream, NGHTTP2_ERR_NOMEM, nghttp2_submit_rst_stream(__VA_ARGS__))
#define nghttp2_session_resume_data(...)                                                                         \
    HX_FAIL(nghttp2_session_resume_data, NGHTTP2_ERR_INVALID_ARGUMENT, nghttp2_session_resume_data(__VA_ARGS__))
#define nghttp2_session_set_stream_user_data(...)                                                                \
    HX_FAIL(nghttp2_session_set_stream_user_data, NGHTTP2_ERR_INVALID_ARGUMENT,                                  \
            nghttp2_session_set_stream_user_data(__VA_ARGS__))
#if NGHTTP2_VERSION_NUM < 0x013d00
#define nghttp2_submit_request(...)                                                                              \
    HX_FAIL(nghttp2_submit_request, NGHTTP2_ERR_NOMEM, nghttp2_submit_request(__VA_ARGS__))
#define nghttp2_session_mem_recv(...)                                                                            \
    HX_FAIL(nghttp2_session_mem_recv, NGHTTP2_ERR_NOMEM, nghttp2_session_mem_recv(__VA_ARGS__))
#define nghttp2_session_mem_send(...)                                                                            \
    HX_FAIL(nghttp2_session_mem_send, NGHTTP2_ERR_NOMEM, nghttp2_session_mem_send(__VA_ARGS__))
#else
#define nghttp2_submit_request2(...)                                                                             \
    HX_FAIL(nghttp2_submit_request2, NGHTTP2_ERR_NOMEM, nghttp2_submit_request2(__VA_ARGS__))
#define nghttp2_session_mem_recv2(...)                                                                           \
    HX_FAIL(nghttp2_session_mem_recv2, NGHTTP2_ERR_NOMEM, nghttp2_session_mem_recv2(__VA_ARGS__))
#define nghttp2_session_mem_send2(...)                                                                           \
    HX_FAIL(nghttp2_session_mem_send2, NGHTTP2_ERR_NOMEM, nghttp2_session_mem_send2(__VA_ARGS__))
#endif

#undef inflateInit2_
#define inflateInit2_(...) HX_FAIL(inflateInit2, Z_MEM_ERROR, inflateInit2_(__VA_ARGS__))
#define inflate(...) HX_FAIL(inflate, Z_MEM_ERROR, inflate(__VA_ARGS__))
#define inflateReset(...) HX_FAIL(inflateReset, Z_STREAM_ERROR, inflateReset(__VA_ARGS__))

#ifdef HX_H3
#define nghttp3_conn_client_new_versioned(...)                                                                   \
    HX_FAIL(nghttp3_conn_client_new, NGHTTP3_ERR_NOMEM, nghttp3_conn_client_new_versioned(__VA_ARGS__))
#define nghttp3_conn_bind_control_stream(...)                                                                    \
    HX_FAIL(nghttp3_conn_bind_control_stream, NGHTTP3_ERR_NOMEM, nghttp3_conn_bind_control_stream(__VA_ARGS__))
#define nghttp3_conn_bind_qpack_streams(...)                                                                     \
    HX_FAIL(nghttp3_conn_bind_qpack_streams, NGHTTP3_ERR_NOMEM, nghttp3_conn_bind_qpack_streams(__VA_ARGS__))
#define nghttp3_conn_submit_request(...)                                                                         \
    HX_FAIL(nghttp3_conn_submit_request, NGHTTP3_ERR_NOMEM, nghttp3_conn_submit_request(__VA_ARGS__))
#define nghttp3_conn_read_stream2(...)                                                                           \
    HX_FAIL(nghttp3_conn_read_stream2, NGHTTP3_ERR_NOMEM, nghttp3_conn_read_stream2(__VA_ARGS__))
#define nghttp3_conn_writev_stream(...)                                                                          \
    HX_FAIL(nghttp3_conn_writev_stream, NGHTTP3_ERR_NOMEM, nghttp3_conn_writev_stream(__VA_ARGS__))
#define nghttp3_conn_add_write_offset(...)                                                                       \
    HX_FAIL(nghttp3_conn_add_write_offset, NGHTTP3_ERR_NOMEM, nghttp3_conn_add_write_offset(__VA_ARGS__))
#define nghttp3_conn_add_ack_offset(...)                                                                         \
    HX_FAIL(nghttp3_conn_add_ack_offset, NGHTTP3_ERR_NOMEM, nghttp3_conn_add_ack_offset(__VA_ARGS__))
#define nghttp3_conn_unblock_stream(...)                                                                         \
    HX_FAIL(nghttp3_conn_unblock_stream, NGHTTP3_ERR_NOMEM, nghttp3_conn_unblock_stream(__VA_ARGS__))
#define nghttp3_conn_resume_stream(...)                                                                          \
    HX_FAIL(nghttp3_conn_resume_stream, NGHTTP3_ERR_NOMEM, nghttp3_conn_resume_stream(__VA_ARGS__))
#define nghttp3_conn_close_stream(...)                                                                           \
    HX_FAIL(nghttp3_conn_close_stream, NGHTTP3_ERR_NOMEM, nghttp3_conn_close_stream(__VA_ARGS__))
#define nghttp3_conn_shutdown_stream_read(...)                                                                   \
    HX_FAIL(nghttp3_conn_shutdown_stream_read, NGHTTP3_ERR_NOMEM, nghttp3_conn_shutdown_stream_read(__VA_ARGS__))
#define ngtcp2_conn_client_new_versioned(...)                                                                    \
    HX_FAIL(ngtcp2_conn_client_new, NGTCP2_ERR_NOMEM, ngtcp2_conn_client_new_versioned(__VA_ARGS__))
#define ngtcp2_conn_open_bidi_stream(...)                                                                        \
    HX_FAIL(ngtcp2_conn_open_bidi_stream, NGTCP2_ERR_NOMEM, ngtcp2_conn_open_bidi_stream(__VA_ARGS__))
#define ngtcp2_conn_open_uni_stream(...)                                                                         \
    HX_FAIL(ngtcp2_conn_open_uni_stream, NGTCP2_ERR_NOMEM, ngtcp2_conn_open_uni_stream(__VA_ARGS__))
#define ngtcp2_conn_writev_stream_versioned(...)                                                                 \
    HX_FAIL(ngtcp2_conn_writev_stream, NGTCP2_ERR_NOMEM, ngtcp2_conn_writev_stream_versioned(__VA_ARGS__))
#define ngtcp2_conn_read_pkt_versioned(...)                                                                      \
    HX_FAIL(ngtcp2_conn_read_pkt, NGTCP2_ERR_NOMEM, ngtcp2_conn_read_pkt_versioned(__VA_ARGS__))
#define ngtcp2_conn_write_connection_close_versioned(...)                                                        \
    HX_FAIL(ngtcp2_conn_write_connection_close, NGTCP2_ERR_NOMEM,                                                 \
            ngtcp2_conn_write_connection_close_versioned(__VA_ARGS__))
#define ngtcp2_conn_handle_expiry(...)                                                                           \
    HX_FAIL(ngtcp2_conn_handle_expiry, NGTCP2_ERR_IDLE_CLOSE, ngtcp2_conn_handle_expiry(__VA_ARGS__))
#define ngtcp2_conn_extend_max_stream_offset(...)                                                                \
    HX_FAIL(ngtcp2_conn_extend_max_stream_offset, NGTCP2_ERR_NOMEM, ngtcp2_conn_extend_max_stream_offset(__VA_ARGS__))
#define ngtcp2_conn_shutdown_stream(...)                                                                         \
    HX_FAIL(ngtcp2_conn_shutdown_stream, NGTCP2_ERR_NOMEM, ngtcp2_conn_shutdown_stream(__VA_ARGS__))
#define ngtcp2_conn_shutdown_stream_read(...)                                                                    \
    HX_FAIL(ngtcp2_conn_shutdown_stream_read, NGTCP2_ERR_NOMEM, ngtcp2_conn_shutdown_stream_read(__VA_ARGS__))
#define ngtcp2_conn_shutdown_stream_write(...)                                                                   \
    HX_FAIL(ngtcp2_conn_shutdown_stream_write, NGTCP2_ERR_NOMEM, ngtcp2_conn_shutdown_stream_write(__VA_ARGS__))
#ifdef HX_H3_OSSL
#define ngtcp2_crypto_ossl_ctx_new(...) HX_FAIL(ngtcp2_crypto_ossl_ctx_new, -1, ngtcp2_crypto_ossl_ctx_new(__VA_ARGS__))
#define ngtcp2_crypto_ossl_configure_client_session(...)                                                         \
    HX_FAIL(ngtcp2_crypto_ossl_configure_client_session, -1, ngtcp2_crypto_ossl_configure_client_session(__VA_ARGS__))
#else
#define ngtcp2_crypto_boringssl_configure_client_context(...)                                                    \
    HX_FAIL(ngtcp2_crypto_boringssl_configure_client_context, -1,                                                 \
            ngtcp2_crypto_boringssl_configure_client_context(__VA_ARGS__))
#endif
#endif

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

#define HX_FAIL(name, error, call) (hx_torture_library_fails(#name, __FILE__) ? (error) : call)

#define nghttp2_option_new(...) HX_FAIL(nghttp2_option_new, NGHTTP2_ERR_NOMEM, nghttp2_option_new(__VA_ARGS__))
#define nghttp2_session_callbacks_new(...)                                                                       \
    HX_FAIL(nghttp2_session_callbacks_new, NGHTTP2_ERR_NOMEM, nghttp2_session_callbacks_new(__VA_ARGS__))
#define nghttp2_session_client_new2(...)                                                                         \
    HX_FAIL(nghttp2_session_client_new2, NGHTTP2_ERR_NOMEM, nghttp2_session_client_new2(__VA_ARGS__))
#define nghttp2_submit_settings(...)                                                                             \
    HX_FAIL(nghttp2_submit_settings, NGHTTP2_ERR_NOMEM, nghttp2_submit_settings(__VA_ARGS__))
#define nghttp2_session_consume(...)                                                                             \
    HX_FAIL(nghttp2_session_consume, NGHTTP2_ERR_NOMEM, nghttp2_session_consume(__VA_ARGS__))
#define nghttp2_session_consume_connection(...)                                                                  \
    HX_FAIL(nghttp2_session_consume_connection, NGHTTP2_ERR_NOMEM, nghttp2_session_consume_connection(__VA_ARGS__))
#define nghttp2_session_set_local_window_size(...)                                                               \
    HX_FAIL(nghttp2_session_set_local_window_size, NGHTTP2_ERR_NOMEM,                                            \
            nghttp2_session_set_local_window_size(__VA_ARGS__))
#define nghttp2_submit_rst_stream(...)                                                                           \
    HX_FAIL(nghttp2_submit_rst_stream, NGHTTP2_ERR_NOMEM, nghttp2_submit_rst_stream(__VA_ARGS__))
#define nghttp2_session_resume_data(...)                                                                         \
    HX_FAIL(nghttp2_session_resume_data, NGHTTP2_ERR_INVALID_ARGUMENT, nghttp2_session_resume_data(__VA_ARGS__))
#define nghttp2_session_set_stream_user_data(...)                                                                \
    HX_FAIL(nghttp2_session_set_stream_user_data, NGHTTP2_ERR_INVALID_ARGUMENT,                                  \
            nghttp2_session_set_stream_user_data(__VA_ARGS__))
#if NGHTTP2_VERSION_NUM < 0x013d00
#define nghttp2_submit_request(...)                                                                              \
    HX_FAIL(nghttp2_submit_request, NGHTTP2_ERR_NOMEM, nghttp2_submit_request(__VA_ARGS__))
#define nghttp2_session_mem_recv(...)                                                                            \
    HX_FAIL(nghttp2_session_mem_recv, NGHTTP2_ERR_NOMEM, nghttp2_session_mem_recv(__VA_ARGS__))
#define nghttp2_session_mem_send(...)                                                                            \
    HX_FAIL(nghttp2_session_mem_send, NGHTTP2_ERR_NOMEM, nghttp2_session_mem_send(__VA_ARGS__))
#else
#define nghttp2_submit_request2(...)                                                                             \
    HX_FAIL(nghttp2_submit_request2, NGHTTP2_ERR_NOMEM, nghttp2_submit_request2(__VA_ARGS__))
#define nghttp2_session_mem_recv2(...)                                                                           \
    HX_FAIL(nghttp2_session_mem_recv2, NGHTTP2_ERR_NOMEM, nghttp2_session_mem_recv2(__VA_ARGS__))
#define nghttp2_session_mem_send2(...)                                                                           \
    HX_FAIL(nghttp2_session_mem_send2, NGHTTP2_ERR_NOMEM, nghttp2_session_mem_send2(__VA_ARGS__))
#endif

#undef inflateInit2_
#define inflateInit2_(...) HX_FAIL(inflateInit2, Z_MEM_ERROR, inflateInit2_(__VA_ARGS__))
#define inflate(...) HX_FAIL(inflate, Z_MEM_ERROR, inflate(__VA_ARGS__))
#define inflateReset(...) HX_FAIL(inflateReset, Z_STREAM_ERROR, inflateReset(__VA_ARGS__))

#ifdef HX_H3
#define nghttp3_conn_client_new_versioned(...)                                                                   \
    HX_FAIL(nghttp3_conn_client_new, NGHTTP3_ERR_NOMEM, nghttp3_conn_client_new_versioned(__VA_ARGS__))
#define nghttp3_conn_bind_control_stream(...)                                                                    \
    HX_FAIL(nghttp3_conn_bind_control_stream, NGHTTP3_ERR_NOMEM, nghttp3_conn_bind_control_stream(__VA_ARGS__))
#define nghttp3_conn_bind_qpack_streams(...)                                                                     \
    HX_FAIL(nghttp3_conn_bind_qpack_streams, NGHTTP3_ERR_NOMEM, nghttp3_conn_bind_qpack_streams(__VA_ARGS__))
#define nghttp3_conn_submit_request(...)                                                                         \
    HX_FAIL(nghttp3_conn_submit_request, NGHTTP3_ERR_NOMEM, nghttp3_conn_submit_request(__VA_ARGS__))
#define nghttp3_conn_read_stream2(...)                                                                           \
    HX_FAIL(nghttp3_conn_read_stream2, NGHTTP3_ERR_NOMEM, nghttp3_conn_read_stream2(__VA_ARGS__))
#define nghttp3_conn_writev_stream(...)                                                                          \
    HX_FAIL(nghttp3_conn_writev_stream, NGHTTP3_ERR_NOMEM, nghttp3_conn_writev_stream(__VA_ARGS__))
#define nghttp3_conn_add_write_offset(...)                                                                       \
    HX_FAIL(nghttp3_conn_add_write_offset, NGHTTP3_ERR_NOMEM, nghttp3_conn_add_write_offset(__VA_ARGS__))
#define nghttp3_conn_add_ack_offset(...)                                                                         \
    HX_FAIL(nghttp3_conn_add_ack_offset, NGHTTP3_ERR_NOMEM, nghttp3_conn_add_ack_offset(__VA_ARGS__))
#define nghttp3_conn_unblock_stream(...)                                                                         \
    HX_FAIL(nghttp3_conn_unblock_stream, NGHTTP3_ERR_NOMEM, nghttp3_conn_unblock_stream(__VA_ARGS__))
#define nghttp3_conn_resume_stream(...)                                                                          \
    HX_FAIL(nghttp3_conn_resume_stream, NGHTTP3_ERR_NOMEM, nghttp3_conn_resume_stream(__VA_ARGS__))
#define nghttp3_conn_close_stream(...)                                                                           \
    HX_FAIL(nghttp3_conn_close_stream, NGHTTP3_ERR_NOMEM, nghttp3_conn_close_stream(__VA_ARGS__))
#define nghttp3_conn_shutdown_stream_read(...)                                                                   \
    HX_FAIL(nghttp3_conn_shutdown_stream_read, NGHTTP3_ERR_NOMEM, nghttp3_conn_shutdown_stream_read(__VA_ARGS__))
#define ngtcp2_conn_client_new_versioned(...)                                                                    \
    HX_FAIL(ngtcp2_conn_client_new, NGTCP2_ERR_NOMEM, ngtcp2_conn_client_new_versioned(__VA_ARGS__))
#define ngtcp2_conn_open_bidi_stream(...)                                                                        \
    HX_FAIL(ngtcp2_conn_open_bidi_stream, NGTCP2_ERR_NOMEM, ngtcp2_conn_open_bidi_stream(__VA_ARGS__))
#define ngtcp2_conn_open_uni_stream(...)                                                                         \
    HX_FAIL(ngtcp2_conn_open_uni_stream, NGTCP2_ERR_NOMEM, ngtcp2_conn_open_uni_stream(__VA_ARGS__))
#define ngtcp2_conn_writev_stream_versioned(...)                                                                 \
    HX_FAIL(ngtcp2_conn_writev_stream, NGTCP2_ERR_NOMEM, ngtcp2_conn_writev_stream_versioned(__VA_ARGS__))
#define ngtcp2_conn_read_pkt_versioned(...)                                                                      \
    HX_FAIL(ngtcp2_conn_read_pkt, NGTCP2_ERR_NOMEM, ngtcp2_conn_read_pkt_versioned(__VA_ARGS__))
#define ngtcp2_conn_write_connection_close_versioned(...)                                                        \
    HX_FAIL(ngtcp2_conn_write_connection_close, NGTCP2_ERR_NOMEM,                                                 \
            ngtcp2_conn_write_connection_close_versioned(__VA_ARGS__))
#define ngtcp2_conn_handle_expiry(...)                                                                           \
    HX_FAIL(ngtcp2_conn_handle_expiry, NGTCP2_ERR_IDLE_CLOSE, ngtcp2_conn_handle_expiry(__VA_ARGS__))
#define ngtcp2_conn_extend_max_stream_offset(...)                                                                \
    HX_FAIL(ngtcp2_conn_extend_max_stream_offset, NGTCP2_ERR_NOMEM, ngtcp2_conn_extend_max_stream_offset(__VA_ARGS__))
#define ngtcp2_conn_shutdown_stream(...)                                                                         \
    HX_FAIL(ngtcp2_conn_shutdown_stream, NGTCP2_ERR_NOMEM, ngtcp2_conn_shutdown_stream(__VA_ARGS__))
#define ngtcp2_conn_shutdown_stream_read(...)                                                                    \
    HX_FAIL(ngtcp2_conn_shutdown_stream_read, NGTCP2_ERR_NOMEM, ngtcp2_conn_shutdown_stream_read(__VA_ARGS__))
#define ngtcp2_conn_shutdown_stream_write(...)                                                                   \
    HX_FAIL(ngtcp2_conn_shutdown_stream_write, NGTCP2_ERR_NOMEM, ngtcp2_conn_shutdown_stream_write(__VA_ARGS__))
#ifdef HX_H3_OSSL
#define ngtcp2_crypto_ossl_ctx_new(...) HX_FAIL(ngtcp2_crypto_ossl_ctx_new, -1, ngtcp2_crypto_ossl_ctx_new(__VA_ARGS__))
#define ngtcp2_crypto_ossl_configure_client_session(...)                                                         \
    HX_FAIL(ngtcp2_crypto_ossl_configure_client_session, -1, ngtcp2_crypto_ossl_configure_client_session(__VA_ARGS__))
#else
#define ngtcp2_crypto_boringssl_configure_client_context(...)                                                    \
    HX_FAIL(ngtcp2_crypto_boringssl_configure_client_context, -1,                                                 \
            ngtcp2_crypto_boringssl_configure_client_context(__VA_ARGS__))
#endif
#endif

#endif
