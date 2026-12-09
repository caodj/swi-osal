/**
 * @file osal_port_user.h
 * @brief swi-osal port selection for a Cortex-M application.
 *
 * Copy this file into your project and replace "cmsis_device.h" with your
 * CMSIS device header (for example "stm32f4xx.h"). Define any OSAL_PORT_*
 * macro before including the generic port to override it.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef OSAL_PORT_USER_H
#define OSAL_PORT_USER_H

#include "cmsis_device.h"           /* your CMSIS device header */

/* Example override: record the failing line before halting.
 * #define OSAL_PORT_ASSERT(expr) \
 *     do { if (!(expr)) { my_fault_record(__LINE__); } } while (0)
 */

#include "port/osal_port_cmsis.h"

#endif /* OSAL_PORT_USER_H */
