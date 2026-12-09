/**
 * @file test_core.c
 * @brief Host tests: lifecycle, events, scheduling order, pend routing,
 *        critical sections, broadcast and statistics.
 *
 * SPDX-License-Identifier: MIT
 */

#include "harness.h"

#define EVT_A (1UL << 0)
#define EVT_B (1UL << 1)
#define EVT_C (1UL << 2)

//==================== Subject before init ====================
#if OSAL_SUBSCRIBE_ENABLE
/* Must stay the first test: the subject is never initialized before it. */
static void test_subject_uninitialized(void) {
    CHECK_EQ(osal_init(&g_tcb[0], 0xFF), OSAL_OK);
    CHECK_EQ(osal_publish_evt(EVT_A), OSAL_ERR_INVALID);
    CHECK_EQ(osal_subject_add_tcb(&g_tcb[0]), OSAL_ERR_INVALID);
}
#endif

//==================== Lifecycle ====================
static void test_init_rejects_null(void) {
    CHECK_ASSERTS(osal_init(NULL, 0xFF), OSAL_ERR_INVALID);
}

static void test_lifecycle(void) {
    static SWI_TCB_t uninit;
    SUB_TASK_PARAM_t param;

    /* An uninitialized TCB is rejected by every entry point. */
    memset(&uninit, 0, sizeof(uninit));
    uninit._internal.mTaskAllocate = MAX_OSAL_SUB_TASK + 1;
    memset(&param, 0, sizeof(param));
    param.pOsalTcb = &uninit;
    param.pSubTaskHandle = rec_handler;
    CHECK_ASSERTS(osal_task_create(&g_task[0], NULL), OSAL_ERR_INVALID);
    CHECK_EQ(osal_task_create(&g_task[0], &param), OSAL_ERR_INVALID);
    CHECK_ASSERTS(osal_deinit(&uninit), OSAL_ERR_INVALID);
    CHECK_EQ(osal_run(&uninit), OSAL_ERR_INVALID);
    CHECK_ASSERTS(osal_run(NULL), OSAL_ERR_INVALID);

    /* Slots are allocated in order until the TCB is full. */
    CHECK_EQ(osal_init(&g_tcb[0], 0xFF), OSAL_OK);
    param.pOsalTcb = &g_tcb[0];
    param.pSubTaskHandle = NULL;
    CHECK_ASSERTS(osal_task_create(&g_task[0], &param), OSAL_ERR_INVALID);
    param.pSubTaskHandle = rec_handler;
    param.mPriority = MAX_OSAL_SUB_TASK;
    CHECK_ASSERTS(osal_task_create(&g_task[0], &param), OSAL_ERR_INVALID);
    for (uint8_t i = 0; i < MAX_OSAL_SUB_TASK; i++) {
        make_task(&g_task[i], &g_tcb[0], i, 0, rec_handler);
        CHECK_EQ(g_task[i]._internal.mTaskSlot, i);
    }
    param.mPriority = 0;
    CHECK_EQ(osal_task_create(&g_task[MAX_OSAL_SUB_TASK], &param),
             OSAL_ERR_RESOURCE);

    /* Deinit clears the tables and unbinds the tasks. */
    CHECK_EQ(osal_deinit(&g_tcb[0]), OSAL_OK);
    CHECK_EQ(g_tcb[0]._internal.mTaskAllocate, 0);
    for (unsigned i = 0; i < MAX_OSAL_SUB_TASK; i++) {
        CHECK(g_tcb[0]._internal.mSubTasks[i] == NULL);
        CHECK(g_tcb[0]._internal.mSubTaskHook[i] == NULL);
        CHECK_EQ(g_tcb[0]._internal.mEvtFlag[i], 0U);
#if OSAL_SUBSCRIBE_ENABLE
        CHECK_EQ(g_tcb[0]._internal.mEvtSubscrMask[i], 0U);
#endif
    }
    CHECK_EQ(osal_task_send_evt(&g_task[0], EVT_A), OSAL_ERR_INVALID);
    CHECK_EQ(osal_run(&g_tcb[0]), OSAL_ERR_INVALID);

    /* A deinitialized TCB can be initialized again. */
    CHECK_EQ(osal_init(&g_tcb[0], 0xFF), OSAL_OK);
    make_task(&g_task[0], &g_tcb[0], 0, 0, rec_handler);
    CHECK_EQ(g_task[0]._internal.mTaskSlot, 0);
}

//==================== Events ====================
static void test_events_accumulate_and_clear(void) {
    CHECK_EQ(osal_init(&g_tcb[0], 0xFF), OSAL_OK);
    make_task(&g_task[0], &g_tcb[0], 0, 0, rec_handler);
    uint8_t slot = g_task[0]._internal.mTaskSlot;

    CHECK_EQ(osal_task_send_evt(&g_task[0], EVT_A), OSAL_OK);
    CHECK_EQ(osal_task_send_evt(&g_task[0], EVT_C), OSAL_OK);
    CHECK_EQ(osal_task_evt_get(&g_tcb[0], slot), EVT_A | EVT_C);
    CHECK_EQ(osal_task_evt_get(&g_tcb[0], slot), 0U);

    /* Two posts before a run give one handler call with both bits. */
    CHECK_EQ(osal_task_send_evt(&g_task[0], EVT_A), OSAL_OK);
    CHECK_EQ(osal_task_send_evt(&g_task[0], EVT_B), OSAL_OK);
    CHECK_EQ(osal_run(&g_tcb[0]), OSAL_OK);
    CHECK_EQ(g_log_n, 1U);
    CHECK_EQ(g_log[0].evt, EVT_A | EVT_B);
    CHECK_EQ(osal_run(&g_tcb[0]), OSAL_OK);
    CHECK_EQ(g_log_n, 1U);

    CHECK_ASSERTS(osal_task_send_evt(&g_task[0], 0), OSAL_ERR_INVALID);
    CHECK_ASSERTS(osal_task_send_evt(NULL, EVT_A), OSAL_ERR_INVALID);
    CHECK_ASSERTS(osal_task_evt_get(NULL, 0), 0U);
    CHECK_ASSERTS(osal_task_evt_get(&g_tcb[0], MAX_OSAL_SUB_TASK), 0U);
}

static unsigned s_lazy_runs;

static int lazy_handler(void *me, uint8_t idx) {
    (void)me;
    (void)idx;
    s_lazy_runs++;
    return 0;
}

static void test_handler_without_evt_get_runs_again(void) {
    s_lazy_runs = 0;
    CHECK_EQ(osal_init(&g_tcb[0], 0xFF), OSAL_OK);
    make_task(&g_task[0], &g_tcb[0], 0, 0, lazy_handler);
    CHECK_EQ(osal_task_send_evt(&g_task[0], EVT_A), OSAL_OK);
    CHECK_EQ(osal_run(&g_tcb[0]), OSAL_OK);
    CHECK_EQ(osal_run(&g_tcb[0]), OSAL_OK);
    CHECK_EQ(s_lazy_runs, 2U);
}

//==================== Scheduling order ====================
#if MAX_OSAL_SUB_TASK >= 3
static void test_priority_order(void) {
    CHECK_EQ(osal_init(&g_tcb[0], 0xFF), OSAL_OK);
    make_task(&g_task[0], &g_tcb[0], 2, 0, rec_handler); /* slot 0 */
    make_task(&g_task[1], &g_tcb[0], 0, 0, rec_handler); /* slot 1 */
    make_task(&g_task[2], &g_tcb[0], 1, 0, rec_handler); /* slot 2 */

    for (unsigned i = 0; i < 3; i++) {
        CHECK_EQ(osal_task_send_evt(&g_task[i], EVT_A), OSAL_OK);
    }
    CHECK_EQ(osal_run(&g_tcb[0]), OSAL_OK);
    CHECK_EQ(g_log_n, 3U);
    CHECK_EQ(g_log[0].slot, 1);
    CHECK_EQ(g_log[1].slot, 2);
    CHECK_EQ(g_log[2].slot, 0);

    /* Only tasks with events run. */
    g_log_n = 0;
    CHECK_EQ(osal_task_send_evt(&g_task[0], EVT_B), OSAL_OK);
    CHECK_EQ(osal_run(&g_tcb[0]), OSAL_OK);
    CHECK_EQ(g_log_n, 1U);
    CHECK_EQ(g_log[0].slot, 0);
    CHECK_EQ(g_log[0].evt, EVT_B);
}

static void test_equal_priority_keeps_slot_order(void) {
    CHECK_EQ(osal_init(&g_tcb[0], 0xFF), OSAL_OK);
    make_task(&g_task[0], &g_tcb[0], 1, 0, rec_handler);
    make_task(&g_task[1], &g_tcb[0], 1, 0, rec_handler);
    CHECK_EQ(osal_task_send_evt(&g_task[1], EVT_A), OSAL_OK);
    CHECK_EQ(osal_task_send_evt(&g_task[0], EVT_A), OSAL_OK);
    CHECK_EQ(osal_run(&g_tcb[0]), OSAL_OK);

    /* A task created after the first run is merged into the order. */
    make_task(&g_task[2], &g_tcb[0], 0, 0, rec_handler);
    for (unsigned i = 0; i < 3; i++) {
        CHECK_EQ(osal_task_send_evt(&g_task[i], EVT_A), OSAL_OK);
    }
    CHECK_EQ(osal_run(&g_tcb[0]), OSAL_OK);

    CHECK_EQ(g_log_n, 5U);
    CHECK_EQ(g_log[0].slot, 0);
    CHECK_EQ(g_log[1].slot, 1);
    CHECK_EQ(g_log[2].slot, 2);
    CHECK_EQ(g_log[3].slot, 0);
    CHECK_EQ(g_log[4].slot, 1);
}
#endif

//==================== Pend routing ====================
#define SWI_ID_0 5U
#define SWI_ID_1 9U

static void test_send_pends_owner_scheduler(void) {
    CHECK_EQ(osal_init(&g_tcb[0], SWI_ID_0), OSAL_OK);
    CHECK_EQ(osal_init(&g_tcb[1], 0xFF), OSAL_OK);
    make_task(&g_task[0], &g_tcb[0], 0, 0, rec_handler);
    make_task(&g_task[1], &g_tcb[1], 0, 0, rec_handler);

    CHECK_EQ(osal_task_send_evt(&g_task[0], EVT_A), OSAL_OK);
    CHECK_EQ(g_pend_count[SWI_ID_0], 1U);
    CHECK_EQ(osal_task_send_evt(&g_task[1], EVT_A), OSAL_OK);
    CHECK_EQ(pend_total(), 1U);
}

/* Test 1 of the original board regression: a handler in one TCB posts to a
   task of another TCB, which pends that TCB's SWI. */
static int chain_handler(void *me, uint8_t idx) {
    uint32_t evt = osal_task_evt_get((SWI_TCB_t *)me, idx);
    if (evt & EVT_A) {
        CHECK_EQ(osal_task_send_evt(&g_task[1], EVT_C), OSAL_OK);
    }
    return 0;
}

static void test_chained_event_across_tcbs(void) {
    CHECK_EQ(osal_init(&g_tcb[0], 0xFF), OSAL_OK);
    CHECK_EQ(osal_init(&g_tcb[1], SWI_ID_1), OSAL_OK);
    make_task(&g_task[0], &g_tcb[0], 0, 0, chain_handler);
    make_task(&g_task[1], &g_tcb[1], 0, 0, rec_handler);

    CHECK_EQ(osal_task_send_evt(&g_task[0], EVT_A), OSAL_OK);
    CHECK_EQ(pend_total(), 0U);
    CHECK_EQ(osal_run(&g_tcb[0]), OSAL_OK);
    CHECK_EQ(g_pend_count[SWI_ID_1], 1U);
    CHECK_EQ(osal_run(&g_tcb[1]), OSAL_OK);
    CHECK_EQ(g_log_n, 1U);
    CHECK_EQ(g_log[0].tcb, 1);
    CHECK_EQ(g_log[0].evt, EVT_C);
}

//==================== Critical sections ====================
static void test_critical_section_keeps_caller_mask(void) {
    CHECK_EQ(osal_init(&g_tcb[0], 0xFF), OSAL_OK);
    make_task(&g_task[0], &g_tcb[0], 0, 0, rec_handler);

    /* Called with interrupts already disabled (e.g. from a masked ISR),
       OSAL must not enable them on exit. */
    g_port_primask = 1U;
    CHECK_EQ(osal_task_send_evt(&g_task[0], EVT_A), OSAL_OK);
    CHECK_EQ(g_port_primask, 1U);
    CHECK_EQ(osal_task_evt_get(&g_tcb[0], 0), EVT_A);
    CHECK_EQ(g_port_primask, 1U);
    g_port_primask = 0U;

    CHECK_EQ(osal_task_send_evt(&g_task[0], EVT_A), OSAL_OK);
    CHECK_EQ(g_port_primask, 0U);
}

//==================== Tick ====================
static void test_tick_counts(void) {
    uint32_t t0 = osal_get_tick();
    osal_tick_handler();
    osal_tick_handler();
    osal_tick_handler();
    CHECK_EQ(osal_get_tick() - t0, 3U);
}

//==================== Broadcast ====================
#if OSAL_SUBSCRIBE_ENABLE
#define SWI_ID_BC 4U

/* Test 2 of the original board regression, plus mask filtering. */
static void test_broadcast_delivers_matching_bits(void) {
    CHECK_EQ(osal_subject_init(), OSAL_OK);
    CHECK_EQ(osal_init(&g_tcb[0], SWI_ID_BC), OSAL_OK);
    CHECK_EQ(osal_init(&g_tcb[1], 0xFF), OSAL_OK);
    make_task(&g_task[0], &g_tcb[0], 0, EVT_A | EVT_B, rec_handler);
    make_task(&g_task[1], &g_tcb[0], 1, 0, rec_handler);
    make_task(&g_task[2], &g_tcb[1], 0, EVT_B, rec_handler);
    CHECK_EQ(osal_subject_add_tcb(&g_tcb[0]), OSAL_OK);
#if MAX_SWI_TCB >= 2
    CHECK_EQ(osal_subject_add_tcb(&g_tcb[1]), OSAL_OK);
#endif
    CHECK_EQ(osal_subject_add_tcb(&g_tcb[0]), OSAL_ERR_INVALID);
    CHECK_EQ(osal_subject_add_tcb(NULL), OSAL_ERR_INVALID);

    /* Only the subscribed bits reach a subscriber. */
    CHECK_EQ(osal_publish_evt(EVT_A | EVT_C), OSAL_OK);
    CHECK_EQ(g_pend_count[SWI_ID_BC], 1U);
    CHECK_EQ(osal_task_evt_get(&g_tcb[0], 0), EVT_A);
    CHECK_EQ(osal_task_evt_get(&g_tcb[0], 1), 0U);
    CHECK_EQ(osal_task_evt_get(&g_tcb[1], 0), 0U);

    CHECK_EQ(osal_publish_evt(EVT_B), OSAL_OK);
    CHECK_EQ(g_pend_count[SWI_ID_BC], 2U);
    CHECK_EQ(osal_task_evt_get(&g_tcb[0], 0), EVT_B);
#if MAX_SWI_TCB >= 2
    CHECK_EQ(osal_task_evt_get(&g_tcb[1], 0), EVT_B);
#endif

    /* Nothing subscribed: no event, no pend. */
    CHECK_EQ(osal_publish_evt(1UL << 31), OSAL_OK);
    CHECK_EQ(g_pend_count[SWI_ID_BC], 2U);

    /* Deinit removes the TCB from the subject. */
    CHECK_EQ(osal_deinit(&g_tcb[0]), OSAL_OK);
    CHECK_EQ(osal_publish_evt(EVT_A | EVT_B), OSAL_OK);
    CHECK_EQ(g_pend_count[SWI_ID_BC], 2U);
    CHECK_EQ(osal_subject_add_tcb(&g_tcb[0]), OSAL_ERR_INVALID);
}

static void test_subject_capacity(void) {
    static SWI_TCB_t tcbs[MAX_SWI_TCB + 1];

    CHECK_EQ(osal_subject_init(), OSAL_OK);
    for (unsigned i = 0; i <= MAX_SWI_TCB; i++) {
        CHECK_EQ(osal_init(&tcbs[i], 0xFF), OSAL_OK);
    }
    for (unsigned i = 0; i < MAX_SWI_TCB; i++) {
        CHECK_EQ(osal_subject_add_tcb(&tcbs[i]), OSAL_OK);
    }
    CHECK_EQ(osal_subject_add_tcb(&tcbs[MAX_SWI_TCB]), OSAL_ERR_RESOURCE);

    /* Removing one observer frees a place. */
    CHECK_EQ(osal_deinit(&tcbs[0]), OSAL_OK);
    CHECK_EQ(osal_subject_add_tcb(&tcbs[MAX_SWI_TCB]), OSAL_OK);
    for (unsigned i = 1; i <= MAX_SWI_TCB; i++) {
        CHECK_EQ(osal_deinit(&tcbs[i]), OSAL_OK);
    }
}

#if MAX_SWI_TCB >= 3
static void test_subject_remove_keeps_later_observers(void) {
    CHECK_EQ(osal_subject_init(), OSAL_OK);
    for (unsigned i = 0; i < 3; i++) {
        CHECK_EQ(osal_init(&g_tcb[i], 0xFF), OSAL_OK);
        make_task(&g_task[i], &g_tcb[i], 0, EVT_A, rec_handler);
        CHECK_EQ(osal_subject_add_tcb(&g_tcb[i]), OSAL_OK);
    }

    /* Remove the first observer, then make it able to receive again without
       registering it: an entry left in the subject would deliver to it. */
    CHECK_EQ(osal_deinit(&g_tcb[0]), OSAL_OK);
    CHECK_EQ(osal_init(&g_tcb[0], 0xFF), OSAL_OK);
    make_task(&g_task[0], &g_tcb[0], 0, EVT_A, rec_handler);

    CHECK_EQ(osal_publish_evt(EVT_A), OSAL_OK);
    CHECK_EQ(osal_task_evt_get(&g_tcb[0], 0), 0U);
    CHECK_EQ(osal_task_evt_get(&g_tcb[1], 0), EVT_A);
    CHECK_EQ(osal_task_evt_get(&g_tcb[2], 0), EVT_A);
}
#endif
#endif

//==================== Statistics ====================
#if OSAL_STATISTIC_ENABLE
static void test_statistics(void) {
    CHECK_EQ(osal_init(&g_tcb[0], 0xFF), OSAL_OK);
    make_task(&g_task[0], &g_tcb[0], 0, 0, rec_handler);

    for (unsigned i = 0; i < 2; i++) {
        CHECK_EQ(osal_task_send_evt(&g_task[0], EVT_A), OSAL_OK);
        CHECK_EQ(osal_run(&g_tcb[0]), OSAL_OK);
    }
    /* The test port advances 10 cycles per read: 10 per handler run. */
    CHECK_EQ(g_task[0]._internal.mExecCount, 2U);
    CHECK_EQ(g_task[0]._internal.mTotalTime, 20U);
    CHECK_EQ(g_tcb[0]._internal.mTotalSchedCount, 2U);

    osal_print_statistics(&g_tcb[0]);
    CHECK(strstr(g_print_buf, "Total Schedule Count: 2\n") != NULL);
    CHECK(strstr(g_print_buf, "\n0\t0\t\t2\t\t10\n") != NULL);

    g_print_buf[0] = '\0';
    osal_print_statistics(NULL);
    CHECK_EQ(g_print_buf[0], '\0');

    osal_task_reset_stats(&g_task[0]);
    osal_task_reset_stats(NULL);
    CHECK_EQ(g_task[0]._internal.mExecCount, 0U);
    CHECK_EQ(g_task[0]._internal.mTotalTime, 0U);
}
#endif

//==================== Registry ====================
#define TEST(fn) {#fn, fn}

const test_case_t g_core_tests[] = {
#if OSAL_SUBSCRIBE_ENABLE
    TEST(test_subject_uninitialized),
#endif
    TEST(test_init_rejects_null),
    TEST(test_lifecycle),
    TEST(test_events_accumulate_and_clear),
    TEST(test_handler_without_evt_get_runs_again),
#if MAX_OSAL_SUB_TASK >= 3
    TEST(test_priority_order),
    TEST(test_equal_priority_keeps_slot_order),
#endif
    TEST(test_send_pends_owner_scheduler),
    TEST(test_chained_event_across_tcbs),
    TEST(test_critical_section_keeps_caller_mask),
    TEST(test_tick_counts),
#if OSAL_SUBSCRIBE_ENABLE
    TEST(test_broadcast_delivers_matching_bits),
    TEST(test_subject_capacity),
#if MAX_SWI_TCB >= 3
    TEST(test_subject_remove_keeps_later_observers),
#endif
#endif
#if OSAL_STATISTIC_ENABLE
    TEST(test_statistics),
#endif
};
const size_t g_core_test_count = sizeof(g_core_tests) / sizeof(g_core_tests[0]);
