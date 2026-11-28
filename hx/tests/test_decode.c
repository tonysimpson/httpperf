#include <stdio.h>
#include <string.h>

#include "../src/decode.h"

static int failures;

#define CHECK(cond)                                                  \
    do {                                                             \
        if (!(cond)) {                                               \
            printf("FAILED %s:%d: %s\n", __func__, __LINE__, #cond); \
            failures++;                                              \
        }                                                            \
    } while (0)

static size_t compress_with(int window, const char *in, size_t len, char *out, size_t cap) {
    z_stream z = {0};
    deflateInit2(&z, Z_DEFAULT_COMPRESSION, Z_DEFLATED, window, 8, Z_DEFAULT_STRATEGY);
    z.next_in = (Bytef *)in;
    z.avail_in = (uInt)len;
    z.next_out = (Bytef *)out;
    z.avail_out = (uInt)cap;
    deflate(&z, Z_FINISH);
    size_t n = z.total_out;
    deflateEnd(&z);
    return n;
}

static size_t gzip(const char *in, size_t len, char *out, size_t cap) {
    return compress_with(16 + MAX_WBITS, in, len, out, cap);
}

static hx_buf decode(const char *coding, const char *in, size_t len, size_t step, int *rc) {
    hx_decoder d = {0};
    hx_buf out = {0};
    *rc = hx_decoder_start(&d, coding, strlen(coding));
    for (size_t at = 0; *rc == 1 && at < len; at += step) {
        if (hx_decoder_feed(&d, in + at, len - at < step ? len - at : step, &out) == -1) {
            *rc = -1;
        }
    }
    hx_decoder_free(&d);
    return out;
}

static bool decodes_to(const char *coding, const char *in, size_t len, size_t step, const char *want) {
    int rc;
    hx_buf out = decode(coding, in, len, step, &rc);
    bool ok = rc == 1 && out.len == strlen(want) && memcmp(out.data, want, out.len) == 0;
    hx_buf_free(&out);
    return ok;
}

static void test_gzip(void) {
    char z[256];
    size_t n = gzip("hello", 5, z, sizeof(z));
    CHECK(decodes_to("gzip", z, n, n, "hello"));
}

static void test_deflate_with_a_zlib_header(void) {
    char z[256];
    size_t n = compress_with(MAX_WBITS, "hello", 5, z, sizeof(z));
    CHECK(decodes_to("deflate", z, n, n, "hello"));
}

static void test_deflate_without_a_zlib_header(void) {
    char z[256];
    size_t n = compress_with(-MAX_WBITS, "hello", 5, z, sizeof(z));
    CHECK(decodes_to("deflate", z, n, n, "hello"));
}

static void test_raw_deflate_one_byte_at_a_time(void) {
    char z[256];
    size_t n = compress_with(-MAX_WBITS, "hello", 5, z, sizeof(z));
    CHECK(decodes_to("deflate", z, n, 1, "hello"));
}

static void test_gzip_twice(void) {
    char once[256], twice[256];
    size_t n = gzip("hello", 5, once, sizeof(once));
    size_t m = gzip(once, n, twice, sizeof(twice));
    CHECK(decodes_to("gzip, gzip", twice, m, m, "hello"));
}

static void test_deflate_then_gzip_is_undone_in_reverse(void) {
    char once[256], twice[256];
    size_t n = compress_with(MAX_WBITS, "hello", 5, once, sizeof(once));
    size_t m = gzip(once, n, twice, sizeof(twice));
    CHECK(decodes_to("deflate, gzip", twice, m, 3, "hello"));
}

static void test_a_big_body_one_byte_at_a_time(void) {
    static char big[100000], z[120000];
    for (size_t i = 0; i < sizeof(big) - 1; i++) {
        big[i] = (char)('a' + (i * 7919) % 26);
    }
    size_t n = gzip(big, sizeof(big) - 1, z, sizeof(z));
    CHECK(decodes_to("gzip", z, n, 1, big));
}

static void test_identity_alone_needs_no_decoding(void) {
    hx_decoder d = {0};
    CHECK(hx_decoder_start(&d, "identity", 8) == 0);
    hx_decoder_free(&d);
}

static void test_an_unknown_coding_is_refused(void) {
    hx_decoder d = {0};
    CHECK(hx_decoder_start(&d, "br", 2) == -1);
    hx_decoder_free(&d);
}

static void test_every_member_of_a_gzip_body_is_decoded(void) {
    char z[512];
    size_t n = gzip("hello ", 6, z, sizeof(z));
    n += gzip("world", 5, z + n, sizeof(z) - n);
    CHECK(decodes_to("gzip", z, n, n, "hello world"));
}

static void test_gzip_members_split_across_feeds_are_all_decoded(void) {
    char z[512];
    size_t n = gzip("hello ", 6, z, sizeof(z));
    n += gzip("world", 5, z + n, sizeof(z) - n);
    CHECK(decodes_to("gzip", z, n, 1, "hello world"));
}

static void test_bytes_after_a_gzip_member_that_are_not_gzip_are_an_error(void) {
    char z[512];
    size_t n = gzip("hello", 5, z, sizeof(z));
    memcpy(z + n, "junk", 4);
    int rc;
    hx_buf out = decode("gzip", z, n + 4, n + 4, &rc);
    CHECK(rc == -1);
    hx_buf_free(&out);
}

static bool complete_after(const char *coding, const char *in, size_t len) {
    hx_decoder d = {0};
    hx_buf out = {0};
    hx_decoder_start(&d, coding, strlen(coding));
    bool fed = hx_decoder_feed(&d, in, len, &out) == 0;
    bool complete = fed && hx_decoder_complete(&d);
    hx_decoder_free(&d);
    hx_buf_free(&out);
    return complete;
}

static void test_a_whole_gzip_body_is_complete(void) {
    char z[256];
    size_t n = gzip("hello", 5, z, sizeof(z));
    CHECK(complete_after("gzip", z, n));
}

static void test_a_cut_off_gzip_body_is_not_complete(void) {
    char z[256];
    size_t n = gzip("hello", 5, z, sizeof(z));
    CHECK(!complete_after("gzip", z, n - 4));
}

static void test_a_cut_off_deflate_body_is_not_complete(void) {
    char z[256];
    size_t n = compress_with(MAX_WBITS, "hello", 5, z, sizeof(z));
    CHECK(!complete_after("deflate", z, n - 2));
}

static void test_an_empty_body_is_complete(void) { CHECK(complete_after("gzip", "", 0)); }

static void test_five_codings_are_refused(void) {
    hx_decoder d = {0};
    const char *coding = "gzip, gzip, gzip, gzip, gzip";
    CHECK(hx_decoder_start(&d, coding, strlen(coding)) == -1);
    hx_decoder_free(&d);
}

static char zeros[16 << 20];

static void test_gzip_of_many_zeros_decodes(void) {
    static char z[1 << 20];
    size_t n = gzip(zeros, sizeof(zeros), z, sizeof(z));
    int rc;
    hx_buf out = decode("gzip", z, n, 1, &rc);
    CHECK(rc == 1 && out.len == sizeof(zeros));
    hx_buf_free(&out);
}

static void test_gzip_of_many_zeros_decodes_in_one_feed(void) {
    static char z[1 << 20];
    size_t n = gzip(zeros, sizeof(zeros), z, sizeof(z));
    int rc;
    hx_buf out = decode("gzip", z, n, n, &rc);
    CHECK(rc == 1 && out.len == sizeof(zeros));
    hx_buf_free(&out);
}

static void test_stacked_gzip_that_expands_too_far_is_an_error(void) {
    static char once[1 << 20], twice[1 << 20], thrice[1 << 20];
    size_t n = gzip(zeros, sizeof(zeros), once, sizeof(once));
    n = gzip(once, n, twice, sizeof(twice));
    n = gzip(twice, n, thrice, sizeof(thrice));
    int rc;
    hx_buf out = decode("gzip, gzip, gzip", thrice, n, n, &rc);
    CHECK(rc == -1);
    hx_buf_free(&out);
}

static void test_corrupt_gzip_is_an_error(void) {
    int rc;
    hx_buf out = decode("gzip", "not gzip at all", 15, 15, &rc);
    CHECK(rc == -1);
    hx_buf_free(&out);
}

int main(void) {
    test_gzip();
    test_deflate_with_a_zlib_header();
    test_deflate_without_a_zlib_header();
    test_raw_deflate_one_byte_at_a_time();
    test_gzip_twice();
    test_deflate_then_gzip_is_undone_in_reverse();
    test_a_big_body_one_byte_at_a_time();
    test_identity_alone_needs_no_decoding();
    test_an_unknown_coding_is_refused();
    test_corrupt_gzip_is_an_error();
    test_five_codings_are_refused();
    test_gzip_of_many_zeros_decodes();
    test_gzip_of_many_zeros_decodes_in_one_feed();
    test_stacked_gzip_that_expands_too_far_is_an_error();
    test_a_whole_gzip_body_is_complete();
    test_a_cut_off_gzip_body_is_not_complete();
    test_a_cut_off_deflate_body_is_not_complete();
    test_an_empty_body_is_complete();
    test_every_member_of_a_gzip_body_is_decoded();
    test_gzip_members_split_across_feeds_are_all_decoded();
    test_bytes_after_a_gzip_member_that_are_not_gzip_are_an_error();
    printf(failures ? "%d failed\n" : "all passed\n", failures);
    return failures != 0;
}
