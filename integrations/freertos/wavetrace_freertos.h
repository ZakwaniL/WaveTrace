/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef WAVETRACE_FREERTOS_H
#define WAVETRACE_FREERTOS_H
#include "wavetrace.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef WT_MAX_TASKS
#define WT_MAX_TASKS 16u
#endif
#ifndef WT_MAX_OBJECTS
#define WT_MAX_OBJECTS 8u
#endif
/* A board supplies a free-running microsecond clock, safe in scheduler and ISR hooks.
 * Heap fields are bytes. Leave unavailable fields as WT_UNKNOWN. */
typedef void (*WT_HeapStats)(void *user, uint32_t *total, uint32_t *free_now, uint32_t *minimum);
typedef struct {
    WT_Port port;
    WT_Micros micros;
    WT_HeapStats heap;
    uint32_t period_us;  /* snapshot period, 0 = 500000 */
} WT_FreeRTOSConfig;

/* Call once before starting the scheduler. Both port lock callbacks are required. */
int WaveTrace_Init(const WT_FreeRTOSConfig *cfg);
/* Call regularly from a single low priority task. Never call this in a trace hook. */
int WaveTrace_Poll(void);
/* Register static objects before the scheduler starts or from the polling task.
 * Unregister before deletion. Names must remain valid until unregistration. */
int WaveTrace_Register(void *handle, uint8_t type, const char *name, uint32_t capacity);
int WaveTrace_Unregister(void *handle);
/* Optional stack allocation in bytes. Pass 0 to unregister before deleting a task. */
int WaveTrace_StackBytes(void *task, uint32_t bytes);
/* Explicit sampling of interrupt entry and exit. No calls into FreeRTOS. */
void WaveTrace_ISR(uint32_t irq, int entering, uint8_t core);
/* No kernel calls. Single core with switch hooks only. 0 means unknown. */
uint32_t WaveTrace_CurrentTask(void);
/* For reporting a previously saved fault. Call in the polling task; retry on WT_BUSY. */
int WaveTrace_ReportFault(const WT_Fault *fault);
uint32_t WaveTrace_Dropped(void);
#ifdef __cplusplus
}
#endif
#endif
