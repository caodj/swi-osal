# Changelog

All notable changes to this project are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project
uses [Semantic Versioning](https://semver.org/).

## [Unreleased]

### Added

- Example ring buffer `examples/common/cbuf_cm.h`: header-only SPSC lock-free
  queue (C11 atomics) for the task-owned mailbox pattern, with host tests and
  a per-core cross-compile check. The OSAL core stays C99.
- The host demo feeds a console task from a simulated UART RX ISR through
  this ring buffer; the demo now builds as C11.

### Changed

- The Cortex-M cross-compile check builds `osal.c` twice per configuration,
  under `-Og -fanalyzer` and at `-O2`, and adds a minimal-capacity
  configuration (`MAX_OSAL_SUB_TASK=1`, `MAX_SWI_TCB=1`).

### Fixed

- GCC `-fanalyzer` reported a stack buffer over-read in the priority map
  rebuild of `osal_run()`; the map is now built by one insertion sort bounded
  by `MAX_OSAL_SUB_TASK`, with the same order (priority, then slot).
- GCC `-fanalyzer` reported the default assertion of the CMSIS port as an
  infinite loop; its spin now executes `__NOP()`.
- GCC `-Warray-bounds` fired in `osal_deinit()`'s observer removal at `-O2`
  with `MAX_SWI_TCB=1`; the shift loop is now also bounded by `MAX_SWI_TCB`.

## [0.1.0] - 2026-12-09

First public release, extracted from an in-house firmware project.

### Added

- Port contract `osal_port.h`: the application supplies `osal_port_user.h`
  (or `OSAL_PORT_IMPL`); missing macros fail the build with `#error`.
- Generic Cortex-M port `port/osal_port_cmsis.h` (CMSIS-Core), with
  per-macro overrides.
- CMake INTERFACE library `swi_osal`.
- Host unit tests in five configurations, a host demo, a Cortex-M example,
  a cross-compile check for M0+/M3/M4/M7/M33/M55, and GitHub Actions CI.

### Changed (from the in-house version)

- Files renamed from `osal_pro_max.h/.c` to `osal.h/.c`; the API is unchanged.
- `OSAL_STATISTIC_ENABLE` now defaults to 0.
- `osal_get_tick()` is available when `OSAL_TIMER_ENABLE` is 0.
- Removed the unused `mTaskStatus` field from `SubTask_t`.
- Statistics output uses portable `printf` formats.

[Unreleased]: https://github.com/caodj/swi-osal/compare/v0.1.0...HEAD
[0.1.0]: https://github.com/caodj/swi-osal/releases/tag/v0.1.0
