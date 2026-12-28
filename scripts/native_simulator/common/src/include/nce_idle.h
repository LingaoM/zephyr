/* SPDX-FileCopyrightText: Copyright (c) 2026 Xiaomi Corporation */
/* SPDX-License-Identifier: Apache-2.0 */

#ifndef NSI_COMMON_SRC_INCL_NCE_IDLE_H
#define NSI_COMMON_SRC_INCL_NCE_IDLE_H

#include "nce_if.h"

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
	idle->irq_deferred = false;
	idle->unlocking = true;
	unlock();
	idle->unlocking = false;

	if (!idle->irq_deferred) {
		nce_halt_cpu(cpu);
	}
}

#endif /* NSI_COMMON_SRC_INCL_NCE_IDLE_H */
