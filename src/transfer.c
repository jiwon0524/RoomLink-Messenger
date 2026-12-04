#include "transfer.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TRANSFER_MAX 64
#define FILE_MAX (10UL * 1024 * 1024)
typedef struct {
    unsigned id;
    int sender, receiver, accepted, ended;
    size_t size, received;
    char room[64], filename[512], hash[65];
} Transfer;
static Transfer transfers[TRANSFER_MAX];
static unsigned next_id = 1;
typedef struct { char room[64], filename[512], hash[65]; size_t size; } SharedFile;
static SharedFile shared[256];
static unsigned shared_count;
void transfer_list(int user, const char *room, TransferSend send_line) {
    char out[1024]; send_line(user, "FILES_BEGIN\n");
    for (unsigned i = 0; i < shared_count; i++) {
        if (strcmp(shared[i].room, room)) continue;
        snprintf(out, sizeof out, "SHARED %s %zu %s\n", shared[i].filename, shared[i].size, shared[i].hash);
        send_line(user, out);
    }
    send_line(user, "FILES_END\n");
}
static Transfer *by_id(unsigned id) {
    for (int i = 0; i < TRANSFER_MAX; i++)
        if (transfers[i].id == id) return &transfers[i];
    return NULL;
}
static int token(const char *s, size_t limit) {
    size_t n = strlen(s);
    if (!n || n > limit) return 0;
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)s[i]) && s[i] != '+' && s[i] != '/' && s[i] != '=') return 0;
    return 1;
}
/* Validate base64 before decoding so a malicious peer cannot publish paths. */
static int base64_value(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}
static int safe_filename(const char *encoded) {
    size_t length = strlen(encoded), used = 0;
    unsigned char decoded[256];
    if (!length || length % 4 || length > 344) return 0;
    for (size_t i = 0; i < length; i += 4) {
        int a = base64_value((unsigned char)encoded[i]);
        int b = base64_value((unsigned char)encoded[i + 1]);
        int c = encoded[i + 2] == '=' ? -1 : base64_value((unsigned char)encoded[i + 2]);
        int d = encoded[i + 3] == '=' ? -1 : base64_value((unsigned char)encoded[i + 3]);
        if (a < 0 || b < 0 || (c < 0 && encoded[i + 2] != '=') || (d < 0 && encoded[i + 3] != '=')) return 0;
        if ((c < 0 && d >= 0) || ((c < 0 || d < 0) && i + 4 != length)) return 0;
        if ((c < 0 && (b & 15)) || (d < 0 && c >= 0 && (c & 3))) return 0;
        unsigned char bytes[3] = { (unsigned char)((a << 2) | (b >> 4)),
            (unsigned char)((b << 4) | (c < 0 ? 0 : c >> 2)),
            (unsigned char)(((c < 0 ? 0 : c) << 6) | (d < 0 ? 0 : d)) };
        int count = c < 0 ? 1 : d < 0 ? 2 : 3;
        for (int j = 0; j < count; j++) {
            unsigned char ch = bytes[j];
            if (!ch || ch < 32 || ch == 127 || ch == '/' || ch == '\\' || used >= 255) return 0;
            decoded[used++] = ch;
        }
    }
    return used && !(used == 1 && decoded[0] == '.') &&
           !(used == 2 && decoded[0] == '.' && decoded[1] == '.');
}
static int digest_valid(const char *s) {
    if (strlen(s) != 64) return 0;
    for (size_t i = 0; i < 64; i++) if (!isxdigit((unsigned char)s[i])) return 0;
    return 1;
}
static void terminate(Transfer *t, const char *reason, TransferSend send_line) {
    char out[128];
    snprintf(out, sizeof out, "FILE_STOP %u %s\n", t->id, reason);
    send_line(t->sender, out);
    send_line(t->receiver, out);
    memset(t, 0, sizeof *t);
}
int transfer_command(int sender, const char *name, const char *room,
                     const char *line, const int *online,
                     const char names[][64], const char rooms[][64],
                     TransferSend send_line) {
    char out[4096], target[64], hash[65], filename[512], chunk[3000], extra;
    unsigned id; unsigned long size;
    if (!strncmp(line, "FILE_OFFER ", 11)) {
        if (sscanf(line + 11, "%63s %lu %64s %511s %c", target, &size, hash, filename, &extra) != 4 ||
            size > FILE_MAX || !digest_valid(hash) || !safe_filename(filename)) {
            send_line(sender, "ERR file_offer\n"); return 1;
        }
        int receiver = -1;
        for (int i = 0; i < TRANSFER_USERS; i++)
            if (online[i] && i != sender && !strcmp(names[i], target) && !strcmp(rooms[i], room)) { receiver = i; break; }
        if (receiver < 0) { send_line(sender, "ERR file_recipient\n"); return 1; }
        Transfer *t = NULL;
        for (int i = 0; i < TRANSFER_MAX; i++) if (!transfers[i].id) { t = &transfers[i]; break; }
        if (!t) { send_line(sender, "ERR file_busy\n"); return 1; }
        do { id = next_id++; } while (!id || by_id(id));
        *t = (Transfer){ .id = id, .sender = sender, .receiver = receiver, .size = size };
        snprintf(t->room, sizeof t->room, "%s", room);
        snprintf(t->filename, sizeof t->filename, "%s", filename);
        snprintf(t->hash, sizeof t->hash, "%s", hash);
        snprintf(out, sizeof out, "FILE_OFFER %u %s %lu %s %s\n", id, name, size, hash, filename);
        send_line(receiver, out);
        snprintf(out, sizeof out, "FILE_SENT %u %s\n", id, target);
        send_line(sender, out); return 1;
    }
    if (!strncmp(line, "FILE_ACCEPT ", 12) || !strncmp(line, "FILE_REJECT ", 12) ||
        !strncmp(line, "FILE_CANCEL ", 12)) {
        if (sscanf(line + 12, "%u %c", &id, &extra) != 1) { send_line(sender, "ERR file_id\n"); return 1; }
        Transfer *t = by_id(id);
        if (!t || (sender != t->sender && sender != t->receiver)) { send_line(sender, "ERR file_id\n"); return 1; }
        if (!strncmp(line, "FILE_ACCEPT ", 12)) {
            if (sender != t->receiver || t->accepted) { send_line(sender, "ERR file_state\n"); return 1; }
            t->accepted = 1;
            snprintf(out, sizeof out, "FILE_ACCEPT %u\n", id); send_line(t->sender, out);
        } else if (!strncmp(line, "FILE_REJECT ", 12)) {
            if (sender != t->receiver || t->accepted) { send_line(sender, "ERR file_state\n"); return 1; }
            terminate(t, "rejected", send_line);
        } else terminate(t, "cancelled", send_line);
        return 1;
    }
    if (!strncmp(line, "FILE_DATA ", 10)) {
        if (sscanf(line + 10, "%u %2999s %c", &id, chunk, &extra) != 2) { send_line(sender, "ERR file_data\n"); return 1; }
        Transfer *t = by_id(id); size_t n = strlen(chunk);
        if (!t || sender != t->sender || !t->accepted || t->ended || !token(chunk, 2048) || n % 4 || n == 0) { send_line(sender, "ERR file_data\n"); return 1; }
        size_t bytes = n / 4 * 3 - (chunk[n-1] == '=') - (n > 1 && chunk[n-2] == '=');
        for (size_t i = 0; i < n - 2; i++) if (chunk[i] == '=') { terminate(t, "invalid", send_line); return 1; }
        if (bytes > t->size - t->received) { terminate(t, "size", send_line); return 1; }
        t->received += bytes;
        snprintf(out, sizeof out, "FILE_DATA %u %s\n", id, chunk); send_line(t->receiver, out); return 1;
    }
    if (!strncmp(line, "FILE_END ", 9)) {
        if (sscanf(line + 9, "%u %c", &id, &extra) != 1) { send_line(sender, "ERR file_id\n"); return 1; }
        Transfer *t = by_id(id);
        if (!t || sender != t->sender || !t->accepted || t->ended) { send_line(sender, "ERR file_state\n"); return 1; }
        if (t->received != t->size) { terminate(t, "size", send_line); return 1; }
        snprintf(out, sizeof out, "FILE_END %u\n", id); send_line(t->receiver, out);
        t->ended = 1; return 1;
    }
    if (!strncmp(line, "FILE_RESULT ", 12)) {
        char result[16];
        if (sscanf(line + 12, "%u %15s %c", &id, result, &extra) != 2) { send_line(sender, "ERR file_id\n"); return 1; }
        Transfer *t = by_id(id);
        if (!t || sender != t->receiver || !t->ended || (strcmp(result, "OK") && strcmp(result, "FAIL"))) {
            send_line(sender, "ERR file_state\n"); return 1;
        }
        if (!strcmp(result, "OK")) {
            unsigned slot;
            if (shared_count < 256) slot = shared_count++;
            else { memmove(shared, shared + 1, 255 * sizeof *shared); slot = 255; }
            snprintf(shared[slot].room, sizeof shared[slot].room, "%s", t->room);
            snprintf(shared[slot].filename, sizeof shared[slot].filename, "%s", t->filename);
            snprintf(shared[slot].hash, sizeof shared[slot].hash, "%s", t->hash);
            shared[slot].size = t->size;
        }
        snprintf(out, sizeof out, "FILE_RESULT %u %s\n", id, result); send_line(t->sender, out);
        char changed[64]; snprintf(changed, sizeof changed, "%s", t->room);
        memset(t, 0, sizeof *t);
        for (int i = 0; i < TRANSFER_USERS; i++) if (online[i] && !strcmp(rooms[i], changed)) transfer_list(i, changed, send_line);
        return 1;
    }
    return 0;
}
void transfer_disconnect(int user, TransferSend send_line) {
    for (int i = 0; i < TRANSFER_MAX; i++)
        if (transfers[i].id && (transfers[i].sender == user || transfers[i].receiver == user))
            terminate(&transfers[i], "disconnected", send_line);
}
