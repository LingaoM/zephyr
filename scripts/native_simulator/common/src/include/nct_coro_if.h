/* SPDX-FileCopyrightText: Copyright (c) 2026 Xiaomi Corporation */
/* SPDX-License-Identifier: Apache-2.0 */

#ifndef NSI_COMMON_SRC_INCLUDE_NCT_CORO_IF_H_
#define NSI_COMMON_SRC_INCLUDE_NCT_CORO_IF_H_

#include <stddef.h>
#include "nsi_utils.h"

/* Create a coroutine using the caller's stack for the lifetime of the thread. */
__hostcall int nct_new_thread_on_stack(void *state, void *payload, void *stack, size_t size);

#endif /* NSI_COMMON_SRC_INCLUDE_NCT_CORO_IF_H_ */
