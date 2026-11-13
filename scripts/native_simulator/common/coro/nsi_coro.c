/*
 * Copyright (c) 2026 Raúl Hernández López
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Stackful coroutines with the host C library's ucontext: it knows the host's ABI, and
 * which registers and state a context switch must save.
 */

#define _GNU_SOURCE
#include <errno.h>
#include <stdint.h>
#include <sys/mman.h>
#include <unistd.h>
#include "nsi_coro.h"
#include "nsi_tracing.h"

/*
 * swapcontext() switches what the CPU holds. errno and the C++ runtime's exception state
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

	if (swapcontext(&from->context, &to->context) != 0) {
		nsi_print_error_and_exit("%s: swapcontext() failed\n", __func__);
	}

	if (__cxa_get_globals != NULL) {
		*__cxa_get_globals() = saved_eh;
	}
	errno = saved_errno;
}
