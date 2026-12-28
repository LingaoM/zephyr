/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Xiaomi Corporation
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include "nsi_guest_stack.h"
#include "posix_guest_stack.h"
#ifdef NSI_ASYNC_IRQ
#include "nsi_async_internal.h"
#endif

struct host_call {
	void (*function)(void *arg);
	void *arg;
	int error;
};

void nsi_stack_resume(struct nsi_stack_bridge **active, struct nsi_coro *guest,
		      struct nsi_coro *host)
{
	struct nsi_stack_bridge bridge = {.guest = guest, .host = host};

	for (;;) {
		*active = &bridge;
		nsi_coro_switch(host, guest);
		*active = NULL;

		struct host_call *call = bridge.pending;

		if (call == NULL) {
			return;
		}

		int saved_errno = errno;

		bridge.pending = NULL;
		errno = call->error;
		call->function(call->arg);
		call->error = errno;
		errno = saved_errno;
	}
}

void posix_call_on_host_stack(void (*function)(void *arg), void *arg)
{
	struct nsi_stack_bridge *bridge = nsi_stack_current();
	struct host_call call = {.function = function, .arg = arg, .error = errno};

	if (bridge == NULL) {
		function(arg);
		return;
	}

	/* A pthread may switch threads inside the call. Its guard follows
	 * the parked pthread, whereas a coroutine always returns directly.
	 */
#ifdef NSI_ASYNC_IRQ
	nsi_async_host_enter();
#endif
	bridge->pending = &call;
	nsi_coro_switch(bridge->guest, bridge->host);
	errno = call.error;
#ifdef NSI_ASYNC_IRQ
	nsi_async_host_leave();
#endif
}

static void enter_stack(void *arg)
{
	struct nsi_stack_call *call = arg;

	call->entry(call->arg);
	nsi_coro_switch(&call->callee, &call->caller);
}

void nsi_stack_init_call(struct nsi_stack_call *call, void *stack, size_t size,
			 void (*entry)(void *arg), void *arg)
{
	call->entry = entry;
	call->arg = arg;
	nsi_coro_init_on_stack(&call->callee, stack, size, enter_stack, call);
}

void nsi_stack_run_irq(void *stack, size_t size, void (*entry)(void *arg), void *arg)
{
	static struct nsi_stack_call irq;

	/* The outermost ISR borrows the interrupted thread's host bridge.
	 * Keep its interrupted context separate from the host-call context.
	 */
#ifdef NSI_ASYNC_IRQ
	nsi_preempt_disable();
#endif
	nsi_stack_init_call(&irq, stack, size, entry, arg);
	nsi_coro_switch(&irq.caller, &irq.callee);
#ifdef NSI_ASYNC_IRQ
	nsi_preempt_enable();
#endif
}
