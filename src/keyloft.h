/* keyloft.h - KeyLoft: a mini Redis-compatible KV server in plain C
 *
 * RESP2 protocol + select() event loop + TTL (lazy & active) +
 * AOF persistence + sampled-LRU eviction. No third-party dependencies.
 */
#ifndef KEYLOFT_H
#define KEYLOFT_H

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#define KL_CLOSE closesocket
#define KL_SOCKERR WSAGetLastError()
#define KL_EWOULD WSAEWOULDBLOCK
#define KL_EAGAIN WSAEWOULDBLOCK
#else
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#define KL_CLOSE close
#define KL_SOCKERR errno
#define KL_EWOULD EWOULDBLOCK
#define KL_EAGAIN  EAGAIN
#endif

#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <signal.h>
#include <stdint.h>

#ifdef _WIN32
#define KL_STRCASECMP   _stricmp
#define KL_STRNCASECMP  _strnicmp
#define KL_SNPRINTF     _snprintf
#else
#define KL_STRCASECMP   strcasecmp
#define KL_STRNCASECMP  strncasecmp
#define KL_SNPRINTF     snprintf
#endif

#define KL_OK   0
#define KL_ERR -1

#define KL_VERSION "1.0.0"

typedef long long mstime_t;

/* ---------- dynamic buffer ---------- */
typedef struct {
    char  *data;
    size_t len;
    size_t cap;
} kl_buf;

void    buf_init(kl_buf *b);
void    buf_free(kl_buf *b);
void    buf_append(kl_buf *b, const char *s, size_t n);
void    buf_appendf(kl_buf *b, const char *fmt, ...);
void    buf_consume(kl_buf *b, size_t n);
mstime_t kl_mstime(void);

/* ---------- RESP protocol ---------- */
/* Parse one command from `in` (RESP array or inline).
 * Returns 1 complete (fills *argc/*argv, consumes bytes),
 *         0 need more data,
 *        -1 protocol error (consumes nothing). */
int  resp_parse(kl_buf *in, int *argc, char ***argv);
void resp_free_argv(int argc, char **argv);

void kl_write_bulk(kl_buf *out, const char *s);
void kl_write_bulkn(kl_buf *out, const char *s, size_t n);
void kl_write_null(kl_buf *out);
void kl_write_simple(kl_buf *out, const char *s);
void kl_write_error(kl_buf *out, const char *s);
void kl_write_int(kl_buf *out, long long v);

int  kl_glob_match(const char *pat, const char *str);

/* ---------- database ---------- */
typedef struct kl_entry {
    char            *key;
    char            *val;
    size_t           klen;
    size_t           vlen;
    mstime_t         expire_at;  /* 0 = never */
    mstime_t         lru;        /* last access time (ms) */
    struct kl_entry *next;
} kl_entry;

typedef struct kl_client kl_client;

typedef struct {
    kl_entry **table;
    size_t     size;        /* bucket count, power of two */
    size_t     used;
    size_t     bytes;       /* rough memory usage (key+val) */
    size_t     cursor;      /* rotating cursor for active expire */
    size_t     maxmemory;   /* bytes, 0 = unlimited */
    long long  evicted;     /* stats: keys evicted */
} kl_db;

void     db_init(kl_db *db);
void     db_free(kl_db *db);
kl_entry *db_lookup(kl_db *db, const char *key, size_t klen);
int      db_set(kl_db *db, const char *key, size_t klen,
                const char *val, size_t vlen, mstime_t expire_at);
int      db_del(kl_db *db, const char *key, size_t klen);
void     db_active_expire(kl_db *db);
void     db_flush(kl_db *db);

/* ---------- server / commands ---------- */
struct kl_client {
    int        fd;
    kl_buf     in;
    kl_buf     out;
    int        argc;          /* filled by parser before dispatch */
    char     **argv;
    int        should_close;
    struct kl_client *next;
};

typedef struct {
    kl_db       db;
    int         port;
    char       *aof_path;
    FILE       *aof;
    int         loading;       /* replaying AOF: don't append again */
    int         shutdown;
    int         listen_fd;
    kl_client  *clients;
} kl_server;

void kl_dispatch(kl_server *s, kl_client *c);  /* argv in c->argc/c->argv */

/* ---------- AOF ---------- */
int aof_open(kl_server *s);
void aof_close(kl_server *s);
void aof_append(kl_server *s, int argc, char **argv);
long aof_load(kl_server *s);   /* replay, returns command count */

/* ---------- event loop / net ---------- */
int  kl_net_init(void);
int  kl_listen(kl_server *s, const char *bind_addr);
void kl_event_loop(kl_server *s);
int  kl_start_server_thread(kl_server *s, void **handle);
void kl_join_server_thread(void *handle);

#endif /* KEYLOFT_H */
