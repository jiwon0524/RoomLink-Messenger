#include "transfer.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static char received[TRANSFER_USERS][8192];
static void capture(int user, const char *line) {
    size_t used = strlen(received[user]);
    assert(used + strlen(line) < sizeof received[user]);
    strcat(received[user], line);
}
static void clear(void) { memset(received, 0, sizeof received); }
static int online[TRANSFER_USERS];
static char names[TRANSFER_USERS][64], rooms[TRANSFER_USERS][64];
static int command(int user, const char *line) {
    return transfer_command(user, names[user], rooms[user], line, online,
                            (const char (*)[64])names, (const char (*)[64])rooms, capture);
}
int main(void) {
    online[0] = online[1] = online[2] = 1;
    strcpy(names[0], "alice"); strcpy(names[1], "bob"); strcpy(names[2], "carol");
    strcpy(rooms[0], "one"); strcpy(rooms[1], "one"); strcpy(rooms[2], "two");
    const char *empty = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
    char line[1024];
    snprintf(line, sizeof line, "FILE_OFFER bob 0 %s ZmlsZQ==", empty);
    assert(command(0, line)); assert(strstr(received[1], "FILE_OFFER 1 alice 0"));
    assert(strstr(received[0], "FILE_SENT 1 bob")); clear();
    command(2, "FILE_ACCEPT 1"); assert(strstr(received[2], "ERR file_id")); clear();
    command(1, "FILE_ACCEPT 1"); assert(strstr(received[0], "FILE_ACCEPT 1")); clear();
    command(0, "FILE_END 1"); assert(strstr(received[1], "FILE_END 1")); clear();
    command(1, "FILE_RESULT 1 OK"); assert(strstr(received[0], "FILE_RESULT 1 OK"));
    assert(strstr(received[0], "SHARED ZmlsZQ== 0")); assert(!strstr(received[2], "SHARED")); clear();
    snprintf(line, sizeof line, "FILE_OFFER bob 10485761 %s ZmlsZQ==", empty);
    command(0, line); assert(strstr(received[0], "ERR file_offer")); clear();
    snprintf(line, sizeof line, "FILE_OFFER bob 0 %s Li4vZXZpbA==", empty);
    command(0, line); assert(strstr(received[0], "ERR file_offer")); clear();
    snprintf(line, sizeof line, "FILE_OFFER carol 0 %s ZmlsZQ==", empty);
    command(0, line); assert(strstr(received[0], "ERR file_recipient")); clear();
    snprintf(line, sizeof line, "FILE_OFFER bob 1 %s ZmlsZQ==", empty);
    command(0, line); assert(strstr(received[0], "FILE_SENT 2")); clear();
    command(1, "FILE_ACCEPT 2"); clear();
    command(0, "FILE_DATA 2 YWJj"); assert(strstr(received[0], "FILE_STOP 2 size")); clear();
    snprintf(line, sizeof line, "FILE_OFFER bob 1 %s ZmlsZQ==", empty);
    command(0, line); assert(strstr(received[0], "FILE_SENT 3")); clear();
    command(0, "FILE_ACCEPT 3"); assert(strstr(received[0], "ERR file_state")); clear();
    command(2, "FILE_CANCEL 3"); assert(strstr(received[2], "ERR file_id")); clear();
    command(1, "FILE_REJECT 3"); assert(strstr(received[0], "FILE_STOP 3 rejected")); clear();
    command(0, line); assert(strstr(received[0], "FILE_SENT 4")); clear();
    command(1, "FILE_ACCEPT 4"); clear();
    command(0, "FILE_END 4"); assert(strstr(received[0], "FILE_STOP 4 size")); clear();
    command(0, line); assert(strstr(received[0], "FILE_SENT 5")); clear();
    transfer_disconnect(0, capture); assert(strstr(received[1], "FILE_STOP 5 disconnected")); clear();
    snprintf(line, sizeof line, "FILE_OFFER bob 0 %s Lg==", empty);
    command(0, line); assert(strstr(received[0], "ERR file_offer")); clear();
    snprintf(line, sizeof line, "FILE_OFFER bob 0 %s Li4=", empty);
    command(0, line); assert(strstr(received[0], "ERR file_offer")); clear();
    snprintf(line, sizeof line, "FILE_OFFER bob 0 %s YS9i", empty);
    command(0, line); assert(strstr(received[0], "ERR file_offer")); clear();
    snprintf(line, sizeof line, "FILE_OFFER bob 0 %s YQBi", empty);
    command(0, line); assert(strstr(received[0], "ERR file_offer")); clear();
    snprintf(line, sizeof line, "FILE_OFFER bob 0 %s YR==", empty);
    command(0, line); assert(strstr(received[0], "ERR file_offer")); clear();
    puts("transfer unit tests passed"); return 0;
}
