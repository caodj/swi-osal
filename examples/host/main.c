/**
 * @file main.c
 * @brief swi-osal host demo: a simulated MCU with one software interrupt
 *        (SWI) and a main loop, run for 1000 ticks of 1 ms.
 *
 *   SWI TCB (swiId 0)                 main-loop TCB (swiId 0xFF)
 *   +-- timer host (prio 0)           +-- logger (prio 0)
 *   +-- blink      (prio 1)  --LED changed broadcast-->  logger
 *
 * - A periodic soft timer toggles the LED every 250 ms; the blink task
 *   publishes a broadcast that the logger in the main loop prints.
 * - At 600 ms a simulated button ISR posts an event to the blink task,
 *   which restarts the timer with a 100 ms period.
 *
 * Every tick runs the "SysTick ISR" (osal_tick_handler), then the pended
 * SWI (osal_run of the SWI TCB), then one main-loop pass.
 *
 * SPDX-License-Identifier: MIT
 */

#include "osal.h"
#include "osal_port_user.h"

#include <stdio.h>

#if !OSAL_TIMER_ENABLE || !OSAL_SUBSCRIBE_ENABLE
#error "the host demo needs OSAL_TIMER_ENABLE and OSAL_SUBSCRIBE_ENABLE"
#endif

uint32_t g_sim_primask;
uint32_t g_sim_pending;

#define SWI_ID        0U
#define SIM_TICKS     1000U
#define BUTTON_TICK   600U

/* Event bits belong to one sub-task, so different sub-tasks reuse bit 0. */
#define EVT_TIMER_SVC    (1UL << 0)  /* timer host: run the timer service */
#define EVT_BLINK        (1UL << 0)  /* blink: blink timer expired */
#define EVT_BUTTON       (1UL << 1)  /* blink: button pressed */
#define EVT_LED_CHANGED  (1UL << 0)  /* broadcast, subscribed by the logger */

static SWI_TCB_t   s_swi_tcb;   /* scheduled from the simulated SWI */
static SWI_TCB_t   s_main_tcb;  /* polled by the main loop */
static SubTask_t   s_host, s_blink, s_logger;
static OsalTimer_t s_blink_timer;

static unsigned s_led, s_toggles, s_logged;

static int host_handler(void *me, uint8_t idx)
{
    if (osal_task_evt_get(me, idx) & EVT_TIMER_SVC) {
        osal_timer_service();
    }
    return 0;
}

static int blink_handler(void *me, uint8_t idx)
{
    uint32_t evt = osal_task_evt_get(me, idx);

    if (evt & EVT_BUTTON) {
        printf("[%4lu ms] button: blink period 100 ms\n",
               (unsigned long)osal_get_tick());
        (void)osal_timer_restart(&s_blink_timer, 100);
    }
    if (evt & EVT_BLINK) {
        s_led ^= 1U;
        s_toggles++;
        (void)osal_publish_evt(EVT_LED_CHANGED);
    }
    return 0;
}

static int logger_handler(void *me, uint8_t idx)
{
    if (osal_task_evt_get(me, idx) & EVT_LED_CHANGED) {
        s_logged++;
        printf("[%4lu ms] LED %s\n", (unsigned long)osal_get_tick(),
               s_led ? "on" : "off");
    }
    return 0;
}

static osal_err_t create_task(SubTask_t *task, SWI_TCB_t *tcb,
                              SubTask_Handler handler, uint8_t prio,
                              uint32_t subscr)
{
    SUB_TASK_PARAM_t param = {
        .pOsalTcb = tcb,
        .pSubTaskHandle = handler,
        .mPriority = prio,
        .mEvtSubscrMask = subscr,
    };
    return osal_task_create(task, &param);
}

#define TRY(call)                                               \
    do {                                                        \
        if ((call) != OSAL_OK) {                                \
            fprintf(stderr, "setup failed: %s\n", #call);       \
            return 1;                                           \
        }                                                       \
    } while (0)

static int setup(void)
{
    const OsalTimerHost_t host = {&s_host, EVT_TIMER_SVC};

    TRY(osal_init(&s_swi_tcb, SWI_ID));
    TRY(osal_init(&s_main_tcb, 0xFF));
    TRY(create_task(&s_host, &s_swi_tcb, host_handler, 0, 0));
    TRY(create_task(&s_blink, &s_swi_tcb, blink_handler, 1, 0));
    TRY(create_task(&s_logger, &s_main_tcb, logger_handler, 0,
                    EVT_LED_CHANGED));

    TRY(osal_subject_init());
    TRY(osal_subject_add_tcb(&s_main_tcb));

    TRY(osal_timer_engine_bind(&host));
    TRY(osal_timer_create(&s_blink_timer, &s_blink, EVT_BLINK,
                          OSAL_TIMER_PERIODIC));
    TRY(osal_timer_start(&s_blink_timer, 250));
    return 0;
}

int main(void)
{
    if (setup() != 0) {
        return 1;
    }

    for (uint32_t t = 1; t <= SIM_TICKS; t++) {
        osal_tick_handler();                        /* SysTick ISR */
        if (t == BUTTON_TICK) {
            (void)osal_task_send_evt(&s_blink, EVT_BUTTON); /* button ISR */
        }
        while (g_sim_pending & (1U << SWI_ID)) {    /* NVIC runs the SWI */
            g_sim_pending &= ~(1U << SWI_ID);
            (void)osal_run(&s_swi_tcb);
        }
        (void)osal_run(&s_main_tcb);                /* main-loop pass */
    }

    printf("%u toggles, %u log lines\n", s_toggles, s_logged);
    return (s_toggles == 6U && s_logged == 6U) ? 0 : 1;
}
