/**
 * @file test_timer.c
 * @brief Host tests: soft timers in polling and host mode, delta-list
 *        ordering, delayed-service compensation and the service batch limit.
 *
 * SPDX-License-Identifier: MIT
 */

#include "harness.h"

#if OSAL_TIMER_ENABLE

#define BIT(i)  ((uint32_t)1U << (i))
#define EVT_T   BIT(0)
#define EVT_SVC BIT(31)
#define SWI_ID_HOST 7U

static void tick(unsigned n) {
    while (n-- > 0U) {
        osal_tick_handler();
    }
}

static uint32_t take(SubTask_t *task) {
    return osal_task_evt_get(task->_internal.pSwiTcb, task->_internal.mTaskSlot);
}

/* Ticks once, services, and returns the target's events. */
static uint32_t step(SubTask_t *task) {
    osal_tick_handler();
    osal_timer_service();
    return take(task);
}

static unsigned popcount32(uint32_t v) {
    unsigned n = 0;
    for (; v != 0U; v &= v - 1U) {
        n++;
    }
    return n;
}

static void setup_target(void) {
    CHECK_EQ(osal_init(&g_tcb[0], 0xFF), OSAL_OK);
    make_task(&g_task[0], &g_tcb[0], 0, 0, rec_handler);
}

//==================== Polling mode ====================
static void test_oneshot_polling(void) {
    setup_target();
    CHECK_EQ(osal_timer_create(&g_timer[0], &g_task[0], EVT_T,
                               OSAL_TIMER_ONESHOT), OSAL_OK);
    CHECK_EQ(osal_timer_start(&g_timer[0], 3), OSAL_OK);
    CHECK_EQ(osal_timer_remaining(&g_timer[0]), 3U);

    CHECK_EQ(step(&g_task[0]), 0U);
    CHECK_EQ(step(&g_task[0]), 0U);
    CHECK_EQ(osal_timer_remaining(&g_timer[0]), 1U);
    CHECK_EQ(step(&g_task[0]), EVT_T);
    CHECK_EQ(osal_timer_remaining(&g_timer[0]), 0U);
    CHECK_EQ(g_timer[0]._internal.mActive, 0);

    for (unsigned i = 0; i < 5; i++) {
        CHECK_EQ(step(&g_task[0]), 0U);
    }
    /* Polling mode never pends a scheduler. */
    CHECK_EQ(pend_total(), 0U);
}

static void test_zero_and_limit_ticks(void) {
    setup_target();
    CHECK_EQ(osal_timer_create(&g_timer[0], &g_task[0], EVT_T,
                               OSAL_TIMER_ONESHOT), OSAL_OK);
    CHECK_EQ(osal_timer_start(&g_timer[0], 0), OSAL_OK);
    CHECK_EQ(take(&g_task[0]), EVT_T);
    CHECK_EQ(g_timer[0]._internal.mActive, 0);

    CHECK_EQ(osal_timer_start(&g_timer[0], 0x80000000UL), OSAL_ERR_RESOURCE);
    CHECK_EQ(osal_timer_start(&g_timer[0], 0x7FFFFFFFUL), OSAL_OK);
    CHECK_EQ(osal_timer_remaining(&g_timer[0]), 0x7FFFFFFFUL);

    CHECK_EQ(osal_timer_create(&g_timer[1], &g_task[0], EVT_T,
                               OSAL_TIMER_PERIODIC), OSAL_OK);
    CHECK_ASSERTS(osal_timer_start(&g_timer[1], 0), OSAL_ERR_INVALID);
}

static void test_periodic_reload(void) {
    unsigned fired[4];
    unsigned n = 0;

    setup_target();
    CHECK_EQ(osal_timer_create(&g_timer[0], &g_task[0], EVT_T,
                               OSAL_TIMER_PERIODIC), OSAL_OK);
    CHECK_EQ(osal_timer_start(&g_timer[0], 4), OSAL_OK);
    for (unsigned t = 1; t <= 12; t++) {
        if (step(&g_task[0]) == EVT_T) {
            CHECK(n < 4U);
            fired[n++] = t;
        }
    }
    CHECK_EQ(n, 3U);
    CHECK_EQ(fired[0], 4U);
    CHECK_EQ(fired[1], 8U);
    CHECK_EQ(fired[2], 12U);
    CHECK_EQ(osal_timer_stop(&g_timer[0]), OSAL_OK);
    CHECK_EQ(step(&g_task[0]), 0U);
}

/* Periodic reload is relative to the service call: a late service shifts
   the phase of later periods (documented behavior). */
static void test_periodic_late_service_shifts_phase(void) {
    setup_target();
    CHECK_EQ(osal_timer_create(&g_timer[0], &g_task[0], EVT_T,
                               OSAL_TIMER_PERIODIC), OSAL_OK);
    CHECK_EQ(osal_timer_start(&g_timer[0], 3), OSAL_OK);
    tick(5);                 /* due at 3, serviced at 5 */
    osal_timer_service();
    CHECK_EQ(take(&g_task[0]), EVT_T);
    CHECK_EQ(osal_timer_remaining(&g_timer[0]), 3U);
    CHECK_EQ(step(&g_task[0]), 0U);
    CHECK_EQ(step(&g_task[0]), 0U);
    CHECK_EQ(step(&g_task[0]), EVT_T);  /* at 8, not 6 */
}

//==================== Delta list ====================
static void test_delta_list_order(void) {
    static const uint32_t dur[] = {5, 3, 8, 3, 1};
    const unsigned count = sizeof(dur) / sizeof(dur[0]);
    unsigned fired_at[sizeof(dur) / sizeof(dur[0])] = {0};

    setup_target();
    for (unsigned i = 0; i < count; i++) {
        CHECK_EQ(osal_timer_create(&g_timer[i], &g_task[0], BIT(i),
                                   OSAL_TIMER_ONESHOT), OSAL_OK);
        CHECK_EQ(osal_timer_start(&g_timer[i], dur[i]), OSAL_OK);
    }
    for (unsigned i = 0; i < count; i++) {
        CHECK_EQ(osal_timer_remaining(&g_timer[i]), dur[i]);
    }
    for (unsigned t = 1; t <= 10; t++) {
        uint32_t evt = step(&g_task[0]);
        for (unsigned i = 0; i < count; i++) {
            if (evt & (BIT(i))) {
                CHECK_EQ(fired_at[i], 0U);
                fired_at[i] = t;
            }
        }
    }
    for (unsigned i = 0; i < count; i++) {
        CHECK_EQ(fired_at[i], dur[i]);
    }
}

static void test_stop_middle_keeps_others(void) {
    setup_target();
    for (unsigned i = 0; i < 3; i++) {
        CHECK_EQ(osal_timer_create(&g_timer[i], &g_task[0], BIT(i),
                                   OSAL_TIMER_ONESHOT), OSAL_OK);
        CHECK_EQ(osal_timer_start(&g_timer[i], 2U * (i + 1U)), OSAL_OK);
    }
    CHECK_EQ(step(&g_task[0]), 0U);
    CHECK_EQ(osal_timer_stop(&g_timer[1]), OSAL_OK);
    CHECK_EQ(osal_timer_stop(&g_timer[1]), OSAL_OK);   /* idempotent */
    CHECK_EQ(osal_timer_remaining(&g_timer[1]), 0U);
    CHECK_EQ(osal_timer_remaining(&g_timer[2]), 5U);

    CHECK_EQ(step(&g_task[0]), BIT(0));   /* t = 2 */
    for (unsigned t = 3; t < 6; t++) {
        CHECK_EQ(step(&g_task[0]), 0U);
    }
    CHECK_EQ(step(&g_task[0]), BIT(2));   /* t = 6 */
}

static void test_restart(void) {
    setup_target();
    CHECK_EQ(osal_timer_create(&g_timer[0], &g_task[0], EVT_T,
                               OSAL_TIMER_ONESHOT), OSAL_OK);
    CHECK_EQ(osal_timer_start(&g_timer[0], 5), OSAL_OK);
    tick(3);
    osal_timer_service();
    CHECK_EQ(osal_timer_restart(&g_timer[0], 5), OSAL_OK);
    /* Starting an active timer again relinks it, never duplicates it. */
    CHECK_EQ(osal_timer_start(&g_timer[0], 5), OSAL_OK);
    CHECK(g_timer[0]._internal.pNext == NULL);
    for (unsigned t = 1; t < 5; t++) {
        CHECK_EQ(step(&g_task[0]), 0U);
    }
    CHECK_EQ(step(&g_task[0]), EVT_T);
    CHECK_EQ(step(&g_task[0]), 0U);
}

/* An expired head left unserviced must not stop later timers from
   advancing (see the comment in osal_tick_handler). */
static void test_delayed_service_compensation(void) {
    static const uint32_t dur[] = {2, 5, 7};

    setup_target();
    for (unsigned i = 0; i < 3; i++) {
        CHECK_EQ(osal_timer_create(&g_timer[i], &g_task[0], BIT(i),
                                   OSAL_TIMER_ONESHOT), OSAL_OK);
        CHECK_EQ(osal_timer_start(&g_timer[i], dur[i]), OSAL_OK);
    }
    tick(5);
    CHECK_EQ(osal_timer_remaining(&g_timer[0]), 0U);
    CHECK_EQ(osal_timer_remaining(&g_timer[1]), 0U);
    CHECK_EQ(osal_timer_remaining(&g_timer[2]), 2U);

    osal_timer_service();
    CHECK_EQ(take(&g_task[0]), (BIT(0)) | (BIT(1)));
    CHECK_EQ(step(&g_task[0]), 0U);
    CHECK_EQ(step(&g_task[0]), BIT(2));
}

//==================== Host mode ====================
static int host_handler(void *me, uint8_t idx) {
    uint32_t evt = osal_task_evt_get((SWI_TCB_t *)me, idx);
    if (evt & EVT_SVC) {
        osal_timer_service();
    }
    CHECK(g_log_n < TEST_LOG_MAX);
    g_log[g_log_n].tcb = 0;
    g_log[g_log_n].slot = idx;
    g_log[g_log_n].evt = evt;
    g_log_n++;
    return 0;
}

static void setup_host(void) {
    OsalTimerHost_t host;

    CHECK_EQ(osal_init(&g_tcb[0], SWI_ID_HOST), OSAL_OK);
    make_task(&g_task[0], &g_tcb[0], 1, 0, rec_handler);  /* target */
    make_task(&g_task[1], &g_tcb[0], 0, 0, host_handler); /* host */
    host.pHostTask = &g_task[1];
    host.mSvcEvt = EVT_SVC;
    CHECK_EQ(osal_timer_engine_bind(&host), OSAL_OK);
}

static void test_host_mode(void) {
    setup_host();
    CHECK_EQ(osal_timer_create(&g_timer[0], &g_task[0], EVT_T,
                               OSAL_TIMER_ONESHOT), OSAL_OK);
    CHECK_EQ(osal_timer_create(&g_timer[1], &g_task[0], BIT(1),
                               OSAL_TIMER_ONESHOT), OSAL_OK);
    CHECK_EQ(osal_timer_start(&g_timer[0], 2), OSAL_OK);
    CHECK_EQ(osal_timer_start(&g_timer[1], 10), OSAL_OK);

    tick(1);
    CHECK_EQ(pend_total(), 0U);
    tick(1);
    CHECK_EQ(g_pend_count[SWI_ID_HOST], 1U);

    /* While the expired head waits for the service, ticks do not post
       the service event again. */
    tick(3);
    CHECK_EQ(g_pend_count[SWI_ID_HOST], 1U);

    /* One pass: the host (priority 0) services, then the target runs. */
    CHECK_EQ(osal_run(&g_tcb[0]), OSAL_OK);
    CHECK_EQ(g_log_n, 2U);
    CHECK_EQ(g_log[0].slot, 1);
    CHECK_EQ(g_log[0].evt, EVT_SVC);
    CHECK_EQ(g_log[1].slot, 0);
    CHECK_EQ(g_log[1].evt, EVT_T);
    CHECK_EQ(osal_timer_remaining(&g_timer[1]), 5U);
}

static void test_service_batch_limit(void) {
    const unsigned count = 10;

    setup_host();
    for (unsigned i = 0; i < count; i++) {
        CHECK_EQ(osal_timer_create(&g_timer[i], &g_task[0], BIT(i),
                                   OSAL_TIMER_ONESHOT), OSAL_OK);
        CHECK_EQ(osal_timer_start(&g_timer[i], 1), OSAL_OK);
    }
    tick(1);
    CHECK_EQ(take(&g_task[1]), EVT_SVC);

    /* At most 8 expiries per call; the rest re-post the service event. */
    osal_timer_service();
    CHECK_EQ(popcount32(take(&g_task[0])), 8U);
    CHECK_EQ(take(&g_task[1]), EVT_SVC);
    osal_timer_service();
    CHECK_EQ(popcount32(take(&g_task[0])), 2U);
    CHECK_EQ(take(&g_task[1]), 0U);
}

static void test_deinit_cancels_timers_and_host(void) {
    OsalTimerHost_t host;

    CHECK_EQ(osal_init(&g_tcb[0], 0xFF), OSAL_OK);
    CHECK_EQ(osal_init(&g_tcb[1], SWI_ID_HOST), OSAL_OK);
    CHECK_EQ(osal_init(&g_tcb[2], 0xFF), OSAL_OK);
    make_task(&g_task[0], &g_tcb[0], 0, 0, rec_handler);
    make_task(&g_task[1], &g_tcb[1], 0, 0, rec_handler);
    make_task(&g_task[2], &g_tcb[2], 0, 0, rec_handler);
    host.pHostTask = &g_task[1];
    host.mSvcEvt = EVT_SVC;
    CHECK_EQ(osal_timer_engine_bind(&host), OSAL_OK);

    /* Timers targeting a deinitialized TCB are cancelled. */
    CHECK_EQ(osal_timer_create(&g_timer[0], &g_task[0], EVT_T,
                               OSAL_TIMER_PERIODIC), OSAL_OK);
    CHECK_EQ(osal_timer_start(&g_timer[0], 3), OSAL_OK);
    CHECK_EQ(osal_deinit(&g_tcb[0]), OSAL_OK);
    CHECK_EQ(g_timer[0]._internal.mActive, 0);
    CHECK_EQ(osal_timer_remaining(&g_timer[0]), 0U);
    CHECK_EQ(osal_timer_start(&g_timer[0], 3), OSAL_ERR_INVALID);

    /* Deinitializing the host's TCB falls back to polling mode. */
    CHECK_EQ(osal_deinit(&g_tcb[1]), OSAL_OK);
    CHECK_EQ(osal_timer_create(&g_timer[1], &g_task[2], EVT_T,
                               OSAL_TIMER_ONESHOT), OSAL_OK);
    CHECK_EQ(osal_timer_start(&g_timer[1], 1), OSAL_OK);
    tick(1);
    CHECK_EQ(pend_total(), 0U);
    osal_timer_service();
    CHECK_EQ(take(&g_task[2]), EVT_T);
}

//==================== Argument checks ====================
static void test_timer_rejects_invalid(void) {
    static SubTask_t stale;
    OsalTimerHost_t host;

    setup_target();

    CHECK_ASSERTS(osal_timer_create(NULL, &g_task[0], EVT_T,
                                    OSAL_TIMER_ONESHOT), OSAL_ERR_INVALID);
    CHECK_ASSERTS(osal_timer_create(&g_timer[0], NULL, EVT_T,
                                    OSAL_TIMER_ONESHOT), OSAL_ERR_INVALID);
    CHECK_ASSERTS(osal_timer_create(&g_timer[0], &g_task[0], 0,
                                    OSAL_TIMER_ONESHOT), OSAL_ERR_INVALID);
    CHECK_EQ(osal_timer_create(&g_timer[0], &g_task[0], EVT_T,
                               (OsalTimerMode_t)2), OSAL_ERR_INVALID);

    /* A task that claims a slot it does not own is not bound. */
    memset(&stale, 0, sizeof(stale));
    stale._internal.pSwiTcb = &g_tcb[0];
    stale._internal.mTaskSlot = 0;
    CHECK_EQ(osal_timer_create(&g_timer[0], &stale, EVT_T,
                               OSAL_TIMER_ONESHOT), OSAL_ERR_INVALID);
    host.pHostTask = &stale;
    host.mSvcEvt = EVT_SVC;
    CHECK_EQ(osal_timer_engine_bind(&host), OSAL_ERR_INVALID);
    host.pHostTask = &g_task[0];
    host.mSvcEvt = 0;
    CHECK_EQ(osal_timer_engine_bind(&host), OSAL_ERR_INVALID);

    /* An active timer cannot be re-created. */
    CHECK_EQ(osal_timer_create(&g_timer[0], &g_task[0], EVT_T,
                               OSAL_TIMER_ONESHOT), OSAL_OK);
    CHECK_EQ(osal_timer_start(&g_timer[0], 4), OSAL_OK);
    CHECK_EQ(osal_timer_create(&g_timer[0], &g_task[0], EVT_T,
                               OSAL_TIMER_ONESHOT), OSAL_ERR_INVALID);

    memset(&g_timer[1], 0, sizeof(g_timer[1]));
    CHECK_ASSERTS(osal_timer_start(&g_timer[1], 1), OSAL_ERR_INVALID);
    CHECK_ASSERTS(osal_timer_start(NULL, 1), OSAL_ERR_INVALID);
    CHECK_ASSERTS(osal_timer_stop(NULL), OSAL_ERR_INVALID);
    CHECK_EQ(osal_timer_remaining(NULL), 0U);
}

//==================== Registry ====================
#define TEST(fn) {#fn, fn}

const test_case_t g_timer_tests[] = {
    TEST(test_oneshot_polling),
    TEST(test_zero_and_limit_ticks),
    TEST(test_periodic_reload),
    TEST(test_periodic_late_service_shifts_phase),
    TEST(test_delta_list_order),
    TEST(test_stop_middle_keeps_others),
    TEST(test_restart),
    TEST(test_delayed_service_compensation),
    TEST(test_host_mode),
    TEST(test_service_batch_limit),
    TEST(test_deinit_cancels_timers_and_host),
    TEST(test_timer_rejects_invalid),
};
const size_t g_timer_test_count = sizeof(g_timer_tests) / sizeof(g_timer_tests[0]);

#else

const test_case_t g_timer_tests[1] = {{NULL, NULL}};
const size_t g_timer_test_count = 0;

#endif /* OSAL_TIMER_ENABLE */
