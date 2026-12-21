#include "server/fsp_server.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "common/Config.h"
#include "common/fsp_packet.h"
#include "common/fsp_socket.h"
#include "server/fsp_dispatcher.h"

#define ACCEPT_POLL_MS 200

typedef struct client_node {
    client_ctx_t ctx;
    struct fsp_server *server;
    struct client_node *prev;
    struct client_node *next;
} client_node_t;

struct fsp_server {
    int listen_fd;
    uint16_t port;
    atomic_int stop; /* lock-free: ghi được từ signal handler */
    atomic_int recv_timeout_ms;
    atomic_int send_timeout_ms;
    atomic_int max_clients;
    int verbose;

    pthread_mutex_t lock; /* bảo vệ danh sách client + bộ đếm */
    pthread_cond_t all_gone;
    client_node_t *clients;
    int active;
    uint64_t next_conn_id;
    uint64_t accepted;
};

static void set_socket_timeout_ms(int fd, int optname, int timeout_ms) {
    if (timeout_ms <= 0)
        return;
    struct timeval tv;
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (suseconds_t)((timeout_ms % 1000) * 1000);
    (void)setsockopt(fd, SOL_SOCKET, optname, &tv, sizeof(tv));
}

static void sleep_ms(long ms) {
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

static void unlink_node_locked(fsp_server_t *s, client_node_t *n) {
    if (n->prev)
        n->prev->next = n->next;
    else
        s->clients = n->next;
    if (n->next)
        n->next->prev = n->prev;
    n->prev = n->next = NULL;
}

static void *client_thread(void *arg) {
    client_node_t *node = (client_node_t *)arg;
    client_ctx_t *ctx = &node->ctx;
    fsp_server_t *s = node->server;

    if (s->verbose)
        printf("[server] client #%llu connected from %s\n", (unsigned long long)ctx->conn_id,
               ctx->peer);

    while (!atomic_load(&s->stop)) {
        fsp_frame_t req;
        if (fsp_recv_frame(ctx->fd, &req) != 0)
            break; /* mất kết nối hoặc frame dị dạng -> Fail-Closed */

        int rc;
        if (req.type == FSP_MSG_PING) {
            rc = fsp_send_frame(ctx->fd, FSP_MSG_PONG, "PONG", NULL, 0);
        } else if (req.type == FSP_MSG_EVENT_REQ || req.type == FSP_MSG_FILE_CHUNK) {
            rc = dispatcher_handle(ctx, &req);
        } else {
            /* Client không được gửi EVENT_RESP / ERROR_RESP / ACK / PONG lên server */
            rc = fsp_send_error(ctx->fd, req.event[0] ? req.event : "UNKNOWN",
                                FSP_STATUS_BAD_REQUEST, "unexpected message type");
        }
        fsp_frame_free(&req);
        if (rc != 0)
            break;
    }

    /* Dọn dẹp theo SDD §4.3: hủy upload dở (M3), hủy phiên (M2)... qua cleanup hook */
    dispatcher_run_cleanups(ctx);

    if (s->verbose)
        printf("[server] client #%llu disconnected\n", (unsigned long long)ctx->conn_id);

    pthread_mutex_lock(&s->lock);
    unlink_node_locked(s, node);
    /* Đóng fd khi còn giữ lock: fsp_server_destroy() chỉ shutdown() fd dưới cùng lock này,
     * nên không bao giờ shutdown nhầm một fd đã bị OS cấp lại cho kết nối khác. */
    fsp_close(ctx->fd);
    ctx->fd = -1;
    s->active--;
    if (s->active == 0)
        pthread_cond_broadcast(&s->all_gone);
    pthread_mutex_unlock(&s->lock);
    /* Từ đây không được chạm vào s nữa: destroy có thể đã giải phóng nó. */

    free(node);
    return NULL;
}

fsp_server_t *fsp_server_create(uint16_t port, int backlog) {
    fsp_server_t *s = (fsp_server_t *)calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->listen_fd = fsp_listen(port, backlog);
    if (s->listen_fd < 0) {
        int saved = errno;
        free(s);
        errno = saved;
        return NULL;
    }
    s->port = fsp_local_port(s->listen_fd);
    atomic_init(&s->stop, 0);
    atomic_init(&s->recv_timeout_ms, (int)(FSP_SOCKET_TIMEOUT_S * 1000u));
    atomic_init(&s->send_timeout_ms, (int)(FSP_SOCKET_TIMEOUT_S * 1000u));
    atomic_init(&s->max_clients, FSP_MAX_CLIENTS);
    s->verbose = 1;
    s->next_conn_id = 1;
    pthread_mutex_init(&s->lock, NULL);
    pthread_cond_init(&s->all_gone, NULL);
    return s;
}

uint16_t fsp_server_port(const fsp_server_t *server) {
    return server ? server->port : 0;
}

void fsp_server_set_verbose(fsp_server_t *server, int verbose) {
    if (server)
        server->verbose = verbose;
}

void fsp_server_set_recv_timeout_ms(fsp_server_t *server, int timeout_ms) {
    if (server)
        atomic_store(&server->recv_timeout_ms, timeout_ms);
}

void fsp_server_set_send_timeout_ms(fsp_server_t *server, int timeout_ms) {
    if (server)
        atomic_store(&server->send_timeout_ms, timeout_ms);
}

void fsp_server_set_max_clients(fsp_server_t *server, int max_clients) {
    if (server)
        atomic_store(&server->max_clients, (max_clients > 0) ? max_clients : FSP_MAX_CLIENTS);
}

void fsp_server_request_stop(fsp_server_t *server) {
    if (server)
        atomic_store(&server->stop, 1);
}

int fsp_server_active_clients(fsp_server_t *server) {
    pthread_mutex_lock(&server->lock);
    int n = server->active;
    pthread_mutex_unlock(&server->lock);
    return n;
}

uint64_t fsp_server_total_accepted(fsp_server_t *server) {
    pthread_mutex_lock(&server->lock);
    uint64_t n = server->accepted;
    pthread_mutex_unlock(&server->lock);
    return n;
}

int fsp_server_run(fsp_server_t *s) {
    if (!s)
        return -1;
    if (s->verbose)
        printf("[server] listening on port %u\n", (unsigned)s->port);

    while (!atomic_load(&s->stop)) {
        struct pollfd pfd = {s->listen_fd, POLLIN, 0};
        int ready = poll(&pfd, 1, ACCEPT_POLL_MS);
        if (ready <= 0)
            continue; /* hết giờ (kiểm tra lại cờ dừng) hoặc EINTR */

        int cfd = accept(s->listen_fd, NULL, NULL);
        if (cfd < 0) {
            if (errno == EMFILE || errno == ENFILE || errno == ENOBUFS || errno == ENOMEM)
                sleep_ms(100); /* hết tài nguyên: chờ client khác ngắt rồi thử lại */
            continue;
        }

        int max_clients = atomic_load(&s->max_clients);
        if (max_clients > 0) {
            pthread_mutex_lock(&s->lock);
            int cur_active = s->active;
            pthread_mutex_unlock(&s->lock);
            if (cur_active >= max_clients) {
                if (s->verbose)
                    printf("[server] rejected client: max_clients=%d reached\n", max_clients);
                fsp_close(cfd);
                continue;
            }
        }

        set_socket_timeout_ms(cfd, SO_RCVTIMEO, atomic_load(&s->recv_timeout_ms));
        set_socket_timeout_ms(cfd, SO_SNDTIMEO, atomic_load(&s->send_timeout_ms));

        client_node_t *node = (client_node_t *)calloc(1, sizeof(*node));
        if (!node) {
            fsp_close(cfd);
            continue;
        }
        node->server = s;
        node->ctx.fd = cfd;
        node->ctx.upload = NULL;
        node->ctx.cwd[0] = '/';
        fsp_peer_address(cfd, node->ctx.peer, sizeof(node->ctx.peer));

        pthread_mutex_lock(&s->lock);
        if (max_clients > 0 && s->active >= max_clients) {
            pthread_mutex_unlock(&s->lock);
            fsp_close(cfd);
            free(node);
            continue;
        }
        node->ctx.conn_id = s->next_conn_id++;
        node->next = s->clients;
        if (s->clients)
            s->clients->prev = node;
        s->clients = node;
        s->active++;
        s->accepted++;
        pthread_mutex_unlock(&s->lock);

        pthread_t tid;
        if (pthread_create(&tid, NULL, client_thread, node) != 0) {
            pthread_mutex_lock(&s->lock);
            unlink_node_locked(s, node);
            s->active--;
            if (s->active == 0)
                pthread_cond_broadcast(&s->all_gone);
            pthread_mutex_unlock(&s->lock);
            fsp_close(cfd);
            free(node);
            continue;
        }
        pthread_detach(tid);
    }
    return 0;
}

void fsp_server_destroy(fsp_server_t *s) {
    if (!s)
        return;
    atomic_store(&s->stop, 1);

    pthread_mutex_lock(&s->lock);
    /* Đánh thức mọi client thread đang chặn trong recv(): recv sẽ trả 0 -> thread thoát */
    for (client_node_t *n = s->clients; n; n = n->next) {
        if (n->ctx.fd >= 0)
            shutdown(n->ctx.fd, SHUT_RDWR);
    }
    while (s->active > 0)
        pthread_cond_wait(&s->all_gone, &s->lock);
    pthread_mutex_unlock(&s->lock);

    fsp_close(s->listen_fd);
    pthread_cond_destroy(&s->all_gone);
    pthread_mutex_destroy(&s->lock);
    free(s);
}

int fsp_server_acquire_storage_lock(const char *lock_path) {
    if (!lock_path || lock_path[0] == '\0') {
        errno = EINVAL;
        return -1;
    }
    int fd = open(lock_path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0)
        return -1;

    struct flock fl;
    memset(&fl, 0, sizeof(fl));
    fl.l_type = F_WRLCK;
    fl.l_whence = SEEK_SET;
    fl.l_start = 0;
    fl.l_len = 0;

    while (fcntl(fd, F_SETLK, &fl) != 0) {
        if (errno == EINTR)
            continue;
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

void fsp_server_release_storage_lock(int lock_fd) {
    if (lock_fd >= 0)
        close(lock_fd);
}
