/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Xiaomi Corporation
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include "nsi_async_internal.h"
#include "nsi_coro.h"
#include "nsi_tracing.h"

static pthread_t cpu_thread;

static void handle_irq(int signo)
{
	int saved = errno;

	(void)signo;
	if (nsi_async_latch_tick()) {
		nsi_async_dispatch_signal();
	}
	errno = saved;
}

int nsi_async_backend_init(int signo, struct sigaction *action)
{
	(void)signo;
	cpu_thread = pthread_self();
	action->sa_handler = handle_irq;
	/* A different coroutine can run before this handler returns. */
	action->sa_flags = SA_NODEFER;
	return 0;
}

void nsi_async_backend_cleanup(void)
{
}

int nsi_async_backend_notify(int signo)
{
	/* Local producers can defer delivery until the next enable. */
	if (pthread_equal(pthread_self(), cpu_thread) && !nsi_async_preemptible()) {
		return 0;
	}
	return -pthread_kill(cpu_thread, signo);
}

/* A host call always returns to the coroutine that issued it. */
void nsi_async_host_enter(void)
{
	nsi_preempt_disable();
}

void nsi_async_host_leave(void)
{
	nsi_preempt_enable();
}

void nsi_async_suspend_dispatch(struct nsi_coro *from)
{
	from->suspended_dispatch = nsi_async_suspend();
}

void nsi_async_resume_dispatch(struct nsi_coro *from)
{
	nsi_async_resume(from->suspended_dispatch);
	from->suspended_dispatch = DISPATCH_NONE;
}

void nsi_async_check_abort(const struct nsi_coro *thread)
{
	if (thread->suspended_dispatch == DISPATCH_SIGNAL) {
		nsi_print_error_and_exit("Cannot abort a coroutine with a suspended "
					 "signal handler\n");
	}
}
