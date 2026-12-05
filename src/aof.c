/* aof.c - append-only file persistence: append write cmds, replay on boot */
#include "keyloft.h"

int aof_open(kl_server *s) {
    if (!s->aof_path) return KL_ERR;
    /* r+ : file must exist if we expect to replay; create if missing */
    FILE *f = fopen(s->aof_path, "ab");
    if (!f) return KL_ERR;
    s->aof = f;
    return KL_OK;
}

void aof_close(kl_server *s) {
    if (s->aof) { fclose(s->aof); s->aof = NULL; }
}

/* append a write command in RESP array form */
void aof_append(kl_server *s, int argc, char **argv) {
    if (!s->aof || s->loading) return;
    kl_buf b;
    buf_init(&b);
    buf_appendf(&b, "*%d\r\n", argc);
    for (int i = 0; i < argc; i++)
        kl_write_bulk(&b, argv[i]);
    fwrite(b.data, 1, b.len, s->aof);
    fflush(s->aof);
    buf_free(&b);
}

/* replay AOF into the db; tolerant of a truncated tail (crash-safe) */
long aof_load(kl_server *s) {
    if (!s->aof_path) return 0;
    FILE *f = fopen(s->aof_path, "rb");
    if (!f) return 0;                       /* first run: no file yet */

    kl_buf content;
    buf_init(&content);
    char chunk[4096];
    size_t r;
    while ((r = fread(chunk, 1, sizeof(chunk), f)) > 0)
        buf_append(&content, chunk, r);
    fclose(f);

    s->loading = 1;
    long count = 0;
    for (;;) {
        int argc = 0;
        char **argv = NULL;
        int rc = resp_parse(&content, &argc, &argv);
        if (rc != 1) break;                 /* 0 = tail truncated, -1 = corrupt */
        if (argc > 0) {
            kl_client fake;
            memset(&fake, 0, sizeof(fake));
            fake.fd = -1;
            buf_init(&fake.in);
            buf_init(&fake.out);
            fake.argc = argc;
            fake.argv = argv;
            kl_dispatch(s, &fake);          /* aof_append skipped: loading=1 */
            resp_free_argv(argc, argv);
            buf_free(&fake.out);
            count++;
        } else {
            resp_free_argv(argc, argv);
        }
    }
    s->loading = 0;
    buf_free(&content);
    return count;
}
