#ifndef _CIRCLE_V3D_POSIX_SYS_SOCKET_H
#define _CIRCLE_V3D_POSIX_SYS_SOCKET_H
#include <sys/types.h>
#include <stddef.h>
typedef unsigned int socklen_t;
typedef unsigned short sa_family_t;
struct sockaddr {
    sa_family_t sa_family;
    char sa_data[14];
};
#define AF_UNIX      1
#define AF_LOCAL     1
#define AF_INET      2
#define SOCK_STREAM  1
#define SOCK_DGRAM   2
#define SOCK_NONBLOCK 04000
#define SOCK_CLOEXEC  02000000
#define SOL_SOCKET   1
#define SO_REUSEADDR 2
#define MSG_NOSIGNAL 0x4000
#define MSG_DONTWAIT 0x0040
#ifdef __cplusplus
extern "C" {
#endif
int socket(int domain, int type, int protocol);
int bind(int sockfd, const struct sockaddr *addr, socklen_t addrlen);
int listen(int sockfd, int backlog);
int accept(int sockfd, struct sockaddr *addr, socklen_t *addrlen);
ssize_t recv(int sockfd, void *buf, size_t len, int flags);
ssize_t send(int sockfd, const void *buf, size_t len, int flags);
#ifdef __cplusplus
}
#endif
#endif
