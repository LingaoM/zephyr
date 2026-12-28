/* SPDX-FileCopyrightText: Copyright (c) 2026 Xiaomi Corporation */
/* SPDX-License-Identifier: Apache-2.0 */

#ifndef NSI_COMMON_SRC_INCL_NCE_IDLE_H
#define NSI_COMMON_SRC_INCL_NCE_IDLE_H

#include "nce_if.h"
#ifdef NSI_ASYNC_IRQ
#include "nsi_async_irq.h"
#endif

struct nce_idle {
	bool unlocking;
	bool irq_deferred;
};

/* An IRQ raised synchronously by unlock() must remain pending until halt returns. */
static inline bool nce_idle_defer(struct nce_idle *idle)
{
	if (idle->unlocking) {
		idle->irq_deferred = true;
		return true;
	}
	return false;
}

/* The caller dispatches IRQs on return, including when we skipped the halt. */
static inline void nce_idle_halt(struct nce_idle *idle, void *cpu, void (*unlock)(void))
{
#ifdef NSI_ASYNC_IRQ
	/* Keep the signal handler from dispatching between unlock and halt. */
	nsi_preempt_disable();
#endif
	idle->irq_deferred = false;
	idle->unlocking = true;
	unlock();
	idle->unlocking = false;

#ifdef NSI_ASYNC_IRQ
	/* Later arrivals wake the hardware event loop directly. */
	if (nsi_async_irq_pending()) {
		idle->irq_deferred = true;
	}
#endif
	if (!idle->irq_deferred) {
		nce_halt_cpu(cpu);
	}
#ifdef NSI_ASYNC_IRQ
	nsi_preempt_enable();
#endif
}

#endif /* NSI_COMMON_SRC_INCL_NCE_IDLE_H */
