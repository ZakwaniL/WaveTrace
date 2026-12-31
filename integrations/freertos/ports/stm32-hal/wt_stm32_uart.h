/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef WT_STM32_UART_H
#define WT_STM32_UART_H

/* CubeMX main.h must include the selected STM32 HAL and UART driver. */
#include "main.h"
#include "wavetrace_freertos.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Single-core Cortex-M, dedicated UART in 8N1 mode, UART IRQ enabled.
 * Call once after HAL init, before creating tasks. Pass NULL for a coarse
 * snapshot clock, or an ISR-safe, 32-bit free-running microsecond counter. */
int WT_STM32_Init(UART_HandleTypeDef *uart, uint32_t (*clock_us)(void));

/* Call once per iteration of a single low-priority task. */
int WT_STM32_Poll(void);

#ifdef __cplusplus
}
#endif
#endif
