/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Xiaomi Corporation
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef NSI_COMMON_SRC_INCL_POSIX_GUEST_STACK_H
#define NSI_COMMON_SRC_INCL_POSIX_GUEST_STACK_H

#include <stddef.h>

/* Enter a pthread's guest stack or dispatch the outermost IRQ on its own stack. */
void posix_run_on_guest_stack(void *stack, size_t size, void (*entry)(void *entry_arg),
			     void *arg);

/* Execute directly when already on the host stack. */
void posix_call_on_host_stack(void (*function)(void *function_arg), void *arg);

#endif /* NSI_COMMON_SRC_INCL_POSIX_GUEST_STACK_H */
