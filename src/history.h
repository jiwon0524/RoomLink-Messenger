#ifndef ROOMLINK_HISTORY_H
#define ROOMLINK_HISTORY_H
#include <glib.h>
void history_append(const char *room, const char *line);
char *history_load(const char *room);
#endif
