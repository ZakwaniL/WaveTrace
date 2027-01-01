/* SPDX-License-Identifier: GPL-3.0-only */
#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "timers.h"
#include "wavetrace_freertos.h"
#include <string.h>

#if configUSE_TRACE_FACILITY != 1
#error Enable configUSE_TRACE_FACILITY in FreeRTOSConfig.h
#endif
#if WT_MAX_TASKS < 1 || WT_MAX_TASKS > 128 || WT_MAX_OBJECTS < 1 || WT_MAX_OBJECTS > 128
#error WT_MAX_TASKS and WT_MAX_OBJECTS must be between 1 and 128
#endif
#ifndef configRUN_TIME_COUNTER_TYPE
#define configRUN_TIME_COUNTER_TYPE uint32_t
#endif
#define TASK_NAME_BYTES ((configMAX_TASK_NAME_LEN < 64) ? configMAX_TASK_NAME_LEN : 64)

typedef struct {
    void *handle;
    uint32_t bytes;
} StackInfo;

typedef struct {
    void *handle;
    uint8_t type;
    const char *name;
    uint32_t capacity;
    uint32_t sends, receives;
} Registration;

static WT_Stream stream;
static WT_FreeRTOSConfig cfg;
static StackInfo stacks[WT_MAX_TASKS];
static Registration registered[WT_MAX_OBJECTS];
static unsigned object_count;
static uint32_t previous;
static volatile uint32_t active_task;
static int started, sampled, events_due;
static TaskStatus_t statuses[WT_MAX_TASKS];
static WT_Task tasks[WT_MAX_TASKS];
static WT_Object objects[WT_MAX_OBJECTS];
static char names[WT_MAX_TASKS][TASK_NAME_BYTES];

static uint32_t ident(const void *p) { return (uint32_t)(uintptr_t)p; }
static uintptr_t lock(void) { return cfg.port.lock(cfg.port.user); }
static void unlock(uintptr_t key) { cfg.port.unlock(cfg.port.user, key); }

int WaveTrace_Init(const WT_FreeRTOSConfig *input) {
    if (started || !input || !input->port.lock || !input->port.unlock || !input->micros ||
        input->period_us > UINT32_MAX / 2u || WT_Init(&stream, &input->port) != WT_OK)
        return WT_INVALID;
    cfg = *input;
    if (!cfg.period_us) cfg.period_us = 500000u;
    started = 1;
    return WT_OK;
}

int WaveTrace_Register(void *handle, uint8_t type, const char *name, uint32_t capacity) {
    uintptr_t key;
    unsigned i;
    Registration *r;
    if (!started || !ident(handle) || !name || type < WT_QUEUE || type > WT_TIMER)
        return WT_INVALID;
#if configUSE_TIMERS == 0
    if (type == WT_TIMER) return WT_INVALID;
#endif
    if (type == WT_TIMER) capacity = 0;
    if (type == WT_BINARY || type == WT_MUTEX || type == WT_RECURSIVE_MUTEX) capacity = 1;
    if (!capacity && type != WT_TIMER) return WT_INVALID;
    key = lock();
    for (i = 0; i < object_count; ++i) {
        if (registered[i].handle == handle) {
            unlock(key);
            return WT_INVALID;
        }
    }
    if (object_count == WT_MAX_OBJECTS) {
        unlock(key);
        return WT_TOO_LARGE;
    }
    r = &registered[object_count++];
    r->handle = handle;
    r->type = type;
    r->capacity = capacity;
    r->name = name;
    r->sends = r->receives = 0;
    unlock(key);
    return WT_OK;
}

int WaveTrace_Unregister(void *handle) {
    uintptr_t key;
    unsigned i;
    if (!started || !handle) return WT_INVALID;
    key = lock();
    for (i = 0; i < object_count; ++i) {
        if (registered[i].handle == handle) {
            registered[i] = registered[--object_count];
            unlock(key);
            return WT_OK;
        }
    }
    unlock(key);
    return WT_INVALID;
}

int WaveTrace_StackBytes(void *task, uint32_t bytes) {
    unsigned i, slot = WT_MAX_TASKS;
    if (!started || !task) return WT_INVALID;
    for (i = 0; i < WT_MAX_TASKS; ++i) {
        if (stacks[i].handle == task) { slot = i; break; }
        if (!stacks[i].handle) slot = i;
    }
    if (slot == WT_MAX_TASKS) return WT_TOO_LARGE;
    stacks[slot].handle = bytes ? task : NULL;
    stacks[slot].bytes = bytes;
    return WT_OK;
}

void WT_OnObject(void *handle, int sent) {
    unsigned i;
    uintptr_t key;
    if (!started) return;
    key = lock();
    for (i = 0; i < object_count; ++i) {
        Registration *r = &registered[i];
        if (r->handle == handle) {
            if (sent) ++r->sends;
            else ++r->receives;
            break;
        }
    }
    unlock(key);
}

void WT_OnSwitch(void *task, int entering, unsigned core) {
    if (started && task) {
#if !defined(configNUMBER_OF_CORES) || configNUMBER_OF_CORES == 1
        active_task = entering ? ident(task) : 0;
#endif
        (void)WT_RecordNow(&stream, cfg.micros, ident(task),
                           entering ? WT_SWITCH_IN : WT_SWITCH_OUT, (uint8_t)core);
    }
}

uint32_t WaveTrace_CurrentTask(void) {
    return active_task;
}

void WaveTrace_ISR(uint32_t irq, int entering, uint8_t core) {
    if (started)
        (void)WT_RecordNow(&stream, cfg.micros, irq, entering ? WT_ISR_ENTER : WT_ISR_EXIT, core);
}

int WaveTrace_ReportFault(const WT_Fault *fault) {
    if (!started) return WT_INVALID;
    return WT_SendFault(&stream, cfg.micros(cfg.port.user), fault);
}

uint32_t WaveTrace_Dropped(void) {
    return started ? WT_Dropped(&stream) : 0;
}

static int idle_task(TaskHandle_t task) {
#if INCLUDE_xTaskGetIdleTaskHandle == 1
#if defined(configNUMBER_OF_CORES) && configNUMBER_OF_CORES > 1
    BaseType_t n;
    for (n = 0; n < configNUMBER_OF_CORES; ++n)
        if (task == xTaskGetIdleTaskHandleForCore(n)) return 1;
    return 0;
#else
    return task == xTaskGetIdleTaskHandle();
#endif
#else
    (void)task;
    return 0;
#endif
}

static uint32_t stack_bytes(const TaskStatus_t *t) {
    unsigned i;
    for (i = 0; i < WT_MAX_TASKS; ++i)
        if (stacks[i].handle == t->xHandle) return stacks[i].bytes;
    /* Older releases differ on when pxEndOfStack is included in TaskStatus_t. */
#if configRECORD_STACK_HIGH_ADDRESS == 1 && \
    (tskKERNEL_VERSION_MAJOR > 11 || (tskKERNEL_VERSION_MAJOR == 11 && tskKERNEL_VERSION_MINOR >= 2))
    if (t->pxEndOfStack && t->pxStackBase && t->pxEndOfStack >= t->pxStackBase)
        return (uint32_t)(((size_t)(t->pxEndOfStack - t->pxStackBase) + 1u) * sizeof(StackType_t));
#endif
    return WT_UNKNOWN;
}

static void sample_task(unsigned index) {
    const TaskStatus_t *t = &statuses[index];
    WT_Task *out = &tasks[index];
    size_t n = 0;
    out->id = ident(t->xHandle);
#if configGENERATE_RUN_TIME_STATS == 1
    out->run_time = (uint32_t)t->ulRunTimeCounter;
#else
    out->run_time = 0;
#endif
    out->stack_total = stack_bytes(t);
    out->stack_min_free = (uint32_t)t->usStackHighWaterMark * sizeof(StackType_t);
    out->state = t->eCurrentState <= eDeleted ? (uint8_t)t->eCurrentState : WT_STATE_UNKNOWN;
    out->priority = t->uxCurrentPriority <= 255u ? (uint8_t)t->uxCurrentPriority : 255u;
    out->flags = idle_task(t->xHandle) ? WT_IDLE : 0;
#if defined(configNUMBER_OF_CORES) && configNUMBER_OF_CORES > 1
    out->core = WT_NO_CORE;
#else
    out->core = 0;
#endif
    while (n + 1 < TASK_NAME_BYTES && t->pcTaskName[n]) {
        names[index][n] = t->pcTaskName[n];
        ++n;
    }
    names[index][n] = 0;
    out->name = names[index];
}

static void sample_object(unsigned i) {
    const Registration *r = &registered[i];
    WT_Object *o = &objects[i];
    o->id = ident(r->handle);
    o->type = r->type;
    o->flags = 0;
    o->capacity = r->capacity;
    o->owner = 0;
    o->name = r->name;
#if defined(WT_HAS_OBJECT_HOOKS) && WT_HAS_OBJECT_HOOKS
    {
        uintptr_t key = lock();
        o->sends = r->sends;
        o->receives = r->type == WT_TIMER ? WT_UNKNOWN : r->receives;
        unlock(key);
    }
#else
    o->sends = o->receives = WT_UNKNOWN;
#endif
#if configUSE_TIMERS == 1
    if (r->type == WT_TIMER) {
        TimerHandle_t timer = (TimerHandle_t)r->handle;
        uint64_t us = (uint64_t)xTimerGetPeriod(timer) * 1000000u / configTICK_RATE_HZ;
        o->value = us < WT_UNKNOWN ? (uint32_t)us : WT_UNKNOWN;
        if (xTimerIsTimerActive(timer)) o->flags |= WT_TIMER_ACTIVE;
        if (uxTimerGetReloadMode(timer)) o->flags |= WT_AUTO_RELOAD;
        return;
    }
#endif
    o->value = (uint32_t)uxQueueMessagesWaiting((QueueHandle_t)r->handle);
#if configUSE_MUTEXES == 1 && INCLUDE_xSemaphoreGetMutexHolder == 1
    if (r->type == WT_MUTEX || r->type == WT_RECURSIVE_MUTEX)
        o->owner = ident(xSemaphoreGetMutexHolder((SemaphoreHandle_t)r->handle));
#endif
}

static int snapshot(uint32_t now) {
    configRUN_TIME_COUNTER_TYPE total = 0;
    UBaseType_t count;
    unsigned i;
    WT_Snapshot sample;
    /* The kernel returns live pcTaskName pointers. Copy before a task can be deleted.
     * No memory allocation, heap queries, formatting, CRC or I/O under suspension. */
    vTaskSuspendAll();
    count = uxTaskGetSystemState(statuses, WT_MAX_TASKS, &total);
    for (i = 0; i < count; ++i) sample_task(i);
    (void)xTaskResumeAll();
    if (!count) return WT_TOO_LARGE;
    for (i = 0; i < object_count; ++i) sample_object(i);
    sample.total_run_time = (uint32_t)total;
    sample.heap_total = sample.heap_free = sample.heap_min_free = WT_UNKNOWN;
    if (cfg.heap) cfg.heap(cfg.port.user, &sample.heap_total, &sample.heap_free, &sample.heap_min_free);
    sample.task_count = (uint16_t)count;
    sample.tasks = tasks;
    sample.object_count = (uint16_t)object_count;
    sample.objects = objects;
    return WT_SendSnapshot(&stream, now, &sample);
}

int WaveTrace_Poll(void) {
    uint32_t now;
    if (!started) return WT_INVALID;
    now = cfg.micros(cfg.port.user);
    if (!stream.length) {
        int due = !sampled || (uint32_t)(now - previous) >= cfg.period_us;
        /* A slow poller may find a snapshot due on every call. Give queued
         * events one frame between snapshots without interrupting partial I/O. */
        if (due && events_due) {
            uintptr_t key = lock();
            if (stream.count || stream.gap) due = 0;
            unlock(key);
        }
        events_due = due;
        if (due) {
            int result;
            previous = now;
            sampled = 1;
            result = snapshot(now);
            if (result != WT_OK) return result;
        }
    }
    return WT_Poll(&stream, cfg.micros(cfg.port.user));
}
