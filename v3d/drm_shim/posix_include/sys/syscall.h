#ifndef _CIRCLE_V3D_POSIX_SYS_SYSCALL_H
#define _CIRCLE_V3D_POSIX_SYS_SYSCALL_H
#define SYS_gettid 178
#define SYS_kcmp   272
#define SYS_ioprio_set 30
#define SYS_ioprio_get 31
#ifdef __cplusplus
extern "C" {
#endif
long syscall(long number, ...);
#ifdef __cplusplus
}
#endif
#endif
