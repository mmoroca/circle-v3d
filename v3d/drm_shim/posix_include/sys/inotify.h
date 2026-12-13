#ifndef _CIRCLE_V3D_POSIX_SYS_INOTIFY_H
#define _CIRCLE_V3D_POSIX_SYS_INOTIFY_H
#include <stdint.h>
#define IN_NONBLOCK   00004000
#define IN_CLOEXEC    02000000
#define IN_MODIFY     0x00000002
#define IN_CLOSE_WRITE 0x00000008
#define IN_MOVED_FROM 0x00000040
#define IN_MOVED_TO   0x00000080
#define IN_MOVE       (IN_MOVED_FROM | IN_MOVED_TO)
#define IN_CREATE     0x00000100
#define IN_DELETE     0x00000200
#define IN_DELETE_SELF 0x00000400
#define IN_MOVE_SELF  0x00000800
#define IN_ONLYDIR    0x01000000
struct inotify_event {
    int      wd;
    uint32_t mask;
    uint32_t cookie;
    uint32_t len;
    char     name[];
};
#ifdef __cplusplus
extern "C" {
#endif
int inotify_init1(int flags);
int inotify_add_watch(int fd, const char *pathname, uint32_t mask);
int inotify_rm_watch(int fd, int wd);
#ifdef __cplusplus
}
#endif
#endif
