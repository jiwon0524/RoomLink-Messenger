#ifndef ROOMLINK_NETWORK_H
#define ROOMLINK_NETWORK_H
#include <glib.h>
typedef struct Network Network;
typedef void (*NetworkEvent)(const char *line, gpointer data);
Network *network_start(const char *host, const char *port, const char *nick,
                       const char *room, NetworkEvent event, gpointer data);
void network_send(Network *network, const char *line);
void network_set_room(Network *network, const char *room);
void network_stop(Network *network);
#endif
