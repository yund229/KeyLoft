/* eventloop.c - single-threaded select() event loop + cross-platform net */
#include "keyloft.h"

#ifdef _WIN32
#include <process.h>
#else
#include <pthread.h>
#endif

int kl_net_init(void) {
#ifdef _WIN32
    WSADATA wsa;
    return WSAStartup(MAKEWORD(2, 2), &wsa) == 0 ? KL_OK : KL_ERR;
#else
    signal(SIGPIPE, SIG_IGN);
    return KL_OK;
#endif
}

static void set_nonblocking(int fd) {
#ifdef _WIN32
    u_long mode = 1;
    ioctlsocket(fd, FIONBIO, &mode);
#else
    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
#endif
}

int kl_listen(kl_server *s, const char *bind_addr) {
    int fd = (int)socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return KL_ERR;

#ifdef _WIN32
    BOOL on = TRUE;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&on, sizeof(on));
#else
    int on = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
#endif

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((unsigned short)s->port);
    if (!bind_addr || !*bind_addr)
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    else if (inet_pton(AF_INET, bind_addr, &addr.sin_addr) != 1) {
        KL_CLOSE(fd);
        return KL_ERR;
    }

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        KL_CLOSE(fd);
        return KL_ERR;
    }
    if (listen(fd, 64) != 0) {
        KL_CLOSE(fd);
        return KL_ERR;
    }
    set_nonblocking(fd);
    s->listen_fd = fd;
    return KL_OK;
}

static void client_free(kl_server *s, kl_client *c) {
    KL_CLOSE(c->fd);
    buf_free(&c->in);
    buf_free(&c->out);
    if (s->clients == c) { s->clients = c->next; free(c); return; }
    kl_client *p = s->clients;
    while (p && p->next != c) p = p->next;
    if (p) p->next = c->next;
    free(c);
}

static void process_input(kl_server *s, kl_client *c) {
    for (;;) {
        int argc = 0;
        char **argv = NULL;
        int rc = resp_parse(&c->in, &argc, &argv);
        if (rc != 1) {
            if (rc < 0) {                      /* protocol error */
                kl_write_error(&c->out, "ERR protocol error");
                c->should_close = 1;
            }
            return;
        }
        c->argc = argc;
        c->argv = argv;
        kl_dispatch(s, c);
        resp_free_argv(argc, argv);
        c->argc = 0;
        c->argv = NULL;
    }
}

static void handle_accept(kl_server *s) {
    for (;;) {
        int fd = (int)accept(s->listen_fd, NULL, NULL);
        if (fd < 0) return;
        set_nonblocking(fd);
#ifdef _WIN32
        BOOL nd = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, (const char *)&nd, sizeof(nd));
#else
        int nd = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nd, sizeof(nd));
#endif
        kl_client *c = (kl_client *)calloc(1, sizeof(kl_client));
        if (!c) { KL_CLOSE(fd); return; }
        c->fd = fd;
        buf_init(&c->in);
        buf_init(&c->out);
        c->next = s->clients;
        s->clients = c;
    }
}

static void handle_readable(kl_server *s, kl_client *c) {
    char tmp[4096];
    for (;;) {
        int r = (int)recv(c->fd, tmp, sizeof(tmp), 0);
        if (r > 0) {
            buf_append(&c->in, tmp, (size_t)r);
            if ((size_t)r < sizeof(tmp)) break;   /* drained (best effort) */
        } else if (r == 0) {                      /* peer closed */
            c->should_close = 1;
            break;
        } else {
            int err = KL_SOCKERR;
            if (err == KL_EWOULD || err == KL_EAGAIN) break;
            c->should_close = 1;
            break;
        }
    }
    if (!c->should_close) process_input(s, c);
}

static void handle_writable(kl_client *c) {
    while (c->out.len > 0) {
        int w = (int)send(c->fd, c->out.data, (int)c->out.len, 0);
        if (w > 0) buf_consume(&c->out, (size_t)w);
        else {
            int err = KL_SOCKERR;
            if (err == KL_EWOULD || err == KL_EAGAIN) return;
            c->should_close = 1;
            return;
        }
    }
}

void kl_event_loop(kl_server *s) {
    long ticks = 0;
    while (!s->shutdown) {
        fd_set rf, wf;
        FD_ZERO(&rf);
        FD_ZERO(&wf);
#ifdef _WIN32
        FD_SET((SOCKET)s->listen_fd, &rf);
#else
        FD_SET(s->listen_fd, &rf);
#endif
        int maxfd = s->listen_fd;
        for (kl_client *c = s->clients; c; c = c->next) {
#ifdef _WIN32
            FD_SET((SOCKET)c->fd, &rf);
#else
            FD_SET(c->fd, &rf);
            if (c->fd > maxfd) maxfd = c->fd;
#endif
            if (c->out.len > 0) {
#ifdef _WIN32
                FD_SET((SOCKET)c->fd, &wf);
#else
                FD_SET(c->fd, &wf);
#endif
            }
        }

        struct timeval tv = { 0, 100000 };  /* 100ms tick */
#ifdef _WIN32
        int n = select(0, &rf, &wf, NULL, &tv);
#else
        int n = select(maxfd + 1, &rf, &wf, NULL, &tv);
#endif
        if (n < 0) continue;

        if (FD_ISSET(s->listen_fd, &rf)) handle_accept(s);

        for (kl_client *c = s->clients; c; ) {
            kl_client *next = c->next;
            if (!c->should_close && FD_ISSET(c->fd, &rf)) handle_readable(s, c);
            /* flush pending output even when closing (error replies must land) */
            if (c->out.len > 0 && FD_ISSET(c->fd, &wf)) handle_writable(c);
            if (c->should_close && c->out.len == 0) client_free(s, c);
            c = next;
        }

        /* periodic housekeeping: active TTL expiry */
        if (++ticks % 5 == 0) db_active_expire(&s->db);
    }
}

/* ---------- server thread (used by tests) ---------- */

#ifdef _WIN32
static unsigned __stdcall server_thread(void *p) {
    kl_event_loop((kl_server *)p);
    return 0;
}

int kl_start_server_thread(kl_server *s, void **handle) {
    uintptr_t h = _beginthreadex(NULL, 0, server_thread, s, 0, NULL);
    if (!h) return KL_ERR;
    *handle = (void *)h;
    return KL_OK;
}

void kl_join_server_thread(void *handle) {
    WaitForSingleObject((HANDLE)handle, INFINITE);
    CloseHandle((HANDLE)handle);
}
#else
static void *server_thread(void *p) {
    kl_event_loop((kl_server *)p);
    return NULL;
}

int kl_start_server_thread(kl_server *s, void **handle) {
    return pthread_create((pthread_t *)handle, NULL, server_thread, s) == 0
               ? KL_OK : KL_ERR;
}

void kl_join_server_thread(void *handle) {
    pthread_join(*(pthread_t *)handle, NULL);
}
#endif
