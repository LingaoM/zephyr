/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Xiaomi Corporation
 * SPDX-License-Identifier: Apache-2.0
 */

#include <pthread.h>
#include <stdlib.h>

#include "host.h"

void probe_pthread_stack(void *arg)
{
	struct stack_probe *probe = arg;
	pthread_attr_t attr;
	void *base;
	size_t size;
	volatile uint8_t local[1024];

	local[0] = 1U;
	local[sizeof(local) - 1U] = local[0];
	probe->host_address = (uintptr_t)&local[0];

	if (pthread_getattr_np(pthread_self(), &attr) != 0) {
		abort();
	}

	if (pthread_attr_getstack(&attr, &base, &size) != 0 ||
	    pthread_attr_destroy(&attr) != 0) {
		abort();
	}

	probe->on_pthread_stack = probe->host_address >= (uintptr_t)base &&
				 probe->host_address - (uintptr_t)base < size;
}
