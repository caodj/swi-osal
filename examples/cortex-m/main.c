/**
 * @file main.c
 * @brief swi-osal on a Cortex-M MCU.
 *
 * - SysTick (1 ms) calls osal_tick_handler().
 * - A peripheral interrupt the application does not use serves as the
 *   software interrupt (SWI); its handler runs the SWI TCB.
 * - The main loop polls a second TCB and sleeps between interrupts.
 *
 *   SWI TCB (APP_SWI_IRQn)           main-loop TCB (swiId 0xFF)
 *   +-- timer host (prio 0)          +-- uptime (prio 0)
 *   +-- blink      (prio 1)  --one-second broadcast-->  uptime
 *
 * To adapt: set the device header in osal_port_user.h, define APP_SWI_IRQn
 * and APP_SWI_IRQHandler (for example SPI3_IRQn and SPI3_IRQHandler on
 * STM32F4), and implement board_led_toggle().
 *
 * SPDX-License-Identifier: MIT
 */

#include "osal.h"
#include "osal_port_user.h"   /* CMSIS device header and port */

#ifndef APP_SWI_IRQn
#error "define APP_SWI_IRQn and APP_SWI_IRQHandler for your device"
#endif
#if !OSAL_TIMER_ENABLE || !OSAL_SUBSCRIBE_ENABLE
#error "this example needs OSAL_TIMER_ENABLE and OSAL_SUBSCRIBE_ENABLE"
#endif

#define BLINK_PERIOD_MS  500U

/* Event bits belong to one sub-task, so different sub-tasks reuse bit 0. */
#define EVT_TIMER_SVC  (1UL << 0)  /* timer host: run the timer service */
#define EVT_BLINK      (1UL << 0)  /* blink: blink timer expired */
#define EVT_SECOND     (1UL << 0)  /* broadcast, subscribed by uptime */

static SWI_TCB_t   s_swi_tcb;
static SWI_TCB_t   s_main_tcb;
static SubTask_t   s_host, s_blink, s_uptime;
static OsalTimer_t s_blink_timer;

static volatile uint32_t s_uptime_s;  /* watch it in a debugger */

/* Board hook: drive an LED here. */
__WEAK void board_led_toggle(void)
{
}

static int host_handler(void *me, uint8_t idx)
{
    if (osal_task_evt_get(me, idx) & EVT_TIMER_SVC) {
        osal_timer_service();
    }
    return 0;
}

static int blink_handler(void *me, uint8_t idx)
{
    static uint32_t toggles;

    if (osal_task_evt_get(me, idx) & EVT_BLINK) {
        board_led_toggle();
        if (++toggles % (1000U / BLINK_PERIOD_MS) == 0U) {
            (void)osal_publish_evt(EVT_SECOND);
        }
    }
    return 0;
}

static int uptime_handler(void *me, uint8_t idx)
{
    if (osal_task_evt_get(me, idx) & EVT_SECOND) {
        s_uptime_s++;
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

static osal_err_t app_setup(void)
{
    const OsalTimerHost_t host = {&s_host, EVT_TIMER_SVC};
    osal_err_t err = OSAL_OK;

    if (err == OSAL_OK) err = osal_init(&s_swi_tcb, (uint8_t)APP_SWI_IRQn);
    if (err == OSAL_OK) err = osal_init(&s_main_tcb, 0xFF);
    if (err == OSAL_OK) err = create_task(&s_host, &s_swi_tcb, host_handler, 0, 0);
    if (err == OSAL_OK) err = create_task(&s_blink, &s_swi_tcb, blink_handler, 1, 0);
    if (err == OSAL_OK) err = create_task(&s_uptime, &s_main_tcb, uptime_handler, 0, EVT_SECOND);
    if (err == OSAL_OK) err = osal_subject_init();
    if (err == OSAL_OK) err = osal_subject_add_tcb(&s_main_tcb);
    if (err == OSAL_OK) err = osal_timer_engine_bind(&host);
    if (err == OSAL_OK) err = osal_timer_create(&s_blink_timer, &s_blink, EVT_BLINK, OSAL_TIMER_PERIODIC);
    if (err == OSAL_OK) err = osal_timer_start(&s_blink_timer, BLINK_PERIOD_MS);
    return err;
}

/* The SWI: pended by OSAL whenever a sub-task of s_swi_tcb gets an event. */
void APP_SWI_IRQHandler(void)
{
    (void)osal_run(&s_swi_tcb);
}

void SysTick_Handler(void)
{
    osal_tick_handler();
}

int main(void)
{
    if (app_setup() != OSAL_OK) {
        for (;;) {
        }
    }

    /* Lowest priority: the SWI preempts the main loop and is preempted by
     * every interrupt that posts events. SysTick_Config() also gives
     * SysTick the lowest priority. */
    NVIC_SetPriority(APP_SWI_IRQn, (1UL << __NVIC_PRIO_BITS) - 1UL);
    NVIC_EnableIRQ(APP_SWI_IRQn);
    (void)SysTick_Config(SystemCoreClock / 1000U);

    for (;;) {
        (void)osal_run(&s_main_tcb);
        /* An event posted between osal_run() and __WFI() waits for the next
         * interrupt, at most one tick with SysTick running. */
        __WFI();
    }
}
