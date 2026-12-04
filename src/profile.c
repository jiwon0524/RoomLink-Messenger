#include "profile.h"
#include <glib/gstdio.h>
#include <string.h>

#define IMAGE_LIMIT 2048
#define FILE_LIMIT (2 * 1024 * 1024)
static char *profile_path(void) {
    char *dir = g_build_filename(g_get_user_config_dir(), "roomlink", NULL);
    if (g_mkdir_with_parents(dir, 0700) != 0) { g_free(dir); return NULL; }
    char *path = g_build_filename(dir, "profile.ini", NULL); g_free(dir); return path;
}
void profile_clear(Profile *p) {
    g_clear_pointer(&p->state, g_free); g_clear_pointer(&p->message, g_free);
    g_clear_pointer(&p->image, g_bytes_unref);
}
void profile_load(Profile *p) {
    memset(p, 0, sizeof *p); p->state = g_strdup("online"); p->message = g_strdup("");
    char *path = profile_path(); if (!path) return;
    GKeyFile *file = g_key_file_new();
    if (g_key_file_load_from_file(file, path, G_KEY_FILE_NONE, NULL)) {
        char *state = g_key_file_get_string(file, "profile", "state", NULL);
        char *message = g_key_file_get_string(file, "profile", "message", NULL);
        char *encoded = g_key_file_get_string(file, "profile", "image", NULL);
        if (state && (!strcmp(state,"online") || !strcmp(state,"away") || !strcmp(state,"busy") || !strcmp(state,"offline"))) { g_free(p->state); p->state = state; } else g_free(state);
        if (message && g_utf8_validate(message, -1, NULL) && strlen(message) <= 240) { g_free(p->message); p->message = message; } else g_free(message);
        if (encoded && strlen(encoded) <= 2800) { gsize size; guchar *bytes = g_base64_decode(encoded, &size); if (size <= IMAGE_LIMIT && size) p->image = g_bytes_new_take(bytes, size); else g_free(bytes); }
        g_free(encoded);
    }
    g_key_file_unref(file); g_free(path);
}
static void save(const Profile *p) {
    char *path = profile_path(); if (!path) return;
    GKeyFile *key = g_key_file_new();
    g_key_file_set_string(key, "profile", "state", p->state);
    g_key_file_set_string(key, "profile", "message", p->message);
    if (p->image) { gsize n; const guchar *data = g_bytes_get_data(p->image, &n); char *b64 = g_base64_encode(data, n); g_key_file_set_string(key, "profile", "image", b64); g_free(b64); }
    gsize size; char *data = g_key_file_to_data(key, &size, NULL);
    g_file_set_contents_full(path, data, size, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
    g_free(data); g_key_file_unref(key); g_free(path);
}
static void size_prepared(GdkPixbufLoader *loader, int width, int height, gpointer data) {
    (void)data;
    if (width > 256 || height > 256) gdk_pixbuf_loader_set_size(loader, 48, 48);
}
GdkPixbuf *profile_pixbuf(const Profile *p, int size) {
    if (!p->image) return NULL;
    gsize n; const guchar *bytes = g_bytes_get_data(p->image, &n);
    if (n > IMAGE_LIMIT) return NULL;
    GdkPixbufLoader *loader = gdk_pixbuf_loader_new();
    g_signal_connect(loader, "size-prepared", G_CALLBACK(size_prepared), NULL);
    GdkPixbuf *result = NULL;
    if (gdk_pixbuf_loader_write(loader, bytes, n, NULL) && gdk_pixbuf_loader_close(loader, NULL)) {
        GdkPixbuf *image = gdk_pixbuf_loader_get_pixbuf(loader);
        if (image) result = gdk_pixbuf_scale_simple(image, size, size, GDK_INTERP_BILINEAR);
    }
    g_object_unref(loader); return result;
}
GBytes *profile_image_load(const char *path, GError **error) {
    GStatBuf statbuf;
    if (g_stat(path, &statbuf) || statbuf.st_size <= 0 || statbuf.st_size > FILE_LIMIT) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "이미지는 2 MiB 이하여야 합니다."); return NULL;
    }
    int w, h; GdkPixbufFormat *format = gdk_pixbuf_get_file_info(path, &w, &h);
    char *name = format ? gdk_pixbuf_format_get_name(format) : NULL;
    gboolean valid = name && (!strcmp(name, "png") || !strcmp(name, "jpeg")) && w > 0 && h > 0 && w <= 4096 && h <= 4096;
    g_free(name);
    if (!valid) { g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "4096×4096 이하의 PNG 또는 JPEG 이미지를 선택하세요."); return NULL; }
    GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file_at_scale(path, 48, 48, FALSE, error);
    if (!pixbuf) return NULL;
    char *bytes = NULL; gsize len = 0;
    gboolean ok = gdk_pixbuf_save_to_buffer(pixbuf, &bytes, &len, "jpeg", error, "quality", "55", NULL);
    g_object_unref(pixbuf);
    if (!ok) return NULL;
    if (len > IMAGE_LIMIT) { g_free(bytes); g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "이미지를 전송 크기로 줄일 수 없습니다."); return NULL; }
    return g_bytes_new_take(bytes, len);
}
char *profile_command(const Profile *p) {
    char *message = *p->message ? g_base64_encode((const guchar *)p->message, strlen(p->message)) : g_strdup("-");
    char *image = g_strdup("-");
    if (p->image) { gsize n; const guchar *bytes = g_bytes_get_data(p->image, &n); g_free(image); image = g_base64_encode(bytes, n); }
    char *command = g_strdup_printf("PROFILE %s %s %s", p->state, message, image);
    g_free(message); g_free(image); return command;
}
typedef struct { GtkWindow *parent; GtkWidget *preview; GBytes *image; } Editor;
static void preview(Editor *e) {
    Profile p = { .image = e->image }; GdkPixbuf *pix = profile_pixbuf(&p, 72);
    if (pix) { gtk_image_set_from_pixbuf(GTK_IMAGE(e->preview), pix); g_object_unref(pix); }
    else gtk_image_set_from_icon_name(GTK_IMAGE(e->preview), "avatar-default-symbolic", GTK_ICON_SIZE_DIALOG);
}
static void choose(GtkButton *button, gpointer data) {
    (void)button; Editor *e = data;
    GtkWidget *dialog = gtk_file_chooser_dialog_new("프로필 이미지", e->parent, GTK_FILE_CHOOSER_ACTION_OPEN, "취소", GTK_RESPONSE_CANCEL, "선택", GTK_RESPONSE_ACCEPT, NULL);
    if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
        char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog)); GError *error = NULL;
        GBytes *bytes = profile_image_load(path, &error); g_free(path);
        if (bytes) { g_clear_pointer(&e->image, g_bytes_unref); e->image = bytes; preview(e); }
        else { GtkWidget *alert = gtk_message_dialog_new(e->parent, GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE, "%s", error->message); gtk_dialog_run(GTK_DIALOG(alert)); gtk_widget_destroy(alert); g_error_free(error); }
    }
    gtk_widget_destroy(dialog);
}
static void reset_image(GtkButton *button, gpointer data) { (void)button; Editor *e = data; g_clear_pointer(&e->image, g_bytes_unref); preview(e); }
gboolean profile_edit(Profile *p, GtkWindow *parent) {
    GtkWidget *dialog = gtk_dialog_new_with_buttons("프로필 설정", parent, GTK_DIALOG_MODAL, "취소", GTK_RESPONSE_CANCEL, "저장", GTK_RESPONSE_ACCEPT, NULL);
    GtkWidget *box = gtk_dialog_get_content_area(GTK_DIALOG(dialog)); gtk_container_set_border_width(GTK_CONTAINER(box), 16);
    Editor editor = { .parent = GTK_WINDOW(dialog), .preview = gtk_image_new(), .image = p->image ? g_bytes_ref(p->image) : NULL };
    GtkWidget *choose_button = gtk_button_new_with_label("이미지 선택"), *reset_button = gtk_button_new_with_label("기본 이미지");
    GtkWidget *message = gtk_entry_new(), *state = gtk_combo_box_text_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(message), "상태 메시지"); gtk_entry_set_max_length(GTK_ENTRY(message), 60); gtk_entry_set_text(GTK_ENTRY(message), p->message);
    const char *ids[] = {"online", "away", "busy", "offline"}; const char *labels[] = {"온라인", "자리 비움", "다른 용무 중", "오프라인"};
    for (int i = 0; i < 4; i++) gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(state), ids[i], labels[i]);
    gtk_combo_box_set_active_id(GTK_COMBO_BOX(state), p->state);
    gtk_box_pack_start(GTK_BOX(box), editor.preview, FALSE, FALSE, 6); gtk_box_pack_start(GTK_BOX(box), choose_button, FALSE, FALSE, 3); gtk_box_pack_start(GTK_BOX(box), reset_button, FALSE, FALSE, 3);
    gtk_box_pack_start(GTK_BOX(box), message, FALSE, FALSE, 3); gtk_box_pack_start(GTK_BOX(box), state, FALSE, FALSE, 3);
    g_signal_connect(choose_button, "clicked", G_CALLBACK(choose), &editor); g_signal_connect(reset_button, "clicked", G_CALLBACK(reset_image), &editor);
    preview(&editor); gtk_widget_show_all(dialog); int response = gtk_dialog_run(GTK_DIALOG(dialog));
    if (response == GTK_RESPONSE_ACCEPT) {
        g_free(p->state); p->state = g_strdup(gtk_combo_box_get_active_id(GTK_COMBO_BOX(state)));
        g_free(p->message); p->message = g_strdup(gtk_entry_get_text(GTK_ENTRY(message)));
        g_clear_pointer(&p->image, g_bytes_unref); p->image = editor.image; editor.image = NULL; save(p);
    }
    g_clear_pointer(&editor.image, g_bytes_unref); gtk_widget_destroy(dialog); return response == GTK_RESPONSE_ACCEPT;
}
