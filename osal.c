/**
 * @file osal.c
 * @brief swi-osal core: scheduling, events, subscription and soft timers.
 *
 * SPDX-License-Identifier: MIT
 */

#include "osal.h"
#include "osal_port.h"

#include <stddef.h>

static volatile uint32_t s_SystemTick = 0;

#define OSAL_TCB_INIT_MAGIC 0x4F53414CUL

#if OSAL_TIMER_ENABLE
#define OSAL_TIMER_MAX_TICKS 0x7FFFFFFFUL
#define OSAL_TIMER_SERVICE_MAX_EXPIRE 8U

static OsalTimer_t *s_TimerHead = NULL;
static OsalTimerHost_t s_TimerHost = {NULL, 0};
#endif

#if OSAL_SUBSCRIBE_ENABLE
/**
 * @brief Default subject control block.
 */
typedef struct {
  SWI_TCB_t *mObservers[MAX_SWI_TCB]; /*!< Observer TCBs */
  uint8_t mTcbCount;                  /*!< Number of registered TCBs */
} OsalSubject_t;
#endif

#if OSAL_SUBSCRIBE_ENABLE
static OsalSubject_t s_DefaultSubject;
static bool s_SubjectInitialized = false;
#endif

static uint32_t s_OsalCriticalDepth = 0;
static uint32_t s_OsalCriticalPrimask = 0;

#if OSAL_STATISTIC_ENABLE
static void statistic_cycle_counter_init(void) {
  /* Initialize once: clearing CYCCNT again would corrupt measurements in
   progress on other TCBs. */
  static bool s_CycleCounterReady = false;
  if (!s_CycleCounterReady) {
    OSAL_PORT_CYCLE_COUNTER_INIT();
    s_CycleCounterReady = true;
  }
}

static uint32_t statistic_get_cycles(void) {
  return OSAL_PORT_GET_CYCLE_COUNT();
}
#endif

static void osal_enter_critical(void) {
  uint32_t _osal_pri_ = OSAL_PORT_GET_PRIMASK();
  OSAL_PORT_DISABLE_IRQ();

  if (s_OsalCriticalDepth++ == 0U) {
    s_OsalCriticalPrimask = _osal_pri_;
  }
}

static void osal_exit_critical(void) {
  if (s_OsalCriticalDepth == 0U) {
    OSAL_ASSERT(0); // unbalanced exit
    return;
  }
  if (--s_OsalCriticalDepth == 0U && s_OsalCriticalPrimask == 0U) {
    OSAL_PORT_ENABLE_IRQ();
  }
}

#define OSAL_ATOMIC_SET_BIT(var, bit)                                          \
  do {                                                                         \
    OSAL_ATOMIC_ENTER_CRITICAL();                                              \
    (var) |= (bit);                                                            \
    OSAL_ATOMIC_EXIT_CRITICAL();                                               \
  } while (0)
#define OSAL_ATOMIC_ENTER_CRITICAL() osal_enter_critical()
#define OSAL_ATOMIC_EXIT_CRITICAL() osal_exit_critical()

static inline void trigger_swi(uint8_t irqNum) {
  OSAL_PORT_PEND_SCHEDULE(irqNum);
}

static void update_priority_map(SWI_TCB_t *pOsalTcb) {
  uint8_t slotList[MAX_OSAL_SUB_TASK];
  uint8_t count = 0;
  /* Insertion sort by priority; equal priorities keep slot order. The bound
     on MAX_OSAL_SUB_TASK restates mTaskAllocate's invariant for static
     analyzers: count stays below i + 1, so slotList stays in range. */
  for (uint8_t i = 0;
       i < pOsalTcb->_internal.mTaskAllocate && i < MAX_OSAL_SUB_TASK; i++) {
    const SubTask_t *pTask = pOsalTcb->_internal.mSubTasks[i];
    if (pTask == NULL)
      continue;
    uint8_t pos = count;
    while (pos > 0 &&
           pOsalTcb->_internal.mSubTasks[slotList[pos - 1]]->_internal.mPriority >
               pTask->_internal.mPriority) {
      slotList[pos] = slotList[pos - 1];
      pos--;
    }
    slotList[pos] = i;
    count++;
  }
  for (int i = 0; i < count; i++)
    pOsalTcb->_internal.mPriorityMap[i] = slotList[i];
  for (int i = count; i < MAX_OSAL_SUB_TASK; i++)
    pOsalTcb->_internal.mPriorityMap[i] = 0xFF;
}

static osal_err_t alloc_task_slot(SWI_TCB_t *tcb, uint8_t *slot) {
  for (uint8_t i = 0; i < tcb->_internal.mTaskAllocate; i++) {
    if (tcb->_internal.mSubTasks[i] == NULL) {
      *slot = i;
      return OSAL_OK;
    }
  }

  if (tcb->_internal.mTaskAllocate >= MAX_OSAL_SUB_TASK)
    return OSAL_ERR_RESOURCE;

  *slot = tcb->_internal.mTaskAllocate++;
  return OSAL_OK;
}

static void clear_task_slot_state(SWI_TCB_t *tcb, uint8_t slot) {
  OSAL_ATOMIC_ENTER_CRITICAL();
  tcb->_internal.mEvtFlag[slot] = 0;
  OSAL_ATOMIC_EXIT_CRITICAL();
}

static bool tcb_is_initialized(const SWI_TCB_t *pOsalTcb) {
  return pOsalTcb && pOsalTcb->_internal.mInitMagic == OSAL_TCB_INIT_MAGIC &&
         pOsalTcb->_internal.mTaskAllocate <= MAX_OSAL_SUB_TASK;
}

static bool task_is_bound(const SubTask_t *pTask) {
  if (!pTask || !pTask->_internal.pSwiTcb)
    return false;

  const SWI_TCB_t *tcb = pTask->_internal.pSwiTcb;
  uint8_t slot = pTask->_internal.mTaskSlot;
  return tcb_is_initialized(tcb) && slot < MAX_OSAL_SUB_TASK &&
         slot < tcb->_internal.mTaskAllocate &&
         tcb->_internal.mSubTasks[slot] == pTask;
}

#if OSAL_SUBSCRIBE_ENABLE
static osal_err_t subject_remove_tcb_internal(SWI_TCB_t *pOsalTcb) {
  if (!s_SubjectInitialized)
    return OSAL_ERR_INVALID;
  for (int i = 0; i < s_DefaultSubject.mTcbCount; i++) {
    if (s_DefaultSubject.mObservers[i] == pOsalTcb) {
      /* mTcbCount never exceeds MAX_SWI_TCB; the second bound states it for
         GCC's -Warray-bounds, which fires at -O2 when MAX_SWI_TCB is 1. */
      for (int j = i; j + 1 < s_DefaultSubject.mTcbCount && j + 1 < MAX_SWI_TCB;
           j++)
        s_DefaultSubject.mObservers[j] = s_DefaultSubject.mObservers[j + 1];
      s_DefaultSubject.mTcbCount--;
      return OSAL_OK;
    }
  }
  return OSAL_ERR_INVALID;
}
#endif

static void task_set_evt_internal(SWI_TCB_t *tcb, uint8_t slot, uint32_t evt) {
  OSAL_ATOMIC_SET_BIT(tcb->_internal.mEvtFlag[slot], evt);
  trigger_swi(tcb->_internal.mSwiId);
}

static inline bool task_has_evt(SWI_TCB_t *tcb, uint8_t slot) {
  return tcb->_internal.mEvtFlag[slot] != 0;
}

#if OSAL_TIMER_ENABLE
static void timer_post_service_evt(void) {
  SubTask_t *hostTask;
  uint32_t svcEvt;

  OSAL_ATOMIC_ENTER_CRITICAL();
  hostTask = s_TimerHost.pHostTask;
  svcEvt = s_TimerHost.mSvcEvt;
  OSAL_ATOMIC_EXIT_CRITICAL();

  if (hostTask && svcEvt) {
    (void)osal_task_send_evt(hostTask, svcEvt);
  }
}

static void timer_unbind_host_tcb(SWI_TCB_t *pOsalTcb) {
  OSAL_ATOMIC_ENTER_CRITICAL();
  if (s_TimerHost.pHostTask &&
      s_TimerHost.pHostTask->_internal.pSwiTcb == pOsalTcb) {
    s_TimerHost.pHostTask = NULL;
    s_TimerHost.mSvcEvt = 0;
  }
  OSAL_ATOMIC_EXIT_CRITICAL();
}

static void timer_insert_locked(OsalTimer_t *pTmr, uint32_t ticks) {
  OsalTimer_t **ppLink = &s_TimerHead;
  uint32_t delta = ticks;

  while (*ppLink && delta > (*ppLink)->_internal.mDelta) {
    delta -= (*ppLink)->_internal.mDelta;
    ppLink = &(*ppLink)->_internal.pNext;
  }

  pTmr->_internal.mDelta = delta;
  pTmr->_internal.pNext = *ppLink;
  if (*ppLink) {
    (*ppLink)->_internal.mDelta -= delta;
  }
  *ppLink = pTmr;
  pTmr->_internal.mActive = 1;
}

static bool timer_is_linked_locked(const OsalTimer_t *pTmr) {
  const OsalTimer_t *pNode = s_TimerHead;

  while (pNode) {
    if (pNode == pTmr) {
      return true;
    }
    pNode = pNode->_internal.pNext;
  }
  return false;
}

static void timer_remove_locked(OsalTimer_t *pTmr) {
  OsalTimer_t **ppLink = &s_TimerHead;

  while (*ppLink) {
    if (*ppLink == pTmr) {
      OsalTimer_t *pNext = pTmr->_internal.pNext;
      if (pNext) {
        pNext->_internal.mDelta += pTmr->_internal.mDelta;
      }
      *ppLink = pNext;
      break;
    }
    ppLink = &(*ppLink)->_internal.pNext;
  }

  pTmr->_internal.pNext = NULL;
  pTmr->_internal.mDelta = 0;
  pTmr->_internal.mActive = 0;
}

static void timer_cancel_target_tcb(SWI_TCB_t *pOsalTcb) {
  OsalTimer_t **ppLink;

  OSAL_ATOMIC_ENTER_CRITICAL();
  ppLink = &s_TimerHead;
  while (*ppLink) {
    OsalTimer_t *pTmr = *ppLink;

    if (pTmr->_internal.pTarget &&
        pTmr->_internal.pTarget->_internal.pSwiTcb == pOsalTcb) {
      OsalTimer_t *pNext = pTmr->_internal.pNext;
      if (pNext) {
        pNext->_internal.mDelta += pTmr->_internal.mDelta;
      }
      *ppLink = pNext;
      pTmr->_internal.pNext = NULL;
      pTmr->_internal.mDelta = 0;
      pTmr->_internal.mActive = 0;
      continue;
    }

    ppLink = &pTmr->_internal.pNext;
  }
  OSAL_ATOMIC_EXIT_CRITICAL();
}
#endif

//==================== Public API ====================
osal_err_t osal_init(SWI_TCB_t *pOsalTcb, uint8_t swiId) {
  OSAL_ASSERT(pOsalTcb);
  if (!pOsalTcb) {
    return OSAL_ERR_INVALID;
  }

  OSAL_PORT_MEMSET(pOsalTcb, 0, sizeof(SWI_TCB_t));
  pOsalTcb->_internal.mSwiId = swiId;
  pOsalTcb->_internal.mInitMagic = OSAL_TCB_INIT_MAGIC;
  OSAL_PORT_MEMSET(pOsalTcb->_internal.mPriorityMap, 0xFF,
                   sizeof(pOsalTcb->_internal.mPriorityMap));
#if OSAL_STATISTIC_ENABLE
  statistic_cycle_counter_init();
#endif

  return OSAL_OK;
}

osal_err_t osal_deinit(SWI_TCB_t *pOsalTcb) {
  OSAL_ASSERT(tcb_is_initialized(pOsalTcb));
  if (!tcb_is_initialized(pOsalTcb))
    return OSAL_ERR_INVALID;
#if OSAL_TIMER_ENABLE
  timer_unbind_host_tcb(pOsalTcb);
  timer_cancel_target_tcb(pOsalTcb);
#endif
#if OSAL_SUBSCRIBE_ENABLE
  (void)subject_remove_tcb_internal(pOsalTcb);
#endif
  OSAL_ATOMIC_ENTER_CRITICAL();
  for (int i = 0; i < pOsalTcb->_internal.mTaskAllocate; i++) {
    pOsalTcb->_internal.mEvtFlag[i] = 0;
    pOsalTcb->_internal.mSubTasks[i] = NULL;
    pOsalTcb->_internal.mSubTaskHook[i] = NULL;
#if OSAL_SUBSCRIBE_ENABLE
    pOsalTcb->_internal.mEvtSubscrMask[i] = 0;
#endif
  }
  pOsalTcb->_internal.mTaskAllocate = 0;
  pOsalTcb->_internal.mPriorityMapValid = false;
  pOsalTcb->_internal.mInitMagic = 0;
  OSAL_ATOMIC_EXIT_CRITICAL();
  return OSAL_OK;
}

osal_err_t osal_task_create(SubTask_t *pTask, SUB_TASK_PARAM_t *pParam) {
  OSAL_ASSERT(pTask && pParam && pParam->pOsalTcb && pParam->pSubTaskHandle);

  if (!pTask || !pParam || !pParam->pOsalTcb || !pParam->pSubTaskHandle) {
    return OSAL_ERR_INVALID;
  }
  OSAL_ASSERT(pParam->mPriority < MAX_OSAL_SUB_TASK);
  if (pParam->mPriority >= MAX_OSAL_SUB_TASK) {
    return OSAL_ERR_INVALID;
  }

  SWI_TCB_t *tcb = pParam->pOsalTcb;
  if (!tcb_is_initialized(tcb))
    return OSAL_ERR_INVALID;

  uint8_t slot;
  osal_err_t ret = alloc_task_slot(tcb, &slot);
  if (ret != OSAL_OK)
    return ret;

  clear_task_slot_state(tcb, slot);
  OSAL_PORT_MEMSET(pTask, 0, sizeof(SubTask_t));
  pTask->_internal.pSwiTcb = tcb;
  pTask->_internal.mTaskSlot = slot;
  pTask->_internal.mPriority = pParam->mPriority;

  tcb->_internal.mSubTasks[slot] = pTask;
  tcb->_internal.mSubTaskHook[slot] = pParam->pSubTaskHandle;
#if OSAL_SUBSCRIBE_ENABLE
  tcb->_internal.mEvtSubscrMask[slot] = pParam->mEvtSubscrMask;
#endif
  tcb->_internal.mPriorityMapValid = false;
  return OSAL_OK;
}

osal_err_t osal_task_send_evt(SubTask_t *pTask, uint32_t evt) {
  OSAL_ASSERT(pTask && evt != 0U);
  if (evt == 0U)
    return OSAL_ERR_INVALID;
  if (!task_is_bound(pTask))
    return OSAL_ERR_INVALID;

  SWI_TCB_t *tcb = pTask->_internal.pSwiTcb;
  uint8_t slot = pTask->_internal.mTaskSlot;
  task_set_evt_internal(tcb, slot, evt);
  return OSAL_OK;
}

#if OSAL_SUBSCRIBE_ENABLE
osal_err_t osal_publish_evt(uint32_t evt) {
  if (!s_SubjectInitialized)
    return OSAL_ERR_INVALID;

  for (int i = 0; i < s_DefaultSubject.mTcbCount; i++) {
    SWI_TCB_t *tcb = s_DefaultSubject.mObservers[i];
    if (!tcb)
      continue;

    bool any_posted = false;

    OSAL_ATOMIC_ENTER_CRITICAL(); /* one critical section per TCB */
    for (int slot = 0; slot < tcb->_internal.mTaskAllocate; slot++) {
      if (!tcb->_internal.mSubTasks[slot])
        continue;
      uint32_t matched = tcb->_internal.mEvtSubscrMask[slot] & evt;
      if (matched != 0) {
        any_posted = true;
        tcb->_internal.mEvtFlag[slot] |= matched; /* already inside the critical section */
      }
    }
    OSAL_ATOMIC_EXIT_CRITICAL();
    if (any_posted) {
      trigger_swi(tcb->_internal.mSwiId); /* pend outside the critical section */
    }
  }
  return OSAL_OK;
}

#endif // OSAL_SUBSCRIBE_ENABLE

uint32_t osal_task_evt_get(SWI_TCB_t *pOsalTcb, uint8_t slot) {
  OSAL_ASSERT(pOsalTcb && slot < MAX_OSAL_SUB_TASK);
  if (!pOsalTcb || slot >= MAX_OSAL_SUB_TASK)
    return 0;
  uint32_t snapshot;
  OSAL_ATOMIC_ENTER_CRITICAL();
  snapshot = pOsalTcb->_internal.mEvtFlag[slot];
  pOsalTcb->_internal.mEvtFlag[slot] = 0;
  OSAL_ATOMIC_EXIT_CRITICAL();
  return snapshot;
}

osal_err_t osal_run(SWI_TCB_t *pOsalTcb) {
  OSAL_ASSERT(pOsalTcb);
  if (!tcb_is_initialized(pOsalTcb))
    return OSAL_ERR_INVALID;
  if (!pOsalTcb->_internal.mPriorityMapValid) {
    update_priority_map(pOsalTcb);
    pOsalTcb->_internal.mPriorityMapValid = true;
  }

  for (int i = 0; i < MAX_OSAL_SUB_TASK; i++) {
    uint8_t slot = pOsalTcb->_internal.mPriorityMap[i];
    if (slot == 0xFF)
      break;
    SubTask_t *pSub = pOsalTcb->_internal.mSubTasks[slot];
    if (!pSub)
      continue;
    if (task_has_evt(pOsalTcb, slot)) {
#if OSAL_STATISTIC_ENABLE
      uint32_t startCycles = statistic_get_cycles();
#endif
      if (pOsalTcb->_internal.mSubTaskHook[slot])
        pOsalTcb->_internal.mSubTaskHook[slot](pOsalTcb, slot);
#if OSAL_STATISTIC_ENABLE
      uint32_t endCycles = statistic_get_cycles();
      /* The handler may change the task table; use the pointer captured
         before the call. */
      pSub->_internal.mExecCount++;
      pSub->_internal.mTotalTime += (endCycles - startCycles);
      pOsalTcb->_internal.mTotalSchedCount++;
#endif
    }
  }
  return OSAL_OK;
}

void osal_tick_handler(void) {
  s_SystemTick++;
#if OSAL_TIMER_ENABLE
  /*
   * Delta-list compensation: skip expired nodes and decrement the first
   * pending one.
   *
   * Why not decrement only the head?
   * When osal_timer_service() runs late, an expired head (mDelta == 0)
   * stays in the list. Decrementing only the head would then do nothing,
   * so no later timer would advance; once the service finally removes the
   * head, its successors would expire late, and the error would grow with
   * every delay.
   *
   * Why does decrementing a middle node keep the delta semantics?
   * A node's mDelta is the number of ticks it waits after its predecessor
   * expires. When all predecessors have expired (mDelta == 0), the node's
   * mDelta equals its absolute remaining ticks from now. Decrementing it
   * records elapsed time and leaves later nodes' relative deltas intact.
   *
   * Why not re-post while an expired head waits for the service?
   * timer_post_service_evt() sets an event bit of the host sub-task, not a
   * queued message; the bit stays set until the handler clears it. After the
   * first post the service event cannot be lost even if a low-priority host
   * runs osal_timer_service() late. Posting again only when a new node
   * reaches 0 avoids pending the scheduler from the ISR on every tick.
   */

  bool needPost = false;

  OSAL_ATOMIC_ENTER_CRITICAL();

  OsalTimer_t *pNode = s_TimerHead;
  while (pNode && pNode->_internal.mDelta == 0) {
    pNode = pNode->_internal.pNext;
  }
  if (pNode && pNode->_internal.mDelta > 0) {
    if (--pNode->_internal.mDelta == 0) {
      needPost = true;
    }
  }

  OSAL_ATOMIC_EXIT_CRITICAL();

  if (needPost) {
    timer_post_service_evt();
  }
#endif
}

uint32_t osal_get_tick(void) { return s_SystemTick; }

#if OSAL_TIMER_ENABLE

osal_err_t osal_timer_engine_bind(const OsalTimerHost_t *pHost) {
  OsalTimerHost_t host = {NULL, 0};

  if (pHost && pHost->pHostTask) {
    if (!task_is_bound(pHost->pHostTask))
      return OSAL_ERR_INVALID;
    host = *pHost;
    if (host.mSvcEvt == 0)
      return OSAL_ERR_INVALID;
  }

  OSAL_ATOMIC_ENTER_CRITICAL();
  s_TimerHost = host;
  OSAL_ATOMIC_EXIT_CRITICAL();
  return OSAL_OK;
}

osal_err_t osal_timer_create(OsalTimer_t *pTmr, SubTask_t *pTarget,
                             uint32_t evt, OsalTimerMode_t mode) {
  OSAL_ASSERT(pTmr && pTarget && evt != 0U);
  if (!pTmr || !pTarget || evt == 0U)
    return OSAL_ERR_INVALID;
  if (!task_is_bound(pTarget))
    return OSAL_ERR_INVALID;
  if (mode != OSAL_TIMER_ONESHOT && mode != OSAL_TIMER_PERIODIC)
    return OSAL_ERR_INVALID;

  OSAL_ATOMIC_ENTER_CRITICAL();
  bool isActive = timer_is_linked_locked(pTmr);
  OSAL_ATOMIC_EXIT_CRITICAL();
  if (isActive)
    return OSAL_ERR_INVALID;

  OSAL_PORT_MEMSET(pTmr, 0, sizeof(OsalTimer_t));
  pTmr->_internal.pTarget = pTarget;
  pTmr->_internal.mEvt = evt;
  pTmr->_internal.mMode = (uint8_t)mode;
  return OSAL_OK;
}

osal_err_t osal_timer_start(OsalTimer_t *pTmr, uint32_t ticks) {
  OSAL_ASSERT(pTmr && pTmr->_internal.pTarget);
  if (!pTmr || !pTmr->_internal.pTarget)
    return OSAL_ERR_INVALID;
  if (!task_is_bound(pTmr->_internal.pTarget))
    return OSAL_ERR_INVALID;
  if (ticks > OSAL_TIMER_MAX_TICKS)
    return OSAL_ERR_RESOURCE;
  OSAL_ASSERT(!(pTmr->_internal.mMode == OSAL_TIMER_PERIODIC && ticks == 0));
  if (pTmr->_internal.mMode == OSAL_TIMER_PERIODIC && ticks == 0)
    return OSAL_ERR_INVALID;

  /*
   * Stop unconditionally: reading mActive outside the critical section
   * would be a TOCTOU race, and timer_remove_locked() is a safe no-op for
   * an unlinked node.
   */
  (void)osal_timer_stop(pTmr);

  pTmr->_internal.mPeriod = ticks;
  if (ticks == 0) {
    pTmr->_internal.pNext = NULL;
    pTmr->_internal.mDelta = 0;
    pTmr->_internal.mActive = 0;
    return osal_task_send_evt(pTmr->_internal.pTarget, pTmr->_internal.mEvt);
  }

  OSAL_ATOMIC_ENTER_CRITICAL();
  timer_insert_locked(pTmr, ticks);
  OSAL_ATOMIC_EXIT_CRITICAL();
  return OSAL_OK;
}

osal_err_t osal_timer_stop(OsalTimer_t *pTmr) {
  OSAL_ASSERT(pTmr);
  if (!pTmr)
    return OSAL_ERR_INVALID;

  OSAL_ATOMIC_ENTER_CRITICAL();
  timer_remove_locked(pTmr);
  OSAL_ATOMIC_EXIT_CRITICAL();
  return OSAL_OK;
}

osal_err_t osal_timer_restart(OsalTimer_t *pTmr, uint32_t ticks) {
  return osal_timer_start(pTmr, ticks);
}

uint32_t osal_timer_remaining(const OsalTimer_t *pTmr) {
  const OsalTimer_t *pNode;
  uint32_t remaining = 0;

  if (!pTmr)
    return 0;

  OSAL_ATOMIC_ENTER_CRITICAL();
  pNode = s_TimerHead;
  while (pNode) {
    remaining += pNode->_internal.mDelta;
    if (pNode == pTmr) {
      OSAL_ATOMIC_EXIT_CRITICAL();
      return remaining;
    }
    pNode = pNode->_internal.pNext;
  }
  OSAL_ATOMIC_EXIT_CRITICAL();
  return 0;
}

void osal_timer_service(void) {
  uint8_t expired = 0;

  while (expired < OSAL_TIMER_SERVICE_MAX_EXPIRE) {
    OsalTimer_t *pTmr;
    bool targetValid;

    OSAL_ATOMIC_ENTER_CRITICAL();
    if (!s_TimerHead || s_TimerHead->_internal.mDelta != 0) {
      OSAL_ATOMIC_EXIT_CRITICAL();
      break;
    }

    pTmr = s_TimerHead;
    s_TimerHead = pTmr->_internal.pNext;
    pTmr->_internal.pNext = NULL;
    pTmr->_internal.mDelta = 0;
    pTmr->_internal.mActive = 0;
    targetValid = task_is_bound(pTmr->_internal.pTarget);
    if (targetValid && pTmr->_internal.mMode == OSAL_TIMER_PERIODIC &&
        pTmr->_internal.mPeriod > 0) {
      timer_insert_locked(pTmr, pTmr->_internal.mPeriod);
    }
    OSAL_ATOMIC_EXIT_CRITICAL();

    if (targetValid) {
      (void)osal_task_send_evt(pTmr->_internal.pTarget, pTmr->_internal.mEvt);
    }

    expired++;
  }

  if (expired == OSAL_TIMER_SERVICE_MAX_EXPIRE) {
    bool needPost = false;

    OSAL_ATOMIC_ENTER_CRITICAL();
    if (s_TimerHead && s_TimerHead->_internal.mDelta == 0) {
      needPost = true;
    }
    OSAL_ATOMIC_EXIT_CRITICAL();

    if (needPost) {
      timer_post_service_evt();
    }
  }
}
#endif

#if OSAL_SUBSCRIBE_ENABLE
osal_err_t osal_subject_init(void) {
  OSAL_PORT_MEMSET(&s_DefaultSubject, 0, sizeof(OsalSubject_t));
  s_SubjectInitialized = true;
  return OSAL_OK;
}

osal_err_t osal_subject_add_tcb(SWI_TCB_t *pOsalTcb) {
  if (!s_SubjectInitialized)
    return OSAL_ERR_INVALID;
  if (!tcb_is_initialized(pOsalTcb))
    return OSAL_ERR_INVALID;
  for (int i = 0; i < s_DefaultSubject.mTcbCount; i++) {
    if (s_DefaultSubject.mObservers[i] == pOsalTcb) {
      return OSAL_ERR_INVALID;
    }
  }
  if (s_DefaultSubject.mTcbCount >= MAX_SWI_TCB)
    return OSAL_ERR_RESOURCE;
  s_DefaultSubject.mObservers[s_DefaultSubject.mTcbCount++] = pOsalTcb;
  return OSAL_OK;
}
#endif // OSAL_SUBSCRIBE_ENABLE

#if OSAL_STATISTIC_ENABLE
void osal_print_statistics(SWI_TCB_t *pOsalTcb) {
  if (!tcb_is_initialized(pOsalTcb))
    return;

  OSAL_PORT_PRINT("\n========== OSAL Statistics ==========\n");
  OSAL_PORT_PRINT("Total Schedule Count: %lu\n",
                  (unsigned long)pOsalTcb->_internal.mTotalSchedCount);
  OSAL_PORT_PRINT("Slot\tPriority\tExecCount\tAvgCycles\n");
  for (int i = 0; i < MAX_OSAL_SUB_TASK; i++) {
    uint8_t slot = pOsalTcb->_internal.mPriorityMap[i];
    if (slot == 0xFF)
      break;
    SubTask_t *task = pOsalTcb->_internal.mSubTasks[slot];
    if (!task)
      continue;
    unsigned long avg =
        task->_internal.mExecCount
            ? (unsigned long)(task->_internal.mTotalTime /
                              task->_internal.mExecCount)
            : 0UL;
    OSAL_PORT_PRINT("%u\t%u\t\t%lu\t\t%lu\n", (unsigned)slot,
                    (unsigned)task->_internal.mPriority,
                    (unsigned long)task->_internal.mExecCount, avg);
  }
  OSAL_PORT_PRINT("======================================\n");
}

void osal_task_reset_stats(SubTask_t *pTask) {
  if (pTask) {
    pTask->_internal.mExecCount = 0;
    pTask->_internal.mTotalTime = 0;
  }
}
#endif
