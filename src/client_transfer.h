#ifndef ROOMLINK_CLIENT_TRANSFER_H
#define ROOMLINK_CLIENT_TRANSFER_H
#include <gtk/gtk.h>
typedef void (*FileSend)(const char *line);
typedef void (*FileNotice)(const char *line);
void file_transfer_init(GtkWindow *parent, GtkWidget *progress, GtkWidget *shared,
                        FileSend send, FileNotice notice);
void file_transfer_choose(void);
void file_transfer_cancel(void);
void file_transfer_disconnect(void);
int file_transfer_line(const char *line);
#endif
