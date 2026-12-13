#ifndef _CIRCLE_V3D_POSIX_SYS_RESOURCE_H
#define _CIRCLE_V3D_POSIX_SYS_RESOURCE_H
#include_next <sys/resource.h>
#include <sys/types.h>
#ifndef PRIO_PROCESS
#define PRIO_PROCESS 0
#define PRIO_PGRP    1
#define PRIO_USER    2
#endif
#ifdef __cplusplus
extern "C" {
#endif
int getpriority(int which, id_t who);
int setpriority(int which, id_t who, int prio);
#ifdef __cplusplus
}
#endif
#endif
