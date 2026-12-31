/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Xiaomi Corporation
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef NSI_ASYNC_INTERNAL_H
#define NSI_ASYNC_INTERNAL_H

#include <signal.h>
#include "nsi_async_irq.h"

/* Some glibc versions omit the public name for the timer target. */
#if defined(__GLIBC__) && !defined(sigev_notify_thread_id)
#define sigev_notify_thread_id _sigev_un._tid
#endif

enum nsi_dispatch_source {
	DISPATCH_NONE,
	DISPATCH_DEFERRED,
	DISPATCH_SIGNAL,
};

/* Exactly one backend supplies these hooks. */
int nsi_async_backend_init(int signo, struct sigaction *action);
void nsi_async_backend_cleanup(void);
int nsi_async_backend_notify(int signo);

void nsi_async_host_enter(void);
void nsi_async_host_leave(void);

/* Signal handlers latch a tick before dispatching or forwarding the IRQ.
 * The idle callback consumes the notification when the CPU is asleep.
 */
bool nsi_async_latch_tick(void);
bool nsi_async_preemptible(void);
void nsi_async_dispatch_signal(void);

/* The caller holds the switch guard until the incoming context is ready. */
enum nsi_dispatch_source nsi_async_suspend(void);
void nsi_async_resume(enum nsi_dispatch_source source);

#endif
