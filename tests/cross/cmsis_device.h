/**
 * @file cmsis_device.h
 * @brief Minimal CMSIS device header for cross-compile checks only.
 *
 * The core header is selected with -DCROSS_CORE_HEADER='"core_cm3.h"'.
 * It stands in for the device header named in examples/cortex-m.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef CMSIS_DEVICE_H
#define CMSIS_DEVICE_H

typedef enum {
    NonMaskableInt_IRQn = -14,
    HardFault_IRQn      = -13,
    SVCall_IRQn         = -5,
    PendSV_IRQn         = -2,
    SysTick_IRQn        = -1,
    Swi0_IRQn           = 0,
} IRQn_Type;

#define __NVIC_PRIO_BITS        3U
#define __Vendor_SysTickConfig  0U
#define __MPU_PRESENT           0U
#define __VTOR_PRESENT          1U
#define __FPU_PRESENT           1U  /* ignored by cores without FPU */
#define __DSP_PRESENT           1U  /* ignored by cores without DSP */
#define __FPU_DP                1U

#include CROSS_CORE_HEADER

extern uint32_t SystemCoreClock;   /* normally from system_<device>.h */

#endif /* CMSIS_DEVICE_H */
