#include "net.h"
#include "protocol.h"
#include <errno.h>
#include <glib-unix.h>
#include <gtk/gtk.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

static GtkWindow *window;
static GtkWidget *nick, *login, *workspace, *room_name, *rooms, *users, *message,
    *status, *title, *history, *cancel, *progress, *send_file;
static const char *port;
static int fd = -1;
static guint watch;
static char input[FRAME], me[49];
static size_t used;
static GtkFileDialog *dialog;
static guint generation;
static char recipient[49];
static char *transfer, *target, *temporary;
static FILE *stream;
static size_t total, offset;
static gboolean sending;
static void notice(const char *text)
{
    gtk_label_set_text(GTK_LABEL(status), text);
}
static const char *value(GtkWidget *entry)
{
    return gtk_editable_get_text(GTK_EDITABLE(entry));
}
static const char *selected(GtkWidget *drop)
{
    GtkStringObject *obj = gtk_drop_down_get_selected_item(GTK_DROP_DOWN(drop));
    return obj ? gtk_string_object_get_string(obj) : NULL;
}
static void set_list(GtkWidget *drop, char **items)
{
    const char *old = selected(drop);
    if (drop == users && *recipient) {
        gboolean found = FALSE;
        for (int i = 1; items[i]; i++)
            if (!strcmp(items[i], recipient))
                found = TRUE;
        if (!found)
            *recipient = 0;
    }
    guint index = 0;
    GtkStringList *model = gtk_string_list_new(NULL);
    for (int i = 1; items[i]; i++) {
        if (drop == users && !strcmp(me, items[i]))
            continue;
        if (old && !strcmp(old, items[i]))
            index = g_list_model_get_n_items(G_LIST_MODEL(model));
        gtk_string_list_append(model, items[i]);
    }
    gtk_drop_down_set_model(GTK_DROP_DOWN(drop), G_LIST_MODEL(model));
    gtk_drop_down_set_selected(GTK_DROP_DOWN(drop), index);
    g_object_unref(model);
}
static void reset(void)
{
    generation++;
    if (stream)
        fclose(stream);
    if (temporary)
        unlink(temporary);
    stream = NULL;
    g_clear_pointer(&temporary, g_free);
    g_clear_pointer(&target, g_free);
    g_clear_pointer(&transfer, g_free);
    offset = total = 0;
    sending = FALSE;
    gtk_widget_set_sensitive(send_file, TRUE);
    gtk_widget_set_sensitive(cancel, FALSE);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress), 0);
}
static void disconnect_server(void)
{
    if (watch)
        g_source_remove(watch);
    watch = 0;
    if (fd >= 0)
        close(fd);
    fd = -1;
    used = 0;
    reset();
    gtk_widget_set_sensitive(login, TRUE);
    gtk_widget_set_sensitive(workspace, FALSE);
    gtk_label_set_text(GTK_LABEL(title), "대기실");
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(history)), "", 0);
    notice("연결이 종료되었습니다. 다시 접속하세요.");
}
static void command(const char *fmt, ...)
{
    if (fd < 0)
        return;
    va_list ap;
    va_start(ap, fmt);
    char *line = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    char *packet = g_strconcat(line, "\n", NULL);
    if (strlen(packet) > FRAME || strpbrk(line, "\r\n"))
        notice("입력 길이 또는 줄바꿈을 확인하세요.");
    else if (send_all(fd, packet, strlen(packet), MSG_DONTWAIT) < 0)
        shutdown(fd, SHUT_RDWR);
    g_free(packet);
    g_free(line);
}
static void abort_transfer(void)
{
    if (transfer)
        command("CANCEL\t%s", transfer);
    reset();
    notice("전송이 취소되었습니다.");
}
static void update_progress(void)
{
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress),
                                  total ? (double)offset / total : 1);
}
static void push_chunk(void)
{
    unsigned char bytes[CHUNK];
    if (offset == total) {
        command("END\t%s", transfer);
        return;
    }
    size_t length = fread(bytes, 1, MIN(sizeof bytes, total - offset), stream);
    if (!length) {
        abort_transfer();
        return;
    }
    char *encoded = g_base64_encode(bytes, length);
    command("DATA\t%s\t%s", transfer, encoded);
    g_free(encoded);
    offset += length;
    update_progress();
}
static void receive_chunk(const char *data)
{
    gsize length;
    guchar *bytes = g_base64_decode(data, &length);
    if (!length || length > total - offset ||
        fwrite(bytes, 1, length, stream) != length)
        abort_transfer();
    else {
        offset += length;
        update_progress();
        command("ACK\t%s", transfer);
    }
    g_free(bytes);
}
static void finish_file(void)
{
    int rc = fclose(stream);
    stream = NULL;
    // 같은 디렉터리의 임시 파일을 링크한다. 기존 파일은 덮어쓰지 않는다.
    if (rc || offset != total || link(temporary, target)) {
        abort_transfer();
        notice("저장 실패 — 기존 파일 또는 권한을 확인하세요.");
        return;
    }
    unlink(temporary);
    g_clear_pointer(&temporary, g_free);
    command("SAVED\t%s", transfer);
}
static void chosen(GObject *obj, GAsyncResult *res, gpointer data)
{
    GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(obj), res, NULL);
    if (GPOINTER_TO_UINT(data) != generation || !file) {
        g_clear_object(&file);
        return;
    }
    char *path = g_file_get_path(file);
    char *name = g_file_get_basename(file);
    const char *peer = selected(users);
    if (!peer || strcmp(peer,recipient) || !path || !name || strpbrk(name, "\r\n\t") ||
        !g_utf8_validate(name, -1, NULL) ||
        !g_file_test(path, G_FILE_TEST_IS_REGULAR) || !(stream = fopen(path, "rb")) ||
        fseek(stream, 0, SEEK_END) || (total = (size_t)ftell(stream)) > LIMIT ||
        fseek(stream, 0, SEEK_SET)) {
        reset();
        notice("10 MiB 이하의 일반 파일과 수신자를 확인하세요.");
    } else {
        generation++;
        sending = TRUE;
        gtk_widget_set_sensitive(send_file, FALSE);
        command("OFFER\t%s\t%zu\t%s", peer, total, name);
        notice("수신 동의 대기 중");
    }
    g_free(path);
    g_free(name);
    g_object_unref(file);
}
static void save_chosen(GObject *obj, GAsyncResult *res, gpointer data)
{
    GFile *file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(obj), res, NULL);
    if (GPOINTER_TO_UINT(data) != generation) {
        g_clear_object(&file);
        return;
    }
    target = file ? g_file_get_path(file) : NULL;
    g_clear_object(&file);
    if (!target || g_file_test(target, G_FILE_TEST_EXISTS)) {
        abort_transfer();
        notice("저장 취소 또는 이미 있는 파일입니다.");
        return;
    }
    temporary = g_strconcat(target, ".XXXXXX", NULL);
    int out = g_mkstemp(temporary);
    if (out < 0) {
        g_clear_pointer(&temporary, g_free);
        abort_transfer();
        return;
    }
    stream = fdopen(out, "wb");
    if (!stream) {
        close(out);
        abort_transfer();
        return;
    }
    command("ACCEPT\t%s", transfer);
    notice("파일 수신 중");
}
static void offer(char **v)
{
    if (sending || transfer || strpbrk(v[4], "/\\")) {
        command("CANCEL\t%s", v[1]);
        return;
    }
    generation++;
    transfer = g_strdup(v[1]);
    total = g_ascii_strtoull(v[3], NULL, 10);
    gtk_widget_set_sensitive(cancel, TRUE);
    gtk_widget_set_sensitive(send_file, FALSE);
    char *label = g_strdup_printf("%s 님의 파일 수신 (%zu 바이트)", v[2], total);
    gtk_file_dialog_set_title(dialog, label);
    g_free(label);
    gtk_file_dialog_set_initial_name(dialog, v[4]);
    gtk_file_dialog_save(dialog, window, NULL, save_chosen,
                         GUINT_TO_POINTER(generation));
}
static void append(const char *name, const char *text)
{
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(history));
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(b, &end);
    char *line = g_strdup_printf("%s    %s\n", name, text);
    gtk_text_buffer_insert(b, &end, line, -1);
    g_free(line);
    if (gtk_text_buffer_get_line_count(b) > 500) {
        GtkTextIter first, next;
        gtk_text_buffer_get_start_iter(b, &first);
        gtk_text_buffer_get_iter_at_line(b, &next, 1);
        gtk_text_buffer_delete(b, &first, &next);
    }
    // When the 500-line limit is reached the height may stay unchanged.
    GtkAdjustment *adj = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(history));
    gtk_adjustment_set_value(adj, gtk_adjustment_get_upper(adj));
}

// GTK recalculates the scroll range after laying out new text.
static void follow_history(GtkAdjustment *adj, gpointer unused)
{
    (void)unused;
    gtk_adjustment_set_value(adj, gtk_adjustment_get_upper(adj));
}

static void dispatch(char **v)
{
    int n = g_strv_length(v);
#define TYPE(x) (!strcmp(v[0], x))
    if (TYPE("OK") && n == 2) {
        g_strlcpy(me, v[1], sizeof me);
        gtk_widget_set_sensitive(workspace, TRUE);
        gtk_widget_grab_focus(room_name);
        notice("방을 만들거나 목록에서 선택하세요.");
    } else if (TYPE("ERROR") && n == 2) {
        gtk_widget_set_sensitive(login, !gtk_widget_get_sensitive(workspace));
        notice(v[1]);
    } else if (TYPE("ROOMS"))
        set_list(rooms, v);
    else if (TYPE("USERS"))
        set_list(users, v);
    else if (TYPE("ROOM")) {
        gtk_label_set_text(GTK_LABEL(title), n == 2 ? v[1] : "대기실");
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(history)), "",
                                 0);
        generation++;
        notice(n == 2 ? "채팅방에 입장했습니다." : "방에서 나왔습니다.");
    } else if (TYPE("MSG") && n == 3)
        append(v[1], v[2]);
    else if (TYPE("OFFER") && n == 5)
        offer(v);
    else if (TYPE("FAILED") && n == 2) {
        if (sending)
            reset();
        notice(v[1]);
    } else if (TYPE("PENDING") && n == 2 && sending) {
        transfer = g_strdup(v[1]);
        gtk_widget_set_sensitive(cancel, TRUE);
    } else if (n >= 2 && transfer && !strcmp(v[1], transfer)) {
        if (TYPE("DONE") && n == 3) {
            reset();
            notice(v[2]);
        } else if (TYPE("NEXT") && sending && stream)
            push_chunk();
        else if (TYPE("DATA") && n == 3 && !sending && stream)
            receive_chunk(v[2]);
        else if (TYPE("END") && !sending && stream)
            finish_file();
    }
}
// GTK 메인 루프에서 한 번에 읽을 양을 제한하고 불완전한 줄은 보관한다.
static gboolean incoming(int sock, GIOCondition condition, gpointer unused)
{
    (void)condition;
    (void)unused;
    char block[8192];
    ssize_t n = recv(sock, block, sizeof block, MSG_DONTWAIT);
    if (n < 0 && (errno == EINTR || errno == EAGAIN))
        return TRUE;
    if (n <= 0)
        goto lost;
    for (ssize_t i = 0; i < n; i++) {
        if (block[i] == '\n') {
            input[used] = 0;
            used = 0;
            if (!*input || !g_utf8_validate(input, -1, NULL))
                goto lost;
            char **v = g_strsplit(input, "\t", -1);
            if (!response_valid(v)) {
                g_strfreev(v);
                goto lost;
            }
            dispatch(v);
            g_strfreev(v);
        } else if (!block[i] || used >= sizeof input - 1)
            goto lost;
        else
            input[used++] = block[i];
    }
    return TRUE;
lost:
    watch = 0;
    disconnect_server();
    return FALSE;
}
static gboolean check_entry(GtkWidget *entry_widget, size_t max_bytes)
{
    const char *text = value(entry_widget);
    if (!*text || strlen(text) > max_bytes || strpbrk(text, "\t\r\n")) {
        notice("내용이 비었거나 너무 깁니다. 탭과 줄바꿈은 사용할 수 없습니다.");
        return FALSE;
    }
    if (text[0] == ' ' || text[strlen(text) - 1] == ' ') {
        notice("처음과 끝의 공백을 제거하세요.");
        return FALSE;
    }
    return TRUE;
}

static void action(GtkWidget *widget, gpointer data)
{
    (void)widget;
    const char *op = data;
    if (!strcmp(op, "REGISTER") && !check_entry(nick, 48))
        return;
    if (!strcmp(op, "CREATE") && !check_entry(room_name, 48))
        return;
    if (!strcmp(op, "CHAT") && !check_entry(message, 2048))
        return;
    if (!strcmp(op, "REGISTER")) {
        if (fd < 0) {
            fd = tcp_connect("127.0.0.1", port);
            if (fd < 0) {
                notice("서버를 먼저 실행하세요.");
                return;
            }
            watch = g_unix_fd_add(fd, G_IO_IN | G_IO_HUP | G_IO_ERR, incoming, NULL);
        }
        gtk_window_set_focus(window, NULL);
        gtk_widget_set_sensitive(login, FALSE);
        command("REGISTER\t%s", value(nick));
    } else if (!strcmp(op, "CREATE"))
        command("CREATE\t%s", value(room_name));
    else if (!strcmp(op, "JOIN")) {
        if (selected(rooms))
            command("JOIN\t%s", selected(rooms));
    } else if (!strcmp(op, "CHAT")) {
        if (*value(message)) {
            command("CHAT\t%s", value(message));
            gtk_editable_set_text(GTK_EDITABLE(message), "");
        }
    } else if (!strcmp(op, "FILE")) {
        if (!selected(users)) {
            notice("같은 방에 다른 사용자가 필요합니다.");
            return;
        }
        g_strlcpy(recipient, selected(users), sizeof recipient);
        gtk_file_dialog_set_title(dialog, "보낼 파일 선택");
        gtk_file_dialog_open(dialog, window, NULL, chosen,
                             GUINT_TO_POINTER(generation));
    } else if (!strcmp(op, "CANCEL"))
        abort_transfer();
    else if (!strcmp(op, "EXIT"))
        disconnect_server();
    else
        command("LEAVE");
}
static GtkWidget *add(GtkWidget *parent, GtkWidget *w, gboolean grow)
{
    gtk_box_append(GTK_BOX(parent), w);
    gtk_widget_set_hexpand(w, grow);
    return w;
}
static GtkWidget *row(GtkWidget *box)
{
    return add(box, gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), TRUE);
}
static GtkWidget *button(GtkWidget *box, const char *label, const char *op)
{
    GtkWidget *w = add(box, gtk_button_new_with_label(label), FALSE);
    g_signal_connect(w, "clicked", G_CALLBACK(action), (gpointer)op);
    return w;
}
static GtkWidget *entry(GtkWidget *box, const char *hint, const char *op)
{
    GtkWidget *w = add(box, gtk_entry_new(), TRUE);
    gtk_entry_set_placeholder_text(GTK_ENTRY(w), hint);
    gtk_entry_set_max_length(GTK_ENTRY(w), !strcmp(op, "CHAT") ? 512 : 16);
    g_signal_connect(w, "activate", G_CALLBACK(action), (gpointer)op);
    return w;
}
static void activate(GtkApplication *app, gpointer unused)
{
    (void)unused;
    window = GTK_WINDOW(gtk_application_window_new(app));
    gtk_window_set_title(window, "Lab3 Messenger");
    gtk_window_set_default_size(window, 720, 540);
    dialog = gtk_file_dialog_new();
    gtk_file_dialog_set_modal(dialog, TRUE);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_start(box, 20);
    gtk_widget_set_margin_end(box, 20);
    gtk_widget_set_margin_top(box, 20);
    gtk_widget_set_margin_bottom(box, 20);
    gtk_window_set_child(window, box);
    GtkWidget *r = row(box);
    gtk_widget_add_css_class(add(r, gtk_label_new("Lab3 Messenger"), FALSE), "title-2");
    login = row(r);
    nick = entry(login, "닉네임", "REGISTER");
    button(login, "접속", "REGISTER");
    button(r, "연결 종료", "EXIT");
    workspace = add(box, gtk_box_new(GTK_ORIENTATION_VERTICAL, 10), TRUE);
    gtk_widget_set_vexpand(workspace, TRUE);
    r = row(workspace);
    room_name = entry(r, "새 채팅방 이름", "CREATE");
    button(r, "만들기", "CREATE");
    rooms = add(r, gtk_drop_down_new(NULL, NULL), TRUE);
    button(r, "입장", "JOIN");
    button(r, "퇴장", "LEAVE");
    title = add(workspace, gtk_label_new("대기실"), TRUE);
    gtk_widget_add_css_class(title, "heading");
    GtkWidget *sc = add(workspace, gtk_scrolled_window_new(), TRUE);
    gtk_widget_set_vexpand(sc, TRUE);
    history = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(history), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(history), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(history), 12);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(history), 10);
    gtk_text_view_set_pixels_below_lines(GTK_TEXT_VIEW(history), 6);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sc), history);
    g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sc)),
                     "changed", G_CALLBACK(follow_history), NULL);
    r = row(workspace);
    message = entry(r, "메시지를 입력하세요", "CHAT");
    gtk_widget_add_css_class(button(r, "전송", "CHAT"), "suggested-action");
    r = row(workspace);
    add(r, gtk_label_new("파일 수신자"), FALSE);
    users = add(r, gtk_drop_down_new(NULL, NULL), TRUE);
    send_file = button(r, "파일 보내기", "FILE");
    cancel = button(r, "전송 취소", "CANCEL");
    progress = add(workspace, gtk_progress_bar_new(), TRUE);
    status = add(box, gtk_label_new("닉네임을 입력하고 접속하세요."), TRUE);
    gtk_widget_set_sensitive(workspace, FALSE);
    gtk_widget_set_sensitive(cancel, FALSE);
    gtk_window_present(window);
    gtk_widget_grab_focus(nick);
}
int main(int argc, char **argv)
{
    port = argc > 1 ? argv[1] : "6060";
    GtkApplication *app =
        gtk_application_new("org.lab3.Messenger", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
    int result = g_application_run(G_APPLICATION(app), 1, argv);
    if (watch)
        g_source_remove(watch);
    if (fd >= 0)
        close(fd);
    if (stream)
        fclose(stream);
    if (temporary)
        unlink(temporary);
    g_free(temporary);
    g_free(target);
    g_free(transfer);
    g_clear_object(&dialog);
    g_object_unref(app);
    return result;
}
