// Lab3 06_multi_client_chat의 접속별 스레드와 종료 절차를 확장하였다.
#include "net.h"
#include <errno.h>
#include <glib.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

enum { MAX_CLIENTS = 16 };
typedef struct Client Client;
enum Phase { IDLE, OFFERED, READY, WAIT_ACK, FINISH };
struct Client {
    int fd;
    char name[49], room[49];
    Client *peer;
    unsigned id;
    gboolean sender;
    enum Phase phase;
    size_t remaining;
    gint64 deadline;
};
static Client clients[MAX_CLIENTS];
static unsigned serial;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static volatile sig_atomic_t stopping;
static int online;
static void stop(int sig)
{
    (void)sig;
    stopping = 1;
}

// 모든 상태 변경과 송신은 lock 안에서 직렬화한다. 느린 연결은 대기하지 않는다.
static void emit(Client *c, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char *msg = g_strdup_vprintf(fmt, ap);
    va_end(ap);
    size_t n = strlen(msg);
    msg = g_realloc(msg, n + 2);
    msg[n++] = '\n';
    if (n > FRAME || send_all(c->fd, msg, n, MSG_DONTWAIT) < 0)
        shutdown(c->fd, SHUT_RDWR);
    g_free(msg);
}
static Client *lookup(const char *name)
{
    for (int i = 0; i < MAX_CLIENTS; i++) {
        Client *c = &clients[i];
        if (c->fd >= 0 && *c->name && !strcmp(c->name, name))
            return c;
    }
    return NULL;
}
static gboolean valid(char *s, size_t limit)
{
    if (!s || !*s || strlen(s) > limit || !g_utf8_validate(s, -1, NULL))
        return FALSE;
    for (char *p = s; *p; p = g_utf8_next_char(p))
        if (g_unichar_iscntrl(g_utf8_get_char(p)))
            return FALSE;
    return *s != ' ' && s[strlen(s) - 1] != ' ';
}
static void lists(void)
{
    GString *rooms = g_string_new("ROOMS");
    for (int i = 0; i < MAX_CLIENTS; i++) {
        Client *c = &clients[i];
        if (!*c->room)
            continue;
        int j = 0;
        while (j < i && strcmp(clients[j].room, c->room))
            j++;
        if (j == i)
            g_string_append_printf(rooms, "\t%s", c->room);
    }
    for (int i = 0; i < MAX_CLIENTS; i++) {
        Client *c = &clients[i];
        if (!*c->name)
            continue;
        emit(c, "%s", rooms->str);
        GString *names = g_string_new("USERS");
        for (int j = 0; j < MAX_CLIENTS; j++) {
            Client *u = &clients[j];
            if (*c->room && !strcmp(c->room, u->room))
                g_string_append_printf(names, "\t%s", u->name);
        }
        emit(c, "%s", names->str);
        g_string_free(names, TRUE);
    }
    g_string_free(rooms, TRUE);
}
static void close_transfer(Client *c, const char *reason)
{
    Client *p = c->peer;
    if (!p)
        return;
    emit(c, "DONE\t%u\t%s", c->id, reason);
    emit(p, "DONE\t%u\t%s", c->id, reason);
    c->peer = p->peer = NULL;
    c->phase = p->phase = IDLE;
}
static void broadcast(Client *c, const char *msg)
{
    for (int i = 0; i < MAX_CLIENTS; i++) {
        Client *p = &clients[i];
        if (*c->room && !strcmp(c->room, p->room))
            emit(p, "MSG\t%s\t%s", c->name, msg);
    }
}
static void leave(Client *c)
{
    close_transfer(c, "전송 취소");
    broadcast(c, "퇴장했습니다.");
    *c->room = 0;
}
static void phase(Client *c, enum Phase state)
{
    c->phase = c->peer->phase = state;
    c->deadline = c->peer->deadline = g_get_monotonic_time() + 120 * G_TIME_SPAN_SECOND;
}
static void handle(Client *c, char **v, int n)
{
    const char *cmd = v[0];
#define IS(x, k) (n == (k) && !strcmp(cmd, x))
    if (!*c->name) {
        if (!IS("REGISTER", 2) || !valid(v[1], 48) || lookup(v[1])) {
            emit(c, "ERROR\t사용할 수 없거나 중복된 닉네임입니다.");
            return;
        }
        strcpy(c->name, v[1]);
        emit(c, "OK\t%s", c->name);
        lists();
        return;
    }
    if (IS("CREATE", 2) || IS("JOIN", 2)) {
        if (!valid(v[1], 48)) {
            emit(c, "ERROR\t방 이름을 확인하세요.");
            return;
        }
        gboolean exists = FALSE;
        for (int i = 0; i < MAX_CLIENTS; i++)
            if (!strcmp(clients[i].room, v[1]))
                exists = TRUE;
        if (exists != IS("JOIN", 2)) {
            emit(c, "ERROR\t방이 이미 있거나 사라졌습니다.");
            return;
        }
        if (strcmp(c->room, v[1])) {
            leave(c);
            strcpy(c->room, v[1]);
            emit(c, "ROOM\t%s", c->room);
            broadcast(c, "입장했습니다.");
            lists();
        }
        return;
    }
    if (IS("LEAVE", 1)) {
        leave(c);
        emit(c, "ROOM");
        lists();
        return;
    }
    if (!*c->room) {
        emit(c, "ERROR\t방에 입장하세요.");
        return;
    }
    if (IS("CHAT", 2) && valid(v[1], 2048)) {
        broadcast(c, v[1]);
        return;
    }
    if (IS("OFFER", 4)) {
        Client *p = lookup(v[1]);
        guint64 size;
        if (!p || p == c || strcmp(p->room, c->room) || p->peer || c->peer ||
            !valid(v[3], 255) || strpbrk(v[3], "/\\") || !strcmp(v[3], ".") ||
            !strcmp(v[3], "..") ||
            !g_ascii_string_to_unsigned(v[2], 10, 0, LIMIT, &size, NULL)) {
            emit(c, "FAILED\t대상, 파일 크기 또는 전송 상태를 확인하세요.");
            return;
        }
        c->peer = p;
        p->peer = c;
        c->sender = TRUE;
        p->sender = FALSE;
        c->id = p->id = ++serial;
        c->remaining = size;
        phase(c, OFFERED);
        emit(c, "PENDING\t%u", c->id);
        emit(p, "OFFER\t%u\t%s\t%s\t%s", p->id, c->name, v[2], v[3]);
        return;
    }
    Client *p = c->peer;
    guint64 id;
    if (!p || n < 2 || !g_ascii_string_to_unsigned(v[1], 10, 0, G_MAXUINT, &id, NULL) ||
        id != c->id) {
        emit(c, "ERROR\t유효하지 않은 요청입니다.");
        return;
    }
    if (IS("CANCEL", 2)) {
        close_transfer(c, "전송 취소");
        return;
    }
    if (!c->sender && ((IS("ACCEPT", 2) && c->phase == OFFERED) ||
                       (IS("ACK", 2) && c->phase == WAIT_ACK))) {
        phase(c, READY);
        emit(p, "NEXT\t%u", c->id);
        return;
    }
    if (c->sender && IS("DATA", 3) && c->phase == READY && strlen(v[2]) <= 4096) {
        gsize len;
        guchar *bytes = g_base64_decode(v[2], &len);
        char *check = g_base64_encode(bytes, len);
        gboolean ok = len > 0 && len <= c->remaining && !strcmp(check, v[2]);
        g_free(bytes);
        g_free(check);
        if (ok) {
            c->remaining -= len;
            phase(c, WAIT_ACK);
            emit(p, "DATA\t%u\t%s", c->id, v[2]);
            return;
        }
    }
    if (c->sender && IS("END", 2) && c->phase == READY && !c->remaining) {
        phase(c, FINISH);
        emit(p, "END\t%u", c->id);
        return;
    }
    if (!c->sender && IS("SAVED", 2) && c->phase == FINISH) {
        close_transfer(c, "전송 완료");
        return;
    }
    close_transfer(c, "전송 순서 또는 크기 오류");
}
// An unattended offer must not reserve both participants indefinitely.
static void expire_transfers(void)
{
    gint64 now = g_get_monotonic_time();
    pthread_mutex_lock(&lock);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        Client *c = &clients[i];
        if (c->peer && now >= c->deadline) {
            close_transfer(c, "전송 대기 시간 초과");
        }
    }
    pthread_mutex_unlock(&lock);
}

static void *serve(void *arg)
{
    Client *c = arg;
    char line[FRAME];
    while (read_socket_line(c->fd, line, sizeof line) == 1) {
        if (!*line || !g_utf8_validate(line, -1, NULL))
            break;
        char **v = g_strsplit(line, "\t", 6);
        pthread_mutex_lock(&lock);
        handle(c, v, g_strv_length(v));
        pthread_mutex_unlock(&lock);
        g_strfreev(v);
    }
    pthread_mutex_lock(&lock);
    leave(c);
    close(c->fd);
    *c = (Client){.fd = -1};
    lists();
    online--;
    pthread_cond_signal(&changed);
    pthread_mutex_unlock(&lock);
    return NULL;
}
int main(int argc, char **argv)
{
    int listener = tcp_listen(argc > 1 ? argv[1] : "6060");
    if (listener < 0) {
        perror("listen");
        return 1;
    }
    struct sigaction action = {.sa_handler = stop};
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    for (int i = 0; i < MAX_CLIENTS; i++)
        clients[i].fd = -1;
    puts("Server ready");
    fflush(stdout);
    while (!stopping) {
        expire_transfers();
        struct pollfd event = {listener, POLLIN, 0};
        int rc = poll(&event, 1, 200);
        if (!rc || (rc < 0 && errno == EINTR))
            continue;
        if (rc < 0)
            break;
        int fd = accept(listener, NULL, NULL);
        if (fd < 0)
            continue;
        pthread_mutex_lock(&lock);
        int i = 0;
        while (i < MAX_CLIENTS && clients[i].fd >= 0)
            i++;
        if (i == MAX_CLIENTS)
            close(fd);
        else {
            pthread_t thread;
            clients[i].fd = fd;
            if (pthread_create(&thread, NULL, serve, &clients[i])) {
                clients[i].fd = -1;
                close(fd);
            } else {
                pthread_detach(thread);
                online++;
            }
        }
        pthread_mutex_unlock(&lock);
    }
    close(listener);
    pthread_mutex_lock(&lock);
    for (int i = 0; i < MAX_CLIENTS; i++)
        if (clients[i].fd >= 0)
            shutdown(clients[i].fd, SHUT_RDWR);
    while (online)
        pthread_cond_wait(&changed, &lock);
    pthread_mutex_unlock(&lock);
    return 0;
}
