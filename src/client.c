#define _POSIX_C_SOURCE 200809L
#include <gtk/gtk.h>
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include "client_transfer.h"
#include "history.h"
#include "network.h"
#include "profile.h"

typedef struct {
    GtkWidget *window, *host, *port, *nick, *room, *input, *view, *status, *rooms, *users, *search;
    char *current_room;
    GtkWidget *self_image, *self_name, *self_message;
    GHashTable *user_rows;
    Profile profile;
    gboolean dark;
    Network *network;
    gboolean connected;
} App;
static App app;
static void append(const char *s) {
    GtkAdjustment *adjustment = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(app.view));
    gboolean at_bottom = !adjustment || gtk_adjustment_get_value(adjustment) + gtk_adjustment_get_page_size(adjustment) >= gtk_adjustment_get_upper(adjustment) - 24;
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(app.view));
    GtkTextIter end; gtk_text_buffer_get_end_iter(b, &end);
    time_t now = time(NULL); struct tm local; localtime_r(&now, &local);
    char stamp[16]; strftime(stamp, sizeof stamp, "%H:%M", &local);
    const char *tag = "system"; char *display = NULL;
    if (g_str_has_prefix(s, "MSG ")) {
        const char *room = s + 4, *name = strchr(room, ' '), *body = name ? strchr(name + 1, ' ') : NULL;
        if (name && body) {
            char *author = g_strndup(name + 1, body - name - 1);
            gboolean own = !strcmp(author, gtk_entry_get_text(GTK_ENTRY(app.nick)));
            tag = own ? "mine" : "theirs";
            display = g_strdup_printf("%s%s%s\n%s  ·  %s\n", own ? "" : author, own ? "" : "\n", "", body + 1, stamp);
            g_free(author);
        }
    } else if (g_str_has_prefix(s, "DM ")) { tag = "theirs"; display = g_strdup_printf("개인 메시지 · %s  %s\n", s + 3, stamp); }
    if (!display) display = g_strdup_printf("%s  ·  %s\n", s, stamp);
    gtk_text_buffer_insert_with_tags_by_name(b, &end, display, -1, tag, NULL); g_free(display);
    if (at_bottom) {
        GtkTextMark *mark = gtk_text_buffer_get_insert(b);
        gtk_text_buffer_get_end_iter(b, &end); gtk_text_buffer_move_mark(b, mark, &end);
        gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(app.view), mark);
    }
    if (app.current_room && (g_str_has_prefix(s, "MSG ") || g_str_has_prefix(s, "DM "))) {
        char *record = g_strdup_printf("[%s] %s", stamp, s); history_append(app.current_room, record); g_free(record);
    }
}
static void update_self(void) {
    GdkPixbuf *pix = profile_pixbuf(&app.profile, 52);
    if (pix) { gtk_image_set_from_pixbuf(GTK_IMAGE(app.self_image), pix); g_object_unref(pix); }
    else gtk_image_set_from_icon_name(GTK_IMAGE(app.self_image), "avatar-default-symbolic", GTK_ICON_SIZE_DIALOG);
    const char *nick = gtk_entry_get_text(GTK_ENTRY(app.nick));
    gtk_label_set_text(GTK_LABEL(app.self_name), *nick ? nick : "내 프로필");
    gtk_label_set_text(GTK_LABEL(app.self_message), *app.profile.message ? app.profile.message : "상태 메시지를 설정하세요");
}
static void send_profile(void) {
    if (!app.connected) return;
    char *command = profile_command(&app.profile); network_send(app.network, command); g_free(command);
}
static void profile_clicked(GtkButton *button, gpointer data) {
    (void)button; (void)data;
    if (profile_edit(&app.profile, GTK_WINDOW(app.window))) { update_self(); send_profile(); }
}
static void nick_changed(GtkEditable *editable, gpointer data) { (void)editable; (void)data; update_self(); }
static void disconnect_server(void) {
    file_transfer_disconnect();
    if (app.network) { network_stop(app.network); app.network = NULL; }
    app.connected = FALSE;
    gtk_widget_set_sensitive(app.nick, TRUE);
    gtk_label_set_text(GTK_LABEL(app.status), "연결 안 됨");
}
static void send_line(const char *line) {
    if (!app.network || !app.connected) { append("먼저 서버에 연결하세요."); return; }
    network_send(app.network, line);
}
static void clear_list(GtkWidget *list) {
    GList *children = gtk_container_get_children(GTK_CONTAINER(list));
    for (GList *p = children; p; p = p->next) gtk_widget_destroy(p->data);
    g_list_free(children);
}
static void add_list(GtkWidget *list, const char *text) {
    GtkWidget *label = gtk_label_new(text); gtk_widget_set_halign(label, GTK_ALIGN_START);
    gtk_container_add(GTK_CONTAINER(list), label); gtk_widget_show_all(list);
}
static void receive_data(const char *line, gpointer data) {
    (void)data;
    if (!strcmp(line, "@connecting")) { gtk_label_set_text(GTK_LABEL(app.status), "연결 중"); return; }
    if (!strcmp(line, "@retry")) { gtk_label_set_text(GTK_LABEL(app.status), "재연결 대기"); return; }
    if (!strcmp(line, "@disconnected")) {
        app.connected = FALSE; file_transfer_disconnect();
        gtk_label_set_text(GTK_LABEL(app.status), "연결 끊김 · 재시도 중"); append("서버 연결이 끊겼습니다."); return;
    }
    if (file_transfer_line(line)) return;
    if (!strcmp(line, "USERS_BEGIN")) { clear_list(app.users); g_hash_table_remove_all(app.user_rows); }
    else if (!strcmp(line, "ROOMS_BEGIN")) clear_list(app.rooms);
    else if (g_str_has_prefix(line, "USER ")) {
        char **parts = g_strsplit(line + 5, " ", 2);
        GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        GtkWidget *image = gtk_image_new_from_icon_name("avatar-default-symbolic", GTK_ICON_SIZE_LARGE_TOOLBAR);
        GtkWidget *label = gtk_label_new(parts[0]); gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_box_pack_start(GTK_BOX(row), image, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(row), label, TRUE, TRUE, 0);
        g_object_set_data(G_OBJECT(row), "image", image); g_object_set_data(G_OBJECT(row), "label", label);
        g_hash_table_insert(app.user_rows, g_strdup(parts[0]), row); gtk_container_add(GTK_CONTAINER(app.users), row); gtk_widget_show_all(app.users); g_strfreev(parts);
    } else if (g_str_has_prefix(line, "PROFILE ")) {
        char **parts = g_strsplit(line + 8, " ", 4);
        if (g_strv_length(parts) == 4) {
            GtkWidget *row = g_hash_table_lookup(app.user_rows, parts[0]);
            if (row) {
                gsize length = 0; guchar *message = strcmp(parts[2], "-") ? g_base64_decode(parts[2], &length) : NULL;
                char *text = message && length <= 240 && !memchr(message, 0, length) && g_utf8_validate((char *)message, length, NULL) ? g_strndup((char *)message, length) : g_strdup("");
                const char *state = !strcmp(parts[1], "away") ? "🟡" : !strcmp(parts[1], "busy") ? "🔴" : !strcmp(parts[1], "offline") ? "⚪" : "🟢";
                char *caption = g_strdup_printf("%s %s%s%s", state, parts[0], *text ? "\n" : "", text);
                gtk_label_set_text(GTK_LABEL(g_object_get_data(G_OBJECT(row), "label")), caption);
                if (strcmp(parts[3], "-") && strlen(parts[3]) <= 2800) {
                    gsize size; guchar *bytes = g_base64_decode(parts[3], &size);
                    if (size && size <= 2048) { Profile remote = { .image = g_bytes_new_take(bytes, size) }; GdkPixbuf *pix = profile_pixbuf(&remote, 36); if (pix) { gtk_image_set_from_pixbuf(GTK_IMAGE(g_object_get_data(G_OBJECT(row), "image")), pix); g_object_unref(pix); } g_bytes_unref(remote.image); } else g_free(bytes);
                } else gtk_image_set_from_icon_name(GTK_IMAGE(g_object_get_data(G_OBJECT(row), "image")), "avatar-default-symbolic", GTK_ICON_SIZE_LARGE_TOOLBAR);
                g_free(caption); g_free(text); g_free(message);
            }
        }
        g_strfreev(parts);
    }
    else if (g_str_has_prefix(line, "ROOM ")) add_list(app.rooms, line + 5);
    else if (!strcmp(line, "OK registered")) {
        app.connected = TRUE; gtk_label_set_text(GTK_LABEL(app.status), "연결됨"); send_profile();
        if (!app.current_room) app.current_room = g_strdup(gtk_entry_get_text(GTK_ENTRY(app.room)));
        char *saved = history_load(app.current_room);
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(app.view)), saved, -1); g_free(saved);
        append("서버에 연결했습니다.");
    } else if (!strcmp(line, "OK room")) {
        g_free(app.current_room); app.current_room = g_strdup(gtk_entry_get_text(GTK_ENTRY(app.room)));
        network_set_room(app.network, app.current_room);
        char *saved = history_load(app.current_room);
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(app.view)), saved, -1); g_free(saved); append("채팅방을 변경했습니다.");
    } else if (strcmp(line, "USERS_END") && strcmp(line, "ROOMS_END")) append(line);
}
static void connect_clicked(GtkButton *button, gpointer unused) {
    (void)button; (void)unused; disconnect_server();
    const char *host = gtk_entry_get_text(GTK_ENTRY(app.host));
    const char *port = gtk_entry_get_text(GTK_ENTRY(app.port));
    const char *nick = gtk_entry_get_text(GTK_ENTRY(app.nick));
    const char *room = gtk_entry_get_text(GTK_ENTRY(app.room));
    if (!*nick || !*room || strpbrk(nick, " \r\n") || strpbrk(room, " \r\n")) { append("닉네임과 방 이름을 공백 없이 입력하세요."); return; }
    g_free(app.current_room); app.current_room = g_strdup(room);
    app.network = network_start(host, port, nick, room, receive_data, NULL);
    gtk_widget_set_sensitive(app.nick, FALSE);
}
static void send_clicked(GtkWidget *widget, gpointer unused) {
    (void)widget; (void)unused;
    const char *text = gtk_entry_get_text(GTK_ENTRY(app.input));
    if (!*text) return;
    char *line = text[0] == '/' ? g_strdup(text + 1) : g_strdup_printf("MSG %s", text);
    send_line(line); g_free(line); gtk_entry_set_text(GTK_ENTRY(app.input), "");
}
static void change_room(GtkButton *button, gpointer unused) {
    (void)button; (void)unused;
    const char *room = gtk_entry_get_text(GTK_ENTRY(app.room));
    if (!*room || strpbrk(room, " \r\n")) { append("방 이름을 공백 없이 입력하세요."); return; }
    char *line = g_strdup_printf("ROOM %s", room); send_line(line); g_free(line);
}
static void search_history(GtkWidget *widget, gpointer unused) {
    (void)widget; (void)unused;
    const char *query = gtk_entry_get_text(GTK_ENTRY(app.search));
    if (!*query) return;
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(app.view));
    GtkTextIter start, match_start, match_end; gtk_text_buffer_get_start_iter(buffer, &start);
    if (gtk_text_iter_forward_search(&start, query, GTK_TEXT_SEARCH_CASE_INSENSITIVE | GTK_TEXT_SEARCH_TEXT_ONLY, &match_start, &match_end, NULL)) {
        gtk_text_buffer_select_range(buffer, &match_start, &match_end);
        gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(app.view), &match_start, 0.1, FALSE, 0, 0);
    } else append("검색 결과가 없습니다.");
}
static void toggle_theme(GtkButton *button, gpointer unused) {
    (void)button; (void)unused; app.dark = !app.dark;
    GtkSettings *settings = gtk_settings_get_default();
    g_object_set(settings, "gtk-application-prefer-dark-theme", app.dark, NULL);
    GtkTextBuffer *buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(app.view));
    GtkTextTag *system_tag = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(buffer), "system");
    if (system_tag) g_object_set(system_tag, "foreground", app.dark ? "#d7e2eb" : "#525b64", NULL);
    GtkCssProvider *provider = gtk_css_provider_new();
    const char *css = app.dark ? "window {background:#20242a;color:#f5f5f5;} #panel {background:#303740;padding:10px;} button {background:#fee500;color:#222;border-radius:8px;} textview text {background:#344452;color:#fafafa;}" : "window {background:#fafafa;color:#222;} #panel {background:#fafafa;padding:10px;} button {background:#fee500;color:#222;border-radius:8px;} textview text {background:#bacee0;color:#222;}";
    gtk_css_provider_load_from_data(provider, css, -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    g_object_unref(provider);
}
static gboolean window_delete(GtkWidget *widget, GdkEvent *event, gpointer data) {
    (void)widget; (void)event; (void)data;
    disconnect_server();
    return FALSE;
}
static void choose_file(GtkButton *button, gpointer data) { (void)button; (void)data; if (app.connected) file_transfer_choose(); else append("먼저 서버에 연결하세요."); }
static void cancel_file(GtkButton *button, gpointer data) { (void)button; (void)data; file_transfer_cancel(); }
static GtkWidget *entry(const char *placeholder, const char *value) {
    GtkWidget *w = gtk_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(w), placeholder);
    gtk_entry_set_text(GTK_ENTRY(w), value); return w;
}
static GtkWidget *panel(const char *title, GtkWidget **list) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8), *label = gtk_label_new(title);
    gtk_widget_set_name(box, "panel"); gtk_box_pack_start(GTK_BOX(box), label, FALSE, FALSE, 0);
    *list = gtk_list_box_new(); gtk_box_pack_start(GTK_BOX(box), *list, TRUE, TRUE, 0); return box;
}
int main(int argc, char **argv) {
    gtk_init(&argc, &argv);
    profile_load(&app.profile); app.user_rows = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_data(css, "* {font-family: 'Noto Sans CJK KR', sans-serif;} window {background:#fafafa;color:#222;} #panel {background:#fafafa;padding:10px;} button {background:#fee500;color:#222;border-radius:8px;border:0;} textview text {background:#bacee0;color:#222;} entry {padding:6px;border-radius:8px;}", -1, NULL);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION); g_object_unref(css);
    app.window = gtk_window_new(GTK_WINDOW_TOPLEVEL); gtk_window_set_title(GTK_WINDOW(app.window), "RoomLink"); gtk_window_set_default_size(GTK_WINDOW(app.window), 1000, 650);
    GtkWidget *outer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8), *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *body = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), *center = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8), *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(outer), 10); gtk_container_add(GTK_CONTAINER(app.window), outer);
    app.host = entry("서버 IP", "127.0.0.1"); app.port = entry("포트", "9100"); app.nick = entry("닉네임", ""); app.room = entry("채팅방", "lobby");
    gtk_entry_set_width_chars(GTK_ENTRY(app.host), 12); gtk_entry_set_width_chars(GTK_ENTRY(app.port), 5);
    gtk_entry_set_width_chars(GTK_ENTRY(app.nick), 9); gtk_entry_set_width_chars(GTK_ENTRY(app.room), 9);
    GtkWidget *theme = gtk_button_new_with_label("테마 전환");
    GtkWidget *connect_button = gtk_button_new_with_label("연결 / 재연결"), *room_button = gtk_button_new_with_label("방 이동"), *send_button = gtk_button_new_with_label("전송");
    app.status = gtk_label_new("연결 안 됨");
    GtkWidget *top_widgets[] = {app.host, app.port, app.nick, app.room, connect_button, room_button, app.status, theme};
    for (size_t i = 0; i < G_N_ELEMENTS(top_widgets); i++) gtk_box_pack_start(GTK_BOX(top), top_widgets[i], FALSE, FALSE, 0);
    GtkWidget *top_scroll = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(top_scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_NEVER);
    gtk_container_add(GTK_CONTAINER(top_scroll), top);
    gtk_box_pack_start(GTK_BOX(outer), top_scroll, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(outer), body, TRUE, TRUE, 0);
    GtkWidget *left = panel("채팅방", &app.rooms), *right = panel("접속자 / 방", &app.users);
    GtkWidget *identity = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *brand = gtk_label_new("●  RoomLink"); gtk_widget_set_name(brand, "brand");
    app.self_image = gtk_image_new(); app.self_name = gtk_label_new("내 프로필"); app.self_message = gtk_label_new("");
    gtk_label_set_ellipsize(GTK_LABEL(app.self_message), PANGO_ELLIPSIZE_END); gtk_label_set_max_width_chars(GTK_LABEL(app.self_message), 16);
    GtkWidget *profile_button = gtk_button_new_with_label("프로필 설정");
    gtk_box_pack_start(GTK_BOX(identity), brand, FALSE, FALSE, 4); gtk_box_pack_start(GTK_BOX(identity), app.self_image, FALSE, FALSE, 2);
    gtk_box_pack_start(GTK_BOX(identity), app.self_name, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(identity), app.self_message, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(identity), profile_button, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(left), identity, FALSE, FALSE, 0); gtk_box_reorder_child(GTK_BOX(left), identity, 0);
    g_signal_connect(profile_button, "clicked", G_CALLBACK(profile_clicked), NULL); g_signal_connect(app.nick, "changed", G_CALLBACK(nick_changed), NULL); update_self();
    GtkWidget *shared; GtkWidget *files = panel("공유 파일", &shared); gtk_box_pack_start(GTK_BOX(right), files, TRUE, TRUE, 0);
    gtk_widget_set_size_request(left, 160, -1); gtk_widget_set_size_request(right, 180, -1);
    gtk_box_pack_start(GTK_BOX(body), left, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(body), center, TRUE, TRUE, 0); gtk_box_pack_start(GTK_BOX(body), right, FALSE, FALSE, 0);
    app.view = gtk_text_view_new();
    GtkTextBuffer *chat_buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(app.view));
    gtk_text_buffer_create_tag(chat_buffer, "mine", "justification", GTK_JUSTIFY_RIGHT, "background", "#fee500", "foreground", "#222222", "pixels-above-lines", 8, "pixels-below-lines", 8, NULL);
    gtk_text_buffer_create_tag(chat_buffer, "theirs", "justification", GTK_JUSTIFY_LEFT, "background", "#ffffff", "foreground", "#222222", "pixels-above-lines", 8, "pixels-below-lines", 8, NULL);
    gtk_text_buffer_create_tag(chat_buffer, "system", "justification", GTK_JUSTIFY_CENTER, "foreground", "#525b64", "pixels-above-lines", 5, NULL);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(app.view), 16); gtk_text_view_set_right_margin(GTK_TEXT_VIEW(app.view), 16);
    gtk_text_view_set_editable(GTK_TEXT_VIEW(app.view), FALSE); gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(app.view), GTK_WRAP_WORD_CHAR);
    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL); gtk_container_add(GTK_CONTAINER(scroll), app.view); gtk_box_pack_start(GTK_BOX(center), scroll, TRUE, TRUE, 0);
    GtkWidget *search_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *search_button = gtk_button_new_with_label("기록 검색");
    app.search = entry("현재 방 기록 검색", ""); gtk_box_pack_start(GTK_BOX(search_row), app.search, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(search_row), search_button, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(center), search_row, FALSE, FALSE, 0);
    g_signal_connect(search_button, "clicked", G_CALLBACK(search_history), NULL); g_signal_connect(app.search, "activate", G_CALLBACK(search_history), NULL);
    g_signal_connect(theme, "clicked", G_CALLBACK(toggle_theme), NULL);
    GtkWidget *progress = gtk_progress_bar_new(); gtk_progress_bar_set_show_text(GTK_PROGRESS_BAR(progress), TRUE);
    gtk_box_pack_start(GTK_BOX(center), progress, FALSE, FALSE, 0);
    GtkWidget *attach = gtk_button_new_with_label("파일 첨부"), *cancel = gtk_button_new_with_label("전송 취소");
    gtk_box_pack_start(GTK_BOX(bottom), attach, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(bottom), cancel, FALSE, FALSE, 0);
    file_transfer_init(GTK_WINDOW(app.window), progress, shared, send_line, append);
    g_signal_connect(attach, "clicked", G_CALLBACK(choose_file), NULL); g_signal_connect(cancel, "clicked", G_CALLBACK(cancel_file), NULL);
    app.input = entry("메시지 (/DM 닉네임 내용)", ""); gtk_box_pack_start(GTK_BOX(bottom), app.input, TRUE, TRUE, 0); gtk_box_pack_start(GTK_BOX(bottom), send_button, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(center), bottom, FALSE, FALSE, 0);
    g_signal_connect(connect_button, "clicked", G_CALLBACK(connect_clicked), NULL); g_signal_connect(room_button, "clicked", G_CALLBACK(change_room), NULL); g_signal_connect(send_button, "clicked", G_CALLBACK(send_clicked), NULL); g_signal_connect(app.input, "activate", G_CALLBACK(send_clicked), NULL); g_signal_connect(app.window, "delete-event", G_CALLBACK(window_delete), NULL); g_signal_connect(app.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    gtk_widget_show_all(app.window); gtk_main(); if (app.network) network_stop(app.network); g_free(app.current_room); profile_clear(&app.profile); g_hash_table_unref(app.user_rows); return 0;
}
