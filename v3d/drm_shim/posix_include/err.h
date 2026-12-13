#ifndef _V3D_POSIX_ERR_H_
#define _V3D_POSIX_ERR_H_

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static inline void warnx(const char *fmt, ...)
{
	va_list ap;
	if (fmt != NULL) {
		va_start(ap, fmt);
		vfprintf(stderr, fmt, ap);
		va_end(ap);
	}
	fputc('\n', stderr);
}

static inline void warn(const char *fmt, ...)
{
	int saved = errno;
	va_list ap;
	if (fmt != NULL) {
		va_start(ap, fmt);
		vfprintf(stderr, fmt, ap);
		va_end(ap);
		fputs(": ", stderr);
	}
	fprintf(stderr, "%s\n", strerror(saved));
}

static inline void errx(int eval, const char *fmt, ...)
{
	va_list ap;
	if (fmt != NULL) {
		va_start(ap, fmt);
		vfprintf(stderr, fmt, ap);
		va_end(ap);
	}
	fputc('\n', stderr);
	exit(eval);
}

static inline void err(int eval, const char *fmt, ...)
{
	int saved = errno;
	va_list ap;
	if (fmt != NULL) {
		va_start(ap, fmt);
		vfprintf(stderr, fmt, ap);
		va_end(ap);
		fputs(": ", stderr);
	}
	fprintf(stderr, "%s\n", strerror(saved));
	exit(eval);
}

#endif /* _V3D_POSIX_ERR_H_ */
