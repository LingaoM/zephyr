/* SPDX-License-Identifier: Apache-2.0 */

/* Asynchronous interrupts for a single native CPU. */

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>
#include "irq_ctrl.h"
#include "nsi_async_irq.h"
#include "nsi_async_internal.h"
#include "nsi_safe_call.h"
#include "nsi_cpu0_interrupts.h"
#include "nsi_hw_scheduler.h"
#include "nsi_tracing.h"

#if NSI_N_CPUS != 1 || N_IRQS > 32
#error "Asynchronous interrupts require one CPU and at most 32 interrupt lines"
#endif

/* Boot and the hardware loop start with delivery disabled. The first
 * Guest thread releases this guard on its own stack.
 */
static unsigned int preempt_count = 1U;
static uint32_t nsi_async_pending;
static sigset_t irq_set;
static int irq_signal;
static struct sigaction old_action;
static bool was_blocked;
static volatile sig_atomic_t dispatching;
static timer_t tick_timer;
static uint64_t epoch;
static bool idle_override;
static void (*idle_wake)(void);

bool nsi_async_irq_pending(void)
{
	return __atomic_load_n(&nsi_async_pending, __ATOMIC_ACQUIRE) != 0U;
}

bool nsi_async_preemptible(void)
{
	return __atomic_load_n(&preempt_count, __ATOMIC_RELAXED) == 0U;
}

void nsi_preempt_disable(void)
{
	__atomic_fetch_add(&preempt_count, 1U, __ATOMIC_ACQUIRE);
}

static bool preempt_release(void)
{
	return __atomic_sub_fetch(&preempt_count, 1U, __ATOMIC_RELEASE) == 0U;
}

bool nsi_async_take_irq(unsigned int irq)
{
	if (irq >= N_IRQS) {
		return false;
	}

	uint32_t bit = 1U << irq;

	if ((__atomic_load_n(&nsi_async_pending, __ATOMIC_RELAXED) & bit) == 0U) {
		return false;
	}
	return (__atomic_fetch_and(&nsi_async_pending, ~bit, __ATOMIC_ACQUIRE) & bit) != 0U;
}

/* An IRQ exit can switch away from this thread before we return. */
static void dispatch_pending(enum nsi_dispatch_source source)
{
	uint32_t pending;
	int saved = errno;

	do {
		nsi_preempt_disable();
		dispatching = source;
		while ((pending = __atomic_load_n(&nsi_async_pending, __ATOMIC_RELAXED)) != 0U) {
			unsigned int irq = __builtin_ctz(pending);

			if (!nsi_async_take_irq(irq)) {
				continue;
			}
			if (irq == TIMER_TICK_IRQ) {
				nsi_async_dispatch_timer();
			} else {
				hw_irq_ctrl_raise_im_from_sw(irq);
			}
		}
		dispatching = DISPATCH_NONE;
	} while (preempt_release() && __atomic_load_n(&nsi_async_pending, __ATOMIC_RELAXED) != 0U);
	errno = saved;
}

void nsi_preempt_enable(void)
{
	if (preempt_release() && __atomic_load_n(&nsi_async_pending, __ATOMIC_RELAXED) != 0U) {
		dispatch_pending(DISPATCH_DEFERRED);
	}
}

enum nsi_dispatch_source nsi_async_suspend(void)
{
	enum nsi_dispatch_source source = dispatching;

	if (source != DISPATCH_NONE) {
		/* Drop only the dispatch guard. The switch guard must remain held. */
		if (__atomic_load_n(&preempt_count, __ATOMIC_RELAXED) < 2U) {
			nsi_print_error_and_exit("Missing thread switch guard\n");
		}
		dispatching = DISPATCH_NONE;
		preempt_release();
	}
	return source;
}

void nsi_async_resume(enum nsi_dispatch_source source)
{
	if (source != DISPATCH_NONE) {
		nsi_preempt_disable();
		dispatching = source;
	}
}

bool nsi_async_latch_tick(void)
{
	void (*wake)(void);

	wake = __atomic_load_n(&idle_wake, __ATOMIC_ACQUIRE);

	/* Timer and device signals can coalesce. Recheck the deadline on either. */
	__atomic_fetch_or(&nsi_async_pending, 1U << TIMER_TICK_IRQ, __ATOMIC_RELAXED);
	if (wake != NULL) {
		wake();
		return false;
	}
	return true;
}

void nsi_async_dispatch_signal(void)
{
	if (nsi_async_preemptible()) {
		dispatch_pending(DISPATCH_SIGNAL);
	}
}

#ifndef NSI_NO_MAIN
/* The hardware thread owns the clock while the Guest is halted. Block
 * the relay signal across the final pending check and sleep atomically.
 */
void nsi_async_idle(uint64_t deadline)
{
	sigset_t previous;
	uint64_t tick = nsi_async_tick_deadline();

	NSI_SAFE_CALL(pthread_sigmask(SIG_BLOCK, &irq_set, &previous));
	nsi_async_take_irq(TIMER_TICK_IRQ);
	if (__atomic_load_n(&nsi_async_pending, __ATOMIC_ACQUIRE) == 0U &&
	    deadline > nsi_hws_get_time()) {
		if (deadline != tick) {
			nsi_async_arm(deadline);
		}
		if (sigsuspend(&previous) != -1 || errno != EINTR) {
			nsi_print_error_and_exit("IRQ wait failed (%d)\n", errno);
		}
		if (deadline != tick) {
			nsi_async_arm(tick);
		}
	}
	NSI_SAFE_CALL(pthread_sigmask(SIG_SETMASK, &previous, NULL));

	uint32_t devices = __atomic_load_n(&nsi_async_pending, __ATOMIC_ACQUIRE) &
			   ~(1U << TIMER_TICK_IRQ);

	if (devices != 0U) {
		unsigned int irq = __builtin_ctz(devices);

		if (nsi_async_take_irq(irq)) {
			hw_irq_ctrl_raise_im(irq);
		}
	}
}
#endif

int nsi_async_raise_irq(unsigned int irq)
{
	if (irq_signal == 0 || irq >= N_IRQS || irq == TIMER_TICK_IRQ) {
		return -EINVAL;
	}

	uint32_t bit = 1U << irq;

	if ((__atomic_fetch_or(&nsi_async_pending, bit, __ATOMIC_RELEASE) & bit) != 0U) {
		return 0;
	}
	return nsi_async_backend_notify(irq_signal);
}

void nsi_async_arm(uint64_t deadline)
{
	struct itimerspec ts = {0};

	if (irq_signal == 0) {
		return;
	}
	if (deadline != NSI_NEVER) {
		uint64_t absolute = epoch + deadline;

		/* An all-zero it_value disarms the timer, even for TIMER_ABSTIME. */
		if (absolute == 0U) {
			absolute = 1U;
		}

		ts.it_value.tv_sec = absolute / 1000000U;
		ts.it_value.tv_nsec = (absolute % 1000000U) * 1000U;
	}
	if (timer_settime(tick_timer, TIMER_ABSTIME, &ts, NULL) != 0) {
		nsi_print_error_and_exit("Cannot arm the CPU timer (%d)\n", errno);
	}
}

bool nsi_async_begin_wait(void (*wake)(void))
{
	uint64_t next = nsi_hws_get_next_event_time();
	uint64_t tick_deadline = nsi_async_tick_deadline();

	/* A wait inside the dispatcher cannot rely on IRQ delivery.
	 * Give the deadline to the caller instead.
	 */
	if (dispatching != DISPATCH_NONE) {
		idle_override = tick_deadline != NSI_NEVER;
		if (idle_override) {
			nsi_async_arm(NSI_NEVER);
		}
		return false;
	}

	/* Publish the wakeup before checking for a signal that arrived
	 * between the event loop's deadline check and the start of idle.
	 */
	__atomic_store_n(&idle_wake, wake, __ATOMIC_RELEASE);
	idle_override = next != tick_deadline;
	if (nsi_async_take_irq(TIMER_TICK_IRQ)) {
		if (next <= nsi_hws_get_time()) {
			wake();
			return true;
		}
		/* The notification could be early or coalesced with a device. */
		nsi_async_arm(next);
	} else if (idle_override) {
		nsi_async_arm(next);
	}
	return true;
}

void nsi_async_end_wait(void)
{
	__atomic_store_n(&idle_wake, NULL, __ATOMIC_RELEASE);

	/* Restore the tick even if a device woke us first. */
	if (idle_override) {
		nsi_async_arm(nsi_async_tick_deadline());
	}
}

int nsi_async_start(int signo, uint64_t epoch_us)
{
	struct sigevent event = {
		.sigev_notify = SIGEV_SIGNAL | SIGEV_THREAD_ID,
		.sigev_signo = signo,
		.sigev_notify_thread_id = gettid(),
	};
	struct sigaction action = {0};
	sigset_t previous;
	int ret;

	if (irq_signal != 0) {
		return -EBUSY;
	}
	sigemptyset(&irq_set);
	sigemptyset(&action.sa_mask);
	if (sigaddset(&irq_set, signo) < 0) {
		return -errno;
	}
	ret = nsi_async_backend_init(signo, &action);
	if (ret != 0) {
		return ret;
	}
	if (sigaction(signo, &action, &old_action) < 0) {
		ret = errno;
		goto cleanup;
	}
	if (timer_create(CLOCK_MONOTONIC, &event, &tick_timer) < 0) {
		ret = errno;
		goto restore;
	}
	epoch = epoch_us;
	irq_signal = signo;
	ret = pthread_sigmask(SIG_UNBLOCK, &irq_set, &previous);
	if (ret != 0) {
		irq_signal = 0;
		timer_delete(tick_timer);
		goto restore;
	}
	was_blocked = sigismember(&previous, signo) == 1;
	return 0;

restore:
	sigaction(signo, &old_action, NULL);
cleanup:
	nsi_async_backend_cleanup();
	return -ret;
}

int nsi_async_stop(void)
{
	int ret;

	if (irq_signal == 0) {
		return 0;
	}
	if (timer_delete(tick_timer) < 0) {
		return -errno;
	}
	ret = was_blocked ? pthread_sigmask(SIG_BLOCK, &irq_set, NULL) : 0;
	if (sigaction(irq_signal, &old_action, NULL) < 0) {
		ret = errno;
	}
	nsi_async_backend_cleanup();
	irq_signal = 0;
	__atomic_store_n(&nsi_async_pending, 0U, __ATOMIC_RELAXED);
	return -ret;
}
