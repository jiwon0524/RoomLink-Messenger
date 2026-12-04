#define _POSIX_C_SOURCE 200809L
#include "network.h"
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

struct Network {
    GThread *thread;
    GAsyncQueue *outgoing;
    GMutex mutex;
    char *host, *port, *nick, *room;
    gint stopping;
    NetworkEvent event;
    gpointer data;
    gint refcount;
};
typedef struct { Network *network; char *line; } Event;
static void release(Network *n) {
    if (!g_atomic_int_dec_and_test(&n->refcount)) return;
    g_async_queue_unref(n->outgoing); g_mutex_clear(&n->mutex);
    g_free(n->host); g_free(n->port); g_free(n->nick); g_free(n->room); g_free(n);
}
static gboolean deliver(gpointer data) {
    Event *e = data;
    if (!g_atomic_int_get(&e->network->stopping)) e->network->event(e->line, e->network->data);
    g_free(e->line); release(e->network); g_free(e); return G_SOURCE_REMOVE;
}
static void emit(Network *n, const char *line) {
    Event *e = g_new(Event, 1); e->network = n; e->line = g_strdup(line);
    g_atomic_int_inc(&n->refcount); g_main_context_invoke(NULL, deliver, e);
}
static int open_socket(Network *n) {
    struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *list = NULL;
    if (getaddrinfo(n->host, n->port, &hints, &list)) return -1;
    int connected = -1;
    for (struct addrinfo *p = list; p && !g_atomic_int_get(&n->stopping); p = p->ai_next) {
        int fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) continue;
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) { close(fd); continue; }
        int result = connect(fd, p->ai_addr, p->ai_addrlen);
        if (result < 0 && errno == EINPROGRESS) {
            struct pollfd item = { .fd = fd, .events = POLLOUT };
            result = poll(&item, 1, 1000);
            int error = 0; socklen_t length = sizeof error;
            if (result > 0 && getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) == 0 && !error) result = 0;
            else result = -1;
        }
        if (!result) { connected = fd; break; }
        close(fd);
    }
    freeaddrinfo(list); return connected;
}
static gboolean send_bytes(Network *n, int fd, const char *buffer, size_t length) {
    while (length && !g_atomic_int_get(&n->stopping)) {
        ssize_t count = send(fd, buffer, length, MSG_NOSIGNAL);
        if (count > 0) { buffer += count; length -= (size_t)count; continue; }
        if (count < 0 && errno == EINTR) continue;
        if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd p = { .fd = fd, .events = POLLOUT };
            if (poll(&p, 1, 250) >= 0) continue;
        }
        return FALSE;
    }
    return !length;
}
static void discard_queue(Network *n) {
    char *item;
    while ((item = g_async_queue_try_pop(n->outgoing))) g_free(item);
}
static gboolean session(Network *n, int fd) {
    g_mutex_lock(&n->mutex);
    char *join = g_strdup_printf("JOIN %s %s\n", n->nick, n->room);
    g_mutex_unlock(&n->mutex);
    gboolean alive = send_bytes(n, fd, join, strlen(join)); g_free(join);
    GString *pending = g_string_new(NULL);
    while (alive && !g_atomic_int_get(&n->stopping)) {
        char *message;
        while ((message = g_async_queue_try_pop(n->outgoing))) {
            alive = send_bytes(n, fd, message, strlen(message)); g_free(message);
            if (!alive) break;
        }
        if (!alive) break;
        struct pollfd p = { .fd = fd, .events = POLLIN };
        int result = poll(&p, 1, 100);
        if (result < 0) { if (errno == EINTR) continue; break; }
        if (!result) continue;
        if (p.revents & (POLLERR | POLLHUP | POLLNVAL)) break;
        if (p.revents & POLLIN) {
            char bytes[4096]; ssize_t count = recv(fd, bytes, sizeof bytes, 0);
            if (count <= 0) { if (count < 0 && (errno == EAGAIN || errno == EINTR)) continue; break; }
            for (ssize_t i = 0; i < count; i++) {
                if (bytes[i] == '\n') {
                    if (!g_utf8_validate(pending->str, pending->len, NULL)) { alive = FALSE; break; }
                    emit(n, pending->str); g_string_truncate(pending, 0);
                } else if (bytes[i] == '\0' || pending->len >= 4095) { alive = FALSE; break; }
                else g_string_append_c(pending, bytes[i]);
            }
        }
    }
    g_string_free(pending, TRUE); return alive;
}
static gpointer worker(gpointer data) {
    Network *n = data;
    while (!g_atomic_int_get(&n->stopping)) {
        emit(n, "@connecting");
        int fd = open_socket(n);
        if (fd >= 0) {
            session(n, fd); shutdown(fd, SHUT_RDWR); close(fd);
            discard_queue(n); emit(n, "@disconnected");
        } else emit(n, "@retry");
        for (int i = 0; i < 20 && !g_atomic_int_get(&n->stopping); i++) g_usleep(100000);
    }
    return NULL;
}
Network *network_start(const char *host, const char *port, const char *nick,
                       const char *room, NetworkEvent event, gpointer data) {
    Network *n = g_new0(Network, 1);
    n->host = g_strdup(host); n->port = g_strdup(port); n->nick = g_strdup(nick); n->room = g_strdup(room);
    n->event = event; n->data = data; n->refcount = 1;
    g_mutex_init(&n->mutex); n->outgoing = g_async_queue_new_full(g_free);
    n->thread = g_thread_new("roomlink-network", worker, n); return n;
}
void network_send(Network *n, const char *line) {
    if (n && !g_atomic_int_get(&n->stopping)) g_async_queue_push(n->outgoing, g_strconcat(line, "\n", NULL));
}
void network_set_room(Network *n, const char *room) {
    if (!n) return;
    g_mutex_lock(&n->mutex); g_free(n->room); n->room = g_strdup(room); g_mutex_unlock(&n->mutex);
}
void network_stop(Network *n) {
    if (!n) return;
    g_atomic_int_set(&n->stopping, 1); g_thread_join(n->thread); release(n);
}
