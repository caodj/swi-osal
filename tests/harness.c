/**
 * @file harness.c
 * @brief Host test port implementation, fixtures and test runner.
 *
 * SPDX-License-Identifier: MIT
 */

#include "harness.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

//==================== Port ====================
uint32_t g_port_primask;
unsigned g_pend_count[TEST_PEND_IDS];
char     g_print_buf[1024];

static uint32_t s_cycles;
static size_t   s_print_len;

void test_port_pend(uint8_t id) { g_pend_count[id]++; }

/* Each read advances by 10 cycles, so one handler run measures 10 cycles. */
uint32_t test_port_cycles(void) {
    s_cycles += 10U;
    return s_cycles;
}

void test_port_print(const char *fmt, ...) {
    va_list ap;
    int n;

    if (s_print_len >= sizeof(g_print_buf) - 1U) {
        return;
    }
    va_start(ap, fmt);
    n = vsnprintf(g_print_buf + s_print_len, sizeof(g_print_buf) - s_print_len,
                  fmt, ap);
    va_end(ap);
    if (n > 0) {
        s_print_len += (size_t)n;
        if (s_print_len > sizeof(g_print_buf) - 1U) {
            s_print_len = sizeof(g_print_buf) - 1U;
        }
    }
}

jmp_buf g_assert_jmp;
int     g_expect_assert;

void test_port_assert_failed(int line) {
    if (g_expect_assert) {
        longjmp(g_assert_jmp, 1);
    }
    char msg[64];
    (void)snprintf(msg, sizeof(msg), "unexpected OSAL assert at osal.c:%d",
                   line);
    test_fail(__FILE__, __LINE__, msg);
}

void port_reset(void) {
    g_port_primask = 0U;
    memset(g_pend_count, 0, sizeof(g_pend_count));
    g_print_buf[0] = '\0';
    s_print_len = 0U;
}

unsigned pend_total(void) {
    unsigned total = 0U;
    for (unsigned i = 0U; i < TEST_PEND_IDS; i++) {
        total += g_pend_count[i];
    }
    return total;
}

//==================== Fixtures ====================
SWI_TCB_t g_tcb[TEST_TCBS];
SubTask_t g_task[TEST_TASKS];
#if OSAL_TIMER_ENABLE
OsalTimer_t g_timer[TEST_TIMERS];
#endif

run_rec_t g_log[TEST_LOG_MAX];
unsigned  g_log_n;

int rec_handler(void *me, uint8_t idx) {
    SWI_TCB_t *tcb = (SWI_TCB_t *)me;
    uint32_t evt = osal_task_evt_get(tcb, idx);
    int which = -1;

    for (unsigned i = 0U; i < TEST_TCBS; i++) {
        if (tcb == &g_tcb[i]) {
            which = (int)i;
        }
    }
    CHECK(g_log_n < TEST_LOG_MAX);
    g_log[g_log_n].tcb = which;
    g_log[g_log_n].slot = idx;
    g_log[g_log_n].evt = evt;
    g_log_n++;
    return 0;
}

void make_task(SubTask_t *task, SWI_TCB_t *tcb, uint8_t prio,
               uint32_t subscr, SubTask_Handler handler) {
    SUB_TASK_PARAM_t param;

    memset(&param, 0, sizeof(param));
    param.pOsalTcb = tcb;
    param.pSubTaskHandle = handler;
    param.mPriority = prio;
#if OSAL_SUBSCRIBE_ENABLE
    param.mEvtSubscrMask = subscr;
#else
    (void)subscr;
#endif
    CHECK_EQ(osal_task_create(task, &param), OSAL_OK);
}

static void fixtures_reset(void) {
    memset(g_tcb, 0, sizeof(g_tcb));
    memset(g_task, 0, sizeof(g_task));
#if OSAL_TIMER_ENABLE
    memset(g_timer, 0, sizeof(g_timer));
#endif
    memset(g_log, 0, sizeof(g_log));
    g_log_n = 0U;
}

/* Returns OSAL's global state (timer list, timer host, subject observers)
   to empty. Deinit cancels timers targeting a TCB and removes it from the
   subject. Never fails a test. */
static void fixtures_teardown(void) {
    g_expect_assert = 0;
    g_port_primask = 0U;
#if OSAL_TIMER_ENABLE
    (void)osal_timer_engine_bind(NULL);
    for (unsigned i = 0U; i < TEST_TIMERS; i++) {
        (void)osal_timer_stop(&g_timer[i]);
    }
#endif
    for (unsigned i = 0U; i < TEST_TCBS; i++) {
        if (g_tcb[i]._internal.mInitMagic != 0U) {
            (void)osal_deinit(&g_tcb[i]);
        }
    }
}

//==================== Runner ====================
static jmp_buf     s_test_jmp;
static int         s_in_test;
static const char *s_fail_file;
static int         s_fail_line;
static char        s_fail_msg[128];

void test_fail(const char *file, int line, const char *msg) {
    s_fail_file = file;
    s_fail_line = line;
    (void)snprintf(s_fail_msg, sizeof(s_fail_msg), "%s", msg);
    if (s_in_test) {
        s_in_test = 0;
        longjmp(s_test_jmp, 1);
    }
}

static int run_suite(const test_case_t *tests, size_t count) {
    static int failed;
    static size_t i;

    failed = 0;
    for (i = 0U; i < count; i++) {
        port_reset();
        fixtures_reset();
        s_fail_file = NULL;
        s_in_test = 1;
        if (setjmp(s_test_jmp) == 0) {
            tests[i].fn();
            s_in_test = 0;
            if (g_port_primask != 0U) {
                test_fail(__FILE__, __LINE__,
                          "interrupts left disabled (unbalanced critical section)");
            }
        }
        s_in_test = 0;
        fixtures_teardown();
        if (s_fail_file != NULL) {
            failed++;
            printf("[FAIL] %s\n       %s:%d: %s\n", tests[i].name, s_fail_file,
                   s_fail_line, s_fail_msg);
        } else {
            printf("[ OK ] %s\n", tests[i].name);
        }
    }
    return failed;
}

int main(void) {
    int failed = 0;

    printf("swi-osal host tests: ASSERT=%d STATISTIC=%d SUBSCRIBE=%d "
           "TIMER=%d MAX_OSAL_SUB_TASK=%d\n",
           OSAL_ASSERT_ENABLE, OSAL_STATISTIC_ENABLE, OSAL_SUBSCRIBE_ENABLE,
           OSAL_TIMER_ENABLE, MAX_OSAL_SUB_TASK);
    failed += run_suite(g_core_tests, g_core_test_count);
    failed += run_suite(g_timer_tests, g_timer_test_count);
    printf("%s: %d failed\n", failed ? "FAILED" : "PASSED", failed);
    return failed ? EXIT_FAILURE : EXIT_SUCCESS;
}
