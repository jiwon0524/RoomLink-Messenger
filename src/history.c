#include "history.h"
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>

/* Encoded room names never become filesystem path components directly. */
static char *history_path(const char *room) {
    char *directory = g_build_filename(g_get_user_data_dir(), "roomlink", "history", NULL);
    if (g_mkdir_with_parents(directory, 0700) < 0) { g_free(directory); return NULL; }
    char *encoded = g_compute_checksum_for_string(G_CHECKSUM_SHA256, room, -1);
    char *file = g_strconcat(encoded, ".log", NULL);
    char *path = g_build_filename(directory, file, NULL);
    g_free(file); g_free(encoded); g_free(directory); return path;
}
void history_append(const char *room, const char *line) {
    if (!room || !*room || !line) return;
    char *path = history_path(room); if (!path) return;
    FILE *stream = g_fopen(path, "a");
    if (stream) { fprintf(stream, "%s\n", line); fclose(stream); }
    g_free(path);
}
char *history_load(const char *room) {
    char *path = history_path(room), *data = NULL;
    if (path) { g_file_get_contents(path, &data, NULL, NULL); g_free(path); }
    return data ? data : g_strdup("");
}
