# swi-osal 设计与使用说明

本文以 [`osal.h`](../osal.h)、[`osal.c`](../osal.c) 和 [`osal_port.h`](../osal_port.h) 的当前代码为准，说明 swi-osal 的调度模型、事件、订阅分发、软定时器、port 层和并发约束。英文概览见 [README](../README.md)。

swi-osal 面向裸机 MCU：在软件中断（SWI）或主循环 polling 中，用一组 `SWI_TCB_t` 承载多个协作子任务。OSAL 只负责调度、事件通知、事件订阅和软定时器；数据缓冲或 mailbox 由任务自己持有。所有控制块由调用者静态持有，OSAL 不做动态内存分配。

## 1. 总体模型

### 1.1 TCB 与子任务

- `SWI_TCB_t` 是一个调度单元，内部包含事件数组、子任务表和优先级表。
- `SubTask_t` 是调用者持有的子任务控制块，创建后绑定到某个 TCB 的一个 slot。
- 每个 TCB 最多 `MAX_OSAL_SUB_TASK` 个子任务（默认 7）。
- 子任务 handler 类型为 `SubTask_Handler`，签名 `int (*)(void *me, uint8_t mIndex)`；`me` 是所属 TCB，`mIndex` 是 slot。返回值由用户定义，OSAL 忽略。
- `osal_run()` 按优先级遍历当前 TCB 中有事件的子任务，逐个调用 handler。同一 TCB 内的子任务协作运行，互不抢占。

### 1.2 SWI 与主循环 polling

- `osal_init()` 第二参数 `swiId` 交给 port 层 `OSAL_PORT_PEND_SCHEDULE(id)` 解释，用于在事件投递后触发调度。Cortex-M 通用 port 中它是 IRQ 号：选一个应用不用的外设中断作为 SWI，在其 handler 中调用 `osal_run()`。
- `swiId == 0xFF` 表示不 pend，适合由主循环主动调用 `osal_run()` 的 TCB。
- 不同 TCB 之间的抢占由各自 SWI 的 NVIC 优先级决定：高优先级 SWI 的 TCB 可以抢占低优先级 SWI 和主循环中的 TCB。
- 同一个 TCB 的 `osal_run()` 不支持重入。

```
 外设 ISR ──send_evt──▶ ┌ SWI TCB（pend SWI_IRQn）┐         ┌ 主循环 TCB（polling）┐
                        │  子任务  prio 0          │         │  子任务  prio 0     │
 SysTick ─▶ tick_handler│  子任务  prio 1          │──广播──▶│  子任务  prio 1     │
            （软定时器） └─────────────────────────┘         └─────────────────────┘
```

## 2. 配置宏

均可用编译器定义覆盖（`-DNAME=value`）。所有包含 `osal.h` 的编译单元必须看到相同的值，否则结构体布局不一致。

| 宏 | 默认值 | 作用 |
|---|---:|---|
| `MAX_OSAL_SUB_TASK` | 7 | 单个 TCB 内最多子任务数；优先级取值 `0 .. MAX_OSAL_SUB_TASK-1` |
| `OSAL_ASSERT_ENABLE` | 1 | 是否启用 `OSAL_ASSERT`（由 `OSAL_PORT_ASSERT` 实现） |
| `OSAL_STATISTIC_ENABLE` | 0 | 是否启用调度统计（需要 port 提供周期计数器和打印） |
| `OSAL_SUBSCRIBE_ENABLE` | 1 | 是否启用 subject 广播订阅 |
| `MAX_SWI_TCB` | 3 | subject 可注册的 TCB 数（仅订阅启用时有效） |
| `OSAL_TIMER_ENABLE` | 1 | 是否启用软定时器 |

`OSAL_ASSERT` 只受 `OSAL_ASSERT_ENABLE` 控制，不受 `NDEBUG` 影响。断言启用时，非法参数触发 `OSAL_PORT_ASSERT`；断言关闭时，同样的调用返回 `OSAL_ERR_INVALID`。需要验证负路径返回码的测试应以 `-DOSAL_ASSERT_ENABLE=0` 编译。

## 3. port 层

OSAL 核心只通过 [`osal_port.h`](../osal_port.h) 列出的宏依赖平台。应用在自己的 include 路径上提供 `osal_port_user.h`；若想换文件名，用 `-DOSAL_PORT_IMPL='"my_port.h"'` 指定。缺少必需宏时，编译期 `#error` 会指出缺哪一个。

| 宏 | 何时必需 | 语义 |
|---|---|---|
| `OSAL_PORT_GET_PRIMASK()` | 总是 | 返回当前中断屏蔽状态（`uint32_t`，非 0 表示已关中断） |
| `OSAL_PORT_DISABLE_IRQ()` / `OSAL_PORT_ENABLE_IRQ()` | 总是 | 全局关/开中断 |
| `OSAL_PORT_PEND_SCHEDULE(id)` | 总是 | 请求调度 `swiId == id` 的 TCB；`id == 0xFF` 时必须什么都不做 |
| `OSAL_PORT_MEMSET(dst, val, size)` | 总是 | 同 `memset`，返回值被忽略 |
| `OSAL_PORT_ASSERT(expr)` | `OSAL_ASSERT_ENABLE` | `expr` 为假时停机或记录现场 |
| `OSAL_PORT_CYCLE_COUNTER_INIT()` / `OSAL_PORT_GET_CYCLE_COUNT()` | `OSAL_STATISTIC_ENABLE` | 启动周期计数器 / 读取 `uint32_t` 计数 |
| `OSAL_PORT_PRINT(fmt, ...)` | `OSAL_STATISTIC_ENABLE` | 同 `printf`，可展开为空 |

### 3.1 Cortex-M 通用 port

[`port/osal_port_cmsis.h`](../port/osal_port_cmsis.h) 基于 CMSIS-Core，适用于各 Cortex-M 内核：

- 临界区用 `__get_PRIMASK()`、`__disable_irq()`、`__enable_irq()`。
- 调度用 `NVIC_SetPendingIRQ(id)`。
- 周期计数器用 DWT `CYCCNT`，自动区分 ARMv8-M 的 `DCB` 与旧内核的 `CoreDebug`。M0/M0+/M23 没有 DWT 周期计数器，在这些内核上启用统计会触发明确的 `#error`，此时要么关闭统计，要么自行定义两个周期计数器宏。
- 默认断言关中断后死循环，保留现场供调试器查看。

用法：先包含 CMSIS 设备头文件，再包含通用 port：

```c
// osal_port_user.h
#include "stm32f4xx.h"
#include "port/osal_port_cmsis.h"
```

通用 port 中每个宏都有 `#ifndef` 保护，在包含它之前定义的宏会被保留，可以逐个覆盖。例如把断言改为记录行号后复位：

```c
// osal_port_user.h
#include "stm32f4xx.h"
void fault_record_and_reset(uint32_t code);
#define OSAL_PORT_ASSERT(expr) \
    do { if (!(expr)) { fault_record_and_reset(0x4F530000UL | (__LINE__ & 0xFFFFUL)); } } while (0)
#include "port/osal_port_cmsis.h"
```

`__LINE__` 指 `osal.c` 中的断言位置。

### 3.2 临界区语义

OSAL 内部临界区可嵌套：最外层进入时保存调用者的 PRIMASK，最外层退出时只在调用者原本开着中断的情况下才开中断。因此在已经关中断的上下文中调用 OSAL API，返回后中断仍保持关闭。

## 4. 关键数据结构

### 4.1 `SUB_TASK_PARAM_t`

创建子任务时传入：

```c
typedef struct {
    SWI_TCB_t*      pOsalTcb;
    SubTask_Handler pSubTaskHandle;
    uint8_t         mPriority;
#if OSAL_SUBSCRIBE_ENABLE
    uint32_t        mEvtSubscrMask;
#endif
} SUB_TASK_PARAM_t;
```

`mEvtSubscrMask` 只用于广播订阅，点对点事件不需要订阅掩码。

### 4.2 `SubTask_t`

由调用者静态或全局持有。字段封装在 `_internal` 内，应用层只通过 API 访问：

```c
typedef struct SubTask {
    struct {
        SWI_TCB_t   *pSwiTcb;
        uint8_t     mTaskSlot;
        uint8_t     mPriority;
#if OSAL_STATISTIC_ENABLE
        uint32_t    mExecCount;
        uint64_t    mTotalTime;
#endif
    } _internal;
} SubTask_t;
```

`mPriority` 数值越小优先级越高。同优先级按 slot 顺序执行。`osal_task_create()` 分配 slot 并使所属 TCB 的优先级表失效，下一次 `osal_run()` 会重建优先级表。

## 5. 初始化与调度

### 5.1 初始化 TCB

```c
static SWI_TCB_t sMainTcb;
static SWI_TCB_t sSwiTcb;

osal_init(&sMainTcb, 0xFF);               /* 主循环 polling，不 pend */
osal_init(&sSwiTcb, (uint8_t)SPI3_IRQn);  /* SPI3 中断作为 SWI */
```

### 5.2 创建子任务

```c
#define EVT_DATA_READY  (1UL << 0)

static SubTask_t sTask;

static int my_task_handler(void *me, uint8_t idx)
{
    uint32_t evt = osal_task_evt_get(me, idx);  /* 原子取快照并清零 */

    if (evt & EVT_DATA_READY) {
        /* 处理事件 */
    }
    return 0;
}

SUB_TASK_PARAM_t param = {
    .pOsalTcb = &sMainTcb,
    .pSubTaskHandle = my_task_handler,
    .mPriority = 0,
#if OSAL_SUBSCRIBE_ENABLE
    .mEvtSubscrMask = 0,
#endif
};

osal_task_create(&sTask, &param);
```

handler **必须**调用 `osal_task_evt_get(me, mIndex)`。它在临界区内原子读取并清零该子任务的全部事件位，返回读取前的快照。不调用的话事件位一直非零，每次 `osal_run()` 都会再次调用该 handler。若本轮无法处理快照中的某些位，用 `osal_task_send_evt()` 重新投递。

### 5.3 运行调度

主循环 TCB：

```c
for (;;) {
    osal_run(&sMainTcb);
    __WFI();   /* 可选：在 osal_run() 与 __WFI() 之间投递的事件要等下一个中断（如 SysTick）唤醒 */
}
```

SWI 绑定的 TCB：

```c
void SPI3_IRQHandler(void)
{
    osal_run(&sSwiTcb);
}

/* 初始化时：SWI 设为低优先级，被所有投递事件的中断抢占 */
NVIC_SetPriority(SPI3_IRQn, (1UL << __NVIC_PRIO_BITS) - 1UL);
NVIC_EnableIRQ(SPI3_IRQn);
```

`osal_run()` 每次调用只做一轮遍历。handler 给同一 TCB 中已经遍历过的子任务投递事件时，会再次 pend SWI，SWI 返回后立即重新进入；主循环 TCB 则在下一轮循环处理。

## 6. 事件

### 6.1 事件位约定

事件是 32 位掩码，OSAL 不保留任何位，也不对投递做位过滤。`osal_task_send_evt()` 和 `osal_timer_create()` 不允许 `evt == 0`。

事件存放在 TCB 内部 `mEvtFlag[slot]`，只属于某个子任务。点对点事件、广播事件和定时器事件最终都写入这一组标志。

- 不同子任务的事件位可以重复使用，互不冲突。目标由 `SubTask_t *` 决定，不由事件位编码。
- 同一子任务内，点对点、广播和定时器事件不能用同一 bit 表示不同含义。
- 同一位在被处理前多次投递会合并为一次；需要计数或携带数据时，用任务自持的缓冲区（见第 8 节）。

### 6.2 发送点对点事件

```c
osal_task_send_evt(&sTask, EVT_DATA_READY);
```

`osal_task_send_evt()` 在临界区内把 `evt` 按位或入目标 slot 的事件标志，再通过 port 层 pend 目标 TCB 的 SWI（`swiId == 0xFF` 时不 pend）。可以在硬件 ISR 中调用。

### 6.3 处理事件

- handler 通过 `osal_task_evt_get()` 一次性取快照并清零；没有单独的清除 API。
- 快照中有多个事件位但本轮只能处理一部分时，把未处理的位用 `osal_task_send_evt()` 重投。

## 7. 广播事件与 subject

广播由一个默认 subject 实现，受 `OSAL_SUBSCRIBE_ENABLE` 控制。

### 7.1 初始化 subject

```c
osal_subject_init();
osal_subject_add_tcb(&sMainTcb);
osal_subject_add_tcb(&sSwiTcb);
```

- 注册的 TCB 不能超过 `MAX_SWI_TCB` 个，超出返回 `OSAL_ERR_RESOURCE`；重复注册返回 `OSAL_ERR_INVALID`。
- observer 列表属于初始化拓扑配置，初始化完成后应冻结。
- `osal_subject_init()` 之前调用 `osal_publish_evt()` 返回 `OSAL_ERR_INVALID`。

### 7.2 订阅与发布

订阅掩码写在 `SUB_TASK_PARAM_t::mEvtSubscrMask`：

```c
#define EVT_MODE_CHANGED  (1UL << 4)

SUB_TASK_PARAM_t param = {
    .pOsalTcb = &sMainTcb,
    .pSubTaskHandle = my_task_handler,
    .mPriority = 1,
    .mEvtSubscrMask = EVT_MODE_CHANGED,
};
osal_task_create(&sTask, &param);

osal_publish_evt(EVT_MODE_CHANGED);
```

`osal_publish_evt(evt)` 遍历 subject 中注册的每个 TCB：在一个临界区内，对每个子任务把 `mEvtSubscrMask[slot] & evt` 的结果或入其事件标志；该 TCB 只要有子任务匹配，就在临界区外 pend 一次它的 SWI。子任务只收到自己订阅的那些位。

## 8. 任务自持 mailbox 模式

OSAL 核心不持有消息队列，也不分配消息内存。需要传递数据时，由消费者任务自己持有 ring buffer 或 mailbox：

```c
#define UART_EVT_MSG_READY  (1UL << 6)

typedef struct {
    uint16_t type;
    uint16_t len;
    uint8_t  data[32];
} UartMsg_t;

/* 生产者：先写缓冲区，再投递事件 */
if (uart_mailbox_push(&msg) == 0) {
    osal_task_send_evt(&sUartTask, UART_EVT_MSG_READY);
}

/* 消费者：取快照后把缓冲区读空 */
static int uart_task_handler(void *me, uint8_t idx)
{
    UartMsg_t msg;
    uint32_t evt = osal_task_evt_get(me, idx);

    if (evt & UART_EVT_MSG_READY) {
        while (uart_mailbox_pop(&msg) == 0) {
            /* handle msg */
        }
    }
    return 0;
}
```

单生产者、单消费者可以用无锁 ring buffer；多生产者或 ISR 与任务混合写入时，由调用者在 push 侧加短临界区。

[examples/common/cbuf_cm.h](../examples/common/cbuf_cm.h) 是一个可直接使用的 SPSC 无锁 ring buffer（仅头文件，需要 C11 `<stdatomic.h>`，不属于 OSAL 核心）。[examples/host](../examples/host/main.c) 中的模拟 UART RX 中断用它向 console 任务投递字节：多次 `osal_task_send_evt()` 合并为一个事件位，任务一次运行把队列读空。

## 9. 软定时器

软定时器受 `OSAL_TIMER_ENABLE` 控制，使用差分链表实现：每个节点的 `mDelta` 表示它在前一个节点到期之后还要等待的 tick 数。所有 `OsalTimer_t` 由调用者持有。

### 9.1 系统 tick

`osal_tick_handler()` 是 tick 入口，应由 SysTick 或周期定时器 ISR 调用，例如 1 ms 一次：

```c
void SysTick_Handler(void)
{
    osal_tick_handler();
}

SysTick_Config(SystemCoreClock / 1000U);
```

`osal_tick_handler()` 会：

- 自增系统 tick，`osal_get_tick()` 读取该计数。
- 链表非空时，跳过已到期（`mDelta == 0`）但还没被 service 取走的节点，递减第一个未到期节点的 `mDelta`。
- 该节点减到 0 时，若绑定了 host，向 host 子任务投递 service 事件。

**为什么不只递减头节点。** service 延迟运行时，已到期的头节点（`mDelta == 0`）仍留在链表中。若只递减头节点，后续定时器在这段时间里都不会前进，等 service 取走头节点后它们会整体延后，误差随每次延迟累积。

**为什么递减中间节点不破坏差分语义。** 当一个节点之前的所有节点都已到期（`mDelta == 0`），该节点的 `mDelta` 就等于它从现在起的绝对剩余 tick。递减它只记录流逝的时间，不改变更后面节点的相对差值。

**为什么到期头节点等待 service 时不重复投递。** service 事件是 host 子任务的事件位而不是排队的消息，handler 调用 `osal_task_evt_get()` 清除前一直保持置位。第一次投递后，即使 host 优先级低、service 迟到，事件也不会丢失。只在有新节点减到 0 时投递，避免每个 tick 都从 ISR pend 调度。

### 9.2 timer service 宿主

两种运行方式：

- **绑定 host 子任务**：tick 发现到期时向 host 投递 service 事件，host handler 调用 `osal_timer_service()`。

  ```c
  #define TIMER_SVC_EVT  (1UL << 2)

  static const OsalTimerHost_t sHost = {
      .pHostTask = &sTimerHostTask,
      .mSvcEvt   = TIMER_SVC_EVT,
  };
  osal_timer_engine_bind(&sHost);

  static int timer_host_handler(void *me, uint8_t idx)
  {
      if (osal_task_evt_get(me, idx) & TIMER_SVC_EVT) {
          osal_timer_service();
      }
      return 0;
  }
  ```

- **主循环 polling**：`osal_timer_engine_bind(NULL)` 或 `pHostTask == NULL`（也是上电默认状态）。tick 只推进时间，应用必须在主循环中周期性调用 `osal_timer_service()`，否则到期事件不会派发。

`osal_timer_engine_bind()` 复制描述符内容，描述符本身不需要长期有效，但 host 子任务必须在定时器运行期间有效。

### 9.3 创建与启动

```c
#define EVT_TIMEOUT  (1UL << 3)

static OsalTimer_t sTimeout;

osal_timer_create(&sTimeout, &sTask, EVT_TIMEOUT, OSAL_TIMER_ONESHOT);
osal_timer_start(&sTimeout, 100);
```

规则：

- `osal_timer_create()` 拒绝 `evt == 0`、未绑定的目标子任务、非法模式，以及仍在链表中的定时器。
- 单次定时器 `ticks == 0` 表示立即向目标投递事件，不进入链表。
- 周期定时器不允许 `ticks == 0`。
- `ticks` 上限为 `0x7FFFFFFF`，超出返回 `OSAL_ERR_RESOURCE`。
- 对活动定时器再次 `osal_timer_start()` 会先停止再重新插入。
- `osal_timer_stop()` 对未激活的定时器也返回 `OSAL_OK`；停止中间节点时，它的差值并入后继节点，其他定时器的到期时刻不变。
- `osal_timer_restart(pTmr, ticks)` 等价于 `osal_timer_start(pTmr, ticks)`；对周期定时器，新的 `ticks` 同时成为新周期。
- `osal_timer_remaining()` 返回查询瞬间的剩余 tick；未激活、已到期待 service 或不在链表中时返回 0。

### 9.4 到期处理

`osal_timer_service()` 从链表头摘除已到期的节点，对每个节点：

- 目标子任务仍有效时，周期定时器按 `mPeriod` 重新插入链表，然后向目标投递 `mEvt`。
- 目标子任务已失效（所属 TCB 已 deinit）时，丢弃该节点，不投递也不重装。
- 每次调用最多处理 8 个到期节点。还有剩余时，若绑定了 host，会再投递一次 service 事件，让出 CPU 后继续；polling 模式下由下一次主循环调用继续处理。

周期重装基于 service 执行时刻，而不是理论到期时刻。host 子任务或主循环因优先级或负载导致 service 延迟时，延迟会转化为相位误差并保留到后续周期，长期运行会缓慢漂移。因此软定时器是协作式软实时机制，不保证严格周期，不应用于波形输出或时钟同步采样。

定时器 API 不在硬件 ISR 中使用。`osal_timer_create/start/stop/restart/service` 应在任务、主循环或 OSAL 子任务上下文中调用。

## 10. 生命周期

- 子任务在初始化阶段创建；达到 `MAX_OSAL_SUB_TASK` 后继续创建返回 `OSAL_ERR_RESOURCE`。
- 没有删除单个子任务的 API。应用启动后，任务表和订阅表应冻结。
- `osal_deinit()` 清理整个 TCB：
  - 若 timer host 属于该 TCB，则解绑 host（回到 polling 模式）；
  - 取消所有以该 TCB 中子任务为目标的定时器；
  - 若该 TCB 已注册到 subject，则从 observer 列表移除；
  - 清空子任务表和事件，TCB 回到未初始化状态。

## 11. 统计

`OSAL_STATISTIC_ENABLE` 启用时可用：

```c
void osal_print_statistics(SWI_TCB_t *pOsalTcb);
void osal_task_reset_stats(SubTask_t *pTask);
```

- `mExecCount`：子任务 handler 执行次数。
- `mTotalTime`：handler 累计周期数（`uint64_t`），来自 `OSAL_PORT_GET_CYCLE_COUNT()` 的差值。
- 周期计数器在第一次 `osal_init()` 中初始化一次；`osal_run()` 热路径只取样。
- `osal_print_statistics()` 通过 `OSAL_PORT_PRINT` 按优先级顺序输出每个子任务的 slot、优先级、执行次数和平均周期数。

## 12. 返回码

| 返回码 | 值 | 含义 |
|---|---:|---|
| `OSAL_OK` | 0 | 成功 |
| `OSAL_ERR_INVALID` | -1 | 无效参数、错误状态、未初始化或对象不存在 |
| `OSAL_ERR_RESOURCE` | -2 | 资源不足：slot 已满、observer 已满或 tick 超上限 |

## 13. 调用上下文与并发约束

| API | 调用上下文 |
|---|---|
| `osal_init` / `osal_deinit` / `osal_task_create` | 初始化、停机或测试，不能与该 TCB 的调度、投递并发 |
| `osal_subject_init` / `osal_subject_add_tcb` | 初始化，不能与发布并发 |
| `osal_timer_engine_bind` / `osal_timer_create` | 初始化 |
| `osal_task_send_evt` | 任意上下文，包括硬件 ISR |
| `osal_task_evt_get` | 该子任务的 handler |
| `osal_run` | 该 TCB 的 SWI handler 或主循环；同一 TCB 不可重入 |
| `osal_publish_evt` | 任务、主循环或子任务；不用于硬件 ISR |
| `osal_tick_handler` | 唯一的 tick 源 ISR |
| `osal_get_tick` | 任意上下文 |
| `osal_timer_start/stop/restart/remaining` | 任务、主循环或子任务；不用于硬件 ISR；同一定时器的 start/stop/restart 不可并发 |
| `osal_timer_service` | timer host 子任务或主循环；不可重入 |
| `osal_print_statistics` / `osal_task_reset_stats` | 诊断上下文 |

总原则：

- 创建 TCB、子任务、subject 注册、timer host 绑定和定时器创建属于拓扑配置，应在初始化阶段完成，并与调度、发布互斥；系统进入正常运行后冻结。
- 事件标志、定时器链表和 timer host 的读写都在 OSAL 临界区内完成；临界区很短，与子任务数和定时器数成正比（`osal_timer_remaining()` 遍历链表）。

## 14. 测试

- 主机单元测试（[`tests/`](../tests)）：用变量模拟 PRIMASK 与 SWI pend，覆盖调度顺序、事件、广播、定时器差分链表、service 延迟补偿、分批 service、deinit 清理和统计。CMake 以 5 种配置各构建一次（默认、关断言、开统计、关订阅与定时器、最小容量），由 `ctest` 运行，CI 下启用 ASan 与 UBSan。
- 交叉编译检查（[`tests/cross/check.sh`](../tests/cross/check.sh)）：用 `arm-none-eabi-gcc` 和 CMSIS 6 核心头文件，为 M0+/M3/M4/M7/M33/M55 编译 `osal.c` 的 5 种配置（含 `MAX_OSAL_SUB_TASK=1`、`MAX_SWI_TCB=1` 的最小容量；M0+ 跳过统计），每种配置各编两遍：`-Og -fanalyzer` 做静态分析，`-O2` 触发 `-Warray-bounds` 等依赖优化的警告；另编 Cortex-M 示例。
- 断言触发后的停机或复位、SWI 实际抢占关系等硬件行为不在主机测试范围内，需要在目标板上验证。
