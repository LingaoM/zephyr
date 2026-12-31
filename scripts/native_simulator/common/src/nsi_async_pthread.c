/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Xiaomi Corporation
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <signal.h>
#include <stdlib.h>
#include "nsi_async_internal.h"
#include "nsi_async_pthread.h"
#include "nsi_safe_call.h"

static pthread_t cpu_thread;
static int irq_signal;

/* The timer targets the persistent hardware thread. It can only signal
 * a worker while holding the published target. A worker withdrawing the
 * target waits for a concurrent send before detaching or giving up the CPU.
 */
enum relay_state {
	PARKED,
	READY,
	SENDING,
};

static unsigned int relay;
static pthread_t worker;
static sem_t sent;
static sigset_t irq_set;
static unsigned int on_host;

static void notify_worker(void)
{
	unsigned int expected = READY;
	int ret;

	if (!__atomic_compare_exchange_n(&relay, &expected, SENDING, false,
					 __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
		return;
	}
	ret = pthread_kill(worker, irq_signal);

	expected = SENDING;
	if (!__atomic_compare_exchange_n(&relay, &expected, READY, false,
					 __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
		if (sem_post(&sent) != 0) {
			_Exit(EXIT_FAILURE);
		}
	}
	if (ret != 0) {
		_Exit(EXIT_FAILURE);
	}
}

static void handle_irq(int signo)
{
	int saved = errno;

	(void)signo;
	if (pthread_equal(pthread_self(), cpu_thread)) {
		if (nsi_async_latch_tick()) {
			notify_worker();
		}
	} else {
		nsi_async_dispatch_signal();
	}
	errno = saved;
}

int nsi_async_backend_init(int signo, struct sigaction *action)
{
	if (sem_init(&sent, 0, 0) < 0) {
		return -errno;
	}
	sigemptyset(&irq_set);
	sigaddset(&irq_set, signo);
	cpu_thread = pthread_self();
	irq_signal = signo;
	action->sa_handler = handle_irq;
	return 0;
}

void nsi_async_backend_cleanup(void)
{
	sem_destroy(&sent);
	irq_signal = 0;
}

int nsi_async_backend_notify(int signo)
{
	return -pthread_kill(cpu_thread, signo);
}

void nsi_async_host_enter(void)
{
	nsi_preempt_disable();
	on_host++;
}

void nsi_async_host_leave(void)
{
	on_host--;
	nsi_preempt_enable();
}

void nsi_async_worker_start(void)
{
	struct sched_param param;
	int policy;

	if (irq_signal == 0) {
		nsi_print_error_and_exit("Start asynchronous IRQ delivery before boot\n");
	}

	/* A spinning FIFO worker would otherwise starve the hardware thread
	 * that relays its timer signals on a uniprocessor host.
	 */
	NSI_SAFE_CALL(pthread_getschedparam(cpu_thread, &policy, &param));
	if (policy == SCHED_FIFO) {
		if (param.sched_priority <= sched_get_priority_min(policy)) {
			nsi_print_error_and_exit("No FIFO priority below the IRQ relay\n");
		}
		param.sched_priority--;
		NSI_SAFE_CALL(pthread_setschedparam(pthread_self(), policy, &param));
	}
	nsi_async_enter(&(struct nsi_irq_state){0});
}

void nsi_async_park(struct nsi_irq_state *state)
{
	sigset_t previous;

	nsi_preempt_disable();
	/* A late notification must not execute on a parked thread. */
	NSI_SAFE_CALL(pthread_sigmask(SIG_BLOCK, &irq_set, &previous));
	state->masked = sigismember(&previous, irq_signal) == 1;
	if (__atomic_exchange_n(&relay, PARKED, __ATOMIC_ACQ_REL) == SENDING) {
		int ret;

		do {
			ret = sem_wait(&sent);
		} while (ret == -1 && errno == EINTR);
		NSI_SAFE_CALL(ret);
	}

	/* The switch guard and Guest IRQ lock follow the virtual CPU.
	 * Host calls and interrupted dispatchers stay with their pthread.
	 */
	state->dispatch = nsi_async_suspend();
	state->host = on_host;
	while (on_host != 0U) {
		nsi_async_host_leave();
	}
}

void nsi_async_enter(const struct nsi_irq_state *state)
{
	nsi_async_resume(state->dispatch);
	for (unsigned int i = 0U; i < state->host; i++) {
		nsi_async_host_enter();
	}
	worker = pthread_self();
	__atomic_store_n(&relay, READY, __ATOMIC_RELEASE);
	if (!state->masked) {
		NSI_SAFE_CALL(pthread_sigmask(SIG_UNBLOCK, &irq_set, NULL));
	}
	nsi_preempt_enable();
}
