/**
 * @file osal_port_user.h
 * @brief Port for the host demo: the interrupt mask and the software
 *        interrupt are plain variables that main() services like an NVIC.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef OSAL_PORT_USER_H
#define OSAL_PORT_USER_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern uint32_t g_sim_primask; /* 1 = interrupts disabled, like PRIMASK */
extern uint32_t g_sim_pending; /* bit n set = software interrupt n pended */

#define OSAL_PORT_GET_PRIMASK()   (g_sim_primask)
#define OSAL_PORT_DISABLE_IRQ()   ((void)(g_sim_primask = 1U))
#define OSAL_PORT_ENABLE_IRQ()    ((void)(g_sim_primask = 0U))

#define OSAL_PORT_PEND_SCHEDULE(id)                         \
    do {                                                     \
        if ((uint8_t)(id) < 32U) {                          \
            g_sim_pending |= (uint32_t)1U << (id);           \
        }                                                    \
    } while (0)

#define OSAL_PORT_MEMSET(dst, val, size)  memset((dst), (val), (size))

#define OSAL_PORT_ASSERT(expr)                              \
    do {                                                     \
        if (!(expr)) {                                       \
            fprintf(stderr, "OSAL assert: %s:%d\n",          \
                    __FILE__, __LINE__);                     \
            abort();                                         \
        }                                                    \
    } while (0)

#endif /* OSAL_PORT_USER_H */
