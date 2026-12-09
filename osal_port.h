/**
 * @file osal_port.h
 * @brief Platform contract of swi-osal.
 *
 * The OSAL core depends on the platform only through the macros below. The
 * application provides them in a header named `osal_port_user.h` on its
 * include path, usually by including its device header, overriding what it
 * needs, and including a ready-made port:
 *
 * @code
 *   // osal_port_user.h
 *   #include "stm32f1xx.h"              // CMSIS device header
 *   #include "port/osal_port_cmsis.h"   // generic Cortex-M port
 * @endcode
 *
 * Defining `OSAL_PORT_IMPL` (a quoted header name) selects another header
 * instead of `osal_port_user.h`.
 *
 * @par Critical section (required)
 *   - OSAL_PORT_GET_PRIMASK()     returns uint32_t, the current interrupt mask
 *   - OSAL_PORT_DISABLE_IRQ()     disables interrupts globally
 *   - OSAL_PORT_ENABLE_IRQ()      enables interrupts globally
 *
 * @par Scheduling (required)
 *   - OSAL_PORT_PEND_SCHEDULE(id) requests a scheduling pass for the TCB whose
 *                                 swiId is `id`; no-op when id == 0xFF
 *
 * @par Memory (required)
 *   - OSAL_PORT_MEMSET(dst, val, size)  same as memset; result ignored
 *
 * @par Assertion (required when OSAL_ASSERT_ENABLE)
 *   - OSAL_PORT_ASSERT(expr)  halts or records state when expr is false;
 *                             independent of NDEBUG
 *
 * @par Statistics (required when OSAL_STATISTIC_ENABLE)
 *   - OSAL_PORT_CYCLE_COUNTER_INIT()  starts the cycle counter
 *   - OSAL_PORT_GET_CYCLE_COUNT()     returns uint32_t, the cycle count
 *   - OSAL_PORT_PRINT(fmt, ...)       same as printf; may expand to nothing
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef OSAL_PORT_H
#define OSAL_PORT_H

#ifdef OSAL_PORT_IMPL
#  include OSAL_PORT_IMPL
#else
#  include "osal_port_user.h"
#endif

#if !defined(OSAL_PORT_GET_PRIMASK) || !defined(OSAL_PORT_DISABLE_IRQ) || \
    !defined(OSAL_PORT_ENABLE_IRQ)
#  error "swi-osal port: OSAL_PORT_GET_PRIMASK/DISABLE_IRQ/ENABLE_IRQ are required"
#endif
#ifndef OSAL_PORT_PEND_SCHEDULE
#  error "swi-osal port: OSAL_PORT_PEND_SCHEDULE is required"
#endif
#ifndef OSAL_PORT_MEMSET
#  error "swi-osal port: OSAL_PORT_MEMSET is required"
#endif
#if OSAL_ASSERT_ENABLE && !defined(OSAL_PORT_ASSERT)
#  error "swi-osal port: OSAL_PORT_ASSERT is required when OSAL_ASSERT_ENABLE"
#endif
#if OSAL_STATISTIC_ENABLE &&                                                \
    (!defined(OSAL_PORT_CYCLE_COUNTER_INIT) ||                              \
     !defined(OSAL_PORT_GET_CYCLE_COUNT) || !defined(OSAL_PORT_PRINT))
#  error "swi-osal port: cycle counter and print macros are required when OSAL_STATISTIC_ENABLE"
#endif

#endif /* OSAL_PORT_H */
