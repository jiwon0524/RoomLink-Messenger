#ifndef ROOMLINK_TRANSFER_H
#define ROOMLINK_TRANSFER_H
#include <stddef.h>

enum { TRANSFER_USERS = 64 };
typedef void (*TransferSend)(int user, const char *line);
/* Caller holds the server registry mutex while calling these functions. */
int transfer_command(int sender, const char *name, const char *room,
                     const char *line, const int *online,
                     const char names[][64], const char rooms[][64],
                     TransferSend send_line);
void transfer_list(int user, const char *room, TransferSend send_line);
void transfer_disconnect(int user, TransferSend send_line);
#endif
