/**
 * @file harness.h
 * @brief Minimal host test harness for swi-osal.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef HARNESS_H
#define HARNESS_H

#include "osal.h"
#include "osal_port_user.h"

#include <setjmp.h>
#include <stddef.h>

//==================== Checks ====================
/* A failed check aborts the current test (longjmp back to the runner), so
   checks work inside handlers too. */
void test_fail(const char *file, int line, const char *msg);

#define CHECK(expr)                                                    \
    do {                                                               \
        if (!(expr)) {                                                 \
            test_fail(__FILE__, __LINE__, #expr);                      \
        }                                                              \
    } while (0)

#define CHECK_EQ(a, b) CHECK((a) == (b))

/* For a call that violates an OSAL_ASSERT: with asserts enabled it must
   assert; with asserts disabled it must return `ret`. */
extern jmp_buf g_assert_jmp;
extern int     g_expect_assert;

#if OSAL_ASSERT_ENABLE
#define CHECK_ASSERTS(call, ret)                                       \
    do {                                                               \
        g_expect_assert = 1;                                           \
        if (setjmp(g_assert_jmp) == 0) {                               \
            (void)(call);                                              \
            g_expect_assert = 0;                                       \
            test_fail(__FILE__, __LINE__, "expected assert: " #call);  \
        }                                                              \
        g_expect_assert = 0;                                           \
    } while (0)
#else
#define CHECK_ASSERTS(call, ret) CHECK((call) == (ret))
#endif

//==================== Port observation ====================
#define TEST_PEND_IDS 256U

extern unsigned g_pend_count[TEST_PEND_IDS];
extern char     g_print_buf[1024];

void port_reset(void);
unsigned pend_total(void);

//==================== Fixtures ====================
#define TEST_TCBS   3U
#define TEST_TASKS  (MAX_OSAL_SUB_TASK + 1)
#define TEST_TIMERS 12U

extern SWI_TCB_t g_tcb[TEST_TCBS];
extern SubTask_t g_task[TEST_TASKS];
#if OSAL_TIMER_ENABLE
extern OsalTimer_t g_timer[TEST_TIMERS];
#endif

/* One handler run, as recorded by rec_handler. */
typedef struct {
    int      tcb;   /* index in g_tcb, -1 if unknown */
    uint8_t  slot;
    uint32_t evt;
} run_rec_t;

#define TEST_LOG_MAX 64U
extern run_rec_t g_log[TEST_LOG_MAX];
extern unsigned  g_log_n;

/* Reads and clears its events, then appends them to g_log. */
int rec_handler(void *me, uint8_t idx);

/* Creates `task` in `tcb` and fails the test on error. */
void make_task(SubTask_t *task, SWI_TCB_t *tcb, uint8_t prio,
               uint32_t subscr, SubTask_Handler handler);

//==================== Registry ====================
typedef void (*test_fn_t)(void);

typedef struct {
    const char *name;
    test_fn_t   fn;
} test_case_t;

extern const test_case_t g_core_tests[];
extern const size_t      g_core_test_count;
extern const test_case_t g_timer_tests[];
extern const size_t      g_timer_test_count;

#endif /* HARNESS_H */
