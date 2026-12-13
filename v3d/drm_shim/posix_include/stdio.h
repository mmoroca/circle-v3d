#ifndef _CIRCLE_V3D_POSIX_STDIO_H
#define _CIRCLE_V3D_POSIX_STDIO_H
#include_next <stdio.h>
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
ssize_t getline(char **lineptr, size_t *n, FILE *stream);
#ifdef __cplusplus
}
#endif
#endif
