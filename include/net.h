#ifndef LAB3_NET_H
#define LAB3_NET_H
#include <stddef.h>

/* read_line: 1 complete line, 0 clean EOF, -1 I/O error, -2 invalid line. */

int read_socket_line(int fd, char *line, size_t capacity);
int send_all(int fd, const void *buffer, size_t count, int flags);
int tcp_listen(const char *port);
int tcp_connect(const char *ipv4, const char *port);
#define LIMIT (10 * 1024 * 1024)
#define CHUNK 3072
#define FRAME 8192
#endif
