#define _POSIX_C_SOURCE 200809L
#include "client_transfer.h"
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_FILE (10 * 1024 * 1024)
typedef struct {
    GtkWindow *parent;
    GtkWidget *progress, *shared;
    FileSend send;
    FileNotice notice;
    char *path, *target, *temp, *final, *expected;
    FILE *stream;
    GChecksum *checksum;
    guint timer, id;
    size_t size, done;
    gboolean receiving, waiting;
} FileState;
static FileState f;
static void reset(void) {
    if (f.timer) { g_source_remove(f.timer); f.timer = 0; }
    if (f.stream) { fclose(f.stream); f.stream = NULL; }
    if (f.temp) { g_unlink(f.temp); g_clear_pointer(&f.temp, g_free); }
    g_clear_pointer(&f.path, g_free); g_clear_pointer(&f.target, g_free);
    g_clear_pointer(&f.final, g_free); g_clear_pointer(&f.expected, g_free);
    g_clear_pointer(&f.checksum, g_checksum_free);
    f.id = 0; f.size = f.done = 0; f.receiving = f.waiting = FALSE;
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(f.progress), 0);
}
static void progress(void) {
    double fraction = f.size ? (double)f.done / (double)f.size : 1.0;
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(f.progress), fraction);
    char *text = g_strdup_printf("%zu / %zu 바이트", f.done, f.size);
    gtk_progress_bar_set_text(GTK_PROGRESS_BAR(f.progress), text); g_free(text);
}
void file_transfer_init(GtkWindow *parent, GtkWidget *bar, GtkWidget *shared,
                        FileSend send, FileNotice notice) {
    f.parent = parent; f.progress = bar; f.shared = shared; f.send = send; f.notice = notice;
}
static void command(const char *prefix, unsigned id) {
    char *s = g_strdup_printf("%s %u", prefix, id); f.send(s); g_free(s);
}
static gboolean send_chunk(gpointer data) {
    (void)data;
    unsigned char bytes[1024];
    size_t n = fread(bytes, 1, sizeof bytes, f.stream);
    if (n) {
        char *encoded = g_base64_encode(bytes, n);
        char *line = g_strdup_printf("FILE_DATA %u %s", f.id, encoded);
        unsigned current = f.id;
        f.send(line); g_free(encoded); g_free(line);
        if (f.id != current || !f.stream) return G_SOURCE_REMOVE;
        f.done += n; progress();
        return G_SOURCE_CONTINUE;
    }
    f.timer = 0;
    if (ferror(f.stream) || f.done != f.size) {
        command("FILE_CANCEL", f.id); f.notice("파일 읽기 실패");
    } else {
        command("FILE_END", f.id); f.notice("파일 데이터 전송 완료 (수신 측 검증 결과는 별도 확인)");
    }
    reset(); return G_SOURCE_REMOVE;
}
static char *hash_file(const char *path, size_t *size) {
    FILE *stream = g_fopen(path, "rb"); if (!stream) return NULL;
    GChecksum *sum = g_checksum_new(G_CHECKSUM_SHA256); unsigned char bytes[8192]; size_t n; *size = 0;
    while ((n = fread(bytes, 1, sizeof bytes, stream)) > 0) {
        *size += n; if (*size > MAX_FILE) break; g_checksum_update(sum, bytes, n);
    }
    gboolean failed = ferror(stream) || *size > MAX_FILE;
    fclose(stream); char *hash = failed ? NULL : g_strdup(g_checksum_get_string(sum)); g_checksum_free(sum); return hash;
}
void file_transfer_choose(void) {
    if (f.waiting || f.id) { f.notice("진행 중인 파일 전송을 먼저 마치세요."); return; }
    GtkWidget *dialog = gtk_file_chooser_dialog_new("보낼 파일 선택", f.parent, GTK_FILE_CHOOSER_ACTION_OPEN,
                                                     "취소", GTK_RESPONSE_CANCEL, "선택", GTK_RESPONSE_ACCEPT, NULL);
    if (gtk_dialog_run(GTK_DIALOG(dialog)) != GTK_RESPONSE_ACCEPT) { gtk_widget_destroy(dialog); return; }
    char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog)); gtk_widget_destroy(dialog);
    size_t size; char *hash = hash_file(path, &size);
    if (!hash) { f.notice("파일을 읽을 수 없거나 10 MiB를 초과합니다."); g_free(path); return; }
    dialog = gtk_dialog_new_with_buttons("수신자", f.parent, GTK_DIALOG_MODAL, "취소", GTK_RESPONSE_CANCEL, "전송 요청", GTK_RESPONSE_ACCEPT, NULL);
    GtkWidget *entry = gtk_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "같은 방의 닉네임");
    gtk_container_add(GTK_CONTAINER(gtk_dialog_get_content_area(GTK_DIALOG(dialog))), entry); gtk_widget_show_all(dialog);
    int response = gtk_dialog_run(GTK_DIALOG(dialog)); const char *target = gtk_entry_get_text(GTK_ENTRY(entry));
    if (response != GTK_RESPONSE_ACCEPT || !*target || strpbrk(target, " \r\n")) { gtk_widget_destroy(dialog); g_free(path); g_free(hash); return; }
    f.target = g_strdup(target); gtk_widget_destroy(dialog);
    char *base = g_path_get_basename(path);
    if (!g_utf8_validate(base, -1, NULL) || strlen(base) > 255) { f.notice("파일 이름은 UTF-8 255바이트 이하여야 합니다."); g_free(base); g_free(path); g_free(hash); reset(); return; }
    char *encoded = g_base64_encode((const guchar *)base, strlen(base));
    char *line = g_strdup_printf("FILE_OFFER %s %zu %s %s", f.target, size, hash, encoded);
    f.path = path; f.size = size; f.waiting = TRUE; f.send(line); f.notice("파일 전송 수락을 기다리는 중입니다.");
    g_free(line); g_free(encoded); g_free(base); g_free(hash);
}
static char *safe_name(const char *encoded) {
    gsize len; guchar *decoded = g_base64_decode(encoded, &len);
    if (!len || len > 255 || memchr(decoded, 0, len)) { g_free(decoded); return NULL; }
    char *name = g_strndup((char *)decoded, len); g_free(decoded);
    if (!g_utf8_validate(name, -1, NULL) || strchr(name, '/') || strchr(name, '\\') || !strcmp(name, ".") || !strcmp(name, "..")) { g_free(name); return NULL; }
    return name;
}
static void receive_offer(unsigned id, const char *sender, size_t size, const char *hash, const char *encoded) {
    if (f.id || f.waiting || size > MAX_FILE) { command("FILE_REJECT", id); return; }
    char *name = safe_name(encoded);
    if (!name || strlen(hash) != 64) { command("FILE_REJECT", id); g_free(name); return; }
    char *question = g_strdup_printf("%s 님이 파일을 보냅니다.\n%s (%zu 바이트)\n수락하시겠습니까?", sender, name, size);
    GtkWidget *dialog = gtk_message_dialog_new(f.parent, GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", question);
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "거절", GTK_RESPONSE_NO, "수락", GTK_RESPONSE_YES, NULL);
    g_free(question); int response = gtk_dialog_run(GTK_DIALOG(dialog)); gtk_widget_destroy(dialog);
    if (response != GTK_RESPONSE_YES) { command("FILE_REJECT", id); g_free(name); return; }
    dialog = gtk_file_chooser_dialog_new("저장할 폴더", f.parent, GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER,
                                         "거절", GTK_RESPONSE_CANCEL, "저장", GTK_RESPONSE_ACCEPT, NULL);
    response = gtk_dialog_run(GTK_DIALOG(dialog));
    char *dir = response == GTK_RESPONSE_ACCEPT ? gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog)) : NULL;
    gtk_widget_destroy(dialog);
    if (!dir) { command("FILE_REJECT", id); g_free(name); return; }
    f.id = id; f.size = size; f.receiving = TRUE; f.expected = g_ascii_strdown(hash, -1);
    f.final = g_build_filename(dir, name, NULL);
    f.temp = g_build_filename(dir, ".roomlink-XXXXXX", NULL);
    int fd = g_mkstemp_full(f.temp, O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0 || !(f.stream = fdopen(fd, "wb"))) {
        if (fd >= 0) close(fd);
        command("FILE_REJECT", id); f.notice("임시 파일 생성 실패"); reset();
    } else { f.checksum = g_checksum_new(G_CHECKSUM_SHA256); command("FILE_ACCEPT", id); progress(); }
    g_free(dir); g_free(name);
}
static void finish_receive(void) {
    gboolean valid = f.done == f.size && !strcmp(g_checksum_get_string(f.checksum), f.expected);
    if (fclose(f.stream)) valid = FALSE;
    f.stream = NULL;
    if (valid) {
        /* link creates the destination atomically and never overwrites an existing file. */
        char *chosen = NULL;
        for (unsigned i = 0; i < 10000; i++) {
            g_free(chosen); chosen = i ? g_strdup_printf("%s (%u)", f.final, i) : g_strdup(f.final);
            if (!link(f.temp, chosen)) break;
            if (errno != EEXIST) { valid = FALSE; break; }
            if (i == 9999) valid = FALSE;
        }
        if (valid) {
            char *message = g_strdup_printf("파일 저장 및 SHA-256 검증 성공: %s", chosen); f.notice(message); g_free(message);
            GtkWidget *label = gtk_label_new(chosen); gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
            gtk_container_add(GTK_CONTAINER(f.shared), label); gtk_widget_show_all(f.shared);
        }
        g_free(chosen);
    }
    if (!valid) f.notice("파일 저장 실패 또는 SHA-256 불일치");
    char *result = g_strdup_printf("FILE_RESULT %u %s", f.id, valid ? "OK" : "FAIL");
    f.send(result); g_free(result); reset();
}
int file_transfer_line(const char *line) {
    unsigned id; unsigned long size; char sender[64], hash[65], encoded[3000];
    if (sscanf(line, "FILE_OFFER %u %63s %lu %64s %2999s", &id, sender, &size, hash, encoded) == 5) { receive_offer(id, sender, size, hash, encoded); return 1; }
    if (sscanf(line, "FILE_SENT %u %63s", &id, sender) == 2) { if (f.waiting && !strcmp(f.target, sender)) { f.id = id; f.waiting = FALSE; } return 1; }
    if (sscanf(line, "FILE_ACCEPT %u", &id) == 1) {
        if (f.id == id && !f.receiving) {
            f.stream = g_fopen(f.path, "rb");
            if (!f.stream) { command("FILE_CANCEL", id); f.notice("파일 열기 실패"); reset(); }
            else f.timer = g_timeout_add(5, send_chunk, NULL);
        }
        return 1;
    }
    if (sscanf(line, "FILE_DATA %u %2999s", &id, encoded) == 2) {
        if (f.id == id && f.receiving) {
            gsize n; guchar *bytes = g_base64_decode(encoded, &n);
            if (n > f.size - f.done || fwrite(bytes, 1, n, f.stream) != n) { command("FILE_CANCEL", id); f.notice("파일 저장 실패"); g_free(bytes); reset(); return 1; }
            g_checksum_update(f.checksum, bytes, n); f.done += n; progress(); g_free(bytes);
        }
        return 1;
    }
    if (sscanf(line, "FILE_END %u", &id) == 1) { if (f.id == id && f.receiving) finish_receive(); return 1; }
    if (sscanf(line, "FILE_RESULT %u %15s", &id, sender) == 2) {
        f.notice(!strcmp(sender, "OK") ? "수신 측 파일 검증 완료" : "수신 측 파일 검증 실패"); return 1;
    }
    if (!strcmp(line, "FILES_BEGIN")) {
        GList *children = gtk_container_get_children(GTK_CONTAINER(f.shared));
        for (GList *p = children; p; p = p->next) gtk_widget_destroy(p->data);
        g_list_free(children); return 1;
    }
    if (!strcmp(line, "FILES_END")) return 1;
    if (sscanf(line, "SHARED %2999s %lu %64s", encoded, &size, hash) == 3) {
        char *name = safe_name(encoded);
        if (name) {
            char *description = g_strdup_printf("%s (%lu 바이트)", name, size);
            GtkWidget *label = gtk_label_new(description); gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
            gtk_container_add(GTK_CONTAINER(f.shared), label); gtk_widget_show_all(f.shared);
            g_free(description); g_free(name);
        }
        return 1;
    }
    if (sscanf(line, "FILE_STOP %u", &id) == 1) { if (f.id == id) { f.notice(line); reset(); } return 1; }
    if (g_str_has_prefix(line, "ERR file_") && f.waiting) { f.notice(line); reset(); return 1; }
    return 0;
}
void file_transfer_cancel(void) {
    if (f.id) { command("FILE_CANCEL", f.id); f.notice("파일 전송 취소"); reset(); }
    else if (f.waiting) f.notice("서버 응답을 기다리는 중입니다.");
}
void file_transfer_disconnect(void) { if (f.id || f.waiting) { f.notice("연결 종료로 파일 전송이 중단되었습니다."); reset(); } }
