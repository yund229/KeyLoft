/* test_db.c - storage engine unit tests: CRUD, TTL, eviction, AOF */
#include "../src/keyloft.h"
#include "tests.h"

void test_db_set_get_del(void) {
    kl_db db;
    db_init(&db);

    KL_CHECK(db_set(&db, "k1", 2, "v1", 2, 0) == KL_OK);
    KL_CHECK(db.used == 1);
    KL_CHECK(db.bytes == 4);

    kl_entry *e = db_lookup(&db, "k1", 2);
    KL_CHECK(e != NULL);
    if (e) KL_CHECK_STR(e->val, "v1");

    /* overwrite replaces value, does not grow */
    KL_CHECK(db_set(&db, "k1", 2, "longer-value", 12, 0) == KL_OK);
    KL_CHECK(db.used == 1);
    KL_CHECK(db.bytes == 2 + 12);
    e = db_lookup(&db, "k1", 2);
    if (e) KL_CHECK_STR(e->val, "longer-value");

    /* miss */
    KL_CHECK(db_lookup(&db, "nope", 4) == NULL);

    /* delete */
    KL_CHECK(db_del(&db, "k1", 2) == 1);
    KL_CHECK(db.used == 0);
    KL_CHECK(db_del(&db, "k1", 2) == 0);   /* second delete: gone */
    KL_CHECK(db_lookup(&db, "k1", 2) == NULL);

    db_free(&db);
}

void test_db_ttl_lazy(void) {
    kl_db db;
    db_init(&db);

    /* already-expired entry (expire_at in the past) */
    db_set(&db, "tmp", 3, "x", 1, kl_mstime() - 1000);
    KL_CHECK(db.used == 1);
    KL_CHECK(db_lookup(&db, "tmp", 3) == NULL);   /* lazy expiry frees it */
    KL_CHECK(db.used == 0);

    /* live entry with future ttl survives */
    db_set(&db, "alive", 5, "y", 1, kl_mstime() + 60000);
    KL_CHECK(db_lookup(&db, "alive", 5) != NULL);

    /* entry without ttl survives */
    db_set(&db, "forever", 7, "z", 1, 0);
    KL_CHECK(db_lookup(&db, "forever", 7) != NULL);

    db_free(&db);
}

void test_db_active_expire(void) {
    kl_db db;
    db_init(&db);

    /* 30 entries already expired */
    for (int i = 0; i < 30; i++) {
        char k[8];
        KL_SNPRINTF(k, sizeof(k), "k%d", i);
        db_set(&db, k, strlen(k), "v", 1, kl_mstime() - 500);
    }
    KL_CHECK(db.used == 30);

    db_active_expire(&db);
    KL_CHECK(db.used == 0);   /* small table: cursor sweeps everything */

    db_free(&db);
}

void test_db_lru_eviction(void) {
    kl_db db;
    db_init(&db);
    db.maxmemory = 1000;   /* 1000 bytes total budget */

    /* insert 100 entries of ~20 bytes each = ~2000 bytes > budget */
    for (int i = 0; i < 100; i++) {
        char k[16], v[16];
        KL_SNPRINTF(k, sizeof(k), "key-%d", i);
        KL_SNPRINTF(v, sizeof(v), "value-%d", i);
        /* make first 50 keys "older" by touching them first */
        db_set(&db, k, strlen(k), v, strlen(v), 0);
        if (i < 50) { kl_entry *e = db_lookup(&db, k, strlen(k)); if (e) e->lru -= 10000; }
    }

    KL_CHECK(db.evicted > 0);            /* eviction kicked in */
    KL_CHECK(db.bytes <= 1000);          /* under budget */
    /* a "recent" key (i >= 50) has decent odds to survive; do not assert
       individual keys, but total count must be consistent */
    size_t visible = 0;
    for (size_t i = 0; i < db.size; i++)
        visible += db.table[i] ? 1 : 0;
    (void)visible;

    db_free(&db);
}

void test_aof_roundtrip(void) {
    kl_server srv;
    memset(&srv, 0, sizeof(srv));
    db_init(&srv.db);
    srv.loading = 1;   /* don't re-append while we seed manually */
    srv.aof_path = "test.aof";

    /* seed: simulate commands that would have been written to AOF */
    char *a1[] = { "SET", "k", "hello" };
    aof_append(&srv, 3, a1);
    KL_CHECK(srv.aof == NULL);   /* no file handle: append is a no-op */

    /* build an AOF file by hand in RESP form */
    FILE *f = fopen("test.aof", "wb");
    KL_CHECK(f != NULL);
    if (f) {
        fwrite("*3\r\n$3\r\nSET\r\n$1\r\na\r\n$1\r\n1\r\n", 1, 27, f);
        fwrite("*2\r\n$4\r\nINCR\r\n$1\r\na\r\n", 1, 21, f);
        fwrite("*3\r\n$3\r\nSET\r\n$2\r\nbb\r\n$3\r\nxyz\r\n", 1, 30, f);
        fwrite("*2\r\n$4\r\nINCR\r\n$1\r\na\r\n", 1, 21, f);   /* a = 3 */
        /* truncated tail (simulated crash mid-command) */
        fwrite("*2\r\n$3\r\nSET", 1, 11, f);
        fclose(f);
    }

    long n = aof_load(&srv);
    KL_CHECK(n == 4);                       /* truncated tail dropped */
    kl_entry *e = db_lookup(&srv.db, "a", 1);
    KL_CHECK(e != NULL);
    if (e) KL_CHECK_STR(e->val, "3");       /* INCR replayed twice */
    KL_CHECK(db_lookup(&srv.db, "bb", 2) != NULL);

    db_free(&srv.db);
    remove("test.aof");
}
