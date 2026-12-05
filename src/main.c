/* main.c - server entry point & CLI */
#include "keyloft.h"

static kl_server *g_server = NULL;

static void on_sigint(int sig) {
    (void)sig;
    if (g_server) g_server->shutdown = 1;
}

static void usage(const char *prog) {
    fprintf(stderr,
        "KeyLoft %s - a mini Redis-compatible KV server\n"
        "usage: %s [-p port] [-b bind_addr] [--aof path] [--maxmemory N]\n"
        "  -p <port>       TCP port (default 6379)\n"
        "  -b <addr>       bind address (default 0.0.0.0)\n"
        "  --aof <path>    append-only file for persistence\n"
        "  --maxmemory <N> memory limit in MB (sampled-LRU eviction)\n"
        "  -v              show version\n",
        KL_VERSION, prog);
}

int main(int argc, char **argv) {
    kl_server server;
    memset(&server, 0, sizeof(server));
    const char *bind = NULL;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-p") && i + 1 < argc) server.port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-b") && i + 1 < argc) bind = argv[++i];
        else if (!strcmp(argv[i], "--aof") && i + 1 < argc) server.aof_path = argv[++i];
        else if (!strcmp(argv[i], "--maxmemory") && i + 1 < argc)
            server.db.maxmemory = (size_t)atoll(argv[++i]) * 1024 * 1024;
        else if (!strcmp(argv[i], "-v")) { printf("KeyLoft %s\n", KL_VERSION); return 0; }
        else { usage(argv[0]); return 1; }
    }
    if (server.port <= 0) server.port = 6379;

    srand((unsigned)time(NULL));
    if (kl_net_init() != KL_OK) {
        fprintf(stderr, "keyloft: network init failed\n");
        return 1;
    }

    db_init(&server.db);
    long replayed = aof_load(&server);      /* replay before accepting */
    if (server.aof_path && aof_open(&server) != KL_OK) {
        fprintf(stderr, "keyloft: cannot open AOF file '%s'\n", server.aof_path);
        return 1;
    }
    if (kl_listen(&server, bind) != KL_OK) {
        fprintf(stderr, "keyloft: cannot bind port %d (in use?)\n", server.port);
        return 1;
    }

    g_server = &server;
    signal(SIGINT, on_sigint);
    signal(SIGTERM, on_sigint);

    printf("KeyLoft %s listening on port %d", KL_VERSION, server.port);
    if (server.aof_path) printf(", aof=%s (replayed %ld cmds)", server.aof_path, replayed);
    if (server.db.maxmemory) printf(", maxmemory=%zuMB", server.db.maxmemory / (1024 * 1024));
    printf("\n");

    kl_event_loop(&server);

    printf("KeyLoft: shutting down\n");
    aof_close(&server);
    db_free(&server.db);
    KL_CLOSE(server.listen_fd);
#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}
