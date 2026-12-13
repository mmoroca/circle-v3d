#ifndef _CIRCLE_V3D_POSIX_SYS_EVENTFD_H
#define _CIRCLE_V3D_POSIX_SYS_EVENTFD_H
#include <stdint.h>
#define EFD_SEMAPHORE 1
#define EFD_CLOEXEC   02000000
#define EFD_NONBLOCK  00004000
typedef uint64_t eventfd_t;
#ifdef __cplusplus
extern "C" {
#endif
int eventfd(unsigned int initval, int flags);
int eventfd_read(int fd, eventfd_t *value);
int eventfd_write(int fd, eventfd_t value);
#ifdef __cplusplus
}
#endif
#endif
