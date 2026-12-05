/* db.c - hash table with chaining, lazy + active TTL, sampled-LRU eviction */
#include "keyloft.h"

/* FNV-1a 64-bit */
static unsigned long long hash_key(const char *key, size_t klen) {
    unsigned long long h = 1469598103934665603ULL;
    for (size_t i = 0; i < klen; i++) {
        h ^= (unsigned char)key[i];
        h *= 1099511628211ULL;
    }
    return h;
}

void db_init(kl_db *db) {
    db->size = 8;
    db->used = 0;
    db->bytes = 0;
    db->cursor = 0;
    db->maxmemory = 0;
    db->evicted = 0;
    db->table = (kl_entry **)calloc(db->size, sizeof(kl_entry *));
    if (!db->table) { fprintf(stderr, "keyloft: out of memory\n"); abort(); }
}

static void entry_free(kl_db *db, kl_entry *e) {
    db->bytes -= e->klen + e->vlen;
    free(e->key);
    free(e->val);
    free(e);
}

static void entry_unlink(kl_db *db, kl_entry *e) {
    size_t idx = (size_t)(hash_key(e->key, e->klen) & (db->size - 1));
    kl_entry **pp = &db->table[idx];
    while (*pp && *pp != e) pp = &(*pp)->next;
    if (*pp) *pp = e->next;
    db->used--;
    entry_free(db, e);
}

static void maybe_grow(kl_db *db) {
    if (db->used < db->size) return;
    size_t newsize = db->size * 2;
    kl_entry **nt = (kl_entry **)calloc(newsize, sizeof(kl_entry *));
    if (!nt) return; /* keep old table on OOM */
    for (size_t i = 0; i < db->size; i++) {
        kl_entry *e = db->table[i];
        while (e) {
            kl_entry *next = e->next;
            size_t idx = (size_t)(hash_key(e->key, e->klen) & (newsize - 1));
            e->next = nt[idx];
            nt[idx] = e;
            e = next;
        }
    }
    free(db->table);
    db->table = nt;
    db->size = newsize;
}

void db_free(kl_db *db) {
    db_flush(db);
    free(db->table);
    db->table = NULL;
}

void db_flush(kl_db *db) {
    for (size_t i = 0; i < db->size; i++) {
        kl_entry *e = db->table[i];
        while (e) {
            kl_entry *next = e->next;
            entry_free(db, e);
            e = next;
        }
        db->table[i] = NULL;
    }
    db->used = 0;
}

/* lazy expiration: called by every lookup */
kl_entry *db_lookup(kl_db *db, const char *key, size_t klen) {
    size_t idx = (size_t)(hash_key(key, klen) & (db->size - 1));
    kl_entry *e = db->table[idx];
    mstime_t now = kl_mstime();
    while (e) {
        if (e->klen == klen && memcmp(e->key, key, klen) == 0) {
            if (e->expire_at && e->expire_at <= now) {
                entry_unlink(db, e);
                return NULL;
            }
            e->lru = now;
            return e;
        }
        e = e->next;
    }
    return NULL;
}

/* sampled-LRU eviction: sample random entries, evict least-recently-used */
static unsigned long long rnd64(void) {
    static unsigned long long s = 88172645463325252ULL;
    s ^= s << 13; s ^= s >> 7; s ^= s << 17;
    return s;
}

static void evict_step(kl_db *db) {
    kl_entry *victim = NULL;
    for (int i = 0; i < 8; i++) {
        size_t idx = (size_t)(rnd64() & (db->size - 1));
        if (db->table[idx]) { victim = db->table[idx]; break; }
    }
    if (!victim) return;
    mstime_t best = victim->lru;
    for (int i = 1; i < 5; i++) {
        size_t idx = (size_t)(rnd64() & (db->size - 1));
        kl_entry *e = db->table[idx];
        while (e) {                    /* pick first with smaller lru */
            if (e->lru < best) { victim = e; best = e->lru; }
            e = e->next;
        }
    }
    entry_unlink(db, victim);
    db->evicted++;
}

int db_set(kl_db *db, const char *key, size_t klen,
           const char *val, size_t vlen, mstime_t expire_at) {
    kl_entry *e = db_lookup(db, key, klen);
    if (e) {
        char *nv = (char *)malloc(vlen + 1);
        if (!nv) return KL_ERR;
        memcpy(nv, val, vlen);
        nv[vlen] = '\0';
        db->bytes -= e->vlen;
        free(e->val);
        e->val = nv;
        e->vlen = vlen;
        db->bytes += vlen;
        e->expire_at = expire_at;
        e->lru = kl_mstime();
    } else {
        e = (kl_entry *)calloc(1, sizeof(kl_entry));
        if (!e) return KL_ERR;
        e->key = (char *)malloc(klen + 1);
        e->val = (char *)malloc(vlen + 1);
        if (!e->key || !e->val) { free(e->key); free(e->val); free(e); return KL_ERR; }
        memcpy(e->key, key, klen);
        e->key[klen] = '\0';
        memcpy(e->val, val, vlen);
        e->val[vlen] = '\0';
        e->klen = klen;
        e->vlen = vlen;
        e->expire_at = expire_at;
        e->lru = kl_mstime();
        size_t idx = (size_t)(hash_key(key, klen) & (db->size - 1));
        e->next = db->table[idx];
        db->table[idx] = e;
        db->used++;
        db->bytes += klen + vlen;
        maybe_grow(db);
    }
    /* enforce maxmemory */
    if (db->maxmemory && db->bytes > db->maxmemory) {
        int rounds = 0;
        while (db->bytes > db->maxmemory && db->used > 0 && rounds++ < 200)
            evict_step(db);
    }
    return KL_OK;
}

int db_del(kl_db *db, const char *key, size_t klen) {
    kl_entry *e = db_lookup(db, key, klen);
    if (!e) return 0;
    entry_unlink(db, e);
    return 1;
}

/* active expiration: scan from rotating cursor, expire what we meet */
void db_active_expire(kl_db *db) {
    int checked = 0;
    while (checked < 64) {
        size_t idx = db->cursor & (db->size - 1);
        kl_entry *e = db->table[idx];
        int expired_here = 0;
        while (e) {
            kl_entry *next = e->next;
            mstime_t now = kl_mstime();
            if (e->expire_at && e->expire_at <= now) {
                entry_unlink(db, e);
                expired_here++;
            }
            e = next;
        }
        db->cursor = (db->cursor + 1) & (db->size - 1);
        checked++;
        if (expired_here >= 5) return; /* heavy load, come back sooner */
    }
}
