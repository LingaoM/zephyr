/*
 * Copyright (c) 2026 Raúl Hernández López
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * Native simulator CPU start/stop emulation with coroutines, instead of nce.c's host threads.
 *
 * nce.c runs the embedded CPU in its own host thread. That thread and the hardware models'
 * thread hand execution to each other with semaphores, so the host's scheduler takes part
 * each time the CPU wakes or halts.
 *
 * Here the embedded CPU is a coroutine in the hardware models' host thread. Waking the CPU
 * switches to it, and halting it switches back.
 *
 * So the embedded software must stay in that host thread: it requires an NCT which does too,
 * like nct_coro.c. What differs from nce.c for the user is described there.
 */

#include <stdbool.h>
#include <stdlib.h>
#include "nce_if.h"
#include "nce_idle.h"
#include "nsi_coro.h"
#include "nsi_async_irq.h"
#include "nsi_main.h"
#include "nsi_tracing.h"
#if defined(NSI_GUEST_STACK)
#include "nsi_guest_stack.h"
#include "posix_guest_stack.h"

/* All guest threads run on the same hardware thread. */
static struct nsi_stack_bridge *active;

struct nsi_stack_bridge *nsi_stack_current(void)
{
	return active;
}

/* Only the coroutine backend runs every ISR on the same host thread. */
static struct nsi_stack_call irq;

static void irq_loop(void *arg)
{
	struct nsi_stack_call *call = arg;

	for (;;) {
		nsi_coro_switch(&call->callee, &call->caller);
		call->entry(call->arg);
	}
}

void nsi_coro_prepare_irq(void)
{
	struct nsi_coro *boot = active->guest;

	/* The first thread has left the boot stack. Park the IRQ coroutine
	 * there before enabling interrupts, so even the first ISR can resume it.
	 */
	if (boot->stack != NULL) {
		nsi_coro_init_on_stack(&irq.callee, boot->stack, boot->stack_size, irq_loop, &irq);
		boot->stack = NULL;
		nsi_coro_switch(&irq.caller, &irq.callee);
	}
}

void posix_run_on_guest_stack(void *stack, size_t size, void (*entry)(void *arg), void *arg)
{
	/* An early interrupt can arrive while boot already uses this stack. */
	if (active->guest->stack == stack) {
		entry(arg);
		return;
	}
	if (stack != irq.callee.stack || size != irq.callee.stack_size) {
		nsi_print_error_and_exit("Unexpected interrupt stack\n");
	}

	nsi_preempt_disable();
	irq.entry = entry;
	irq.arg = arg;
	nsi_coro_switch(&irq.caller, &irq.callee);
	nsi_preempt_enable();
}
#endif

struct nce {
	struct nsi_coro cpu; /* Where the CPU resumes: its boot code, or where it halted */
	struct nsi_coro hw;  /* Where the hardware models resume when the CPU halts */
	bool cpu_halted;
	struct nce_idle idle;
	bool terminate;
	void (*start_routine)(void);
};

static void nce_boot(void *this_arg)
{
	struct nce *this = this_arg;

	this->start_routine();
}

/* Initialize an instance of the CPU emulator */
void *nce_init(void)
{
	struct nce *this = calloc(1, sizeof(*this));

	if (this == NULL) {
		nsi_print_error_and_exit("%s: Can't allocate memory\n", __func__);
	}
	this->cpu_halted = true;
	return this;
}

/*
 * Called by the hardware models, with the CPU halted: nothing to do.
 * Called by the embedded software: resume the hardware models, which then exit. Never return.
 */
void nce_terminate(void *this_arg)
{
	struct nce *this = this_arg;

#if defined(NSI_GUEST_STACK)
	if (this != NULL && active == NULL) {
		this->cpu_halted = true;
		free(this);
		return;
	}
#endif
	if ((this == NULL) || this->cpu_halted) {
		return;
	}
	/* This context never resumes. Leave delivery disabled during teardown. */
	nsi_preempt_disable();
	this->terminate = true;
	this->cpu_halted = true;
	nsi_coro_switch(&this->cpu, &this->hw);
}

/*
 * Boot the CPU: run <start_routine> on a new stack, and return when the embedded software
 * first calls nce_halt_cpu().
 */
#if defined(NSI_GUEST_STACK)
void nce_boot_cpu_on_stack(void *this_arg, void (*start_routine)(void), void *stack, size_t size)
{
	struct nce *this = this_arg;

	this->start_routine = start_routine;
	nsi_coro_init_on_stack(&this->cpu, stack, size, nce_boot, this);
	nce_wake_cpu(this);
}
#else
void nce_boot_cpu(void *this_arg, void (*start_routine)(void))
{
	struct nce *this = this_arg;

	this->start_routine = start_routine;
	nsi_coro_create(&this->cpu, nce_boot, this);
	nce_wake_cpu(this);
}
#endif

/* Halt the CPU: resume the hardware models, and return when they call nce_wake_cpu(). */
void nce_halt_cpu(void *this_arg)
{
	struct nce *this = this_arg;

	if (this->cpu_halted) {
		nsi_print_error_and_exit("Programming error on: %s ",
					 "This CPU was already halted\n");
	}
	nsi_preempt_disable();
	this->cpu_halted = true;
	nsi_coro_switch(&this->cpu, &this->hw);
	nsi_preempt_enable();
}

bool nce_defer_irq(void *this_arg)
{
	struct nce *this = this_arg;

	return nce_idle_defer(&this->idle);
}

void nce_halt_cpu_atomic(void *this_arg, void (*unlock)(void))
{
	struct nce *this = this_arg;

	nce_idle_halt(&this->idle, this, unlock);
}

/* Wake the CPU: resume the embedded software, and return when it calls nce_halt_cpu(). */
void nce_wake_cpu(void *this_arg)
{
	struct nce *this = this_arg;

	if (!this->cpu_halted) {
		nsi_print_error_and_exit("Programming error on: %s ",
					 "This CPU was already awake\n");
	}
	this->cpu_halted = false;
#if defined(NSI_GUEST_STACK)
	nsi_stack_resume(&active, &this->cpu, &this->hw);
#else
	nsi_coro_switch(&this->hw, &this->cpu);
#endif

	if (this->terminate) {
		nsi_exit(0);
	}
}

/* Return 0 if the CPU is sleeping (or terminated), and !=0 if the CPU is running */
int nce_is_cpu_running(void *this_arg)
{
	struct nce *this = this_arg;

	return (this != NULL) && !this->cpu_halted;
}
