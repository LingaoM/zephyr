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
#include "nsi_coro.h"
#include "nsi_main.h"
#include "nsi_tracing.h"
#if defined(NSI_CORO_GUEST_STACK)
#include <errno.h>
#include "posix_guest_stack.h"

struct host_call {
	void (*function)(void *arg);
	void *arg;
	int error;
};
#endif

struct nce {
	struct nsi_coro cpu; /* Where the CPU resumes: its boot code, or where it halted */
	struct nsi_coro hw;  /* Where the hardware models resume when the CPU halts */
	bool cpu_halted;
	bool terminate;
	void (*start_routine)(void);
#if defined(NSI_CORO_GUEST_STACK)
	struct host_call *host_call;
	bool on_cpu;
	bool on_boot_stack;
#endif
};

#if defined(NSI_CORO_GUEST_STACK)
/* Guest-stack mode is limited to a single simulated CPU. */
static struct nce *guest_cpu;

struct irq_call {
	struct nsi_coro interrupted;
	struct nsi_coro irq;
	void (*dispatch)(void *arg);
	void *arg;
};

static void enter_irq_stack(void *arg)
{
	struct irq_call *call = arg;

	call->dispatch(call->arg);
	nsi_coro_switch(&call->irq, &call->interrupted);
}

void posix_run_on_guest_stack(void *stack, size_t size, void (*entry)(void *arg), void *arg)
{
	static struct irq_call call;

	/* An early interrupt can arrive while boot already uses this stack. */
	if (guest_cpu->on_boot_stack && guest_cpu->cpu.stack == stack) {
		entry(arg);
		return;
	}

	call.dispatch = entry;
	call.arg = arg;
	nsi_coro_init_on_stack(&call.irq, stack, size, enter_irq_stack, &call);
	nsi_coro_switch(&call.interrupted, &call.irq);
}

void posix_call_on_host_stack(void (*function)(void *arg), void *arg)
{
	struct nce *cpu = guest_cpu;
	struct host_call call = {.function = function, .arg = arg, .error = errno};

	if (cpu == NULL || !cpu->on_cpu) {
		function(arg);
		return;
	}

	cpu->host_call = &call;
	nsi_coro_switch(&cpu->cpu, &cpu->hw);
	errno = call.error;
}

struct nsi_coro *nsi_coro_boot_context(void)
{
	guest_cpu->on_boot_stack = false;
	return &guest_cpu->cpu;
}
#endif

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
#if defined(NSI_CORO_GUEST_STACK)
	guest_cpu = this;
#endif
	return this;
}

/*
 * Called by the hardware models, with the CPU halted: nothing to do.
 * Called by the embedded software: resume the hardware models, which then exit. Never return.
 */
void nce_terminate(void *this_arg)
{
	struct nce *this = this_arg;

#if defined(NSI_CORO_GUEST_STACK)
	if (this != NULL && !this->on_cpu) {
		this->cpu_halted = true;
		guest_cpu = NULL;
		free(this);
		return;
	}
#endif
	if ((this == NULL) || this->cpu_halted) {
		return;
	}
	this->terminate = true;
	this->cpu_halted = true;
	nsi_coro_switch(&this->cpu, &this->hw);
}

/*
 * Boot the CPU: run <start_routine> on a new stack, and return when the embedded software
 * first calls nce_halt_cpu().
 */
#if defined(NSI_CORO_GUEST_STACK)
void nce_boot_cpu_on_stack(void *this_arg, void (*start_routine)(void), void *stack, size_t size)
{
	struct nce *this = this_arg;

	this->on_boot_stack = true;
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
	this->cpu_halted = true;
	nsi_coro_switch(&this->cpu, &this->hw);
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
#if defined(NSI_CORO_GUEST_STACK)
	do {
		this->on_cpu = true;
		nsi_coro_switch(&this->hw, &this->cpu);
		this->on_cpu = false;

		if (this->host_call != NULL) {
			struct host_call *call = this->host_call;
			int saved_errno = errno;

			this->host_call = NULL;
			errno = call->error;
			call->function(call->arg);
			call->error = errno;
			errno = saved_errno;
		}
	} while (!this->cpu_halted);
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
