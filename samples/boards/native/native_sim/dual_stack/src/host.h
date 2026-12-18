/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Xiaomi Corporation
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef NATIVE_SIM_DUAL_STACK_HOST_H_
#define NATIVE_SIM_DUAL_STACK_HOST_H_

#include <stdbool.h>
#include <stdint.h>

struct stack_probe {
	uintptr_t host_address;
	bool on_pthread_stack;
};

void probe_pthread_stack(void *arg);

#endif /* NATIVE_SIM_DUAL_STACK_HOST_H_ */
