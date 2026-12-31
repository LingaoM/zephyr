/*
 * Copyright (c) 2026 Raúl Hernández López
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Stackful coroutines: execution contexts with their own stack. One runs only when another
 * switches to it, on that one's host thread, until it switches to another itself.
 */
#ifndef NSI_COMMON_CORO_NSI_CORO_H
#define NSI_COMMON_CORO_NSI_CORO_H

#include <setjmp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <ucontext.h>

/* As a host thread's. It is only reserved: the host commits the pages that are used. */
#define NSI_CORO_STACK_SIZE (8 * 1024 * 1024)

struct nsi_coro {
#if defined(NSI_CORO_SIGLONGJMP)
	ucontext_t context; /* Where it starts */
	sigjmp_buf env;     /* Where it resumes, while it is switched out */
	bool resumable;     /* It has run: resume it. Otherwise, start it */
#else
	ucontext_t context; /* Where it resumes, while it is switched out */
#endif
#ifdef NSI_ASYNC_IRQ
	unsigned char suspended_dispatch;
#endif
	void *stack;
	size_t stack_size;
	void (*entry)(void *arg);
	void *arg;
};

/* NCT holds the switch guard across both calls. A suspended signal
 * handler must return on its own stack before that stack can be freed.
 */
#ifdef NSI_ASYNC_IRQ
void nsi_async_suspend_dispatch(struct nsi_coro *from);
void nsi_async_resume_dispatch(struct nsi_coro *from);
void nsi_async_check_abort(const struct nsi_coro *thread);
#else
static inline void nsi_async_suspend_dispatch(struct nsi_coro *from)
{
	(void)from;
}

static inline void nsi_async_resume_dispatch(struct nsi_coro *from)
{
	(void)from;
}

static inline void nsi_async_check_abort(const struct nsi_coro *thread)
{
	(void)thread;
}
#endif

/* Give <coro> a stack. The first switch to it calls <entry>, which must not return. */
void nsi_coro_create(struct nsi_coro *coro, void (*entry)(void *arg), void *arg);
void nsi_coro_init_on_stack(struct nsi_coro *coro, void *stack, size_t size,
			   void (*entry)(void *arg), void *arg);

#if defined(NSI_GUEST_STACK)
struct nsi_coro *nsi_coro_boot_context(void);
#endif

/* Free the stack of a coroutine which is not running. */
void nsi_coro_free(struct nsi_coro *coro);

/*
 * Suspend the running code, saving where it resumes in <from>, and resume <to>.
 * <from> needs no nsi_coro_create(): it can be the host thread's own context.
 */
void nsi_coro_switch(struct nsi_coro *from, struct nsi_coro *to);

#endif /* NSI_COMMON_CORO_NSI_CORO_H */
