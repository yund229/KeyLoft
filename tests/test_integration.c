/* test_integration.c - full-stack test: real server thread + TCP client */
#include "../src/keyloft.h"
#include "tests.h"

#ifdef _WIN32
#include <windows.h>
#define KL_SLEEP(ms) Sleep(ms)
#else
#include <unistd.h>
#define KL_SLEEP(ms) usleep((ms) * 1000)
#endif

#define TEST_PORT 6390

static int conn(void) {
    int fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(TEST_PORT);
    addr.sin_addr.s_addr = htonl(0x7F000001);  /* 127.0.0.1 */
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        KL_CLOSE(fd);
        return -1;
    }
    return fd;
}

/* send RESP array command */
static void send_cmd(int fd, int n, const char **args) {
    kl_buf b;
    buf_init(&b);
    buf_appendf(&b, "*%d\r\n", n);
    for (int i = 0; i < n; i++)
        kl_write_bulk(&b, args[i]);
    send(fd, b.data, (int)b.len, 0);
    buf_free(&b);
}

/* read one complete reply into out (handles bulk/array recursion shallowly) */
static int read_reply(int fd, kl_buf *out) {
    char tmp[512];
    for (;;) {
        /* try to satisfy from current buffer */
        size_t i = 0;
        int complete = 0;
        while (i < out->len) {
            char t = out->data[i];
            if (t == '+' || t == '-' || t == ':') {
                while (i + 1 < out->len && !(out->data[i] == '\r' && out->data[i + 1] == '\n')) i++;
                if (i + 1 < out->len && out->data[i] == '\r' && out->data[i + 1] == '\n') {
                    complete = 1;
                    break;
                }
                break;
            } else if (t == '$') {
                /* find len line */
                size_t l = i;
                while (l + 1 < out->len && !(out->data[l] == '\r' && out->data[l + 1] == '\n')) l++;
                if (l + 1 >= out->len) break;
                long long blen = atoll(out->data + i + 1);
                if (blen < 0) { complete = 1; break; }
                if (out->len >= l + 2 + (size_t)blen + 2) { i = l + 2 + (size_t)blen + 2; complete = 1; break; }
                break;
            } else if (t == '*') {
                /* for KEYS: count bulk items, require total present */
                size_t l = i;
                while (l + 1 < out->len && !(out->data[l] == '\r' && out->data[l + 1] == '\n')) l++;
                if (l + 1 >= out->len) break;
                long long n = atoll(out->data + i + 1);
                if (n == 0) { complete = 1; break; }
                if (n < 0) { complete = 1; break; }
                /* naive: wait for at least n bulk terminators */
                long long seen = 0;
                for (size_t j = i; j < out->len; j++)
                    if (out->data[j] == '$' || out->data[j] == '*') seen++;
                if (seen >= n + 1) { complete = 1; }
                break;
            } else { i++; }
        }
        if (complete) return 1;

        int r = (int)recv(fd, tmp, sizeof(tmp), 0);
        if (r <= 0) return 0;
        buf_append(out, tmp, (size_t)r);
    }
}

void test_integration_socket(void) {
    kl_server srv;
    memset(&srv, 0, sizeof(srv));
    db_init(&srv.db);
    srv.port = TEST_PORT;

    KL_CHECK(kl_listen(&srv, NULL) == KL_OK);

    void *th = NULL;
    KL_CHECK(kl_start_server_thread(&srv, &th) == KL_OK);

    /* wait for server to come up */
    int fd = -1;
    for (int i = 0; i < 50 && fd < 0; i++) { fd = conn(); if (fd < 0) KL_SLEEP(20); }
    KL_CHECK(fd >= 0);
    if (fd < 0) { srv.shutdown = 1; kl_join_server_thread(th); return; }

    kl_buf reply;
    char text[256];

#define CMD(...) do { \
        const char *_a[] = { __VA_ARGS__ }; \
        send_cmd(fd, (int)(sizeof(_a) / sizeof(_a[0])), _a); \
        buf_init(&reply); \
        KL_CHECK(read_reply(fd, &reply) == 1); \
    } while (0)

#define REPLY_IS(want) do { \
        size_t _n = strlen(want); \
        KL_CHECK(reply.len >= _n && memcmp(reply.data, want, _n) == 0); \
        buf_free(&reply); \
    } while (0)

    /* PING */
    CMD("PING");
    REPLY_IS("+PONG\r\n");

    /* inline command support */
    send(fd, "PING\r\n", 6, 0);
    buf_init(&reply);
    KL_CHECK(read_reply(fd, &reply) == 1);
    REPLY_IS("+PONG\r\n");

    /* SET / GET */
    CMD("SET", "name", "keyloft");
    REPLY_IS("+OK\r\n");
    CMD("GET", "name");
    REPLY_IS("$7\r\nkeyloft\r\n");
    CMD("GET", "missing");
    REPLY_IS("$-1\r\n");

    /* SET NX / XX */
    CMD("SET", "name", "other", "NX");
    REPLY_IS("$-1\r\n");               /* rejected: key exists */
    CMD("SET", "fresh", "v", "XX");
    REPLY_IS("$-1\r\n");               /* rejected: key missing */
    CMD("SET", "fresh", "v");
    REPLY_IS("+OK\r\n");
    CMD("SET", "fresh", "v2", "XX");
    REPLY_IS("+OK\r\n");
    CMD("GET", "fresh");
    REPLY_IS("$2\r\nv2\r\n");

    /* INCR / DECR with ttl preservation */
    CMD("INCR", "hits");
    REPLY_IS(":1\r\n");
    CMD("INCR", "hits");
    REPLY_IS(":2\r\n");
    CMD("DECR", "hits");
    REPLY_IS(":1\r\n");
    CMD("SET", "cnt", "10", "EX", "100");
    REPLY_IS("+OK\r\n");
    CMD("INCR", "cnt");
    REPLY_IS(":11\r\n");
    CMD("TTL", "cnt");
    /* ttl must still be positive (preserved by INCR) */
    text[0] = '\0';
    { size_t i = 1; while (i < reply.len && reply.data[i] != '\r') i++; memcpy(text, reply.data + 1, i - 1); text[i - 1] = '\0'; }
    KL_CHECK(atoll(text) > 0);
    buf_free(&reply);
    CMD("INCR", "notnum");
    REPLY_IS(":1\r\n");    /* INCR on missing key creates it with value 1 */
    CMD("GET", "notnum");
    REPLY_IS("$1\r\n1\r\n");

    /* INCR on non-numeric value errors */
    CMD("INCR", "name");
    REPLY_IS("-ERR value is not an integer or out of range\r\n");

    /* EXPIRE + TTL */
    CMD("EXPIRE", "name", "50");
    REPLY_IS(":1\r\n");
    CMD("TTL", "name");
    REPLY_IS(":50\r\n");
    CMD("TTL", "missing");
    REPLY_IS(":-2\r\n");

    /* TYPE / EXISTS / DEL */
    CMD("TYPE", "name");
    REPLY_IS("+string\r\n");
    CMD("TYPE", "missing");
    REPLY_IS("+none\r\n");
    CMD("EXISTS", "name", "missing");
    REPLY_IS(":1\r\n");
    CMD("DEL", "name");
    REPLY_IS(":1\r\n");
    CMD("DEL", "name");
    REPLY_IS(":0\r\n");
    CMD("TTL", "name");
    REPLY_IS(":-2\r\n");

    /* KEYS pattern */
    CMD("SET", "user:1", "alice");
    REPLY_IS("+OK\r\n");
    CMD("SET", "user:2", "bob");
    REPLY_IS("+OK\r\n");
    CMD("KEYS", "user:*");
    KL_CHECK(reply.len > 0 && reply.data[0] == '*' && reply.data[1] == '2');
    buf_free(&reply);
    CMD("KEYS", "user:?");
    KL_CHECK(reply.len > 0 && reply.data[0] == '*' && reply.data[1] == '2');
    buf_free(&reply);
    CMD("KEYS", "zzz*");
    REPLY_IS("*0\r\n");

    /* DBSIZE / FLUSHALL */
    CMD("DBSIZE");
    KL_CHECK(reply.len > 2 && reply.data[0] == ':');
    buf_free(&reply);
    CMD("FLUSHALL");
    REPLY_IS("+OK\r\n");
    CMD("DBSIZE");
    REPLY_IS(":0\r\n");

    /* wrong arity */
    CMD("GET");
    REPLY_IS("-ERR wrong number of arguments for 'GET' command\r\n");

    /* unknown command */
    CMD("NOSUCH");
    REPLY_IS("-ERR unknown command 'NOSUCH'\r\n");

    /* protocol error kills the connection */
    send(fd, "*1\r\n+bad\r\n", 11, 0);
    buf_init(&reply);
    KL_CHECK(read_reply(fd, &reply) == 1);
    REPLY_IS("-ERR protocol error\r\n");
    /* server closes; verify recv returns 0 */
    KL_SLEEP(100);
    char tmp[64];
    int r = (int)recv(fd, tmp, sizeof(tmp), 0);
    KL_CHECK(r == 0);
    KL_CLOSE(fd);

    /* fresh connection still works (server survived bad client) */
    fd = conn();
    KL_CHECK(fd >= 0);
    if (fd >= 0) {
        CMD("SET", "after", "crash");
        REPLY_IS("+OK\r\n");
        KL_CLOSE(fd);
    }

    /* graceful shutdown */
    srv.shutdown = 1;
    kl_join_server_thread(th);
    db_free(&srv.db);
}
