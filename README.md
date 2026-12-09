# swi-osal

[![CI](https://github.com/caodj/swi-osal/actions/workflows/ci.yml/badge.svg)](https://github.com/caodj/swi-osal/actions/workflows/ci.yml)

A tiny cooperative scheduler for bare-metal microcontrollers. Sub-tasks run
from a software interrupt (SWI) or from the main loop, woken by 32-bit event
flags, with publish/subscribe broadcast and soft timers.

- One C file and one header; C99; no dynamic memory: every object is owned by
  the caller.
- Several scheduling units (TCBs), each bound to its own interrupt priority,
  so a fast TCB preempts a slow one through the NVIC, while sub-tasks inside
  one TCB run to completion in priority order.
- Events are bit flags: posting is cheap, safe from interrupts, and repeated
  posts of the same bit merge.
- Delta-list soft timers driven by a 1 ms (or any) tick.
- Portable through a handful of macros; a generic CMSIS port covers Cortex-M.
- Host unit tests across five configurations, run under ASan and UBSan.

## Concepts

```
 IRQ / ISR ──send_evt──▶ ┌ SWI TCB (pends SWI_IRQn) ┐        ┌ main-loop TCB (polled) ┐
                         │  sub-task  prio 0        │        │  sub-task  prio 0      │
 SysTick ─▶ tick_handler │  sub-task  prio 1        │──pub──▶│  sub-task  prio 1      │
            (timers)     └──────────────────────────┘        └────────────────────────┘
```

| Term | Meaning |
| --- | --- |
| TCB (`SWI_TCB_t`) | A scheduling unit with up to `MAX_OSAL_SUB_TASK` sub-tasks. `osal_run(tcb)` runs every sub-task that has pending events, in priority order. |
| SWI | The interrupt that runs a TCB: posting an event pends it through the port. Any spare peripheral IRQ works on Cortex-M. A TCB created with `swiId = 0xFF` is never pended; the main loop polls it. |
| Sub-task (`SubTask_t`) | A handler `int handler(void *me, uint8_t idx)` plus a priority (lower runs first). |
| Event | 32 user bits per sub-task. The handler reads and clears them with `osal_task_evt_get(me, idx)`. |
| Subject | One default broadcast channel. `osal_publish_evt(evt)` sets `evt & mask` on every subscribed sub-task of every registered TCB. |
| Soft timer (`OsalTimer_t`) | Posts an event to a sub-task after N ticks, once or periodically. |

## Getting started

### 1. Add the sources

With CMake:

```cmake
add_subdirectory(swi-osal)
target_link_libraries(app PRIVATE swi_osal)
```

`swi_osal` is an INTERFACE library: `osal.c` is compiled with your target's
flags, definitions and include directories. Without CMake, compile `osal.c`
and add the repository root to the include path.

### 2. Provide the port

Create `osal_port_user.h` on your include path. On Cortex-M it usually only
includes the device header and the generic port:

```c
// osal_port_user.h
#include "stm32f4xx.h"              // your CMSIS device header
#include "port/osal_port_cmsis.h"   // generic Cortex-M port
```

Define any `OSAL_PORT_*` macro before including the generic port to override
it. To use another file name, compile with `-DOSAL_PORT_IMPL='"my_port.h"'`.

| Macro | Required | Generic CMSIS port |
| --- | --- | --- |
| `OSAL_PORT_GET_PRIMASK()` | always | `__get_PRIMASK()` |
| `OSAL_PORT_DISABLE_IRQ()` / `OSAL_PORT_ENABLE_IRQ()` | always | `__disable_irq()` / `__enable_irq()` |
| `OSAL_PORT_PEND_SCHEDULE(id)` | always; must ignore `id == 0xFF` | `NVIC_SetPendingIRQ(id)` |
| `OSAL_PORT_MEMSET(dst, val, size)` | always | `memset` |
| `OSAL_PORT_ASSERT(expr)` | if `OSAL_ASSERT_ENABLE` | disable interrupts and spin |
| `OSAL_PORT_CYCLE_COUNTER_INIT()` / `OSAL_PORT_GET_CYCLE_COUNT()` | if `OSAL_STATISTIC_ENABLE` | DWT `CYCCNT` (absent on M0/M0+/M23) |
| `OSAL_PORT_PRINT(fmt, ...)` | if `OSAL_STATISTIC_ENABLE` | `printf` |

A missing macro stops the build with an `#error` naming it.

### 3. Write the application

```c
#include "osal.h"

#define EVT_RX       (1UL << 0)
#define EVT_TIMEOUT  (1UL << 1)

static SWI_TCB_t   s_tcb;
static SubTask_t   s_proto;
static OsalTimer_t s_timeout;

static int proto_handler(void *me, uint8_t idx)
{
    uint32_t evt = osal_task_evt_get(me, idx);   // read and clear, atomically

    if (evt & EVT_RX) {
        // drain the receive buffer, then restart the timeout
        osal_timer_start(&s_timeout, 100);
    }
    if (evt & EVT_TIMEOUT) {
        // no data for 100 ticks
    }
    return 0;
}

void USART1_IRQHandler(void)                     // any ISR may post events
{
    // ... store the received byte in a buffer the task owns ...
    osal_task_send_evt(&s_proto, EVT_RX);
}

void SysTick_Handler(void)   { osal_tick_handler(); }
void SPI3_IRQHandler(void)   { osal_run(&s_tcb); }  // spare IRQ used as the SWI

int main(void)
{
    SUB_TASK_PARAM_t p = { .pOsalTcb = &s_tcb, .pSubTaskHandle = proto_handler,
                           .mPriority = 0, .mEvtSubscrMask = 0 };

    osal_init(&s_tcb, SPI3_IRQn);
    osal_task_create(&s_proto, &p);
    osal_timer_create(&s_timeout, &s_proto, EVT_TIMEOUT, OSAL_TIMER_ONESHOT);

    NVIC_SetPriority(SPI3_IRQn, (1UL << __NVIC_PRIO_BITS) - 1UL);
    NVIC_EnableIRQ(SPI3_IRQn);
    SysTick_Config(SystemCoreClock / 1000U);

    for (;;) {
        osal_timer_service();   // no timer host bound: poll the service
        __WFI();
    }
}
```

Instead of polling `osal_timer_service()`, bind a host sub-task with
`osal_timer_engine_bind()`: the tick handler then posts a service event to it
when a timer expires. See [examples/cortex-m](examples/cortex-m/main.c).

## Configuration

Override with compiler definitions, for example `-DMAX_OSAL_SUB_TASK=4`.
Every file that includes `osal.h` must see the same values.

| Macro | Default | Meaning |
| --- | ---: | --- |
| `MAX_OSAL_SUB_TASK` | 7 | Sub-tasks per TCB; priorities are `0 .. MAX_OSAL_SUB_TASK-1` |
| `OSAL_ASSERT_ENABLE` | 1 | Check API misuse with `OSAL_PORT_ASSERT`; independent of `NDEBUG` |
| `OSAL_STATISTIC_ENABLE` | 0 | Count runs and cycles per sub-task; `osal_print_statistics()` |
| `OSAL_SUBSCRIBE_ENABLE` | 1 | Publish/subscribe through the default subject |
| `MAX_SWI_TCB` | 3 | TCBs that can register with the subject |
| `OSAL_TIMER_ENABLE` | 1 | Soft timers |

With asserts enabled, invalid arguments trigger `OSAL_PORT_ASSERT`; with
asserts disabled, the same calls return `OSAL_ERR_INVALID`.

## API

All functions return `osal_err_t` (`OSAL_OK`, `OSAL_ERR_INVALID`,
`OSAL_ERR_RESOURCE`) unless noted. [osal.h](osal.h) documents each one,
including the calling context.

| Function | Use from |
| --- | --- |
| `osal_init(tcb, swiId)` / `osal_deinit(tcb)` | initialization |
| `osal_task_create(task, param)` | initialization |
| `osal_task_send_evt(task, evt)` | anywhere, including ISRs |
| `osal_task_evt_get(tcb, idx)` → `uint32_t` | the sub-task's handler |
| `osal_run(tcb)` | the TCB's SWI handler or the main loop |
| `osal_tick_handler()` / `osal_get_tick()` → `uint32_t` | tick ISR / anywhere |
| `osal_subject_init()` / `osal_subject_add_tcb(tcb)` | initialization |
| `osal_publish_evt(evt)` | tasks and the main loop |
| `osal_timer_engine_bind(host)` / `osal_timer_create(tmr, task, evt, mode)` | initialization |
| `osal_timer_start` / `stop` / `restart` / `remaining` | tasks and the main loop |
| `osal_timer_service()` | the timer host sub-task or the main loop |
| `osal_print_statistics(tcb)` / `osal_task_reset_stats(task)` | diagnostics |

## Rules

- A handler must call `osal_task_evt_get(me, idx)`; otherwise its events stay
  set and the handler runs again on every `osal_run()`. If it cannot handle
  every bit now, it posts the rest again with `osal_task_send_evt()`.
- Event bits are per sub-task. Within one sub-task, point-to-point,
  broadcast and timer events must not give one bit two meanings.
- OSAL has no message queue. A task that needs data owns a ring buffer or
  mailbox; producers fill it and post an event.
  [examples/common/cbuf_cm.h](examples/common/cbuf_cm.h) is one such ring
  buffer.
- Create TCBs, sub-tasks, subscriptions, the timer host and timers during
  initialization, then freeze them. There is no API to delete a single
  sub-task; `osal_deinit()` clears a whole TCB.
- `osal_run()` must not re-enter for the same TCB.
- Timer and publish calls are not for hardware ISRs; `osal_task_send_evt()`
  is.
- Soft timers are cooperative. A periodic timer reloads when the service
  runs, so a late service shifts all later periods. Do not use them for
  waveform generation or clock-synchronous sampling.

## Examples

| Example | Shows |
| --- | --- |
| [examples/host](examples/host/main.c) | A simulated MCU on the desktop: SWI TCB, main-loop TCB, timer host, broadcast, a UART RX ISR feeding a task-owned ring buffer. Built and run by `ctest`. |
| [examples/cortex-m](examples/cortex-m/main.c) | The same layout on real hardware: SysTick tick, a spare IRQ as the SWI, `__WFI()` in the main loop. |
| [examples/common/cbuf_cm.h](examples/common/cbuf_cm.h) | A header-only single-producer / single-consumer lock-free ring buffer for the task-owned mailbox pattern. Needs C11 `<stdatomic.h>`; the OSAL core stays C99. Tested by `ctest` and cross-compiled by the Cortex-M check. |

## Building the tests

```bash
cmake -S . -B build -DSWI_OSAL_SANITIZE=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

The Cortex-M cross-compile check builds `osal.c` for six cores and several
configurations, each under GCC's static analyzer (`-Og -fanalyzer`) and at
`-O2`. It needs `arm-none-eabi-gcc` and the CMSIS 6 core headers:

```bash
git clone --depth 1 --branch v6.4.0 https://github.com/ARM-software/CMSIS_6
tests/cross/check.sh CMSIS_6/CMSIS/Core/Include
```

## Documentation

- [osal.h](osal.h): API reference.
- [osal_port.h](osal_port.h): port contract.
- [docs/design.zh-CN.md](docs/design.zh-CN.md): design and usage guide in Chinese
  (event model, timer internals, concurrency rules).

## License

[MIT](LICENSE)
