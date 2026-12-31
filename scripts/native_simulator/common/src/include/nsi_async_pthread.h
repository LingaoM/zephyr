/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Xiaomi Corporation
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef NSI_ASYNC_PTHREAD_H
#define NSI_ASYNC_PTHREAD_H

#include <stdbool.h>

/* State retained on a parked pthread's own stack. */
struct nsi_irq_state {
	int dispatch;
	bool masked;
	unsigned int host;
};

void nsi_async_worker_start(void);
void nsi_async_park(struct nsi_irq_state *state);
void nsi_async_enter(const struct nsi_irq_state *state);
#endif
