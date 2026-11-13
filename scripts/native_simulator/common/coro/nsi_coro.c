/*
 * Copyright (c) 2026 Raúl Hernández López
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Stackful coroutines with the host C library's ucontext: it knows the host's ABI, and
 * which registers and state a context switch must save.
 *
 * By default each switch is a swapcontext(). That also saves and restores the signal mask,
 * with a system call, and (in glibc) the floating point environment.
 *
 * With NSI_CORO_SIGLONGJMP, ucontext only starts each coroutine, and each later switch is a
 * sigsetjmp() and a siglongjmp() which leave the signal mask alone: no system call.
 * QEMU's coroutines do the same. But:
 *  - No standard defines a longjmp() to another stack. C libraries just restore the saved
 *    registers. glibc's fortified longjmp() checks the stack, and refuses: this file must
 *    be built without _FORTIFY_SOURCE.
 *  - They do not save the floating point environment (rounding mode, exception flags and
 *    traps). All coroutines share it, unless NSI_CORO_FP_ENV is defined. Then
 *    nsi_coro_switch() saves and restores it, which costs time.
 */

#define _GNU_SOURCE
#if defined(NSI_CORO_SIGLONGJMP)
#undef _FORTIFY_SOURCE
#endif
#include <errno.h>
#include <fenv.h>
#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>
#include "nsi_coro.h"
#include "nsi_tracing.h"

/*
 * A switch changes what the CPU holds. errno and the C++ runtime's exception state
 * (if one is linked) are instead thread-local data of the host thread, which all its
 * coroutines share: nsi_coro_switch() keeps each coroutine's own.
 */
struct cxa_eh_globals {
	void *caught_exceptions;
	unsigned int uncaught_exceptions;
};
struct cxa_eh_globals *__cxa_get_globals(void) __attribute__((weak));

static void start(unsigned int high, unsigned int low)
{
	struct nsi_coro *coro = (struct nsi_coro *)(uintptr_t)(((uint64_t)high << 32) | low);

	if (__cxa_get_globals != NULL) {
		*__cxa_get_globals() = (struct cxa_eh_globals){0};
	}
	coro->entry(coro->arg);
	nsi_print_error_and_exit("%s: The coroutine's entry function returned\n", __func__);
}

void nsi_coro_create(struct nsi_coro *coro, void (*entry)(void *arg), void *arg)
{
	uint64_t self = (uintptr_t)coro;

	/* The lowest page is a guard: a stack overflow faults instead of corrupting memory */
	coro->stack = mmap(NULL, NSI_CORO_STACK_SIZE, PROT_READ | PROT_WRITE,
			   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	if ((coro->stack == MAP_FAILED) ||
	    (mprotect(coro->stack, sysconf(_SC_PAGESIZE), PROT_NONE) != 0) ||
	    (getcontext(&coro->context) != 0)) {
		nsi_print_error_and_exit("%s: Cannot create a coroutine\n", __func__);
	}
	coro->entry = entry;
	coro->arg = arg;
	coro->context.uc_link = NULL;
	coro->context.uc_stack.ss_sp = coro->stack;
	coro->context.uc_stack.ss_size = NSI_CORO_STACK_SIZE;
	/* makecontext() passes int arguments only */
	makecontext(&coro->context, (void (*)(void))start, 2, (unsigned int)(self >> 32),
		    (unsigned int)self);
#if defined(NSI_CORO_SIGLONGJMP)
	coro->resumable = false;
#endif
}

void nsi_coro_free(struct nsi_coro *coro)
{
	munmap(coro->stack, NSI_CORO_STACK_SIZE);
}

void nsi_coro_switch(struct nsi_coro *from, struct nsi_coro *to)
{
	/* These locals are on this coroutine's stack until it resumes */
	int saved_errno = errno;
	struct cxa_eh_globals saved_eh = {0};

	if (__cxa_get_globals != NULL) {
		saved_eh = *__cxa_get_globals();
	}

#if defined(NSI_CORO_SIGLONGJMP)
#if defined(NSI_CORO_FP_ENV)
	fenv_t saved_fp_env;

	fegetenv(&saved_fp_env);
#endif
	from->resumable = true;
	if (sigsetjmp(from->env, 0) == 0) {
		if (to->resumable) {
			siglongjmp(to->env, 1);
		}
		setcontext(&to->context);
		nsi_print_error_and_exit("%s: setcontext() failed\n", __func__);
	}
#if defined(NSI_CORO_FP_ENV)
	fesetenv(&saved_fp_env);
#endif
#else
	if (swapcontext(&from->context, &to->context) != 0) {
		nsi_print_error_and_exit("%s: swapcontext() failed\n", __func__);
	}
#endif

	if (__cxa_get_globals != NULL) {
		*__cxa_get_globals() = saved_eh;
	}
	errno = saved_errno;
}
