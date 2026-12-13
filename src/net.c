#include "net.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

static int address(struct sockaddr_in *addr, const char *ip, const char *port)
{
    char *end;
    errno = 0;
    long n = strtol(port, &end, 10);
    *addr = (struct sockaddr_in){.sin_family = AF_INET};
    if (errno || end == port || *end || n < 1 || n > 65535 ||
        inet_pton(AF_INET, ip, &addr->sin_addr) != 1) {
        errno = EINVAL;
        return -1;
    }
    addr->sin_port = htons((unsigned short)n);
    return 0;
}

static int fail_close(int fd)
{
    int saved = errno;
    close(fd);
    errno = saved;
    return -1;
}

int tcp_listen(const char *port)
{
    struct sockaddr_in addr;
    if (address(&addr, "127.0.0.1", port) < 0)
        return -1;
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    int yes = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes) < 0 ||
        bind(fd, (struct sockaddr *)&addr, sizeof addr) < 0 || listen(fd, 16) < 0)
        return fail_close(fd);
    return fd;
}

int tcp_connect(const char *ip, const char *port)
{
    struct sockaddr_in addr;
    if (address(&addr, ip, port) < 0)
        return -1;
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) < 0)
        return fail_close(fd);
    return fd;
}

// Each server worker owns one socket for its lifetime.
int read_socket_line(int fd, char *line, size_t cap)
{
    static _Thread_local char block[8192];
    static _Thread_local size_t start, end;
    size_t len = 0;
    for (;;) {
        if (start == end) {
            ssize_t n = recv(fd, block, sizeof block, 0);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                return n < 0 ? -1 : (len ? -2 : 0);
            start = 0;
            end = (size_t)n;
        }
        char c = block[start++];
        if (c == '\n') {
            line[len] = 0;
            return 1;
        }
        if (!c || c == '\r' || len + 1 >= cap)
            return -2;
        line[len++] = c;
    }
}

int send_all(int fd, const void *buf, size_t count, int flags)
{
    const char *p = buf;
    while (count) {
        ssize_t n = send(fd, p, count, flags | MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        p += n;
        count -= (size_t)n;
    }
    return 0;
}
