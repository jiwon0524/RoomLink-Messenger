#ifndef ROOMLINK_PROFILE_H
#define ROOMLINK_PROFILE_H
#include <gtk/gtk.h>
typedef struct {
    char *state, *message;
    GBytes *image;
} Profile;
void profile_load(Profile *profile);
void profile_clear(Profile *profile);
gboolean profile_edit(Profile *profile, GtkWindow *parent);
GBytes *profile_image_load(const char *path, GError **error);
char *profile_command(const Profile *profile);
GdkPixbuf *profile_pixbuf(const Profile *profile, int size);
#endif
