/* SPDX-License-Identifier: Apache-2.0 */

#ifndef NSI_ASYNC_IRQ_H
#define NSI_ASYNC_IRQ_H

#include <stdbool.h>
#include <stdint.h>

/* Start on the CPU thread before boot. Reserve signo for this CPU.
 * epoch_us is the CLOCK_MONOTONIC timestamp at Guest time zero.
 * Disconnect external IRQ sources before stopping on the same thread.
 */
int nsi_async_start(int signo, uint64_t epoch_us);
int nsi_async_stop(void);

/* Latch a device IRQ. The host still wakes a halted CPU through its usual
 * event loop. It can claim a deferred line there or cancel a stale request.
 */
int nsi_async_raise_irq(unsigned int irq);
bool nsi_async_irq_pending(void);
bool nsi_async_take_irq(unsigned int irq);

/* Bracket a halted CPU's wait. Return true for an untimed wait, false
 * when the caller must supply the timeout. The signal-safe wake function
 * must also work before blocking. Call end_wait() in either case.
 */
bool nsi_async_begin_wait(void (*wake)(void));
void nsi_async_end_wait(void);

/* Simulator hooks for the one-shot timer model. */
uint64_t nsi_async_tick_deadline(void);
void nsi_async_arm(uint64_t deadline);
void nsi_async_dispatch_timer(void);

/* Standard main waits for the next hardware event or device IRQ. */
void nsi_async_idle(uint64_t deadline);

/* CPU thread only. A protected operation may move to another stack.
 * Balance it there only after the destination is ready for interrupts.
 */
#ifdef NSI_ASYNC_IRQ
void nsi_preempt_disable(void);
void nsi_preempt_enable(void);
#else
static inline void nsi_preempt_disable(void) {}
static inline void nsi_preempt_enable(void) {}
#endif

#endif
