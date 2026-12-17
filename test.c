#include "cat2.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond) do {                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static int convert(const unsigned char *src, size_t len,
                   unsigned char **out, size_t *out_len,
                   const cat2_options_t *opts, cat2_detect_stats_t *stats) {
    *out = NULL;
    *out_len = 0;
    return cat2_convert_buffer(src, len, out, out_len, opts, stats);
}

static void test_ascii_conversion(void) {
    const char *ascii_input = "Hello, World!\nThis is a standard ASCII text string.\n";
    unsigned char *out = NULL;
    size_t out_len = 0;
    cat2_detect_stats_t stats;

    CHECK(convert((const unsigned char*)ascii_input, strlen(ascii_input),
                  &out, &out_len, NULL, &stats) == 0);
    CHECK(out != NULL);
    CHECK(out_len == strlen(ascii_input));
    CHECK(strcmp((char*)out, ascii_input) == 0);
    CHECK(stats.dominant_encoding == CAT2_ENC_ASCII);
    CHECK(stats.ascii_bytes > 0);
    CHECK(stats.lines_processed == 2);
    free(out);
}

static void test_ebcdic_conversion(void) {
    /* "Hello z/OS!\n" in EBCDIC-1047 */
    const unsigned char ebcdic_input[] = {
        0xC8, 0x85, 0x93, 0x93, 0x96, 0x40, 0xA9, 0x61, 0xD6, 0xE2, 0x5A, 0x15
    };

    unsigned char *out = NULL;
    size_t out_len = 0;
    cat2_detect_stats_t stats;

    CHECK(convert(ebcdic_input, sizeof(ebcdic_input), &out, &out_len, NULL, &stats) == 0);
    CHECK(out != NULL);
    CHECK(strcmp((char*)out, "Hello z/OS!\n") == 0);
    CHECK(stats.dominant_encoding == CAT2_ENC_EBCDIC);
    CHECK(stats.ebcdic_bytes > 0);
    free(out);
}

static void test_utf8_conversion(void) {
    const char *utf8_input = "UTF-8 test: café, 🚀 rocket, and 你好世界!\n";
    unsigned char *out = NULL;
    size_t out_len = 0;
    cat2_detect_stats_t stats;

    CHECK(convert((const unsigned char*)utf8_input, strlen(utf8_input),
                  &out, &out_len, NULL, &stats) == 0);
    CHECK(out != NULL);
    CHECK(strcmp((char*)out, utf8_input) == 0);
    CHECK(stats.dominant_encoding == CAT2_ENC_UTF8);
    CHECK(stats.utf8_bytes > 0);
    free(out);
}

static void test_mixed_conversion(void) {
    /* Line 1: ASCII "Part 1: ASCII\n", line 2: EBCDIC "Part 2: EBCDIC\n" */
    const unsigned char line1[] = "Part 1: ASCII\n";
    const unsigned char line2_ebcdic[] = {
        0xD7, 0x81, 0x99, 0xA3, 0x40, 0xF2, 0x7A, 0x40,
        0xC5, 0xC2, 0xC3, 0xC4, 0xC9, 0xC3, 0x15
    };

    unsigned char mixed[256];
    memcpy(mixed, line1, sizeof(line1) - 1);
    memcpy(mixed + sizeof(line1) - 1, line2_ebcdic, sizeof(line2_ebcdic));
    size_t total_len = (sizeof(line1) - 1) + sizeof(line2_ebcdic);

    unsigned char *out = NULL;
    size_t out_len = 0;
    cat2_detect_stats_t stats;

    CHECK(convert(mixed, total_len, &out, &out_len, NULL, &stats) == 0);
    CHECK(out != NULL);
    CHECK(strstr((char*)out, "Part 1: ASCII\n") != NULL);
    CHECK(strstr((char*)out, "Part 2: EBCDIC\n") != NULL);
    CHECK(stats.lines_processed == 2);
    free(out);
}

/* Byte that has no ASCII representation must not end the line: the rest of the
   line keeps the codepage chosen for it. EBCDIC 0x4A is the cent sign. */
static void test_unmapped_byte_keeps_codepage(void) {
    const unsigned char ebcdic[] = {
        0xC1, 0xC2, 0xC3, 0x4A, 0xC4, 0xC5, 0xC6, 0x15
    };
    unsigned char *out = NULL;
    size_t out_len = 0;
    cat2_detect_stats_t stats;

    CHECK(convert(ebcdic, sizeof(ebcdic), &out, &out_len, NULL, &stats) == 0);
    CHECK(out != NULL);
    CHECK(strcmp((char*)out, "ABC.DEF\n") == 0);
    CHECK(strchr((char*)out, 'J') == NULL);
    CHECK(stats.lines_processed == 1);
    free(out);
}

/* ANSI colour codes are ordinary control bytes and must survive a pipe. */
static void test_ansi_escapes(void) {
    const char *in = "\x1b[31mred\x1b[0m plain\n";
    unsigned char *out = NULL;
    size_t out_len = 0;

    CHECK(convert((const unsigned char*)in, strlen(in), &out, &out_len, NULL, NULL) == 0);
    CHECK(out != NULL);
    CHECK(strcmp((char*)out, in) == 0);
    free(out);
}

/* A double conversion is what a mistagged transfer produces: ASCII run through
   a2e twice, or EBCDIC run through e2a twice. Both must decode. */
static void test_double_converted(void) {
    const char *plain = "Double conversion test: abc XYZ 0123\n";
    size_t n = strlen(plain);
    unsigned char decoded[256];

    for (size_t i = 0; i < n; i++) {
        decoded[i] = cat2_a2e[cat2_a2e[(unsigned char)plain[i]]];
    }
    unsigned char *out = NULL;
    size_t out_len = 0;
    cat2_detect_stats_t stats;

    CHECK(convert(decoded, n, &out, &out_len, NULL, &stats) == 0);
    CHECK(out != NULL);
    CHECK(strcmp((char*)out, plain) == 0);
    CHECK(stats.dominant_encoding == CAT2_ENC_DOUBLE_ASCII);
    CHECK(stats.double_ascii_bytes == n);
    free(out);

    for (size_t i = 0; i < n; i++) {
        decoded[i] = cat2_e2a[cat2_e2a[cat2_a2e[(unsigned char)plain[i]]]];
    }
    out = NULL;
    CHECK(convert(decoded, n, &out, &out_len, NULL, &stats) == 0);
    CHECK(out != NULL);
    CHECK(strcmp((char*)out, plain) == 0);
    CHECK(stats.dominant_encoding == CAT2_ENC_DOUBLE_EBCDIC);
    CHECK(stats.double_ebcdic_bytes == n);
    free(out);
}

/* 0x25 is the line feed of IBM-1047 and must break lines like 0x15 does. */
static void test_ebcdic_lf(void) {
    const unsigned char ebcdic[] = {0xC1, 0xC2, 0xC3, 0x25, 0xC4, 0xC5, 0xC6, 0x25};
    unsigned char *out = NULL;
    size_t out_len = 0;
    cat2_detect_stats_t stats;

    CHECK(convert(ebcdic, sizeof(ebcdic), &out, &out_len, NULL, &stats) == 0);
    CHECK(out != NULL);
    CHECK(strcmp((char*)out, "ABC\nDEF\n") == 0);
    CHECK(stats.lines_processed == 2);
    free(out);
}

/* A line longer than the 4096 byte window must not change tables half way. */
static void test_long_line(void) {
    size_t n = 4095 + 1 + 200 + 1;
    unsigned char *in = (unsigned char*)malloc(n);
    unsigned char *expect = (unsigned char*)malloc(n + 1);
    CHECK(in && expect);
    if (!in || !expect) { free(in); free(expect); return; }

    memset(in, 0xC1, 4095);      /* 'A' in EBCDIC */
    in[4095] = 0x4A;             /* cent sign, no ASCII representation */
    memset(in + 4096, 0xC1, 200);
    in[n - 1] = 0x15;            /* newline */

    memset(expect, 'A', 4095);
    expect[4095] = '.';
    memset(expect + 4096, 'A', 200);
    expect[n - 1] = '\n';
    expect[n] = '\0';

    unsigned char *out = NULL;
    size_t out_len = 0;
    cat2_detect_stats_t stats;

    CHECK(convert(in, n, &out, &out_len, NULL, &stats) == 0);
    CHECK(out != NULL);
    CHECK(out_len == n);
    CHECK(strcmp((char*)out, (char*)expect) == 0);
    CHECK(stats.lines_processed == 1);
    free(in);
    free(expect);
    free(out);
}

/* A multi-byte sequence split by the window edge must be reassembled. */
static void test_utf8_split(void) {
    const char *tail = " tail\n";
    size_t n = 4094 + strlen("你") + strlen(tail);
    unsigned char *in = (unsigned char*)malloc(n);
    CHECK(in != NULL);
    if (!in) return;
    memset(in, 'A', 4094);
    memcpy(in + 4094, "你", strlen("你"));
    memcpy(in + 4094 + strlen("你"), tail, strlen(tail));

    unsigned char *out = NULL;
    size_t out_len = 0;
    cat2_detect_stats_t stats;

    CHECK(convert(in, n, &out, &out_len, NULL, &stats) == 0);
    CHECK(out != NULL);
    CHECK(out_len == n);
    CHECK(memcmp(out, in, n) == 0);
    CHECK(stats.dominant_encoding == CAT2_ENC_UTF8);
    free(in);
    free(out);
}

/* Empty input is an empty conversion, not an error. */
static void test_empty_input(void) {
    unsigned char *out = NULL;
    size_t out_len = 0;
    cat2_detect_stats_t stats;

    CHECK(convert((const unsigned char*)"", 0, &out, &out_len, NULL, &stats) == 0);
    CHECK(out != NULL);
    CHECK(out_len == 0);
    CHECK(out[0] == '\0');
    CHECK(stats.total_bytes == 0);
    CHECK(stats.dominant_encoding == CAT2_ENC_UNKNOWN);
    free(out);
}

/* -e output converts the decoded text back to IBM-1047. */
static void test_ebcdic_output(void) {
    cat2_options_t opts;
    cat2_options_init(&opts);
    opts.out_mode = CAT2_OUT_EBCDIC;

    unsigned char *out = NULL;
    size_t out_len = 0;
    CHECK(convert((const unsigned char*)"hi\n", 3, &out, &out_len, &opts, NULL) == 0);
    CHECK(out != NULL);
    CHECK(out_len == 3);
    CHECK(out[0] == 0x88 && out[1] == 0x89 && out[2] == 0x15);
    free(out);
}

/* The last line of a file often has no newline. A '%' in it must not be taken
   for an EBCDIC line feed. */
static void test_last_line_without_newline(void) {
    const char *in = "build step ok\n50% done";
    unsigned char *out = NULL;
    size_t out_len = 0;
    cat2_detect_stats_t stats;

    CHECK(convert((const unsigned char*)in, strlen(in), &out, &out_len, NULL, &stats) == 0);
    CHECK(out != NULL);
    CHECK(strcmp((char*)out, in) == 0);
    CHECK(stats.dominant_encoding == CAT2_ENC_ASCII);
    free(out);
}

/* Valid UTF-8 must survive when a later byte in the same line is invalid. */
static void test_utf8_then_invalid_byte(void) {
    const unsigned char in[] = "ok caf\xc3\xa9 \xff tail\n";
    const unsigned char expect[] = "ok caf\xc3\xa9 . tail\n";
    unsigned char *out = NULL;
    size_t out_len = 0;
    cat2_detect_stats_t stats;

    CHECK(convert(in, sizeof(in) - 1, &out, &out_len, NULL, &stats) == 0);
    CHECK(out != NULL);
    CHECK(out_len == sizeof(expect) - 1);
    CHECK(memcmp(out, expect, sizeof(expect) - 1) == 0);
    free(out);
}

int main(void) {
    printf("Running cat2 unit tests...\n");
    test_ascii_conversion();
    test_ebcdic_conversion();
    test_utf8_conversion();
    test_mixed_conversion();
    test_unmapped_byte_keeps_codepage();
    test_ansi_escapes();
    test_double_converted();
    test_ebcdic_lf();
    test_long_line();
    test_utf8_split();
    test_empty_input();
    test_ebcdic_output();
    test_last_line_without_newline();
    test_utf8_then_invalid_byte();

    if (failures) {
        printf("%d cat2 test(s) FAILED\n", failures);
        return 1;
    }
    printf("All cat2 unit tests passed!\n");
    return 0;
}
