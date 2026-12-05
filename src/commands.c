/* commands.c - command dispatch table
 *
 * SET k v [EX s] [PX ms] [NX|XX] / GET / DEL / EXISTS / EXPIRE / TTL /
 * PTTL / INCR / DECR / KEYS / DBSIZE / FLUSHALL / TYPE / PING / ECHO
 */
#include "keyloft.h"

typedef void (*kl_cmdfn)(kl_server *s, kl_client *c);

typedef struct {
    const char *name;
    int         min_arity;   /* argc including command word */
    int         is_write;    /* append to AOF */
    kl_cmdfn    fn;
} kl_cmd;

/* ---- helpers ---- */

static int parse_ll(const char *s, long long *out) {
    if (!*s) return 0;
    char *end = NULL;
    long long v = strtoll(s, &end, 10);
    if (end == s || *end != '\0') return 0;
    *out = v;
    return 1;
}

static kl_entry *lookup_or_null(kl_db *db, const char *k) {
    return db_lookup(db, k, strlen(k));
}

static int reply_int(kl_server *s, kl_client *c, long long v) {
    (void)s;
    kl_write_int(&c->out, v);
    return 0;
}

/* ---- commands ---- */

static void cmd_ping(kl_server *s, kl_client *c) {
    (void)s;
    if (c->argc == 1) kl_write_simple(&c->out, "PONG");
    else kl_write_bulk(&c->out, c->argv[1]);
}

static void cmd_echo(kl_server *s, kl_client *c) {
    (void)s;
    kl_write_bulk(&c->out, c->argv[1]);
}

static void cmd_get(kl_server *s, kl_client *c) {
    (void)s;
    kl_entry *e = lookup_or_null(&s->db, c->argv[1]);
    if (!e) { kl_write_null(&c->out); return; }
    kl_write_bulkn(&c->out, e->val, e->vlen);
}

static void cmd_set(kl_server *s, kl_client *c) {
    mstime_t expire_at = 0;
    int nx = 0, xx = 0;

    for (int i = 3; i < c->argc; i++) {
        const char *opt = c->argv[i];
        if (!KL_STRCASECMP(opt, "NX")) nx = 1;
        else if (!KL_STRCASECMP(opt, "XX")) xx = 1;
        else if (!KL_STRCASECMP(opt, "EX") || !KL_STRCASECMP(opt, "PX")) {
            if (i + 1 >= c->argc) { kl_write_error(&c->out, "ERR syntax error"); return; }
            long long t;
            if (!parse_ll(c->argv[++i], &t) || t <= 0) {
                kl_write_error(&c->out, "ERR invalid expire time");
                return;
            }
            expire_at = kl_mstime() + (!KL_STRCASECMP(c->argv[i - 1], "EX") ? t * 1000 : t);
        }
        else { kl_write_error(&c->out, "ERR syntax error"); return; }
    }
    if (nx && xx) { kl_write_error(&c->out, "ERR syntax error"); return; }

    kl_entry *existing = lookup_or_null(&s->db, c->argv[1]);
    if (nx && existing) { kl_write_null(&c->out); return; }
    if (xx && !existing) { kl_write_null(&c->out); return; }

    db_set(&s->db, c->argv[1], strlen(c->argv[1]),
           c->argv[2], strlen(c->argv[2]), expire_at);
    kl_write_simple(&c->out, "OK");
}

static void cmd_del(kl_server *s, kl_client *c) {
    long long n = 0;
    for (int i = 1; i < c->argc; i++)
        n += db_del(&s->db, c->argv[i], strlen(c->argv[i]));
    kl_write_int(&c->out, n);
}

static void cmd_exists(kl_server *s, kl_client *c) {
    (void)s;
    long long n = 0;
    for (int i = 1; i < c->argc; i++)
        if (lookup_or_null(&s->db, c->argv[i])) n++;
    kl_write_int(&c->out, n);
}

static void cmd_expire(kl_server *s, kl_client *c) {
    long long secs;
    if (!parse_ll(c->argv[2], &secs) || secs < 0) {
        kl_write_error(&c->out, "ERR invalid expire time");
        return;
    }
    kl_entry *e = lookup_or_null(&s->db, c->argv[1]);
    if (!e) { kl_write_int(&c->out, 0); return; }
    e->expire_at = kl_mstime() + secs * 1000;
    kl_write_int(&c->out, 1);
}

static void reply_ttl(kl_client *c, kl_entry *e) {
    if (!e) { kl_write_int(&c->out, -2); return; }
    if (!e->expire_at) { kl_write_int(&c->out, -1); return; }
    mstime_t left = e->expire_at - kl_mstime();
    if (left < 0) left = 0;
    kl_write_int(&c->out, (left + 999) / 1000);   /* round up like Redis */
}

static void cmd_ttl(kl_server *s, kl_client *c) {
    reply_ttl(c, lookup_or_null(&s->db, c->argv[1]));
    (void)s;
}

static void cmd_pttl(kl_server *s, kl_client *c) {
    kl_entry *e = lookup_or_null(&s->db, c->argv[1]);
    (void)s;
    if (!e) { kl_write_int(&c->out, -2); return; }
    if (!e->expire_at) { kl_write_int(&c->out, -1); return; }
    mstime_t left = e->expire_at - kl_mstime();
    kl_write_int(&c->out, left < 0 ? 0 : left);
}

/* INCR/DECR: integer value, preserves TTL like real Redis */
static void incr_decr(kl_server *s, kl_client *c, long long delta) {
    kl_entry *e = lookup_or_null(&s->db, c->argv[1]);
    long long v = delta;                    /* missing key starts at 0 */
    if (e) {
        long long cur;
        if (!parse_ll(e->val, &cur)) {
            kl_write_error(&c->out, "ERR value is not an integer or out of range");
            return;
        }
        v = cur + delta;
        /* overflow check */
        if ((delta > 0 && v < cur) || (delta < 0 && v > cur)) {
            kl_write_error(&c->out, "ERR increment or decrement would overflow");
            return;
        }
    }
    char tmp[32];
    KL_SNPRINTF(tmp, sizeof(tmp), "%lld", v);
    mstime_t keep_expire = e ? e->expire_at : 0;
    db_set(&s->db, c->argv[1], strlen(c->argv[1]),
           tmp, strlen(tmp), keep_expire);
    kl_write_int(&c->out, v);
}

static void cmd_incr(kl_server *s, kl_client *c) { incr_decr(s, c, 1); }
static void cmd_decr(kl_server *s, kl_client *c) { incr_decr(s, c, -1); }

static void cmd_keys(kl_server *s, kl_client *c) {
    (void)s;
    kl_db *db = &s->db;
    long long n = 0;
    kl_buf listbuf;
    buf_init(&listbuf);
    mstime_t now = kl_mstime();
    for (size_t i = 0; i < db->size; i++) {
        kl_entry *e = db->table[i];
        while (e) {
            kl_entry *next = e->next;
            if (e->expire_at && e->expire_at <= now) {
                /* lazy cleanup while scanning */
                db_del(db, e->key, e->klen);
            } else if (kl_glob_match(c->argv[1], e->key)) {
                buf_append(&listbuf, e->key, e->klen + 1);
                n++;
            }
            e = next;
        }
    }
    buf_appendf(&c->out, "*%lld\r\n", n);
    const char *p = listbuf.data;
    for (long long i = 0; i < n; i++) {
        kl_write_bulk(&c->out, p);
        p += strlen(p) + 1;
    }
    buf_free(&listbuf);
}

static void cmd_dbsize(kl_server *s, kl_client *c) {
    db_active_expire(&s->db);
    kl_write_int(&c->out, (long long)s->db.used);
}

static void cmd_flushall(kl_server *s, kl_client *c) {
    (void)c;
    db_flush(&s->db);
    kl_write_simple(&c->out, "OK");
}

static void cmd_type(kl_server *s, kl_client *c) {
    (void)s;
    if (lookup_or_null(&s->db, c->argv[1]))
        kl_write_simple(&c->out, "string");
    else
        kl_write_simple(&c->out, "none");
}

/* ---- dispatch table ---- */

static const kl_cmd cmd_table[] = {
    { "PING",     1, 0, cmd_ping },
    { "ECHO",     2, 0, cmd_echo },
    { "GET",      2, 0, cmd_get },
    { "SET",      3, 1, cmd_set },
    { "DEL",      2, 1, cmd_del },
    { "EXISTS",   2, 0, cmd_exists },
    { "EXPIRE",   3, 1, cmd_expire },
    { "TTL",      2, 0, cmd_ttl },
    { "PTTL",     2, 0, cmd_pttl },
    { "INCR",     2, 1, cmd_incr },
    { "DECR",     2, 1, cmd_decr },
    { "KEYS",     2, 0, cmd_keys },
    { "DBSIZE",   1, 0, cmd_dbsize },
    { "FLUSHALL", 1, 1, cmd_flushall },
    { "TYPE",     2, 0, cmd_type },
    { NULL,       0, 0, NULL },
};

void kl_dispatch(kl_server *s, kl_client *c) {
    if (c->argc <= 0) return;
    for (const kl_cmd *cmd = cmd_table; cmd->name; cmd++) {
        if (!KL_STRCASECMP(c->argv[0], cmd->name)) {
            if (c->argc < cmd->min_arity) {
                char err[128];
                KL_SNPRINTF(err, sizeof(err),
                            "ERR wrong number of arguments for '%s' command",
                            cmd->name);
                kl_write_error(&c->out, err);
                return;
            }
            cmd->fn(s, c);
            if (cmd->is_write && !s->loading)
                aof_append(s, c->argc, c->argv);
            return;
        }
    }
    char err[96];
    KL_SNPRINTF(err, sizeof(err), "ERR unknown command '%s'", c->argv[0]);
    kl_write_error(&c->out, err);
}
