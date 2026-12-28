/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Xiaomi Corporation
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef NSI_GUEST_STACK_H
#define NSI_GUEST_STACK_H

#include "../coro/nsi_coro.h"

struct nsi_stack_bridge {
	struct nsi_coro *guest;
	struct nsi_coro *host;
	struct host_call *pending;
};

struct nsi_stack_call {
	struct nsi_coro caller;
	struct nsi_coro callee;
	void (*entry)(void *arg);
	void *arg;
};

/* The CPU backend owns the active bridge for the current host thread. */
struct nsi_stack_bridge *nsi_stack_current(void);

/* Service host calls until the guest yields to the hardware loop. */
void nsi_stack_resume(struct nsi_stack_bridge **active, struct nsi_coro *guest,
		      struct nsi_coro *host);
void nsi_stack_init_call(struct nsi_stack_call *call, void *stack, size_t size,
			 void (*entry)(void *arg), void *arg);
void nsi_stack_run_irq(void *stack, size_t size, void (*entry)(void *arg), void *arg);

#endif /* NSI_GUEST_STACK_H */
