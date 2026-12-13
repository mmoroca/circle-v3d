#ifndef _V3D_POSIX_LIMITS_H_
#define _V3D_POSIX_LIMITS_H_

#include_next <limits.h>

#ifndef LLONG_MAX
#define LLONG_MAX __LONG_LONG_MAX__
#endif

#ifndef LLONG_MIN
#define LLONG_MIN (-LLONG_MAX - 1LL)
#endif

#ifndef ULLONG_MAX
#define ULLONG_MAX (LLONG_MAX * 2ULL + 1ULL)
#endif

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

#ifndef NAME_MAX
#define NAME_MAX 255
#endif

#ifndef SSIZE_MAX
#define SSIZE_MAX __LONG_MAX__
#endif

#endif /* _V3D_POSIX_LIMITS_H_ */
