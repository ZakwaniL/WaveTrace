/*
 * WaveTrace MCU Agent - WTRT v1, portable C99 encoder.
 * SPDX-License-Identifier: GPL-3.0-only
 * Compile all translation units with the same WT_* capacities.
 */
#ifndef WAVETRACE_H
#define WAVETRACE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef WT_TX_CAPACITY
#define WT_TX_CAPACITY 2048u
#endif
#ifndef WT_EVENT_CAPACITY
#define WT_EVENT_CAPACITY 128u
#endif
#ifndef WT_EVENT_BATCH
#define WT_EVENT_BATCH 32u
#endif

#define WT_UNKNOWN UINT32_MAX
#define WT_NO_CORE UINT8_MAX
#define WT_NAME_MAX 63u

enum WT_Result {
    WT_OK = 0,
    WT_BUSY = 1,      /* Finish sending the pending frame, then retry. */
    WT_INVALID = -1,
    WT_TOO_LARGE = -2,
    WT_IO_ERROR = -3
};
enum WT_State { WT_RUNNING, WT_READY, WT_BLOCKED, WT_SUSPENDED, WT_DELETED, WT_STATE_UNKNOWN };
enum WT_ObjectType { WT_QUEUE = 1, WT_BINARY, WT_COUNTING, WT_MUTEX, WT_RECURSIVE_MUTEX, WT_TIMER };
enum WT_EventType { WT_SWITCH_IN = 1, WT_SWITCH_OUT, WT_ISR_ENTER, WT_ISR_EXIT, WT_EVENT_GAP };
enum { WT_IDLE = 1, WT_TIMER_ACTIVE = 1, WT_AUTO_RELOAD = 2 };

/* Return bytes copied/consumed, 0 for backpressure. A pointer must not be retained. */
typedef size_t (*WT_Write)(void *user, const uint8_t *data, size_t length);
/* Supply both callbacks when producers can preempt the consumer. Save/restore IRQ masks. */
typedef uintptr_t (*WT_Lock)(void *user);
typedef void (*WT_Unlock)(void *user, uintptr_t saved);
typedef uint32_t (*WT_Micros)(void *user);

typedef struct {
    WT_Write write;
    WT_Lock lock;
    WT_Unlock unlock;
    void *user;
} WT_Port;

typedef struct {
    uint32_t id, run_time, stack_total, stack_min_free;
    uint8_t state, priority, flags, core;
    const char *name;
} WT_Task;

typedef struct {
    uint32_t id;
    uint8_t type, flags;
    uint32_t value, capacity, owner, sends, receives;
    const char *name;
} WT_Object;

typedef struct {
    uint32_t total_run_time, heap_total, heap_free, heap_min_free;
    const WT_Task *tasks;
    uint16_t task_count;
    const WT_Object *objects;
    uint16_t object_count;
} WT_Snapshot;

typedef struct {
    uint32_t task_id, pc, lr, sp, xpsr, cfsr, hfsr, mmfar, bfar;
    const char *reason;
} WT_Fault;

typedef struct {
    uint32_t micros, id;
    uint8_t type, core, gap_before;
} WT_Event;

/* Static storage is recommended. Initialize via WT_Init; don't mutate fields. */
typedef struct {
    WT_Port port;
    uint8_t tx[WT_TX_CAPACITY];
    WT_Event events[WT_EVENT_CAPACITY];
    uint32_t seq, dropped;
    uint16_t first, count, length, offset;
    uint8_t gap, gap_pending;
} WT_Stream;

int WT_Init(WT_Stream *s, const WT_Port *port);
/* Enqueue one complete frame; inputs are copied before return. Single consumer. */
int WT_SendSnapshot(WT_Stream *s, uint32_t micros, const WT_Snapshot *snapshot);
int WT_SendFault(WT_Stream *s, uint32_t micros, const WT_Fault *fault);
/* ISR-safe with suitable lock callbacks. Returns WT_BUSY and counts a drop on overflow. */
int WT_Record(WT_Stream *s, uint32_t micros, uint32_t id, uint8_t type, uint8_t core);
/* With nested IRQs, read the clock inside the lock to preserve event ordering. */
int WT_RecordNow(WT_Stream *s, WT_Micros clock_us, uint32_t id, uint8_t type, uint8_t core);
uint32_t WT_Dropped(WT_Stream *s);
/* One bounded write per call. Repeat while WT_BUSY from the consumer, never from a hook. */
int WT_Poll(WT_Stream *s, uint32_t micros);

#ifdef __cplusplus
}
#endif
#endif
