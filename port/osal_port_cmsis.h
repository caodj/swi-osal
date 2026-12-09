/**
 * @file osal_port_cmsis.h
 * @brief Generic Cortex-M port of swi-osal, based on CMSIS-Core.
 *
 * Include the CMSIS device header first, then this file, from your
 * `osal_port_user.h`. Any macro defined before this file is kept, so a
 * project can override single parts (for example OSAL_PORT_ASSERT).
 *
 * - Scheduling pends the IRQ number given as `swiId` in `osal_init()`; pick
 *   an unused peripheral IRQ as the software interrupt and call `osal_run()`
 *   from its handler.
 * - The cycle counter uses DWT CYCCNT, which Cortex-M0/M0+/M23 lack: on those
 *   cores keep OSAL_STATISTIC_ENABLE at 0 or provide your own counter.
 * - The default assertion disables interrupts and spins, keeping the state
 *   for a debugger.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef OSAL_PORT_CMSIS_H
#define OSAL_PORT_CMSIS_H

#ifndef __CORTEX_M
#  error "swi-osal CMSIS port: include the CMSIS device header before osal_port_cmsis.h"
#endif

#include <string.h>
#include <stdio.h>

/* --- Critical section --- */
#ifndef OSAL_PORT_GET_PRIMASK
#define OSAL_PORT_GET_PRIMASK()    __get_PRIMASK()
#endif
#ifndef OSAL_PORT_DISABLE_IRQ
#define OSAL_PORT_DISABLE_IRQ()    __disable_irq()
#endif
#ifndef OSAL_PORT_ENABLE_IRQ
#define OSAL_PORT_ENABLE_IRQ()     __enable_irq()
#endif

/* --- Scheduling: pend the SWI; no-op when id == 0xFF --- */
#ifndef OSAL_PORT_PEND_SCHEDULE
#define OSAL_PORT_PEND_SCHEDULE(id)                     \
    do {                                                 \
        if ((uint8_t)(id) != 0xFFU) {                   \
            NVIC_SetPendingIRQ((IRQn_Type)(id));         \
        }                                                \
    } while (0)
#endif

/* --- Cycle counter (OSAL_STATISTIC_ENABLE only); ARMv8-M names DCB --- */
#ifndef OSAL_PORT_CYCLE_COUNTER_INIT
#  if !defined(DWT)
#    if OSAL_STATISTIC_ENABLE
#      error "swi-osal CMSIS port: this core has no DWT cycle counter; set OSAL_STATISTIC_ENABLE=0 or define OSAL_PORT_CYCLE_COUNTER_INIT and OSAL_PORT_GET_CYCLE_COUNT"
#    endif
#  elif defined(DCB_DEMCR_TRCENA_Msk)
#    define OSAL_PORT_CYCLE_COUNTER_INIT()              \
    do {                                                 \
        DCB->DEMCR |= DCB_DEMCR_TRCENA_Msk;             \
        DWT->CYCCNT = 0U;                                \
        DWT->CTRL  |= DWT_CTRL_CYCCNTENA_Msk;           \
    } while (0)
#  else
#    define OSAL_PORT_CYCLE_COUNTER_INIT()              \
    do {                                                 \
        CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk; \
        DWT->CYCCNT = 0U;                                \
        DWT->CTRL  |= DWT_CTRL_CYCCNTENA_Msk;           \
    } while (0)
#  endif
#endif
#ifndef OSAL_PORT_GET_CYCLE_COUNT
#define OSAL_PORT_GET_CYCLE_COUNT()  (DWT->CYCCNT)
#endif

/* --- Assertion (OSAL_ASSERT_ENABLE only): stop with interrupts off --- */
#ifndef OSAL_PORT_ASSERT
#define OSAL_PORT_ASSERT(expr)                          \
    do {                                                 \
        if (!(expr)) {                                   \
            __disable_irq();                             \
            for (;;) {                                   \
                __NOP(); /* keeps -fanalyzer quiet */    \
            }                                            \
        }                                                \
    } while (0)
#endif

/* --- Memory --- */
#ifndef OSAL_PORT_MEMSET
#define OSAL_PORT_MEMSET(dst, val, size)  memset((dst), (val), (size))
#endif

/* --- Log output (OSAL_STATISTIC_ENABLE only) --- */
#ifndef OSAL_PORT_PRINT
#define OSAL_PORT_PRINT(fmt, ...)         printf((fmt), ##__VA_ARGS__)
#endif

#endif /* OSAL_PORT_CMSIS_H */
