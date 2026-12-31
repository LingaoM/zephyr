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

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#if defined(NSI_CORO_SIGLONGJMP)
#undef _FORTIFY_SOURCE
#endif
#include <errno.h>
#include <fenv.h>
#include <stdint.h>
#if !defined(NSI_GUEST_STACK)
#include <sys/mman.h>
#include <unistd.h>
#endif
#include "nsi_coro.h"
#include "nsi_async_irq.h"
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

static void start_coro(void *arg)
{
	struct nsi_coro *coro = arg;

	if (__cxa_get_globals != NULL) {
		*__cxa_get_globals() = (struct cxa_eh_globals){0};
	}
#if defined(NSI_CORO_SIGLONGJMP)
	/* setcontext() has consumed the shared bootstrap context. */
	nsi_preempt_enable();
#endif
	coro->entry(coro->arg);
	nsi_print_error_and_exit("%s: The coroutine's entry function returned\n", __func__);
}

static void start(int high, int low)
{
	start_coro((void *)(uintptr_t)(((uint64_t)(uint32_t)high << 32) | (uint32_t)low));
}

static void prepare_context(ucontext_t *context, struct nsi_coro *coro)
{
	uint64_t self = (uintptr_t)coro;
	int saved_errno = errno;

	if (getcontext(context) != 0) {
		nsi_print_error_and_exit("%s: Cannot get coroutine context\n", __func__);
	}
	context->uc_link = NULL;
	context->uc_stack.ss_sp = coro->stack;
	context->uc_stack.ss_size = coro->stack_size;
	context->uc_stack.ss_flags = 0;
	/* makecontext() passes int arguments only */
	errno = 0;
	makecontext(context, (void (*)(void))start, 2, (int)(self >> 32), (int)self);
	if (errno != 0) {
		nsi_print_error_and_exit("%s: Cannot initialize coroutine context\n", __func__);
	}
	errno = saved_errno;
}

void nsi_coro_init_on_stack(struct nsi_coro *coro, void *stack, size_t size,
			   void (*entry)(void *arg), void *arg)
{
	if (stack == NULL || size < 32U || size > UINTPTR_MAX - (uintptr_t)stack) {
		nsi_print_error_and_exit("%s: Invalid coroutine stack range\n", __func__);
	}

	coro->stack = stack;
	coro->stack_size = size;
	coro->entry = entry;
	coro->arg = arg;

#if defined(NSI_CORO_SIGLONGJMP)
	coro->resumable = false;
#else
	prepare_context(&coro->context, coro);
#endif
}

#if !defined(NSI_GUEST_STACK)
void nsi_coro_create(struct nsi_coro *coro, void (*entry)(void *arg), void *arg)
{
	/* The lowest page is a guard. */
	void *stack = mmap(NULL, NSI_CORO_STACK_SIZE, PROT_READ | PROT_WRITE,
			   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);

	if (stack == MAP_FAILED || mprotect(stack, sysconf(_SC_PAGESIZE), PROT_NONE) != 0) {
		nsi_print_error_and_exit("%s: Cannot map a coroutine stack\n", __func__);
	}
	nsi_coro_init_on_stack(coro, stack, NSI_CORO_STACK_SIZE, entry, arg);
}

void nsi_coro_free(struct nsi_coro *coro)
{
	munmap(coro->stack, coro->stack_size);
}
#endif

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

		/* A single native CPU starts one coroutine at a time. Keep
		 * asynchronous IRQs deferred until start_coro() takes over.
		 */
#if NSI_N_CPUS == 1
		static ucontext_t bootstrap;
#else
		static _Thread_local ucontext_t bootstrap;
#endif

		nsi_preempt_disable();
		prepare_context(&bootstrap, to);
		setcontext(&bootstrap);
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
