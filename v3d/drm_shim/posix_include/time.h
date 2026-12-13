#ifndef _CIRCLE_V3D_POSIX_TIME_H
#define _CIRCLE_V3D_POSIX_TIME_H
#include_next <time.h>
#ifndef TIMER_ABSTIME
#define TIMER_ABSTIME 1
#endif
#ifndef CLOCK_MONOTONIC_RAW
#define CLOCK_MONOTONIC_RAW 4
#endif
#ifdef __cplusplus
extern "C" {
#endif
int clock_nanosleep(clockid_t clockid, int flags,
                    const struct timespec *request,
                    struct timespec *remain);
#ifdef __cplusplus
}
#endif
#endif
