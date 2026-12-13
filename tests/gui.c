// Exercise GTK signals and storage helpers. The native chooser requires manual testing.
#define main application_main
#include "../src/client.c"
#undef main

static void pump(void)
{
    gint64 until = g_get_monotonic_time() + 350000;
    while (g_get_monotonic_time() < until) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
}

static void enter(GtkWidget *w, const char *text)
{
    gtk_editable_set_text(GTK_EDITABLE(w), text);
    g_signal_emit_by_name(w, "activate");
    pump();
}

static void check_storage(const char *dir, gboolean conflict)
{
    target = g_build_filename(dir, conflict ? "existing" : "new", NULL);
    char *saved = g_strdup(target);
    if (conflict)
        g_assert_true(g_file_set_contents(saved, "old", 3, NULL));
    temporary = g_strconcat(target, ".XXXXXX", NULL);
    char *partial = g_strdup(temporary);
    stream = fdopen(g_mkstemp(temporary), "wb");
    total = 3;
    transfer = g_strdup("1");
    receive_chunk("AAoB");
    finish_file();
    reset();
    gchar *contents = NULL;
    gsize size;
    g_assert_true(g_file_get_contents(saved, &contents, &size, NULL));
    g_assert_cmpmem(contents, size, conflict ? "old" : "\0\n\1", 3);
    g_assert_false(g_file_test(partial, G_FILE_TEST_EXISTS));
    unlink(saved);
    g_free(contents);
    g_free(partial);
    g_free(saved);
}

int main(int argc, char **argv)
{
    g_assert_cmpint(argc, ==, 2);
    port = argv[1];
    GtkApplication *app = gtk_application_new("org.lab3.Check", G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
    activate(app, NULL);
    pump();
    enter(nick, "테스트");
    g_assert_true(gtk_widget_get_sensitive(workspace));
    enter(room_name, "모임");
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(title)), ==, "모임");
    enter(message, "반갑습니다");
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(history));
    GtkTextIter first, last;
    gtk_text_buffer_get_bounds(buf, &first, &last);
    char *log = gtk_text_buffer_get_text(buf, &first, &last, FALSE);
    g_assert_nonnull(strstr(log, "반갑습니다"));
    g_free(log);
    for (int i = 0; i < 50; i++)
        append("테스트", "메시지");
    pump();
    GtkAdjustment *scroll = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(history));
    double bottom = gtk_adjustment_get_upper(scroll) - gtk_adjustment_get_page_size(scroll);
    g_assert_cmpfloat(bottom, >, 0);
    g_assert_cmpfloat(gtk_adjustment_get_value(scroll), >=, bottom - 2);
    action(NULL, "LEAVE");
    pump();
    g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(title)), ==, "대기실");
    disconnect_server();
    char *dir = g_dir_make_tmp("messenger-XXXXXX", NULL);
    g_assert_nonnull(dir);
    check_storage(dir, FALSE);
    check_storage(dir, TRUE);
    g_assert_cmpint(rmdir(dir), ==, 0);
    g_free(dir);
    gtk_window_destroy(window);
    g_object_unref(app);
    puts("PASS GTK registration, create, chat, auto-scroll, leave, binary save, conflict and cleanup");
}
