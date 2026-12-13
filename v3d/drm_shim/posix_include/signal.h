#ifndef _V3D_POSIX_SIGNAL_H_
#define _V3D_POSIX_SIGNAL_H_

#define sigaction _newlib_sigaction
#include_next <signal.h>
#undef sigaction

#ifdef __cplusplus
extern "C" {
#endif

#ifndef SA_SIGINFO
#define SA_SIGINFO 0x00000004
#endif

struct sigaction {
	union {
		void (*sa_handler)(int);
		void (*sa_sigaction)(int, siginfo_t *, void *);
	};
	sigset_t sa_mask;
	int sa_flags;
};

static inline int sigaction(int signum, const struct sigaction *act,
			    struct sigaction *oldact)
{
	(void)signum;
	(void)act;
	if (oldact != NULL) {
		oldact->sa_handler = SIG_DFL;
		oldact->sa_flags = 0;
	}
	return 0;
}

#ifdef __cplusplus
}
#endif

#endif /* _V3D_POSIX_SIGNAL_H_ */
