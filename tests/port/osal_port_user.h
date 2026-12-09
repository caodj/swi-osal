/**
 * @file osal_port_user.h
 * @brief Host test port: simulated interrupt mask, recorded scheduler pends,
 *        deterministic cycle counter, captured print output and assertions
 *        routed to the test harness.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef OSAL_PORT_USER_H
#define OSAL_PORT_USER_H

#include <stdint.h>
#include <string.h>

#if defined(__GNUC__)
#  define TEST_PRINTF_LIKE(f, a) __attribute__((format(printf, f, a)))
#else
#  define TEST_PRINTF_LIKE(f, a)
#endif

/* 1 = interrupts disabled, like PRIMASK. */
extern uint32_t g_port_primask;

void     test_port_pend(uint8_t id);
uint32_t test_port_cycles(void);
void     test_port_assert_failed(int line);
void     test_port_print(const char *fmt, ...) TEST_PRINTF_LIKE(1, 2);

#define OSAL_PORT_GET_PRIMASK()   (g_port_primask)
#define OSAL_PORT_DISABLE_IRQ()   ((void)(g_port_primask = 1U))
#define OSAL_PORT_ENABLE_IRQ()    ((void)(g_port_primask = 0U))

#define OSAL_PORT_PEND_SCHEDULE(id)                     \
    do {                                                 \
        if ((uint8_t)(id) != 0xFFU) {                   \
            test_port_pend((uint8_t)(id));              \
        }                                                \
    } while (0)

#define OSAL_PORT_MEMSET(dst, val, size)  memset((dst), (val), (size))

#define OSAL_PORT_ASSERT(expr)                          \
    do {                                                 \
        if (!(expr)) {                                   \
            test_port_assert_failed(__LINE__);           \
        }                                                \
    } while (0)

#define OSAL_PORT_CYCLE_COUNTER_INIT()  ((void)0)
#define OSAL_PORT_GET_CYCLE_COUNT()     test_port_cycles()
#define OSAL_PORT_PRINT(...)            test_port_print(__VA_ARGS__)

#endif /* OSAL_PORT_USER_H */
