#define _POSIX_C_SOURCE 200809L
#include "cat2.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SERVER_NAME "cat2-mcp"
#define SERVER_VERSION CAT2_VERSION

typedef struct {
    char *data;
    size_t len;
    size_t cap;
    int failed; /* an allocation failed; further appends are no-ops */
} Buf;

static void buf_init(Buf *b) {
    b->cap = 4096;
    b->len = 0;
    b->failed = 0;
    b->data = (char*)malloc(b->cap);
    if (!b->data) {
        b->cap = 0;
        b->failed = 1;
        return;
    }
    b->data[0] = '\0';
}

static void buf_free(Buf *b) {
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
    b->failed = 0;
}

static void buf_reserve(Buf *b, size_t extra) {
    if (b->failed) return;
    if (b->len + extra + 1 <= b->cap) return;
    size_t cap = b->cap ? b->cap : 4096;
    while (b->len + extra + 1 > cap) cap *= 2;
    char *p = (char*)realloc(b->data, cap);
    if (!p) {
        b->failed = 1;
        return;
    }
    b->data = p;
    b->cap = cap;
}

static void buf_append(Buf *b, const char *s) {
    if (b->failed) return;
    size_t slen = strlen(s);
    buf_reserve(b, slen);
    if (b->failed) return;
    memcpy(b->data + b->len, s, slen + 1);
    b->len += slen;
}

static void buf_append_escaped(Buf *b, const char *src) {
    static const char *hexd = "0123456789abcdef";
    for (; *src; src++) {
        unsigned char c = (unsigned char)*src;
        switch (c) {
            case '"':  buf_append(b, "\\\""); break;
            case '\\': buf_append(b, "\\\\"); break;
            case '\n': buf_append(b, "\\n"); break;
            case '\r': buf_append(b, "\\r"); break;
            case '\t': buf_append(b, "\\t"); break;
            default:
                if (c < 0x20) {
                    char u[7];
                    u[0] = '\\'; u[1] = 'u'; u[2] = '0'; u[3] = '0';
                    u[4] = hexd[(c >> 4) & 0xf]; u[5] = hexd[c & 0xf]; u[6] = '\0';
                    buf_append(b, u);
                } else {
                    buf_reserve(b, 1);
                    if (b->failed) return;
                    b->data[b->len++] = (char)c;
                    b->data[b->len] = '\0';
                }
        }
        if (b->failed) return;
    }
}

static void send_line(const char *json) {
    fputs(json, stdout);
    fputc('\n', stdout);
    fflush(stdout);
}

static void send_error(const char *id, int code, const char *message) {
    Buf b; buf_init(&b);
    buf_append(&b, "{\"jsonrpc\":\"2.0\",\"id\":");
    buf_append(&b, id);
    buf_append(&b, ",\"error\":{\"code\":");
    char cb[32]; snprintf(cb, sizeof(cb), "%d", code);
    buf_append(&b, cb);
    buf_append(&b, ",\"message\":\"");
    buf_append_escaped(&b, message);
    buf_append(&b, "\"}}");
    if (b.failed) buf_free(&b);
    else { send_line(b.data); buf_free(&b); }
}

static void send_result(const char *id, const char *result_json) {
    Buf b; buf_init(&b);
    buf_append(&b, "{\"jsonrpc\":\"2.0\",\"id\":");
    buf_append(&b, id);
    buf_append(&b, ",\"result\":");
    buf_append(&b, result_json);
    buf_append(&b, "}");
    if (b.failed) buf_free(&b);
    else { send_line(b.data); buf_free(&b); }
}

static void tool_result(const char *id, const char *text, int is_error) {
    Buf r; buf_init(&r);
    buf_append(&r, "{\"content\":[{\"type\":\"text\",\"text\":\"");
    buf_append_escaped(&r, text);
    buf_append(&r, "\"}]");
    if (is_error) buf_append(&r, ",\"isError\":true");
    buf_append(&r, "}");
    if (r.failed) {
        buf_free(&r);
        send_error(id, -32603, "Out of memory");
        return;
    }
    send_result(id, r.data);
    buf_free(&r);
}

/* Locate "key" : and return the pointer just past the colon, or NULL. A key that
   only appears inside a string value has no colon after it, so it is skipped. */
static const char *find_key_value(const char *json, const char *key) {
    char needle[160];
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    const char *p = json;
    for (;;) {
        p = strstr(p, needle);
        if (!p) return NULL;
        const char *q = p + strlen(needle);
        while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
        if (*q == ':') return q + 1;
        p++;
    }
}

static int hexval(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void utf8_put(char *out, size_t outsz, size_t *i, unsigned long cp) {
    unsigned char bytes[4];
    size_t n;
    if (cp < 0x80) { bytes[0] = (unsigned char)cp; n = 1; }
    else if (cp < 0x800) {
        bytes[0] = (unsigned char)(0xC0 | (cp >> 6));
        bytes[1] = (unsigned char)(0x80 | (cp & 0x3F));
        n = 2;
    } else if (cp < 0x10000) {
        bytes[0] = (unsigned char)(0xE0 | (cp >> 12));
        bytes[1] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
        bytes[2] = (unsigned char)(0x80 | (cp & 0x3F));
        n = 3;
    } else {
        bytes[0] = (unsigned char)(0xF0 | (cp >> 18));
        bytes[1] = (unsigned char)(0x80 | ((cp >> 12) & 0x3F));
        bytes[2] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
        bytes[3] = (unsigned char)(0x80 | (cp & 0x3F));
        n = 4;
    }
    if (*i + n + 1 > outsz) { *i = outsz ? outsz - 1 : 0; return; }
    memcpy(out + *i, bytes, n);
    *i += n;
    out[*i] = '\0';
}

static int json_get_string(const char *json, const char *key, char *out, size_t outsz) {
    if (outsz == 0) return 0;
    out[0] = '\0';
    const char *p = find_key_value(json, key);
    if (!p) return 0;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != '"') return 0;
    p++;
    size_t i = 0;
    while (*p && *p != '"') {
        if (*p == '\\') {
            p++;
            switch (*p) {
                case '"': case '\\': case '/':
                    if (i + 1 >= outsz) goto done;
                    out[i++] = *p;
                    break;
                case 'b':
                    if (i + 1 >= outsz) goto done;
                    out[i++] = '\b';
                    break;
                case 'f':
                    if (i + 1 >= outsz) goto done;
                    out[i++] = '\f';
                    break;
                case 'n':
                    if (i + 1 >= outsz) goto done;
                    out[i++] = '\n';
                    break;
                case 'r':
                    if (i + 1 >= outsz) goto done;
                    out[i++] = '\r';
                    break;
                case 't':
                    if (i + 1 >= outsz) goto done;
                    out[i++] = '\t';
                    break;
                case 'u': {
                    unsigned long cp = 0;
                    for (int k = 1; k <= 4; k++) {
                        int v = hexval((unsigned char)p[k]);
                        if (v < 0) { cp = 0; break; }
                        cp = (cp << 4) | (unsigned long)v;
                    }
                    p += 4;
                    if (cp >= 0xD800 && cp <= 0xDBFF &&
                        p[1] == '\\' && p[2] == 'u') {
                        unsigned long lo = 0;
                        int ok = 1;
                        for (int k = 3; k <= 6; k++) {
                            int v = hexval((unsigned char)p[k]);
                            if (v < 0) { ok = 0; break; }
                            lo = (lo << 4) | (unsigned long)v;
                        }
                        if (ok && lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            p += 6;
                        }
                    }
                    /* An unpaired surrogate is not a Unicode scalar value and
                       cannot be encoded as UTF-8. Keep the JSON valid. */
                    if (cp >= 0xD800 && cp <= 0xDFFF) cp = 0xFFFD;
                    utf8_put(out, outsz, &i, cp);
                    break;
                }
                default:
                    if (i + 1 >= outsz) goto done;
                    out[i++] = *p;
                    break;
            }
            if (*p) p++;
        } else {
            if (i + 1 >= outsz) goto done;
            out[i++] = *p++;
        }
    }
done:
    if (i < outsz) out[i] = '\0';
    return 1;
}

static int json_get_number(const char *json, const char *key, long *out) {
    const char *p = find_key_value(json, key);
    if (!p) return 0;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p == '"') p++;
    char *end = NULL;
    long v = strtol(p, &end, 10);
    if (end == p) return 0;
    *out = v;
    return 1;
}

/* Parse space, comma, colon or 0x separated hex digit pairs. */
static int parse_hex(const char *s, unsigned char **out, size_t *out_len) {
    size_t cap = strlen(s) / 2 + 1;
    unsigned char *buf = (unsigned char*)malloc(cap);
    if (!buf) return -1;
    size_t n = 0;
    int hi = -1;
    for (; *s; s++) {
        int c = (unsigned char)*s;
        if (c == '0' && (s[1] == 'x' || s[1] == 'X') && hi < 0) { s++; continue; }
        int v = hexval(c);
        if (v < 0) {
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
                c == ',' || c == ':' || c == '-' || c == '_') {
                if (hi >= 0) { free(buf); return -1; } /* odd digit count */
                continue;
            }
            free(buf);
            return -1;
        }
        if (hi < 0) {
            hi = v;
        } else {
            buf[n++] = (unsigned char)((hi << 4) | v);
            hi = -1;
        }
    }
    if (hi >= 0) { free(buf); return -1; }
    *out = buf;
    *out_len = n;
    return 0;
}

static int is_valid_utf8(const unsigned char *s, size_t n) {
    size_t i = 0;
    while (i < n) {
        unsigned char c = s[i];
        size_t need;
        if (c < 0x80) { i++; continue; }
        if ((c & 0xE0) == 0xC0) { need = 2; if (c < 0xC2) return 0; }
        else if ((c & 0xF0) == 0xE0) { need = 3; }
        else if ((c & 0xF8) == 0xF0) { need = 4; if (c > 0xF4) return 0; }
        else return 0;
        if (i + need > n) return 0;
        for (size_t k = 1; k < need; k++) {
            if ((s[i + k] & 0xC0) != 0x80) return 0;
        }
        if (need == 3 && c == 0xE0 && s[i + 1] < 0xA0) return 0;
        if (need == 3 && c == 0xED && s[i + 1] >= 0xA0) return 0;
        if (need == 4 && c == 0xF0 && s[i + 1] < 0x90) return 0;
        if (need == 4 && c == 0xF4 && s[i + 1] >= 0x90) return 0;
        i += need;
    }
    return 1;
}

static void json_get_id(const char *json, char *out, size_t outsz) {
    const char *p = strstr(json, "\"id\"");
    if (!p) { snprintf(out, outsz, "null"); return; }
    p += 4;
    while (*p && (*p == ' ' || *p == '\t' || *p == ':')) p++;
    if (!*p) { snprintf(out, outsz, "null"); return; }
    size_t i = 0;
    if (*p == '"') {
        out[i++] = *p++;
        while (*p && i + 1 < outsz) {
            if (*p == '\\') {
                out[i++] = *p++;
                if (*p && i + 1 < outsz) out[i++] = *p++;
                continue;
            }
            out[i++] = *p;
            if (*p++ == '"') break;
        }
        out[i] = '\0';
        return;
    }
    while (*p && i + 1 < outsz) {
        if (*p == ',' || *p == '}' || *p == ']' || *p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
            break;
        out[i++] = *p++;
    }
    out[i] = '\0';
    if (!i) snprintf(out, outsz, "null");
}

static const char *find_arguments(const char *req) {
    const char *p = find_key_value(req, "arguments");
    if (!p) return NULL;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return (*p == '{') ? p : NULL;
}

static void handle_initialize(const char *id) {
    send_result(id,
        "{"
          "\"protocolVersion\":\"2024-11-05\","
          "\"capabilities\":{\"tools\":{}},"
          "\"serverInfo\":{\"name\":\"" SERVER_NAME "\","
                         "\"version\":\"" SERVER_VERSION "\"}"
        "}");
}

static void handle_tools_list(const char *id) {
    send_result(id,
        "{"
          "\"tools\":["
            "{"
              "\"name\":\"cat2_read\","
              "\"description\":\"Read and auto-decode a file (ASCII, IBM-1047 EBCDIC, UTF-8, double-converted) into clean readable text for AI analysis.\","
              "\"inputSchema\":{"
                "\"type\":\"object\","
                "\"properties\":{"
                  "\"path\":{\"type\":\"string\",\"description\":\"File path to read and decode.\"},"
                  "\"max_bytes\":{\"type\":\"number\",\"description\":\"Maximum bytes to read (default 65536, maximum 16777216).\"}"
                "},"
                "\"required\":[\"path\"]"
              "}"
            "},"
            "{"
              "\"name\":\"cat2_detect\","
              "\"description\":\"Analyze a file or snippet to detect codepage distributions (ASCII, EBCDIC-1047, UTF-8, double-converted, binary).\" ,"
              "\"inputSchema\":{"
                "\"type\":\"object\","
                "\"properties\":{"
                  "\"path\":{\"type\":\"string\",\"description\":\"File path to analyze.\"}"
                "},"
                "\"required\":[\"path\"]"
              "}"
            "},"
            "{"
              "\"name\":\"cat2_convert\","
              "\"description\":\"Convert text or raw byte input with cat2's auto-detection or explicit EBCDIC/ASCII translation. Non UTF-8 results are returned as hex.\","
              "\"inputSchema\":{"
                "\"type\":\"object\","
                "\"properties\":{"
                  "\"text\":{\"type\":\"string\",\"description\":\"Text to decode, or hex digit pairs when input_format is hex.\"},"
                  "\"target\":{\"type\":\"string\",\"description\":\"Target encoding: 'ascii' (default) or 'ebcdic'.\"},"
                  "\"input_format\":{\"type\":\"string\",\"description\":\"'text' (default) or 'hex' for raw bytes such as EBCDIC. Hex accepts C885 or 'C8 85' or 'c8:85'.\"},"
                  "\"output_format\":{\"type\":\"string\",\"description\":\"'text' (default) or 'hex'. Text that is not valid UTF-8 is always returned as hex.\"}"
                "},"
                "\"required\":[\"text\"]"
              "}"
            "},"
            "{"
              "\"name\":\"cat2_help\","
              "\"description\":\"Return cat2 usage summary and codepage details.\","
              "\"inputSchema\":{\"type\":\"object\",\"properties\":{}}"
            "}"
          "]"
        "}");
}

static void handle_cat2_read(const char *id, const char *args) {
    char path[4096] = {0};
    json_get_string(args, "path", path, sizeof(path));
    if (!path[0]) {
        send_error(id, -32602, "cat2_read requires path parameter");
        return;
    }

    long max_read = 65536;
    json_get_number(args, "max_bytes", &max_read);
    if (max_read <= 0) max_read = 65536;
    if (max_read > 16777216L) max_read = 16777216L;

    FILE *f = fopen(path, "rb");
    if (!f) {
        char err[4300];
        snprintf(err, sizeof(err), "Cannot open '%s': %s", path, strerror(errno));
        tool_result(id, err, 1);
        return;
    }

    unsigned char *raw = (unsigned char*)malloc((size_t)max_read + 1);
    if (!raw) {
        fclose(f);
        send_error(id, -32603, "Out of memory");
        return;
    }

    size_t nr = fread(raw, 1, (size_t)max_read, f);
    int truncated = (fgetc(f) != EOF);
    fclose(f);
    raw[nr] = 0;

    cat2_options_t opts;
    cat2_options_init(&opts);
    cat2_detect_stats_t stats;
    unsigned char *out_text = NULL;
    size_t out_len = 0;

    int rc = cat2_convert_buffer(raw, nr, &out_text, &out_len, &opts, &stats);
    free(raw);

    if (rc < 0 || !out_text) {
        tool_result(id, "Error decoding file buffer", 1);
        return;
    }
    if (memchr(out_text, 0, out_len) != NULL || !is_valid_utf8(out_text, out_len)) {
        free(out_text);
        tool_result(id, "Error decoding file buffer: output is not valid UTF-8", 1);
        return;
    }

    Buf b; buf_init(&b);
    char num[64];
    buf_append(&b, "[cat2] File: ");
    buf_append(&b, path);
    buf_append(&b, " | Dominant Encoding: ");
    buf_append(&b, cat2_encoding_name(stats.dominant_encoding));
    snprintf(num, sizeof(num), " (%.1f%% confidence) | ", stats.confidence * 100.0);
    buf_append(&b, num);
    snprintf(num, sizeof(num), "%zu bytes read", nr);
    buf_append(&b, num);
    if (truncated) buf_append(&b, " [truncated, raise max_bytes to read more]");
    buf_append(&b, "\n\n");
    buf_append(&b, (const char*)out_text);
    free(out_text);

    if (b.failed) {
        buf_free(&b);
        send_error(id, -32603, "Out of memory");
        return;
    }
    tool_result(id, b.data, 0);
    buf_free(&b);
}

static void handle_cat2_detect(const char *id, const char *args) {
    char path[4096] = {0};
    json_get_string(args, "path", path, sizeof(path));
    if (!path[0]) {
        send_error(id, -32602, "cat2_detect requires path parameter");
        return;
    }

    cat2_detect_stats_t stats;
    if (cat2_detect_file(path, &stats) < 0) {
        char err[4300];
        snprintf(err, sizeof(err), "Cannot open '%s': %s", path, strerror(errno));
        tool_result(id, err, 1);
        return;
    }

    Buf b; buf_init(&b);
    char num[160];
    double pct = (double)stats.total_bytes;

    buf_append(&b, "File: ");
    buf_append(&b, path);
    buf_append(&b, "\nDominant Encoding : ");
    buf_append(&b, cat2_encoding_name(stats.dominant_encoding));
    snprintf(num, sizeof(num), " (%.1f%% confidence)\nTotal Bytes       : %zu\n", stats.confidence * 100.0, stats.total_bytes);
    buf_append(&b, num);

    struct { const char *label; size_t value; } rows[] = {
        {"ASCII Bytes      ", stats.ascii_bytes},
        {"EBCDIC Bytes     ", stats.ebcdic_bytes},
        {"UTF-8 Bytes      ", stats.utf8_bytes},
        {"Double ASCII     ", stats.double_ascii_bytes},
        {"Double EBCDIC    ", stats.double_ebcdic_bytes},
        {"Invalid/Binary   ", stats.invalid_bytes},
    };
    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
        buf_append(&b, rows[i].label);
        snprintf(num, sizeof(num), ": %zu (%.1f%%)\n", rows[i].value,
                 pct > 0.0 ? (double)rows[i].value * 100.0 / pct : 0.0);
        buf_append(&b, num);
    }
    snprintf(num, sizeof(num), "Lines Processed   : %zu\n", stats.lines_processed);
    buf_append(&b, num);

    if (b.failed) {
        buf_free(&b);
        send_error(id, -32603, "Out of memory");
        return;
    }
    tool_result(id, b.data, 0);
    buf_free(&b);
}

static void append_hex(Buf *b, const unsigned char *data, size_t len) {
    char hdr[64];
    snprintf(hdr, sizeof(hdr), "hex (%zu bytes):\n", len);
    buf_append(b, hdr);
    for (size_t i = 0; i < len; i++) {
        char hx[8];
        snprintf(hx, sizeof(hx), "%02x%s", data[i], ((i % 16) == 15 || i + 1 == len) ? "\n" : " ");
        buf_append(b, hx);
        if (b->failed) return;
    }
}

static void handle_cat2_convert(const char *id, const char *args) {
    size_t text_cap = strlen(args) + 1;
    char *text = (char*)malloc(text_cap);
    if (!text) {
        send_error(id, -32603, "Out of memory");
        return;
    }
    text[0] = '\0';
    char target[32] = {0};
    char in_fmt[32] = {0};
    char out_fmt[32] = {0};
    json_get_string(args, "text", text, text_cap);
    json_get_string(args, "target", target, sizeof(target));
    json_get_string(args, "input_format", in_fmt, sizeof(in_fmt));
    json_get_string(args, "output_format", out_fmt, sizeof(out_fmt));

    unsigned char *input = NULL;
    size_t input_len = 0;
    int owned = 0;
    if (strcmp(in_fmt, "hex") == 0) {
        if (parse_hex(text, &input, &input_len) != 0) {
            free(text);
            tool_result(id, "input_format is hex but the text is not an even number of hex digits", 1);
            return;
        }
        owned = 1;
    } else {
        input = (unsigned char*)text;
        input_len = strlen(text);
    }

    cat2_options_t opts;
    cat2_options_init(&opts);
    if (strcmp(target, "ebcdic") == 0) opts.out_mode = CAT2_OUT_EBCDIC;

    cat2_detect_stats_t stats;
    unsigned char *out_text = NULL;
    size_t out_len = 0;

    int rc = cat2_convert_buffer(input, input_len, &out_text, &out_len, &opts, &stats);
    if (owned) free(input);
    free(text);

    if (rc < 0 || !out_text) {
        free(out_text);
        tool_result(id, "Conversion error", 1);
        return;
    }

    /* JSON strings must be valid UTF-8 and cannot carry NUL, so anything else is
       returned as hex. */
    int binary_out = memchr(out_text, 0, out_len) != NULL || !is_valid_utf8(out_text, out_len);
    if (strcmp(out_fmt, "hex") == 0 || binary_out) {
        Buf b; buf_init(&b);
        append_hex(&b, out_text, out_len);
        if (b.failed) {
            buf_free(&b);
            send_error(id, -32603, "Out of memory");
        } else {
            tool_result(id, b.data, 0);
            buf_free(&b);
        }
    } else {
        tool_result(id, (const char*)out_text, 0);
    }
    free(out_text);
}

static void handle_cat2_help(const char *id) {
    tool_result(id,
        "cat2, intelligent multi-candidate codepage decoder and viewer for z/OS and Unix.\n\n"
        "Tools:\n"
        "  - cat2_read: Read and auto-decode a file into readable text (path, max_bytes).\n"
        "  - cat2_detect: Report the codepage breakdown (ASCII, IBM-1047 EBCDIC, UTF-8, double-converted, binary).\n"
        "  - cat2_convert: Convert text or raw bytes (input_format text|hex, output_format text|hex, target ascii|ebcdic).\n"
        "                 EBCDIC results are not UTF-8, so they come back as hex.\n"
        "  - cat2_help: Show this guide.\n", 0);
}

static void handle_tools_call(const char *id, const char *req) {
    const char *args = find_arguments(req);
    char name[64] = {0};
    const char *params = strstr(req, "\"params\"");
    if (params) json_get_string(params, "name", name, sizeof(name));
    if (!name[0]) { send_error(id, -32602, "missing tool name"); return; }

    char empty[] = "{}";
    if (!args) args = empty;

    if (strcmp(name, "cat2_read") == 0) handle_cat2_read(id, args);
    else if (strcmp(name, "cat2_detect") == 0) handle_cat2_detect(id, args);
    else if (strcmp(name, "cat2_convert") == 0) handle_cat2_convert(id, args);
    else if (strcmp(name, "cat2_help") == 0) handle_cat2_help(id);
    else {
        char msg[128];
        snprintf(msg, sizeof(msg), "unknown tool: %s", name);
        send_error(id, -32601, msg);
    }
}

static void dispatch(const char *line) {
    char method[128] = {0};
    char id[128] = {0};
    json_get_string(line, "method", method, sizeof(method));
    json_get_id(line, id, sizeof(id));

    if (strcmp(method, "initialize") == 0) {
        handle_initialize(id);
    } else if (strcmp(method, "tools/list") == 0) {
        handle_tools_list(id);
    } else if (strcmp(method, "tools/call") == 0) {
        handle_tools_call(id, line);
    } else if (strcmp(method, "notifications/initialized") == 0) {
        /* No-op */
    } else if (strcmp(method, "ping") == 0) {
        send_result(id, "{}");
    } else if (id[0] && strcmp(id, "null") != 0) {
        send_error(id, -32601, "Method not found");
    }
}

int main(void) {
    char *line = NULL;
    size_t cap = 0;
    ssize_t n;
    while ((n = getline(&line, &cap, stdin)) > 0) {
        while (n > 0 && (line[n-1] == '\n' || line[n-1] == '\r')) line[--n] = '\0';
        if (n > 0) dispatch(line);
    }
    free(line);
    return 0;
}
