#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include "transfer.h"

#define USERS 64
#define LINE 4096
#define NAME 64

typedef struct { int fd; int active; char name[NAME]; char room[NAME]; char profile[3600]; } User;
static User users[USERS];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t workers_done = PTHREAD_COND_INITIALIZER;
static int worker_count;
static volatile sig_atomic_t stopping;
static void stop_signal(int signal_number) { (void)signal_number; stopping = 1; }

/* The registry mutex also serializes writes, preserving complete protocol lines. */
static int write_all(int fd, const char *s) {
    size_t n = strlen(s);
    while (n) {
        ssize_t k = send(fd, s, n, MSG_NOSIGNAL);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return -1;
        s += k; n -= (size_t)k;
    }
    return 0;
}
static int read_line(int fd, char *s, size_t cap) {
    size_t n = 0;
    while (n + 1 < cap) {
        char c; ssize_t k = recv(fd, &c, 1, 0);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0 || c == '\0' || c == '\r') return -1;
        if (c == '\n') { s[n] = 0; return 0; }
        s[n++] = c;
    }
    return -1;
}
static int valid(const char *s) {
    size_t n = strlen(s);
    if (!n || n >= NAME) return 0;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)s[i] <= 32 || s[i] == 127) return 0;
    return 1;
}
static void send_user(int i, const char *s) {
    if (write_all(users[i].fd, s) < 0) shutdown(users[i].fd, SHUT_RDWR);
}
static void transfer_send(int i, const char *s) {
    if (i >= 0 && i < USERS && users[i].active) send_user(i, s);
}
static int handle_transfer(int index, const char *line) {
    int online[USERS]; char names[USERS][NAME], rooms[USERS][NAME];
    for (int i = 0; i < USERS; i++) {
        online[i] = users[i].active;
        memcpy(names[i], users[i].name, NAME);
        memcpy(rooms[i], users[i].room, NAME);
    }
    return transfer_command(index, users[index].name, users[index].room, line,
                            online, (const char (*)[64])names,
                            (const char (*)[64])rooms, transfer_send);
}
static void room_message(const char *room, const char *s) {
    for (int i = 0; i < USERS; i++)
        if (users[i].active && !strcmp(users[i].room, room)) send_user(i, s);
}
static void lists(void) {
    char line[LINE];
    for (int i = 0; i < USERS; i++) if (users[i].active) {
        send_user(i, "USERS_BEGIN\n");
        for (int j = 0; j < USERS; j++) if (users[j].active) {
            snprintf(line, sizeof line, "USER %s %s\n", users[j].name, users[j].room);
            send_user(i, line);
        }
        send_user(i, "USERS_END\n");
        for (int j = 0; j < USERS; j++) if (users[j].active && users[j].profile[0]) {
            snprintf(line, sizeof line, "PROFILE %s %s\n", users[j].name, users[j].profile);
            send_user(i, line);
        }
        send_user(i, "ROOMS_BEGIN\n");
        for (int j = 0; j < USERS; j++) if (users[j].active) {
            int seen = 0;
            for (int k = 0; k < j; k++)
                if (users[k].active && !strcmp(users[k].room, users[j].room)) seen = 1;
            if (!seen) { snprintf(line, sizeof line, "ROOM %s\n", users[j].room); send_user(i, line); }
        }
        send_user(i, "ROOMS_END\n");
        transfer_list(i, users[i].room, transfer_send);
    }
}
static void *client(void *arg) {
    int idx = *(int *)arg; free(arg);
    int fd = users[idx].fd;
    char line[LINE], out[LINE + 256], name[NAME], room[NAME];
    if (read_line(fd, line, sizeof line) < 0 ||
        sscanf(line, "JOIN %63s %63s", name, room) != 2 || !valid(name) || !valid(room)) {
        write_all(fd, "ERR registration\n"); goto done;
    }
    pthread_mutex_lock(&lock);
    for (int i = 0; i < USERS; i++) if (users[i].active && !strcmp(users[i].name, name)) {
        send_user(idx, "ERR duplicate\n"); pthread_mutex_unlock(&lock); goto done;
    }
    strcpy(users[idx].name, name); strcpy(users[idx].room, room); users[idx].active = 1;
    send_user(idx, "OK registered\n");
    snprintf(out, sizeof out, "EVENT %s 님이 입장했습니다.\n", name);
    room_message(room, out); lists();
    fprintf(stderr, "[JOIN] %s %s\n", name, room);
    pthread_mutex_unlock(&lock);
    while (read_line(fd, line, sizeof line) == 0) {
        pthread_mutex_lock(&lock);
        if (handle_transfer(idx, line)) {
            /* Transfer frames are handled while holding the registry lock. */
        } else if (!strncmp(line, "PROFILE ", 8)) {
            char status[16] = {0}, message[512], image[2800], extra;
            int count = sscanf(line + 8, "%15s %511s %2799s %c", status, message, image, &extra);
            int state_ok = !strcmp(status, "online") || !strcmp(status, "away") || !strcmp(status, "busy") || !strcmp(status, "offline");
            int safe = count == 3 && state_ok;
            for (const char *p = line + 8; safe && *p; p++)
                if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || strchr(" +/=-", *p))) safe = 0;
            if (!safe || strlen(line + 8) >= sizeof users[idx].profile) send_user(idx, "ERR profile\n");
            else {
                strcpy(users[idx].profile, line + 8);
                snprintf(out, sizeof out, "PROFILE %s %s\n", users[idx].name, users[idx].profile);
                for (int i = 0; i < USERS; i++) if (users[i].active) send_user(i, out);
            }
        } else if (!strncmp(line, "MSG ", 4) && line[4]) {
            snprintf(out, sizeof out, "MSG %s %s %s\n", users[idx].room, users[idx].name, line + 4);
            room_message(users[idx].room, out);
        } else if (!strncmp(line, "ROOM ", 5) && valid(line + 5)) {
            snprintf(out, sizeof out, "EVENT %s 님이 나갔습니다.\n", users[idx].name);
            room_message(users[idx].room, out); transfer_disconnect(idx, transfer_send);
            strcpy(users[idx].room, line + 5); send_user(idx, "OK room\n");
            snprintf(out, sizeof out, "EVENT %s 님이 입장했습니다.\n", users[idx].name);
            room_message(users[idx].room, out); lists();
        } else if (!strncmp(line, "DM ", 3)) {
            char *message = strchr(line + 3, ' '); int found = 0;
            if (message) {
                *message++ = 0;
                if (*message) for (int i = 0; i < USERS; i++)
                    if (users[i].active && !strcmp(users[i].name, line + 3)) {
                        snprintf(out, sizeof out, "DM %s %s\n", users[idx].name, message);
                        send_user(i, out); found = 1; break;
                    }
            }
            if (!found) send_user(idx, "ERR recipient\n");
        } else if (!strcmp(line, "LIST")) lists();
        else if (!strcmp(line, "QUIT")) { pthread_mutex_unlock(&lock); break; }
        else send_user(idx, "ERR command\n");
        pthread_mutex_unlock(&lock);
    }
done:
    pthread_mutex_lock(&lock);
    int was_active = users[idx].active;
    if (was_active) transfer_disconnect(idx, transfer_send);
    if (was_active) {
        fprintf(stderr, "[LEAVE] %s\n", users[idx].name);
        snprintf(out, sizeof out, "EVENT %s 님이 나갔습니다.\n", users[idx].name);
        users[idx].active = 0; room_message(users[idx].room, out);
    }
    users[idx].active = 0; users[idx].profile[0] = 0; users[idx].fd = -1;
    close(fd);
    if (was_active && !stopping) lists();
    worker_count--;
    pthread_cond_signal(&workers_done);
    pthread_mutex_unlock(&lock);
    return NULL;
}
int main(int argc, char **argv) {
    const char *ip = argc > 1 ? argv[1] : "0.0.0.0";
    char *end; long port = argc > 2 ? strtol(argv[2], &end, 10) : 9100;
    if (argc > 3 || (argc > 2 && (*end || port < 1 || port > 65535))) { fprintf(stderr, "usage: %s [IP [PORT]]\n", argv[0]); return 1; }
    struct sigaction action = {0}; action.sa_handler = stop_signal; sigemptyset(&action.sa_mask);
    sigaction(SIGTERM, &action, NULL); sigaction(SIGINT, &action, NULL);
    for (int i = 0; i < USERS; i++) users[i].fd = -1;
    int server = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    if (server < 0) { perror("socket"); return 1; }
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons((unsigned short)port) };
    if (inet_pton(AF_INET, ip, &addr.sin_addr) != 1 || bind(server, (void *)&addr, sizeof addr) < 0 || listen(server, 32) < 0) {
        perror("listen"); close(server); return 1;
    }
    fprintf(stderr, "RoomLink listening on %s:%ld\n", ip, port);
    while (!stopping) {
        struct pollfd listener = { .fd = server, .events = POLLIN };
        int ready = poll(&listener, 1, 250);
        if (ready < 0) { if (errno == EINTR) continue; perror("poll"); break; }
        if (!ready || !(listener.revents & POLLIN)) continue;
        int fd = accept(server, NULL, NULL);
        if (fd < 0) { if (errno == EINTR) continue; perror("accept"); break; }
        struct timeval timeout = { .tv_sec = 2, .tv_usec = 0 };
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
        pthread_mutex_lock(&lock);
        int i; for (i = 0; i < USERS && users[i].fd != -1; i++);
        if (i == USERS) { write_all(fd, "ERR full\n"); close(fd); }
        else {
            users[i].fd = fd;
            int *index = malloc(sizeof *index); pthread_t thread;
            if (!index) { users[i].fd = -1; close(fd); }
            else { *index = i; if (pthread_create(&thread, NULL, client, index)) { free(index); users[i].fd = -1; close(fd); } else { worker_count++; pthread_detach(thread); } }
        }
        pthread_mutex_unlock(&lock);
    }
    close(server);
    pthread_mutex_lock(&lock);
    for (int i = 0; i < USERS; i++) if (users[i].fd >= 0) shutdown(users[i].fd, SHUT_RDWR);
    while (worker_count) pthread_cond_wait(&workers_done, &lock);
    pthread_mutex_unlock(&lock);
    pthread_cond_destroy(&workers_done); pthread_mutex_destroy(&lock);
    fprintf(stderr, "RoomLink stopped cleanly\n"); return 0;
}
