/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Xiaomi Corporation
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <ucontext.h>

#include "posix_guest_stack.h"

#if !defined(__linux__) || !defined(__x86_64__) || !defined(__GLIBC__)
#error "The POSIX guest stack backend requires x86-64 Linux with glibc"
#endif

struct stack_bridge {
	ucontext_t guest;
	ucontext_t host;
	void (*entry)(void *arg);
	void *entry_arg;
	void (*host_call)(void *arg);
	void *host_arg;
	int saved_errno;
};

/* Zephyr can publish the next thread before the current pthread yields. */
static _Thread_local struct stack_bridge *active_bridge;

static void switch_context(ucontext_t *from, ucontext_t *to)
{
	if (swapcontext(from, to) != 0) {
		perror("swapcontext");
		abort();
	}
}

static void enter_guest(void)
{
	struct stack_bridge *bridge = active_bridge;

	bridge->entry(bridge->entry_arg);
}

void posix_run_on_guest_stack(void *stack, size_t size, void (*entry)(void *entry_arg),
			     void *arg)
{
	struct stack_bridge bridge = {
		.entry = entry,
		.entry_arg = arg,
		.saved_errno = errno,
	};

	if (getcontext(&bridge.guest) != 0) {
		perror("getcontext");
		abort();
	}

	bridge.guest.uc_stack.ss_sp = stack;
	bridge.guest.uc_stack.ss_size = size;
	bridge.guest.uc_stack.ss_flags = 0;
	bridge.guest.uc_link = &bridge.host;
	makecontext(&bridge.guest, enter_guest, 0);

	for (;;) {
		active_bridge = &bridge;
		switch_context(&bridge.host, &bridge.guest);
		active_bridge = NULL;

		if (bridge.host_call == NULL) {
			return;
		}

		errno = bridge.saved_errno;
		bridge.host_call(bridge.host_arg);
		bridge.saved_errno = errno;
		bridge.host_call = NULL;
	}
}

void posix_call_on_host_stack(void (*function)(void *function_arg), void *arg)
{
	struct stack_bridge *bridge = active_bridge;

	if (bridge == NULL) {
		function(arg);
		return;
	}

	bridge->host_call = function;
	bridge->host_arg = arg;
	bridge->saved_errno = errno;
	switch_context(&bridge->guest, &bridge->host);
	errno = bridge->saved_errno;
}

void __real_nce_halt_cpu(void *nce);
void __real_nct_swap_threads(void *nct, int next_thread);
int __real_nct_new_thread(void *nct, void *payload);
void __real_nct_abort_thread(void *nct, int thread);
int __real_nct_thread_name_set(void *nct, int thread, const char *name);

void __wrap_nce_halt_cpu(void *nce)
{
	posix_call_on_host_stack(__real_nce_halt_cpu, nce);
}

struct thread_call {
	void *nct;
	int index;
	void *payload;
	const char *name;
	int result;
};

static void swap_threads(void *arg)
{
	const struct thread_call *call = arg;

	__real_nct_swap_threads(call->nct, call->index);
}

void __wrap_nct_swap_threads(void *nct, int next_thread)
{
	struct thread_call call = {.nct = nct, .index = next_thread};

	posix_call_on_host_stack(swap_threads, &call);
}

static void new_thread(void *arg)
{
	struct thread_call *call = arg;

	call->result = __real_nct_new_thread(call->nct, call->payload);
}

int __wrap_nct_new_thread(void *nct, void *payload)
{
	struct thread_call call = {.nct = nct, .payload = payload};

	posix_call_on_host_stack(new_thread, &call);
	return call.result;
}

static void abort_thread(void *arg)
{
	const struct thread_call *call = arg;

	__real_nct_abort_thread(call->nct, call->index);
}

void __wrap_nct_abort_thread(void *nct, int thread)
{
	struct thread_call call = {.nct = nct, .index = thread};

	posix_call_on_host_stack(abort_thread, &call);
}

static void thread_name_set(void *arg)
{
	struct thread_call *call = arg;

	call->result = __real_nct_thread_name_set(call->nct, call->index, call->name);
}

int __wrap_nct_thread_name_set(void *nct, int thread, const char *name)
{
	struct thread_call call = {.nct = nct, .index = thread, .name = name};

	posix_call_on_host_stack(thread_name_set, &call);
	return call.result;
}

void __real_nsi_exit(int status) __attribute__((noreturn));
void __real_nsi_vprint_error_and_exit(const char *format, va_list args) __attribute__((noreturn));
void __real_nsi_vprint_trace(const char *format, va_list args);
void __real_nsi_vprint_warning(const char *format, va_list args);

static void exit_host(void *arg)
{
	__real_nsi_exit(*(const int *)arg);
}

void __wrap_nsi_exit(int status)
{
	posix_call_on_host_stack(exit_host, &status);
	__builtin_unreachable();
}

struct trace_call {
	void (*print)(const char *format, va_list args);
	const char *format;
	va_list args;
};

static void print_host(void *arg)
{
	struct trace_call *call = arg;

	call->print(call->format, call->args);
}

static void trace(void (*print)(const char *message, va_list print_args), const char *format,
		  va_list args)
{
	struct trace_call call = {.print = print, .format = format};

	va_copy(call.args, args);
	posix_call_on_host_stack(print_host, &call);
	va_end(call.args);
}

void __wrap_nsi_vprint_error_and_exit(const char *format, va_list args)
{
	trace(__real_nsi_vprint_error_and_exit, format, args);
	__builtin_unreachable();
}

void __wrap_nsi_vprint_trace(const char *format, va_list args)
{
	trace(__real_nsi_vprint_trace, format, args);
}

void __wrap_nsi_vprint_warning(const char *format, va_list args)
{
	trace(__real_nsi_vprint_warning, format, args);
}
