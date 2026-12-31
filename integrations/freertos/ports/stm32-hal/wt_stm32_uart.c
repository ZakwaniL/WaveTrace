/* SPDX-License-Identifier: GPL-3.0-only */
#include "wt_stm32_uart.h"
#include "wavetrace_cortex_m.h"
#include <string.h>

/* Classic STM32 HAL. This port must have exclusive use of the UART.
 * No custom HAL callbacks needed. Do not enable RX or share the TX path. */
static UART_HandleTypeDef *trace_uart;
static uint32_t (*read_us)(void);
static uint8_t tx_chunk[256];
static int uart_failed;

static size_t uart_write(void *user, const uint8_t *data, size_t size)
{
    UART_HandleTypeDef *uart = (UART_HandleTypeDef *)user;
    HAL_StatusTypeDef result;
    /* The previous interrupt transfer owns tx_chunk until the HAL is ready. */
    if (!size || HAL_UART_GetState(uart) != HAL_UART_STATE_READY) return 0;
    if (size > sizeof tx_chunk) size = sizeof tx_chunk;
    memcpy(tx_chunk, data, size);
    result = HAL_UART_Transmit_IT(uart, tx_chunk, (uint16_t)size);
    if (result == HAL_OK) return size;
    if (result != HAL_BUSY) uart_failed = 1;
    return 0;
}

static uint32_t micros(void *user)
{
    (void)user;
    return read_us ? read_us() : (uint32_t)(HAL_GetTick() * 1000u);
}

int WT_STM32_Init(UART_HandleTypeDef *uart, uint32_t (*clock_us)(void))
{
    const WT_FreeRTOSConfig config = {
        { uart_write, WT_CortexLock, WT_CortexUnlock, uart },
        micros, NULL, 500000u
    };
    int result;
    if (!uart || trace_uart || HAL_UART_GetState(uart) != HAL_UART_STATE_READY)
        return WT_INVALID;
    read_us = clock_us;
    result = WaveTrace_Init(&config);
    if (result == WT_OK) trace_uart = uart;
    return result;
}

int WT_STM32_Poll(void)
{
    int result;
    if (!trace_uart) return WT_INVALID;
    uart_failed = 0;
    result = WaveTrace_Poll();
    return uart_failed ? WT_IO_ERROR : result;
}
