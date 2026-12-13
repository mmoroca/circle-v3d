//
// v3d_posix_shim.cpp
//
// Bare-metal POSIX / newlib / pthreads / syscall runtime bridge for running
// Mesa v3dv (Vulkan 1.3) and Gallium v3d (OpenGL / OpenGL ES) statically on
// Circle (Raspberry Pi 4 / Pi 5 AArch64) with zero Linux kernel or circle-stdlib
// dependency.
//
// Routes:
//   - newlib _malloc_r/_free_r/_calloc_r/_realloc_r -> Circle CMemorySystem heap
//   - open/close/fstat/stat/ioctl/mmap/munmap/poll  -> v3d_drm_shim (DRM + syncobj)
//   - stdout / stderr writes                        -> Circle CLogger
//   - clock_gettime / gettimeofday / nanosleep      -> Circle CTimer (1 MHz)
//   - sysconf(_SC_PHYS_PAGES / _SC_PAGESIZE)        -> Circle CMemorySystem
//   - pthread_mutex/cond/rwlock/once/key/barrier    -> lock-free / atomic bare-metal
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <http://www.gnu.org/licenses/>.
//
#include <circle/alloc.h>
#include <circle/logger.h>
#include <circle/memory.h>
#include <circle/sysconfig.h>
#include <circle/timer.h>

#if KERNEL_MAX_SIZE < 0x1000000
#error "circle-v3d Mesa builds require KERNEL_MAX_SIZE >= 0x1000000 (32 MiB recommended). Run ./configure -r 4 (or -r 5) to generate libs/circle/Config2.mk, then rebuild Circle lib/."
#endif
#if KERNEL_STACK_SIZE < 0x100000
#error "circle-v3d Mesa builds require KERNEL_STACK_SIZE >= 0x100000 (2 MiB recommended) for the NIR/VIR shader compiler. Run ./configure and rebuild Circle lib/."
#endif

#include <v3d/drm_shim/v3d_drm_shim.h>
#include <xf86drm.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <reent.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/time.h>
#include <sys/types.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>
#include <dlfcn.h>

static const char FromMesa[] = "mesa";

// =========================================================================
// 0. AArch64 Thread-Local Storage (TPIDR_EL0) initialization
// =========================================================================
// Mesa uses C11 _Thread_local (.tdata + .tbss, e.g. _mesa_glapi_tls_Dispatch
// and util_call_once_data). GCC emits `mrs xN, tpidr_el0` + Variant I TCB
// offset (16-byte TCB followed by .tdata and .tbss). Circle does not set
// TPIDR_EL0 on boot, so we populate a static TLS block and copy .tdata
// initializers before any Mesa code executes.

extern "C" {
extern const uint8_t __tdata_start[];
extern const uint8_t __tdata_end[];
}

alignas(64) static uint8_t s_BareTlsBlock[8192];

extern "C" void v3d_posix_init_tls (void)
{
	uintptr_t cur = 0;
	__asm__ volatile ("mrs %0, tpidr_el0" : "=r" (cur));
	if (cur == 0)
	{
		const size_t tdataSize = (size_t) (__tdata_end - __tdata_start);
		if (tdataSize > 0U && (16U + tdataSize) <= sizeof (s_BareTlsBlock))
		{
			memcpy (s_BareTlsBlock + 16U, __tdata_start, tdataSize);
		}
		__asm__ volatile ("msr tpidr_el0, %0" :: "r" (s_BareTlsBlock));
		__asm__ volatile ("isb");
	}
}

__attribute__((constructor))
static void v3d_posix_tls_ctor (void)
{
	v3d_posix_init_tls ();
}

// =========================================================================
// 1. Unified heap: forward newlib reentrant allocator -> Circle CMemorySystem
// =========================================================================

extern "C" void *_malloc_r (struct _reent *r, size_t size)
{
	(void) r;
	return malloc (size > 0U ? size : 1U);
}

extern "C" void _free_r (struct _reent *r, void *ptr)
{
	(void) r;
	if (ptr != 0)
	{
		free (ptr);
	}
}

extern "C" void *_calloc_r (struct _reent *r, size_t nmemb, size_t size)
{
	(void) r;
	size_t total = nmemb * size;
	if (total == 0U)
	{
		total = 1U;
	}
	void *p = malloc (total);
	if (p != 0)
	{
		memset (p, 0, total);
	}
	return p;
}

extern "C" void *_realloc_r (struct _reent *r, void *ptr, size_t size)
{
	(void) r;
	if (ptr == 0)
	{
		return malloc (size > 0U ? size : 1U);
	}
	if (size == 0U)
	{
		free (ptr);
		return 0;
	}
	return realloc (ptr, size);
}

extern "C" void *_memalign_r (struct _reent *r, size_t align, size_t size)
{
	(void) r;
	// Circle HeapAllocate guarantees 16-byte alignment (HEAP_BLOCK_ALIGN).
	// Mesa is built with -UHAVE_POSIX_MEMALIGN so it uses os_malloc_aligned.
	if (align <= 16U)
	{
		return malloc (size > 0U ? size : 1U);
	}
	return 0;
}

extern "C" int posix_memalign (void **memptr, size_t alignment, size_t size)
{
	if (alignment == 0U || (alignment & (alignment - 1U)) != 0U)
	{
		return EINVAL;
	}
	if (alignment <= 16U)
	{
		void *p = malloc (size > 0U ? size : 1U);
		if (p == 0)
		{
			return ENOMEM;
		}
		*memptr = p;
		return 0;
	}
	return ENOMEM;
}

// =========================================================================
// 2. Logging bridge (stdout/stderr/syslog -> Circle CLogger)
// =========================================================================

static char s_LogLineBuf[256];
static size_t s_LogLineLen = 0U;

static void flush_mesa_log_line (TLogSeverity sev)
{
	if (s_LogLineLen == 0U)
	{
		return;
	}
	s_LogLineBuf[s_LogLineLen] = '\0';
	if (CLogger::Get () != 0)
	{
		CLogger::Get ()->Write (FromMesa, sev, "%s", s_LogLineBuf);
	}
	s_LogLineLen = 0U;
}

static void emit_mesa_console (const char *buf, size_t len, TLogSeverity sev)
{
	for (size_t i = 0U; i < len; ++i)
	{
		char c = buf[i];
		if (c == '\r')
		{
			continue;
		}
		if (c == '\n')
		{
			flush_mesa_log_line (sev);
		}
		else
		{
			if (s_LogLineLen + 1U >= sizeof (s_LogLineBuf))
			{
				flush_mesa_log_line (sev);
			}
			s_LogLineBuf[s_LogLineLen++] = c;
		}
	}
}

extern "C" void openlog (const char *ident, int option, int facility)
{
	(void) ident;
	(void) option;
	(void) facility;
}

extern "C" void syslog (int priority, const char *fmt, ...)
{
	char tmp[256];
	va_list ap;
	va_start (ap, fmt);
	int n = vsnprintf (tmp, sizeof (tmp), fmt, ap);
	va_end (ap);
	if (n > 0)
	{
		TLogSeverity sev = (priority <= LOG_ERR) ? LogError :
				   (priority == LOG_WARNING) ? LogWarning : LogNotice;
		emit_mesa_console (tmp, (size_t) ((size_t) n < sizeof (tmp) ? n : (int) sizeof (tmp) - 1), sev);
		flush_mesa_log_line (sev);
	}
}

// =========================================================================
// 3. Newlib syscalls + POSIX FD routing (DRM + sync_file + console)
// =========================================================================

static const int V3D_NULL_FD = 99;

extern "C" int _open_r (struct _reent *r, const char *path, int flags, int mode)
{
	(void) flags;
	(void) mode;
	if (path == 0)
	{
		errno = EINVAL;
		r->_errno = EINVAL;
		return -1;
	}
	int drm_fd = v3d_drm_open_render_node (path);
	if (drm_fd >= 0)
	{
		return drm_fd;
	}
	if (strcmp (path, "/dev/null") == 0)
	{
		return V3D_NULL_FD;
	}
	errno = ENOENT;
	r->_errno = ENOENT;
	return -1;
}

extern "C" int open (const char *path, int flags, ...)
{
	return _open_r (_REENT, path, flags, 0);
}

extern "C" int _close_r (struct _reent *r, int fd)
{
	if (fd == V3D_NULL_FD || fd == 0 || fd == 1 || fd == 2)
	{
		return 0;
	}
	if (v3d_drm_is_shim_fd (fd))
	{
		int rc = v3d_drm_close_fd (fd);
		if (rc < 0)
		{
			r->_errno = errno;
		}
		return rc;
	}
	r->_errno = EBADF;
	return -1;
}

extern "C" int close (int fd)
{
	return _close_r (_REENT, fd);
}

extern "C" _ssize_t _write_r (struct _reent *r, int fd, const void *buf, size_t cnt)
{
	if (fd == 1 || fd == 2)
	{
		emit_mesa_console ((const char *) buf, cnt, (fd == 2) ? LogWarning : LogNotice);
		return (_ssize_t) cnt;
	}
	if (fd == V3D_NULL_FD)
	{
		return (_ssize_t) cnt;
	}
	r->_errno = EBADF;
	return -1;
}

extern "C" _READ_WRITE_RETURN_TYPE write (int fd, const void *buf, size_t cnt)
{
	return (_READ_WRITE_RETURN_TYPE) _write_r (_REENT, fd, buf, cnt);
}

extern "C" _ssize_t _read_r (struct _reent *r, int fd, void *buf, size_t cnt)
{
	(void) buf;
	(void) cnt;
	if (fd == V3D_NULL_FD)
	{
		return 0;
	}
	r->_errno = EBADF;
	return -1;
}

extern "C" _READ_WRITE_RETURN_TYPE read (int fd, void *buf, size_t cnt)
{
	return (_READ_WRITE_RETURN_TYPE) _read_r (_REENT, fd, buf, cnt);
}

extern "C" _off_t _lseek_r (struct _reent *r, int fd, _off_t pos, int whence)
{
	if (fd == V3D_NULL_FD)
	{
		return 0;
	}
	if (fd >= V3D_BARE_PRIME_FD_BASE && fd < V3D_BARE_PRIME_FD_MAX)
	{
		const int64_t sz = v3d_drm_prime_fd_size (fd);
		if (sz < 0)
		{
			errno = EBADF;
			r->_errno = EBADF;
			return -1;
		}
		if (whence == SEEK_END)
		{
			return (_off_t) (sz + pos);
		}
		if (whence == SEEK_SET)
		{
			return pos;
		}
		return 0;
	}
	errno = ESPIPE;
	r->_errno = ESPIPE;
	return -1;
}

extern "C" int _fstat_r (struct _reent *r, int fd, struct stat *st)
{
	if (st == 0)
	{
		r->_errno = EINVAL;
		return -1;
	}
	memset (st, 0, sizeof (*st));
	if (fd == V3D_BARE_RENDER_FD)
	{
		st->st_mode = S_IFCHR | 0666;
		st->st_rdev = (dev_t) makedev (226, 128);
		st->st_ino  = 128;
		return 0;
	}
	if (fd == V3D_BARE_PRIMARY_FD)
	{
		st->st_mode = S_IFCHR | 0666;
		st->st_rdev = (dev_t) makedev (226, 0);
		st->st_ino  = 1;
		return 0;
	}
	if (v3d_drm_is_shim_fd (fd) || fd == 0 || fd == 1 || fd == 2 || fd == V3D_NULL_FD)
	{
		st->st_mode = S_IFCHR | 0666;
		st->st_ino  = (ino_t) fd;
		return 0;
	}
	r->_errno = EBADF;
	return -1;
}

extern "C" int _stat_r (struct _reent *r, const char *path, struct stat *st)
{
	if (path == 0 || st == 0)
	{
		r->_errno = EINVAL;
		return -1;
	}
	if (strcmp (path, "/dev/dri/renderD128") == 0)
	{
		return _fstat_r (r, V3D_BARE_RENDER_FD, st);
	}
	if (strcmp (path, "/dev/dri/card0") == 0)
	{
		return _fstat_r (r, V3D_BARE_PRIMARY_FD, st);
	}
	r->_errno = ENOENT;
	return -1;
}

extern "C" int _isatty_r (struct _reent *r, int fd)
{
	(void) r;
	return (fd == 0 || fd == 1 || fd == 2) ? 1 : 0;
}

extern "C" int _kill_r (struct _reent *r, int pid, int sig)
{
	(void) pid;
	(void) sig;
	r->_errno = ENOSYS;
	return -1;
}

extern "C" int _getpid_r (struct _reent *r)
{
	(void) r;
	return 1;
}

extern "C" pid_t getpid (void) { return 1; }
extern "C" uid_t getuid (void) { return 0; }
extern "C" uid_t geteuid (void) { return 0; }
extern "C" gid_t getgid (void) { return 0; }
extern "C" gid_t getegid (void) { return 0; }

extern "C" void _exit (int status)
{
	flush_mesa_log_line (LogPanic);
	if (CLogger::Get () != 0)
	{
		CLogger::Get ()->Write (FromMesa, LogPanic, "Mesa called _exit(%d)", status);
	}
	for (;;)
	{
		__asm__ volatile ("wfe");
	}
}

extern "C" void *_sbrk_r (struct _reent *r, ptrdiff_t incr)
{
	(void) incr;
	r->_errno = ENOMEM;
	return (void *) -1;
}

extern "C" int ioctl (int fd, unsigned long request, ...)
{
	va_list ap;
	va_start (ap, request);
	void *arg = va_arg (ap, void *);
	va_end (ap);
	return drmIoctl (fd, request, arg);
}

extern "C" void *mmap (void *addr, size_t length, int prot, int flags, int fd, off_t offset)
{
	return v3d_drm_mmap (addr, length, prot, flags, fd, (int64_t) offset);
}

extern "C" void *mmap64 (void *addr, size_t length, int prot, int flags, int fd, int64_t offset)
{
	return v3d_drm_mmap (addr, length, prot, flags, fd, offset);
}

extern "C" int munmap (void *addr, size_t length)
{
	return v3d_drm_munmap (addr, length);
}

extern "C" int poll (struct pollfd *fds, nfds_t nfds, int timeout)
{
	(void) timeout;
	int ready = 0;
	for (nfds_t i = 0; i < nfds; ++i)
	{
		fds[i].revents = 0;
		if (v3d_drm_is_shim_fd (fds[i].fd))
		{
			fds[i].revents = (short) (fds[i].events & (POLLIN | POLLOUT));
			if (fds[i].revents != 0)
			{
				++ready;
			}
		}
	}
	return ready;
}

extern "C" int fcntl (int fd, int cmd, ...)
{
	va_list ap;
	va_start (ap, cmd);
	int arg = va_arg (ap, int);
	va_end (ap);
	(void) arg;
	if (!v3d_drm_is_shim_fd (fd) && fd != V3D_NULL_FD && fd > 2)
	{
		errno = EBADF;
		return -1;
	}
	switch (cmd)
	{
	case F_DUPFD:
#ifdef F_DUPFD_CLOEXEC
	case F_DUPFD_CLOEXEC:
#endif
		return fd;
	case F_GETFD:
	case F_SETFD:
	case F_GETFL:
	case F_SETFL:
		return 0;
	default:
		return 0;
	}
}

extern "C" int dup (int oldfd)
{
	return oldfd;
}

extern "C" int dup2 (int oldfd, int newfd)
{
	(void) oldfd;
	return newfd;
}

extern "C" ssize_t getline (char **lineptr, size_t *n, FILE *stream)
{
	(void) lineptr;
	(void) n;
	(void) stream;
	return -1;
}

// =========================================================================
// 4. Time & Clocks (backed by Circle 1 MHz CTimer)
// =========================================================================

extern "C" int clock_gettime (clockid_t clockid, struct timespec *tp)
{
	(void) clockid;
	if (tp == 0)
	{
		errno = EINVAL;
		return -1;
	}
	const u64 us = CTimer::GetClockTicks64 ();
	tp->tv_sec  = (time_t) (us / 1000000ULL);
	tp->tv_nsec = (long) ((us % 1000000ULL) * 1000ULL);
	return 0;
}

extern "C" int clock_getres (clockid_t clockid, struct timespec *res)
{
	(void) clockid;
	if (res != 0)
	{
		res->tv_sec  = 0;
		res->tv_nsec = 1000L;
	}
	return 0;
}

extern "C" int _gettimeofday_r (struct _reent *r, struct timeval *tv, void *tz)
{
	(void) r;
	(void) tz;
	if (tv != 0)
	{
		const u64 us = CTimer::GetClockTicks64 ();
		tv->tv_sec  = (time_t) (us / 1000000ULL);
		tv->tv_usec = (suseconds_t) (us % 1000000ULL);
	}
	return 0;
}

extern "C" int nanosleep (const struct timespec *req, struct timespec *rem)
{
	if (req != 0)
	{
		u64 us = (u64) req->tv_sec * 1000000ULL + ((u64) req->tv_nsec + 999ULL) / 1000ULL;
		if (us > 0ULL)
		{
			if (us > 0xFFFFFFFFULL)
			{
				us = 0xFFFFFFFFULL;
			}
			CTimer::SimpleusDelay ((unsigned) us);
		}
	}
	if (rem != 0)
	{
		rem->tv_sec  = 0;
		rem->tv_nsec = 0;
	}
	return 0;
}

extern "C" int clock_nanosleep (clockid_t clockid, int flags,
				const struct timespec *request,
				struct timespec *remain)
{
	if (request == 0)
	{
		return EINVAL;
	}
	if ((flags & TIMER_ABSTIME) != 0)
	{
		struct timespec now;
		clock_gettime (clockid, &now);
		int64_t diff_ns = ((int64_t) request->tv_sec - (int64_t) now.tv_sec) * 1000000000LL +
				  ((int64_t) request->tv_nsec - (int64_t) now.tv_nsec);
		if (diff_ns > 0)
		{
			struct timespec rel;
			rel.tv_sec  = (time_t) (diff_ns / 1000000000LL);
			rel.tv_nsec = (long) (diff_ns % 1000000000LL);
			nanosleep (&rel, remain);
		}
		return 0;
	}
	return nanosleep (request, remain) == 0 ? 0 : errno;
}

extern "C" int usleep (useconds_t usec)
{
	if (usec > 0U)
	{
		CTimer::SimpleusDelay ((unsigned) usec);
	}
	return 0;
}

extern "C" int sched_yield (void)
{
	__asm__ volatile ("yield");
	return 0;
}

// =========================================================================
// 5. System Info, dlfcn, auxv, syscall & socket stubs
// =========================================================================

extern "C" long sysconf (int name)
{
	switch (name)
	{
	case _SC_PAGESIZE:
		return 4096L;
	case _SC_PHYS_PAGES:
	{
		size_t bytes = (CMemorySystem::Get () != 0)
			       ? CMemorySystem::Get ()->GetMemSize ()
			       : (512UL * 1024UL * 1024UL);
		return (long) (bytes / 4096UL);
	}
#ifdef _SC_NPROCESSORS_ONLN
	case _SC_NPROCESSORS_ONLN:
		return 1L;
#endif
#ifdef _SC_NPROCESSORS_CONF
	case _SC_NPROCESSORS_CONF:
		return 1L;
#endif
	default:
		errno = EINVAL;
		return -1L;
	}
}

extern "C" int getpagesize (void)
{
	return 4096;
}

extern "C" void *dlopen (const char *filename, int flags)
{
	(void) filename;
	(void) flags;
	return 0;
}

extern "C" int dlclose (void *handle)
{
	(void) handle;
	return 0;
}

extern "C" void *dlsym (void *handle, const char *symbol)
{
	(void) handle;
	(void) symbol;
	return 0;
}

extern "C" char *dlerror (void)
{
	return (char *) "dlopen unsupported on bare metal";
}

extern "C" int dladdr (const void *addr, Dl_info *info)
{
	(void) addr;
	(void) info;
	return 0;
}

extern "C" unsigned long getauxval (unsigned long type)
{
	(void) type;
	// On AArch64 NEON/ASIMD is mandatory in ARMv8-A; u_cpu_detect already knows AArch64 has ASIMD.
	return 0UL;
}

extern "C" long syscall (long number, ...)
{
	if (number == SYS_gettid)
	{
		return 1L;
	}
	if (number == SYS_kcmp)
	{
		va_list ap;
		va_start (ap, number);
		long pid1 = va_arg (ap, long);
		long pid2 = va_arg (ap, long);
		long type = va_arg (ap, long);
		unsigned long idx1 = va_arg (ap, unsigned long);
		unsigned long idx2 = va_arg (ap, unsigned long);
		va_end (ap);
		(void) pid1;
		(void) pid2;
		(void) type;
		return (idx1 == idx2) ? 0L : (idx1 < idx2 ? 1L : 2L);
	}
	errno = ENOSYS;
	return -1L;
}

extern "C" int eventfd (unsigned int initval, int flags)
{
	(void) initval;
	(void) flags;
	errno = ENOSYS;
	return -1;
}

extern "C" int socket (int d, int t, int p) { (void) d; (void) t; (void) p; errno = ENOSYS; return -1; }
extern "C" int bind (int s, const struct sockaddr *a, socklen_t l) { (void) s; (void) a; (void) l; errno = ENOSYS; return -1; }
extern "C" int listen (int s, int b) { (void) s; (void) b; errno = ENOSYS; return -1; }
extern "C" int accept (int s, struct sockaddr *a, socklen_t *l) { (void) s; (void) a; (void) l; errno = ENOSYS; return -1; }
extern "C" ssize_t recv (int s, void *b, size_t l, int f) { (void) s; (void) b; (void) l; (void) f; errno = ENOSYS; return -1; }
extern "C" ssize_t send (int s, const void *b, size_t l, int f) { (void) s; (void) b; (void) l; (void) f; errno = ENOSYS; return -1; }

// =========================================================================
// 6. Bare-metal POSIX threads (atomic mutexes, rwlocks, once, TLS, barriers)
// =========================================================================

static const uint32_t MTX_RECURSIVE_BIT = 0x80000000U;
static const uint32_t MTX_COUNT_MASK    = 0x7FFFFFFFU;

extern "C" int pthread_mutexattr_init (pthread_mutexattr_t *attr)
{
	if (attr == 0)
	{
		return EINVAL;
	}
	memset (attr, 0, sizeof (*attr));
	attr->is_initialized = 1;
	attr->type           = PTHREAD_MUTEX_NORMAL;
	return 0;
}

extern "C" int pthread_mutexattr_destroy (pthread_mutexattr_t *attr)
{
	(void) attr;
	return 0;
}

extern "C" int pthread_mutexattr_settype (pthread_mutexattr_t *attr, int type)
{
	if (attr == 0)
	{
		return EINVAL;
	}
	attr->type      = type;
	attr->recursive = (type == PTHREAD_MUTEX_RECURSIVE) ? 1 : 0;
	return 0;
}

extern "C" int pthread_mutex_init (pthread_mutex_t *mutex, const pthread_mutexattr_t *attr)
{
	if (mutex == 0)
	{
		return EINVAL;
	}
	uint32_t init = 0U;
	if (attr != 0 && (attr->type == PTHREAD_MUTEX_RECURSIVE || attr->recursive != 0))
	{
		init = MTX_RECURSIVE_BIT;
	}
	__atomic_store_n (mutex, init, __ATOMIC_RELEASE);
	return 0;
}

extern "C" int pthread_mutex_destroy (pthread_mutex_t *mutex)
{
	if (mutex != 0)
	{
		__atomic_store_n (mutex, 0U, __ATOMIC_RELEASE);
	}
	return 0;
}

extern "C" int pthread_mutex_lock (pthread_mutex_t *mutex)
{
	if (mutex == 0)
	{
		return EINVAL;
	}
	// Normalize static PTHREAD_MUTEX_INITIALIZER (0xFFFFFFFF) -> 0.
	uint32_t cur = __atomic_load_n (mutex, __ATOMIC_RELAXED);
	if (cur == 0xFFFFFFFFU)
	{
		uint32_t expected = 0xFFFFFFFFU;
		__atomic_compare_exchange_n (mutex, &expected, 0U, false,
					     __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
		cur = __atomic_load_n (mutex, __ATOMIC_RELAXED);
	}

	if ((cur & MTX_RECURSIVE_BIT) != 0U)
	{
		// Single-threaded bare-metal recursive mutex: increment depth.
		__atomic_fetch_add (mutex, 1U, __ATOMIC_ACQUIRE);
		return 0;
	}

	for (;;)
	{
		uint32_t expected = 0U;
		if (__atomic_compare_exchange_n (mutex, &expected, 1U, false,
						 __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
		{
			return 0;
		}
		__asm__ volatile ("yield");
	}
}

extern "C" int pthread_mutex_trylock (pthread_mutex_t *mutex)
{
	if (mutex == 0)
	{
		return EINVAL;
	}
	uint32_t cur = __atomic_load_n (mutex, __ATOMIC_RELAXED);
	if (cur == 0xFFFFFFFFU)
	{
		uint32_t expected = 0xFFFFFFFFU;
		__atomic_compare_exchange_n (mutex, &expected, 0U, false,
					     __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
		cur = __atomic_load_n (mutex, __ATOMIC_RELAXED);
	}
	if ((cur & MTX_RECURSIVE_BIT) != 0U)
	{
		__atomic_fetch_add (mutex, 1U, __ATOMIC_ACQUIRE);
		return 0;
	}
	uint32_t expected = 0U;
	return __atomic_compare_exchange_n (mutex, &expected, 1U, false,
					    __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)
	       ? 0 : EBUSY;
}

extern "C" int pthread_mutex_unlock (pthread_mutex_t *mutex)
{
	if (mutex == 0)
	{
		return EINVAL;
	}
	uint32_t cur = __atomic_load_n (mutex, __ATOMIC_RELAXED);
	if ((cur & MTX_RECURSIVE_BIT) != 0U)
	{
		if ((cur & MTX_COUNT_MASK) > 0U)
		{
			__atomic_fetch_sub (mutex, 1U, __ATOMIC_RELEASE);
		}
		return 0;
	}
	__atomic_store_n (mutex, 0U, __ATOMIC_RELEASE);
	return 0;
}

extern "C" int pthread_condattr_init (pthread_condattr_t *attr)
{
	if (attr != 0)
	{
		memset (attr, 0, sizeof (*attr));
		attr->is_initialized = 1;
	}
	return 0;
}

extern "C" int pthread_condattr_destroy (pthread_condattr_t *attr) { (void) attr; return 0; }
extern "C" int pthread_condattr_setclock (pthread_condattr_t *attr, clockid_t cid)
{
	if (attr != 0)
	{
		attr->clock = (clock_t) cid;
	}
	return 0;
}

extern "C" int pthread_cond_init (pthread_cond_t *cond, const pthread_condattr_t *attr)
{
	(void) attr;
	if (cond != 0)
	{
		*cond = 0U;
	}
	return 0;
}

extern "C" int pthread_cond_destroy (pthread_cond_t *cond) { (void) cond; return 0; }
extern "C" int pthread_cond_signal (pthread_cond_t *cond) { (void) cond; return 0; }
extern "C" int pthread_cond_broadcast (pthread_cond_t *cond) { (void) cond; return 0; }
extern "C" int pthread_cond_wait (pthread_cond_t *cond, pthread_mutex_t *mutex)
{
	(void) cond;
	(void) mutex;
	return 0;
}
extern "C" int pthread_cond_timedwait (pthread_cond_t *cond, pthread_mutex_t *mutex,
				       const struct timespec *abstime)
{
	(void) cond;
	(void) mutex;
	(void) abstime;
	return ETIMEDOUT;
}

extern "C" int pthread_rwlock_init (pthread_rwlock_t *rwlock, const pthread_rwlockattr_t *attr)
{
	(void) attr;
	if (rwlock != 0)
	{
		*rwlock = 0U;
	}
	return 0;
}
extern "C" int pthread_rwlock_destroy (pthread_rwlock_t *rwlock) { (void) rwlock; return 0; }
extern "C" int pthread_rwlock_rdlock (pthread_rwlock_t *rwlock) { (void) rwlock; return 0; }
extern "C" int pthread_rwlock_wrlock (pthread_rwlock_t *rwlock) { (void) rwlock; return 0; }
extern "C" int pthread_rwlock_tryrdlock (pthread_rwlock_t *rwlock) { (void) rwlock; return 0; }
extern "C" int pthread_rwlock_trywrlock (pthread_rwlock_t *rwlock) { (void) rwlock; return 0; }
extern "C" int pthread_rwlock_unlock (pthread_rwlock_t *rwlock) { (void) rwlock; return 0; }

extern "C" int pthread_once (pthread_once_t *once_control, void (*init_routine) (void))
{
	if (once_control == 0 || init_routine == 0)
	{
		return EINVAL;
	}
	if (__atomic_load_n (&once_control->init_executed, __ATOMIC_ACQUIRE) == 2)
	{
		return 0;
	}
	int expected = 0;
	if (__atomic_compare_exchange_n (&once_control->init_executed, &expected, 1, false,
					 __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
	{
		init_routine ();
		__atomic_store_n (&once_control->init_executed, 2, __ATOMIC_RELEASE);
	}
	else
	{
		while (__atomic_load_n (&once_control->init_executed, __ATOMIC_ACQUIRE) != 2)
		{
			__asm__ volatile ("yield");
		}
	}
	return 0;
}

static const unsigned V3D_MAX_TLS_KEYS = 64U;
static uint8_t s_TlsUsed[V3D_MAX_TLS_KEYS];
static void   *s_TlsValues[V3D_MAX_TLS_KEYS];

extern "C" int pthread_key_create (pthread_key_t *key, void (*destructor) (void *))
{
	(void) destructor;
	if (key == 0)
	{
		return EINVAL;
	}
	for (unsigned i = 0U; i < V3D_MAX_TLS_KEYS; ++i)
	{
		if (!s_TlsUsed[i])
		{
			s_TlsUsed[i]   = 1U;
			s_TlsValues[i] = 0;
			*key = (pthread_key_t) i;
			return 0;
		}
	}
	return EAGAIN;
}

extern "C" int pthread_key_delete (pthread_key_t key)
{
	if (key >= V3D_MAX_TLS_KEYS)
	{
		return EINVAL;
	}
	s_TlsUsed[key]   = 0U;
	s_TlsValues[key] = 0;
	return 0;
}

extern "C" void *pthread_getspecific (pthread_key_t key)
{
	return (key < V3D_MAX_TLS_KEYS && s_TlsUsed[key]) ? s_TlsValues[key] : 0;
}

extern "C" int pthread_setspecific (pthread_key_t key, const void *value)
{
	if (key >= V3D_MAX_TLS_KEYS || !s_TlsUsed[key])
	{
		return EINVAL;
	}
	s_TlsValues[key] = (void *) value;
	return 0;
}

extern "C" int pthread_barrier_init (pthread_barrier_t *barrier,
				     const pthread_barrierattr_t *attr,
				     unsigned count)
{
	(void) attr;
	if (barrier == 0 || count == 0U)
	{
		return EINVAL;
	}
	*barrier = count;
	return 0;
}

extern "C" int pthread_barrier_destroy (pthread_barrier_t *barrier) { (void) barrier; return 0; }
extern "C" int pthread_barrier_wait (pthread_barrier_t *barrier)
{
	(void) barrier;
	return PTHREAD_BARRIER_SERIAL_THREAD;
}

extern "C" pthread_t pthread_self (void) { return (pthread_t) 1; }
extern "C" int pthread_equal (pthread_t t1, pthread_t t2) { return t1 == t2; }
extern "C" int pthread_attr_init (pthread_attr_t *attr) { (void) attr; return 0; }
extern "C" int pthread_attr_destroy (pthread_attr_t *attr) { (void) attr; return 0; }
extern "C" int pthread_attr_setstacksize (pthread_attr_t *attr, size_t sz) { (void) attr; (void) sz; return 0; }
extern "C" int pthread_create (pthread_t *thread, const pthread_attr_t *attr,
			       void *(*start_routine) (void *), void *arg)
{
	(void) thread;
	(void) attr;
	(void) start_routine;
	(void) arg;
	return EAGAIN;
}
extern "C" int pthread_join (pthread_t thread, void **retval) { (void) thread; (void) retval; return 0; }
extern "C" int pthread_detach (pthread_t thread) { (void) thread; return 0; }
extern "C" int pthread_sigmask (int how, const sigset_t *set, sigset_t *oldset)
{
	(void) how;
	(void) set;
	(void) oldset;
	return 0;
}
extern "C" int pthread_setname_np (pthread_t thread, const char *name)
{
	(void) thread;
	(void) name;
	return 0;
}

extern "C" int pthread_cancel (pthread_t thread) { (void) thread; return 0; }
extern "C" int pthread_setcanceltype (int type, int *oldtype)
{
	if (oldtype != 0)
	{
		*oldtype = type;
	}
	return 0;
}

extern "C" ssize_t readlink (const char *pathname, char *buf, size_t bufsiz)
{
	(void) pathname;
	(void) buf;
	(void) bufsiz;
	errno = ENOSYS;
	return -1;
}

extern "C" int access (const char *pathname, int mode)
{
	(void) pathname;
	(void) mode;
	errno = ENOENT;
	return -1;
}

extern "C" int _unlink (const char *pathname)
{
	(void) pathname;
	errno = ENOSYS;
	return -1;
}

extern "C" void _fini (void)
{
}

// Minimal POSIX regex stubs (used only by Mesa DRI_CONF app-name regex matching).
extern "C" int regcomp (void *preg, const char *regex, int cflags)
{
	(void) preg;
	(void) regex;
	(void) cflags;
	return 1;
}
extern "C" int regexec (const void *preg, const char *string, size_t nmatch, void *pmatch, int eflags)
{
	(void) preg;
	(void) string;
	(void) nmatch;
	(void) pmatch;
	(void) eflags;
	return 1;
}
extern "C" void regfree (void *preg)
{
	(void) preg;
}

extern "C" int sched_getcpu (void)
{
	return 0;
}

extern "C" int setpriority (int which, unsigned int who, int prio)
{
	(void) which;
	(void) who;
	(void) prio;
	return 0;
}

extern "C" int pthread_setschedparam (pthread_t thread, int policy, const struct sched_param *param)
{
	(void) thread;
	(void) policy;
	(void) param;
	return 0;
}

extern "C" int _isatty (int fd)
{
	return (fd == 1 || fd == 2) ? 1 : 0;
}

// =========================================================================
// Additional POSIX / Linux stubs referenced by unused Mesa utility modules
// (mesa_cache_db, os_file_notify, anon_file, driver_ddebug, threads_posix).
// Needed when linking Mesa static archives with --whole-archive and
// GC_SECTIONS=0.
// =========================================================================

extern "C" int mkdir (const char *pathname, mode_t mode)
{
	(void) pathname;
	(void) mode;
	errno = ENOSYS;
	return -1;
}

extern "C" int flock (int fd, int operation)
{
	(void) fd;
	(void) operation;
	errno = ENOSYS;
	return -1;
}

extern "C" int ftruncate (int fd, off_t length)
{
	(void) fd;
	(void) length;
	errno = ENOSYS;
	return -1;
}

extern "C" int inotify_init1 (int flags)
{
	(void) flags;
	errno = ENOSYS;
	return -1;
}

extern "C" int inotify_add_watch (int fd, const char *pathname, uint32_t mask)
{
	(void) fd;
	(void) pathname;
	(void) mask;
	errno = ENOSYS;
	return -1;
}

extern "C" int inotify_rm_watch (int fd, int wd)
{
	(void) fd;
	(void) wd;
	errno = ENOSYS;
	return -1;
}

extern "C" int eventfd_read (int fd, eventfd_t *value)
{
	(void) fd;
	(void) value;
	errno = ENOSYS;
	return -1;
}

extern "C" int eventfd_write (int fd, eventfd_t value)
{
	(void) fd;
	(void) value;
	errno = ENOSYS;
	return -1;
}

extern "C" FILE *popen (const char *command, const char *type)
{
	(void) command;
	(void) type;
	errno = ENOSYS;
	return 0;
}

extern "C" int pclose (FILE *stream)
{
	(void) stream;
	errno = ENOSYS;
	return -1;
}

extern "C" void sync (void)
{
}

extern "C" int pthread_getcpuclockid (pthread_t thread, clockid_t *clock_id)
{
	(void) thread;
	if (clock_id != 0)
	{
		*clock_id = CLOCK_MONOTONIC;
	}
	return 0;
}

extern "C" int pthread_mutex_timedlock (pthread_mutex_t *mutex,
					const struct timespec *abstime)
{
	(void) abstime;
	return pthread_mutex_lock (mutex);
}

extern "C" void pthread_exit (void *value_ptr)
{
	(void) value_ptr;
	for (;;)
	{
		__asm__ volatile ("wfe");
	}
}
