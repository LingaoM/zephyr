/* SPDX-FileCopyrightText: Copyright (c) 2026 Xiaomi Corporation */
/* SPDX-License-Identifier: Apache-2.0 */

#ifndef ZEPHYR_ARCH_POSIX_INCLUDE_POSIX_PTHREAD_HOSTCALLS_H_
#define ZEPHYR_ARCH_POSIX_INCLUDE_POSIX_PTHREAD_HOSTCALLS_H_

#include "nce_if.h"
#include "nct_if.h"

typedef void (*nce_unlock_fn)(void);

__hostcall void nce_halt_cpu(void *state);
__hostcall void nce_halt_cpu_atomic(void *state, nce_unlock_fn unlock);
__hostcall void nct_swap_threads(void *state, int thread_idx);
__hostcall int nct_new_thread(void *state, void *payload);

#endif /* ZEPHYR_ARCH_POSIX_INCLUDE_POSIX_PTHREAD_HOSTCALLS_H_ */
