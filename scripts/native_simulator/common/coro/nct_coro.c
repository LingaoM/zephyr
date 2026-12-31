/*
 * Copyright (c) 2026 Raúl Hernández López
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Native simulator CPU threading emulation with coroutines, instead of nct.c's host threads.
 *
 * nct.c gives each embedded thread a host thread, and lets only one of them run: it wakes
 * the next one with a semaphore, and blocks the previous one. So the host's scheduler takes
 * part in every embedded context switch.
 *
 * Here each embedded thread is a coroutine on the host thread which runs the embedded CPU,
 * and a context switch is a switch of stack and registers in that host thread.
 * The embedded OS decides which thread runs, as before.
 *
 * What differs from nct.c:
 *  - A debugger sees one host thread. It shows the embedded thread which is running, not the
 *    others.
 *  - All embedded threads share the host thread's thread-local storage. Only errno and the
 *    C++ exception state are saved and restored on context switches.
 *  - Tools which follow the stack of each host thread (sanitizers, Valgrind) need to be told
 *    about each switch. This code does not tell them.
 */

#include <limits.h>
#include <stdlib.h>
#include "nct_if.h"
#include "nsi_coro.h"
#include "nsi_async_irq.h"
#include "nsi_tracing.h"
#if defined(NSI_GUEST_STACK)
#include "nct_coro_if.h"
#include "posix_guest_stack.h"
#include "nsi_guest_stack.h"
#endif

struct nct_slot {
	struct nsi_coro *thread;
	int id;
};

struct nct {
	void (*entry)(void *payload);
	struct nct_slot *threads;
	int n_threads;
	int next_id;
	struct nsi_coro *running;
#if !defined(NSI_GUEST_STACK)
	struct nsi_coro boot;      /* Whoever starts the first thread. Never resumed */
#endif
	struct nsi_coro *zombie;   /* Aborted while running. Freed once another one runs */
};

static void *nct_alloc(void *old, size_t size)
{
	void *new = realloc(old, size);

	if (new == NULL) {
		nsi_print_error_and_exit("%s: Can't allocate memory\n", __func__);
	}
	return new;
}

static void nct_free(void *arg)
{
	struct nsi_coro *thread = arg;

#if !defined(NSI_GUEST_STACK)
	nsi_coro_free(thread);
#endif
	free(thread);
}

#if defined(NSI_ASYNC_IRQ) || defined(NSI_GUEST_STACK)
/* The first thread inherits the boot guard. Subsequent threads inherit
 * the guard taken by nct_swap_threads(), including on first activation.
 */
static void (*thread_entry)(void *payload);

static void start_thread(void *payload)
{
#if defined(NSI_GUEST_STACK)
	nsi_coro_prepare_irq();
#endif
	nsi_preempt_enable();
	thread_entry(payload);
}
#endif

static void nct_switch_to(struct nct *this, struct nsi_coro *to)
{
	struct nsi_coro *from = this->running;

	nsi_async_suspend_dispatch(from);
	this->running = to;
	nsi_coro_switch(from, to);
	nsi_async_resume_dispatch(from);

	/* Resumed, so this is not running on the stack of a thread which aborted itself */
	if (this->zombie != NULL) {
#if defined(NSI_GUEST_STACK)
		posix_call_on_host_stack(nct_free, this->zombie);
#else
		nct_free(this->zombie);
#endif
		this->zombie = NULL;
	}
	nsi_preempt_enable();
}

/*
 * Initialize an instance of the threading emulator.
 * <fptr> is what each new thread runs, with the payload of nct_new_thread().
 */
void *nct_init(void (*fptr)(void *))
{
	struct nct *this = nct_alloc(NULL, sizeof(*this));

#if defined(NSI_ASYNC_IRQ) || defined(NSI_GUEST_STACK)
	thread_entry = fptr;
	fptr = start_thread;
#endif
	*this = (struct nct){.entry = fptr};
#if !defined(NSI_GUEST_STACK)
	this->running = &this->boot;
#endif
	return this;
}

void nct_clean_up(void *this_arg)
{
#if defined(NSI_GUEST_STACK)
	struct nct *this = this_arg;

	if (this == NULL) {
		return;
	}

	for (int i = 0; i < this->n_threads; i++) {
		if (this->threads[i].thread != NULL) {
			nct_free(this->threads[i].thread);
		}
	}
	if (this->zombie != NULL) {
		nct_free(this->zombie);
	}
	free(this->threads);
	free(this);
#else
	/* Cleanup may run on a coroutine stack. Process exit will release it. */
	(void)this_arg;
#endif
}

static int nct_add_thread(struct nct *this, struct nsi_coro *thread)
{
	int slot = 0;

#ifdef NSI_ASYNC_IRQ
	thread->suspended_dispatch = 0;
#endif

	if (this->next_id == INT_MAX) {
		nsi_print_error_and_exit("%s: Coroutine thread ID exhausted\n", __func__);
	}

	/* Reuse an aborted thread's slot while keeping the diagnostic ID unique. */
	while (slot < this->n_threads && this->threads[slot].thread != NULL) {
		slot++;
	}
	if (slot == this->n_threads) {
		this->threads = nct_alloc(this->threads, ((size_t)slot + 1U) * sizeof(*this->threads));
		this->n_threads++;
	}
	this->threads[slot] = (struct nct_slot){.thread = thread, .id = this->next_id++};
	return slot;
}

#if defined(NSI_GUEST_STACK)
int nct_new_thread_on_stack(void *this_arg, void *payload, void *stack, size_t size)
{
	struct nct *this = this_arg;
	struct nsi_coro *thread = nct_alloc(NULL, sizeof(*thread));

	nsi_coro_init_on_stack(thread, stack, size, this->entry, payload);
	return nct_add_thread(this, thread);
}
#else
/* Create a thread, which runs when it is first swapped to. Return its index. */
int nct_new_thread(void *this_arg, void *payload)
{
	struct nct *this = this_arg;
	struct nsi_coro *thread = nct_alloc(NULL, sizeof(*thread));

	nsi_coro_create(thread, this->entry, payload);
	return nct_add_thread(this, thread);
}
#endif

/* Let the first embedded thread run. The caller's context is abandoned: this never returns. */
void nct_first_thread_start(void *this_arg, int next_allowed_thread_nbr)
{
	struct nct *this = this_arg;

#if defined(NSI_GUEST_STACK)
	this->running = nsi_stack_current()->guest;
#endif
	nct_switch_to(this, this->threads[next_allowed_thread_nbr].thread);
}

/*
 * Let <next_allowed_thread_nbr> run instead of the calling thread, which resumes (this
 * returns) when another thread swaps back to it.
 */
void nct_swap_threads(void *this_arg, int next_allowed_thread_nbr)
{
	struct nct *this = this_arg;
	struct nsi_coro *next = this->threads[next_allowed_thread_nbr].thread;

	if (next != this->running) {
		nsi_preempt_disable();
		nct_switch_to(this, next);
	}
}

/*
 * Abort a thread. If it is the calling thread, it continues until it swaps to another, and
 * never resumes.
 */
void nct_abort_thread(void *this_arg, int thread_idx)
{
	struct nct *this = this_arg;
	struct nsi_coro *thread = this->threads[thread_idx].thread;

	if (thread == NULL) {
		return;
	}
	nsi_async_check_abort(thread);
	this->threads[thread_idx].thread = NULL;

	if (thread != this->running) {
		nct_free(thread);
		return;
	}
	if (this->zombie != NULL) { /* It started a thread which never swapped back */
		nct_free(this->zombie);
	}
	this->zombie = thread;
}

int nct_get_unique_thread_id(void *this_arg, int thread_idx)
{
	struct nct *this = this_arg;

	return this->threads[thread_idx].id;
}

/* Coroutines have no name that a host tool could show */
int nct_thread_name_set(void *this_arg, int thread_idx, const char *str)
{
	(void)this_arg;
	(void)thread_idx;
	(void)str;

	return 0;
}

void nct_get_thread_stack(void *this_arg, int thread_idx, void **stack_addr,
			  unsigned long *stack_size)
{
	struct nct *this = this_arg;
	struct nsi_coro *thread = this->threads[thread_idx].thread;

	*stack_addr = thread->stack;
	*stack_size = thread->stack_size;
}
