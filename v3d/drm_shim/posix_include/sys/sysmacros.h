#ifndef _CIRCLE_V3D_SYS_SYSMACROS_H
#define _CIRCLE_V3D_SYS_SYSMACROS_H

#include <sys/types.h>

static inline unsigned int gnu_dev_major (dev_t dev)
{
	return (unsigned int) (((dev >> 8) & 0xfffU) | ((unsigned int) (dev >> 32) & ~0xfffU));
}

static inline unsigned int gnu_dev_minor (dev_t dev)
{
	return (unsigned int) ((dev & 0xffU) | ((unsigned int) (dev >> 12) & ~0xffU));
}

static inline dev_t gnu_dev_makedev (unsigned int maj, unsigned int min)
{
	return (dev_t) (((min & 0xffU) | ((maj & 0xfffU) << 8) |
			 (((unsigned long long) (min & ~0xffU)) << 12) |
			 (((unsigned long long) (maj & ~0xfffU)) << 32)));
}

#define major(dev)	gnu_dev_major(dev)
#define minor(dev)	gnu_dev_minor(dev)
#define makedev(ma, mi)	gnu_dev_makedev(ma, mi)

#endif
