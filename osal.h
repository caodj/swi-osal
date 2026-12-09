/**
 * @file osal.h
 * @brief swi-osal public API.
 *
 * Cooperative sub-tasks dispatched from a software interrupt (SWI) or a
 * main-loop poll, with point-to-point events, publish/subscribe broadcast
 * and delta-list soft timers. No dynamic memory allocation: every control
 * block is owned by the caller.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef OSAL_H
#define OSAL_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

//==================== Configuration ====================
/* Override any of these with compiler definitions (-DNAME=value). */

/** Maximum sub-tasks per TCB; also the exclusive upper bound of priorities. */
#ifndef MAX_OSAL_SUB_TASK
#define MAX_OSAL_SUB_TASK       7
#endif

/** Enable OSAL_ASSERT (implemented by the port's OSAL_PORT_ASSERT). */
#ifndef OSAL_ASSERT_ENABLE
#define OSAL_ASSERT_ENABLE      1
#endif

/** Enable per-task execution statistics (needs a port cycle counter). */
#ifndef OSAL_STATISTIC_ENABLE
#define OSAL_STATISTIC_ENABLE   0
#endif

/** Enable publish/subscribe broadcast through the default subject. */
#ifndef OSAL_SUBSCRIBE_ENABLE
#define OSAL_SUBSCRIBE_ENABLE   1
#endif

/** Enable soft timers. */
#ifndef OSAL_TIMER_ENABLE
#define OSAL_TIMER_ENABLE       1
#endif

#if OSAL_SUBSCRIBE_ENABLE
    /** Maximum TCBs that can observe the default subject. */
    #ifndef MAX_SWI_TCB
    #define MAX_SWI_TCB         3
    #endif
#endif

//==================== Error codes ====================
/**
 * @brief Return codes of the public API.
 */
typedef enum {
    OSAL_OK = 0,
    OSAL_ERR_INVALID = -1,     /*!< Invalid argument or state, not initialized, or object not found */
    OSAL_ERR_RESOURCE = -2,    /*!< Out of resources: slots full or configuration limit reached */
} osal_err_t;

//==================== Types ====================
/**
 * @brief Sub-task handler.
 *
 * @param me The `SWI_TCB_t` pointer passed to `osal_run()`.
 * @param mIndex Slot of the sub-task being run.
 * @return User-defined; OSAL ignores the value.
 * @note The handler **must** call `osal_task_evt_get(me, mIndex)` to read and
 *       clear its events atomically. Otherwise `mEvtFlag[mIndex] != 0` stays
 *       true and the next `osal_run()` calls the handler again.
 */
typedef int (*SubTask_Handler)(void *me, uint8_t mIndex);

/**
 * @brief Forward declaration of the task control block.
 */
typedef struct SWI_TCB SWI_TCB_t;

/**
 * @brief Caller-owned sub-task control block. Access it only through the API.
 */
typedef struct SubTask {
    struct {
        SWI_TCB_t   *pSwiTcb;     /*!< Owning TCB */
        uint8_t     mTaskSlot;    /*!< Slot inside the owning TCB */
        uint8_t     mPriority;    /*!< Priority; lower value runs first */
#if OSAL_STATISTIC_ENABLE
        uint32_t    mExecCount;   /*!< Number of handler runs */
        uint64_t    mTotalTime;   /*!< Accumulated handler CPU cycles */
#endif
    } _internal;
} SubTask_t;

#if OSAL_TIMER_ENABLE
/**
 * @brief Soft timer mode.
 */
typedef enum {
    OSAL_TIMER_ONESHOT = 0,  /*!< Fires once */
    OSAL_TIMER_PERIODIC = 1, /*!< Reloads after each expiry */
} OsalTimerMode_t;

/**
 * @brief Caller-owned soft timer node.
 */
typedef struct OsalTimer {
    struct {
        struct OsalTimer *pNext;   /*!< Delta-list link */
        uint32_t          mDelta;  /*!< Ticks after the previous node expires */
        uint32_t          mPeriod; /*!< Period in ticks */
        SubTask_t        *pTarget; /*!< Sub-task that receives the expiry event */
        uint32_t          mEvt;    /*!< Event bits posted on expiry */
        uint8_t           mMode;   /*!< `OsalTimerMode_t` value */
        uint8_t           mActive; /*!< Non-zero while linked in the active list */
    } _internal;
} OsalTimer_t;

/**
 * @brief Host that runs the timer service.
 *
 * With `pHostTask == NULL` the timers are serviced by main-loop polling;
 * otherwise the tick handler posts `mSvcEvt` to `pHostTask`, whose handler
 * calls `osal_timer_service()`.
 */
typedef struct {
    SubTask_t *pHostTask; /*!< Sub-task that receives the service event */
    uint32_t   mSvcEvt;   /*!< Event bits that wake the host sub-task */
} OsalTimerHost_t;
#endif

/**
 * @brief Task control block: one scheduling unit holding several sub-tasks.
 */
struct SWI_TCB {
    struct {
        volatile uint32_t mEvtFlag[MAX_OSAL_SUB_TASK]; /*!< Pending events per slot */

        SubTask_t*      mSubTasks[MAX_OSAL_SUB_TASK];    /*!< Sub-task table */
        SubTask_Handler mSubTaskHook[MAX_OSAL_SUB_TASK]; /*!< Handler table */

        uint8_t         mPriorityMap[MAX_OSAL_SUB_TASK]; /*!< Slots sorted by priority */
        uint8_t         mTaskAllocate;                   /*!< Highest slot range ever allocated */
        bool            mPriorityMapValid;               /*!< Priority map is up to date */

#if OSAL_SUBSCRIBE_ENABLE
        uint32_t        mEvtSubscrMask[MAX_OSAL_SUB_TASK]; /*!< Broadcast subscription mask per slot */
#endif

        uint32_t        mInitMagic;  /*!< Initialization marker; rejects uninitialized TCBs */
        uint8_t         mSwiId;      /*!< Scheduler id interpreted by the port; 0xFF = none */

#if OSAL_STATISTIC_ENABLE
        uint32_t        mTotalSchedCount; /*!< Total handler runs */
#endif
    } _internal;
};

//==================== Parameters ====================

/**
 * @brief Sub-task creation parameters.
 */
typedef struct {
    SWI_TCB_t*      pOsalTcb;       /*!< TCB that owns the sub-task */
    SubTask_Handler pSubTaskHandle; /*!< Handler */
    uint8_t         mPriority;      /*!< Priority; lower value runs first */
#if OSAL_SUBSCRIBE_ENABLE
    uint32_t        mEvtSubscrMask; /*!< Broadcast events the sub-task subscribes to */
#endif
} SUB_TASK_PARAM_t;

//==================== API ====================
/**
 * @brief Initialize a task control block.
 *
 * @param pOsalTcb TCB to initialize.
 * @param swiId Scheduler id passed to the port's `OSAL_PORT_PEND_SCHEDULE(id)`
 *              (for Cortex-M ports, the IRQ number of the SWI); `0xFF` means
 *              no pend, for a TCB polled from the main loop.
 * @return `OSAL_OK` on success.
 * @par Context
 * Task or system initialization; not from a hardware ISR.
 * @par Thread safety
 * The caller owns the TCB exclusively during initialization.
 * @par Side effects
 * Clears and rebuilds the TCB. With `OSAL_STATISTIC_ENABLE`, also initializes
 * the port cycle counter once.
 */
osal_err_t osal_init(SWI_TCB_t *pOsalTcb, uint8_t swiId);

/**
 * @brief Deinitialize a task control block.
 *
 * @param pOsalTcb TCB to deinitialize.
 * @return `OSAL_OK` on success.
 * @par Context
 * System shutdown or test; not from a hardware ISR.
 * @par Thread safety
 * The TCB must not be in scheduling, event posting, broadcast or timer dispatch.
 * @par Side effects
 * Unbinds the timer host if it belongs to this TCB, cancels timers targeting
 * this TCB, removes the TCB from the default subject if registered, and
 * clears the sub-task table.
 */
osal_err_t osal_deinit(SWI_TCB_t *pOsalTcb);

/**
 * @brief Create a sub-task in a TCB.
 *
 * @param pTask Caller-owned sub-task control block.
 * @param pParam Creation parameters (`mPriority`: lower value runs first).
 * @return `OSAL_OK` on success; `OSAL_ERR_INVALID` for invalid arguments or
 *         `pParam->mPriority >= MAX_OSAL_SUB_TASK`; `OSAL_ERR_RESOURCE` when
 *         all slots are taken.
 * @par Context
 * System initialization or topology configuration; not from a hardware ISR.
 * @par Thread safety
 * Freeze the task topology after initialization; must not run concurrently
 * with scheduling, event posting or timer dispatch on the same TCB.
 * @par Side effects
 * Allocates a slot, clears its events, fills the sub-task table and
 * invalidates the priority map.
 */
osal_err_t osal_task_create(SubTask_t *pTask, SUB_TASK_PARAM_t *pParam);

/**
 * @brief Post point-to-point events to a sub-task.
 *
 * @param pTask Target sub-task.
 * @param evt Event bits (all 32 bits are user bits); must not be 0.
 * @return `OSAL_OK` on success; `OSAL_ERR_INVALID` if `evt == 0` or the task
 *         is not bound to an initialized TCB.
 * @par Context
 * Task or hardware ISR.
 * @par Thread safety
 * Bits are set inside a critical section; the caller keeps `pTask` and its
 * TCB alive.
 * @par Side effects
 * Sets the target's event bits and pends the TCB's scheduler (`mSwiId`).
 */
osal_err_t osal_task_send_evt(SubTask_t *pTask, uint32_t evt);

#if OSAL_SUBSCRIBE_ENABLE
/**
 * @brief Publish broadcast events to the default subject.
 *
 * @param evt Event bits (all 32 bits are user bits).
 * @return `OSAL_OK` on success; `OSAL_ERR_INVALID` if the subject is not
 *         initialized.
 * @par Context
 * Task or OSAL sub-task; not intended for hardware peripheral ISRs.
 * @par Thread safety
 * Event bits are set inside a critical section per TCB; freeze the observer
 * list and subscription masks after initialization.
 * @par Side effects
 * For each registered TCB, sets the matching bits of every subscribed
 * sub-task and pends that TCB's scheduler.
 */
osal_err_t osal_publish_evt(uint32_t evt);

/**
 * @brief Initialize the default subject.
 *
 * @return `OSAL_OK` on success.
 * @par Context
 * Task or system initialization; not from a hardware ISR.
 * @par Thread safety
 * The caller owns the subject exclusively; must not run concurrently with
 * publishing.
 * @par Side effects
 * Clears the observer list and marks the subject initialized.
 */
osal_err_t osal_subject_init(void);

/**
 * @brief Register a TCB as an observer of the default subject.
 *
 * @param pOsalTcb TCB to register.
 * @return `OSAL_OK` on success; `OSAL_ERR_INVALID` if the subject or TCB is
 *         not initialized or the TCB is already registered;
 *         `OSAL_ERR_RESOURCE` if `MAX_SWI_TCB` observers are registered.
 * @par Context
 * System initialization or topology configuration; not from a hardware ISR.
 * @par Thread safety
 * Freeze the observer list after initialization; must not run concurrently
 * with publishing or other observer changes.
 * @par Side effects
 * Appends the TCB to the observer list.
 */
osal_err_t osal_subject_add_tcb(SWI_TCB_t *pOsalTcb);

#endif

/**
 * @brief Atomically read and clear the events of a sub-task.
 *
 * @param pOsalTcb Owning TCB.
 * @param slot Sub-task slot.
 * @return Event bits before clearing.
 * @par Context
 * Task or sub-task handler; the caller keeps `pOsalTcb` alive.
 * @par Thread safety
 * Read and clear happen in one critical section; events posted afterwards
 * are not lost.
 * @par Side effects
 * Clears `mEvtFlag[slot]`.
 */
uint32_t osal_task_evt_get(SWI_TCB_t *pOsalTcb, uint8_t slot);

/**
 * @brief Run one scheduling pass of a TCB.
 *
 * Calls, in priority order, the handler of every sub-task that has pending
 * events.
 *
 * @param pOsalTcb TCB to schedule.
 * @return `OSAL_OK` when the pass completes; `OSAL_ERR_INVALID` if the TCB is
 *         not initialized.
 * @par Context
 * Main loop or the TCB's SWI IRQ handler; not reentrant for the same TCB.
 * @par Thread safety
 * The task table and priority map must not change during scheduling.
 * @par Side effects
 * May rebuild the priority map, calls user handlers, and updates statistics
 * when enabled.
 */
osal_err_t osal_run(SWI_TCB_t *pOsalTcb);

/**
 * @brief System tick entry point.
 *
 * @par Context
 * SysTick or a periodic timer ISR.
 * @par Thread safety
 * Works with the timer-list critical sections; call it from one tick source
 * only.
 * @par Side effects
 * Increments the system tick; with timers enabled, decrements the first
 * pending timer and may post the timer service event.
 */
void osal_tick_handler(void);

/**
 * @brief Get the system tick count.
 *
 * @return Snapshot of the tick counter incremented by `osal_tick_handler()`.
 * @par Context
 * Any, including ISRs.
 * @par Thread safety
 * A single aligned 32-bit read on 32-bit targets; the value may change right
 * after the read.
 * @par Side effects
 * None.
 */
uint32_t osal_get_tick(void);

#if OSAL_TIMER_ENABLE
/**
 * @brief Bind the soft-timer service host.
 *
 * @param pHost Host descriptor; `NULL` or `pHostTask == NULL` selects
 *              main-loop polling, where the application calls
 *              `osal_timer_service()` periodically.
 * @return `OSAL_OK` on success; `OSAL_ERR_INVALID` if the host task is not
 *         bound or `mSvcEvt == 0`.
 * @par Context
 * Task or system configuration; not from a hardware ISR.
 * @par Thread safety
 * The descriptor is copied inside a critical section; the host task must
 * stay valid while timers run.
 * @par Side effects
 * Replaces the global timer host.
 */
osal_err_t osal_timer_engine_bind(const OsalTimerHost_t *pHost);

/**
 * @brief Create a soft timer.
 *
 * @param pTmr Caller-owned timer.
 * @param pTarget Sub-task that receives the expiry event.
 * @param evt Event bits posted on expiry (all 32 bits are user bits); must
 *            not be 0.
 * @param mode Timer mode.
 * @return `OSAL_OK` on success; `OSAL_ERR_INVALID` for invalid arguments,
 *         an unbound target, or a timer that is still active.
 * @par Context
 * Task or system initialization; not from a hardware ISR.
 * @par Thread safety
 * The caller owns `pTmr` exclusively; it must not be in the active list.
 * @par Side effects
 * Clears and initializes `pTmr`.
 */
osal_err_t osal_timer_create(OsalTimer_t *pTmr, SubTask_t *pTarget,
                             uint32_t evt, OsalTimerMode_t mode);

/**
 * @brief Start a soft timer.
 *
 * @param pTmr Created timer.
 * @param ticks Ticks until expiry; 0 posts the event immediately for a
 *              one-shot timer.
 * @return `OSAL_OK` on success; `OSAL_ERR_INVALID` for invalid arguments, an
 *         unbound target, or a periodic timer with `ticks == 0`;
 *         `OSAL_ERR_RESOURCE` if `ticks > 0x7FFFFFFF`.
 * @par Context
 * Task, main loop or sub-task; not from a hardware ISR.
 * @par Thread safety
 * List changes happen inside critical sections; start/stop/restart of the
 * same timer must not run concurrently.
 * @par Side effects
 * Stops the timer if active, then links it into the active list.
 */
osal_err_t osal_timer_start(OsalTimer_t *pTmr, uint32_t ticks);

/**
 * @brief Stop a soft timer.
 *
 * @param pTmr Timer.
 * @return `OSAL_OK` on success (also when the timer is not active);
 *         `OSAL_ERR_INVALID` if `pTmr == NULL`.
 * @par Context
 * Task, main loop or sub-task; not from a hardware ISR.
 * @par Thread safety
 * List changes happen inside critical sections; start/stop/restart of the
 * same timer must not run concurrently.
 * @par Side effects
 * Unlinks the timer and clears its link, delta and active flag.
 */
osal_err_t osal_timer_stop(OsalTimer_t *pTmr);

/**
 * @brief Restart a soft timer with a new tick count.
 *
 * @param pTmr Created timer.
 * @param ticks New ticks until expiry.
 * @return Same as `osal_timer_start()`.
 * @par Context
 * Task, main loop or sub-task; not from a hardware ISR.
 * @par Thread safety
 * Same as `osal_timer_start()`.
 * @par Side effects
 * Same as `osal_timer_start()`.
 */
osal_err_t osal_timer_restart(OsalTimer_t *pTmr, uint32_t ticks);

/**
 * @brief Query the remaining ticks of a soft timer.
 *
 * @param pTmr Timer.
 * @return Remaining ticks of an active timer; 0 if inactive, not found or
 *         `pTmr == NULL`.
 * @par Context
 * Task or diagnostics; not from a hardware ISR.
 * @par Thread safety
 * Walks the list inside a critical section; the result is a snapshot.
 * @par Side effects
 * None.
 */
uint32_t osal_timer_remaining(const OsalTimer_t *pTmr);

/**
 * @brief Dispatch expired soft timers.
 *
 * Handles at most 8 expired timers per call and re-posts the service event
 * if more remain. Periodic timers reload relative to the time of this call,
 * so a delayed service shifts the phase of later periods: timers are
 * cooperative soft real-time and do not guarantee a strict period.
 *
 * @par Context
 * Timer host sub-task or main-loop polling; not from a hardware ISR.
 * @par Thread safety
 * Unlinking and relinking happen inside critical sections; not reentrant.
 * @par Side effects
 * Unlinks expired timers, relinks periodic ones, and posts their events.
 * Not suitable for strict waveform generation or clock-synchronous sampling.
 */
void  osal_timer_service(void);
#endif

#if OSAL_STATISTIC_ENABLE
/**
 * @brief Print the scheduling statistics of a TCB.
 *
 * @param pOsalTcb Target TCB; ignored if not initialized.
 * @par Context
 * Task or diagnostics; not from a hardware ISR.
 * @par Thread safety
 * Not locked; the output is a snapshot if values change concurrently.
 * @par Side effects
 * Prints through the port's `OSAL_PORT_PRINT`.
 */
void osal_print_statistics(SWI_TCB_t *pOsalTcb);

/**
 * @brief Reset the statistics of a sub-task.
 *
 * @param pTask Target sub-task; `NULL` does nothing.
 * @par Context
 * Task or diagnostics; not from a hardware ISR.
 * @par Thread safety
 * Must not run concurrently with statistics updates of the same sub-task.
 * @par Side effects
 * Clears `mExecCount` and `mTotalTime`.
 */
void osal_task_reset_stats(SubTask_t *pTask);
#endif

/*
 * Internal assertion, implemented by the port's OSAL_PORT_ASSERT. Controlled
 * only by OSAL_ASSERT_ENABLE, independent of NDEBUG. Usable only in sources
 * that include osal_port.h.
 */
#if OSAL_ASSERT_ENABLE
#define OSAL_ASSERT(expr) OSAL_PORT_ASSERT(expr)
#else
#define OSAL_ASSERT(expr) ((void)0)
#endif

#ifdef __cplusplus
}
#endif

#endif // OSAL_H
