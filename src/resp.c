/* resp.c - RESP2 protocol parser & reply writer, plus glob matching */
#include "keyloft.h"

/* ---------- dynamic buffer ---------- */

void buf_init(kl_buf *b) {
    b->data = NULL;
    b->len = b->cap = 0;
}

void buf_free(kl_buf *b) {
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

static void buf_reserve(kl_buf *b, size_t need) {
    if (b->len + need <= b->cap) return;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < b->len + need) cap *= 2;
    char *p = (char *)realloc(b->data, cap);
    if (!p) { fprintf(stderr, "keyloft: out of memory\n"); abort(); }
    b->data = p;
    b->cap = cap;
}

void buf_append(kl_buf *b, const char *s, size_t n) {
    if (!n) return;
    buf_reserve(b, n);
    memcpy(b->data + b->len, s, n);
    b->len += n;
}

void buf_appendf(kl_buf *b, const char *fmt, ...) {
    char tmp[128];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n < sizeof(tmp)) {
        buf_append(b, tmp, (size_t)n);
    } else {
        char *big = (char *)malloc((size_t)n + 1);
        if (!big) return;
        va_start(ap, fmt);
        vsnprintf(big, (size_t)n + 1, fmt, ap);
        va_end(ap);
        buf_append(b, big, (size_t)n);
        free(big);
    }
}

void buf_consume(kl_buf *b, size_t n) {
    if (n > b->len) n = b->len;
    memmove(b->data, b->data + n, b->len - n);
    b->len -= n;
}

/* wall-clock milliseconds since epoch */
mstime_t kl_mstime(void) {
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    long long t = ((long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return t / 10000LL - 11644473600000LL;
#else
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (mstime_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#endif
}

/* ---------- reply writer ---------- */

void kl_write_bulkn(kl_buf *out, const char *s, size_t n) {
    buf_appendf(out, "$%llu\r\n", (unsigned long long)n);
    buf_append(out, s, n);
    buf_append(out, "\r\n", 2);
}

void kl_write_bulk(kl_buf *out, const char *s) {
    kl_write_bulkn(out, s, strlen(s));
}

void kl_write_null(kl_buf *out) {
    buf_append(out, "$-1\r\n", 5);
}

void kl_write_simple(kl_buf *out, const char *s) {
    buf_appendf(out, "+%s\r\n", s);
}

void kl_write_error(kl_buf *out, const char *s) {
    buf_appendf(out, "-%s\r\n", s);
}

void kl_write_int(kl_buf *out, long long v) {
    buf_appendf(out, ":%lld\r\n", v);
}

/* ---------- glob matching (* and ? with backtracking) ---------- */

int kl_glob_match(const char *pat, const char *str) {
    const char *p = pat, *s = str;
    const char *star_p = NULL, *star_s = NULL;

    while (*s) {
        if (*p == '?' || *p == *s) { p++; s++; }
        else if (*p == '*') { star_p = ++p; star_s = s; }
        else if (star_p) { p = star_p; s = ++star_s; }
        else return 0;
    }
    while (*p == '*') p++;
    return *p == '\0';
}

/* ---------- parser helpers ---------- */

/* parse decimal long starting at *pos (bounded by end).
 * returns parsed value, advances *pos past digits; -1 if no digits. */
static long long parse_long(const char *p, size_t len, size_t *pos, int *ok) {
    long long v = 0;
    size_t start = *pos;
    *ok = 1;
    if (start < len && p[start] == '-') start++; /* sign handled by caller */
    int neg = (*pos < len && p[*pos] == '-');
    size_t digits = 0;
    while (start < len && p[start] >= '0' && p[start] <= '9') {
        v = v * 10 + (p[start] - '0');
        start++;
        digits++;
    }
    if (digits == 0) { *ok = 0; return -1; }
    *pos = start;
    return neg ? -v : v;
}

/* find CRLF at/after *pos; returns index of '\r' or (size_t)-1 */
static size_t find_crlf(const char *p, size_t len, size_t pos) {
    for (size_t i = pos; i + 1 < len; i++)
        if (p[i] == '\r' && p[i + 1] == '\n') return i;
    return (size_t)-1;
}

#define KL_MAX_ARGS 128
#define KL_MAX_BULK (512ULL * 1024 * 1024)

static int parse_resp_array(kl_buf *in, int *argc, char ***argv) {
    const char *p = in->data;
    size_t len = in->len;
    size_t pos = 1; /* past '*' */
    size_t idx;

    idx = find_crlf(p, len, pos);
    if (idx == (size_t)-1) return 0;
    int ok;
    long long n = parse_long(p, idx, &pos, &ok);
    if (!ok || n < 0 || n > KL_MAX_ARGS) return -1;
    pos = idx + 2;

    char **args = (char **)calloc((size_t)n, sizeof(char *));
    if (!args) return -1;

    for (long long i = 0; i < n; i++) {
        if (pos >= len) { resp_free_argv((int)i, args); return 0; }  /* need more */
        if (p[pos] != '$') { resp_free_argv((int)i, args); return -1; }
        pos++;
        idx = find_crlf(p, len, pos);
        if (idx == (size_t)-1) { resp_free_argv((int)i, args); return 0; }
        long long blen = parse_long(p, idx, &pos, &ok);
        if (!ok || blen < 0 || (unsigned long long)blen > KL_MAX_BULK) {
            resp_free_argv((int)i, args);
            return -1;
        }
        pos = idx + 2;
        if (len < pos + (size_t)blen + 2) { resp_free_argv((int)i, args); return 0; }
        args[i] = (char *)malloc((size_t)blen + 1);
        if (!args[i]) { resp_free_argv((int)i, args); return -1; }
        memcpy(args[i], p + pos, (size_t)blen);
        args[i][blen] = '\0';
        pos += (size_t)blen + 2; /* skip value + CRLF */
    }

    buf_consume(in, pos);
    *argc = (int)n;
    *argv = args;
    return 1;
}

/* inline commands: split one line by whitespace */
static int parse_inline(kl_buf *in, int *argc, char ***argv) {
    size_t nl = (size_t)-1;
    for (size_t i = 0; i < in->len; i++)
        if (in->data[i] == '\n') { nl = i; break; }
    if (nl == (size_t)-1) return 0;

    char **args = (char **)calloc(KL_MAX_ARGS, sizeof(char *));
    if (!args) return -1;
    int n = 0;
    size_t i = 0;
    while (i < nl && n < KL_MAX_ARGS) {
        while (i < nl && (in->data[i] == ' ' || in->data[i] == '\t' || in->data[i] == '\r')) i++;
        size_t start = i;
        while (i < nl && in->data[i] != ' ' && in->data[i] != '\t' && in->data[i] != '\r') i++;
        if (i > start) {
            args[n] = (char *)malloc(i - start + 1);
            if (!args[n]) break;
            memcpy(args[n], in->data + start, i - start);
            args[n][i - start] = '\0';
            n++;
        }
    }
    buf_consume(in, nl + 1);
    *argc = n;
    *argv = args;
    return 1;
}

int resp_parse(kl_buf *in, int *argc, char ***argv) {
    if (in->len == 0) return 0;
    if (in->data[0] == '*') return parse_resp_array(in, argc, argv);
    return parse_inline(in, argc, argv);
}

void resp_free_argv(int argc, char **argv) {
    for (int i = 0; i < argc; i++) free(argv[i]);
    free(argv);
}
