/*
 * Copyright (c) 2023 Nordic Semiconductor ASA
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Linker command/script file for the native simulator runner
 */

#include "linker_tables.h"

SECTIONS
 {
	nsi_tasks :
	{
		NSI_LINK_TASKS
	}

	nsi_hw_events :
	{
		NSI_LINK_HW_EVENTS
	}
 } INSERT AFTER .data;

/*
 * Note this script augments the default host linker script
 */
