#include "profile.h"
#include <glib/gstdio.h>
#include <string.h>
int main(void) {
    GError *error = NULL;
    char *directory = g_dir_make_tmp("roomlink-profile-XXXXXX", &error);
    g_assert_no_error(error); g_assert_nonnull(directory);
    char *valid = g_build_filename(directory, "image.png", NULL);
    char *invalid = g_build_filename(directory, "invalid.png", NULL);
    GdkPixbuf *source = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 80, 40);
    gdk_pixbuf_fill(source, 0x82b9dfff);
    g_assert_true(gdk_pixbuf_save(source, valid, "png", &error, NULL)); g_assert_no_error(error); g_object_unref(source);
    GBytes *bytes = profile_image_load(valid, &error);
    g_assert_no_error(error); g_assert_nonnull(bytes); g_assert_cmpuint(g_bytes_get_size(bytes), <=, 2048);
    Profile profile = { .state = g_strdup("away"), .message = g_strdup("자리 비움"), .image = bytes };
    GdkPixbuf *image = profile_pixbuf(&profile, 36);
    g_assert_nonnull(image); g_assert_cmpint(gdk_pixbuf_get_width(image), ==, 36); g_object_unref(image);
    char *command = profile_command(&profile);
    g_assert_true(g_str_has_prefix(command, "PROFILE away ")); g_free(command); profile_clear(&profile);
    g_assert_true(g_file_set_contents(invalid, "not an image", -1, &error)); g_assert_no_error(error);
    g_assert_null(profile_image_load(invalid, &error)); g_assert_nonnull(error); g_clear_error(&error);
    g_unlink(valid); g_unlink(invalid); g_rmdir(directory);
    g_free(valid); g_free(invalid); g_free(directory);
    g_print("profile image tests passed\n"); return 0;
}
