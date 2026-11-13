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

#include <stdlib.h>
#include "nct_if.h"
#include "nsi_coro.h"
#include "nsi_tracing.h"

struct nct {
	void (*entry)(void *payload);
	struct nsi_coro **threads; /* By thread index. NULL once aborted */
	int n_threads;
	struct nsi_coro *running;
	struct nsi_coro boot;      /* Whoever starts the first thread. Never resumed */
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

static void nct_free(struct nsi_coro *thread)
{
	nsi_coro_free(thread);
	free(thread);
}

static void nct_switch_to(struct nct *this, struct nsi_coro *to)
{
	struct nsi_coro *from = this->running;

	this->running = to;
	nsi_coro_switch(from, to);

	/* Resumed, so this is not running on the stack of a thread which aborted itself */
	if (this->zombie != NULL) {
		nct_free(this->zombie);
		this->zombie = NULL;
	}
}

/*
 * Initialize an instance of the threading emulator.
 * <fptr> is what each new thread runs, with the payload of nct_new_thread().
 */
void *nct_init(void (*fptr)(void *))
{
	struct nct *this = nct_alloc(NULL, sizeof(*this));

	*this = (struct nct){.entry = fptr};
	this->running = &this->boot;
	return this;
}

/*
 * The host frees the stacks when the process exits. They cannot be freed here: this may
 * be running on one of them, or the host thread of the CPU may be blocked on one.
 */
void nct_clean_up(void *this_arg)
{
	(void)this_arg;
}

/* Create a thread, which runs when it is first swapped to. Return its index. */
int nct_new_thread(void *this_arg, void *payload)
{
	struct nct *this = this_arg;
	struct nsi_coro *thread = nct_alloc(NULL, sizeof(*thread));

	nsi_coro_create(thread, this->entry, payload);
	this->threads = nct_alloc(this->threads, (this->n_threads + 1) * sizeof(*this->threads));
	this->threads[this->n_threads] = thread;
	return this->n_threads++;
}

/* Let the first embedded thread run. The caller's context is abandoned: this never returns. */
void nct_first_thread_start(void *this_arg, int next_allowed_thread_nbr)
{
	struct nct *this = this_arg;

	nct_switch_to(this, this->threads[next_allowed_thread_nbr]);
}

/*
 * Let <next_allowed_thread_nbr> run instead of the calling thread, which resumes (this
 * returns) when another thread swaps back to it.
 */
void nct_swap_threads(void *this_arg, int next_allowed_thread_nbr)
{
	struct nct *this = this_arg;
	struct nsi_coro *next = this->threads[next_allowed_thread_nbr];

	if (next != this->running) {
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
	struct nsi_coro *thread = this->threads[thread_idx];

	if (thread == NULL) {
		return;
	}
	this->threads[thread_idx] = NULL;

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
	(void)this_arg;

	return thread_idx;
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

	*stack_addr = this->threads[thread_idx]->stack;
	*stack_size = NSI_CORO_STACK_SIZE;
}
