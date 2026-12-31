/* SPDX-License-Identifier: GPL-3.0-only
 * Include after the board CMSIS device header. Single-core Cortex-M only.
 */
#ifndef WAVETRACE_CORTEX_M_H
#define WAVETRACE_CORTEX_M_H

#include "wavetrace.h"

#ifndef __CORTEX_M
#error Include your CMSIS device header before wavetrace_cortex_m.h
#endif

static inline uintptr_t WT_CortexLock(void *user) {
    uint32_t key;
    (void)user;
    key = __get_PRIMASK();
    __disable_irq();
    return key;
}

static inline void WT_CortexUnlock(void *user, uintptr_t key) {
    (void)user;
    __set_PRIMASK((uint32_t)key);
}

#if __CORTEX_M == 3 || __CORTEX_M == 4 || __CORTEX_M == 7
/* Preserve the record in a retained, non-cacheable, NOLOAD RAM section.
 * The tag is written last. Never retain a pointer to the old firmware image. */
typedef struct {
    uint32_t tag, task_id, pc, lr, sp, xpsr, cfsr, hfsr, mmfar, bfar, check;
} WT_CortexCrash;

static inline uint32_t WT_CortexCheck(const volatile WT_CortexCrash *r) {
    return UINT32_C(0x76ef9931) ^ r->task_id ^ r->pc ^ r->lr ^ r->sp ^
           r->xpsr ^ r->cfsr ^ r->hfsr ^ r->mmfar ^ r->bfar;
}

/* sp is the hardware exception frame address, captured before the handler prologue.
 * [ram_begin, ram_end) must be a single readable RAM region. Use 0,0 to skip stack reads.
 * No kernel calls, transport, heap allocation, return to faulting code or board reset here. */
static inline void WT_CortexCapture(volatile WT_CortexCrash *r, uint32_t task_id, uintptr_t sp,
                                    uintptr_t ram_begin, uintptr_t ram_end) {
    const uint32_t cfsr = SCB->CFSR;
    r->tag = 0;
    r->task_id = task_id;
    r->sp = (uint32_t)sp;
    r->cfsr = cfsr;
    r->hfsr = SCB->HFSR;
    r->mmfar = SCB->MMFAR;
    r->bfar = SCB->BFAR;
    r->pc = 0;
    r->lr = 0;
    r->xpsr = 0;
    /* Skip the frame on stacking errors or when the supplied SP is out of bounds. */
    if (sp && !(sp & 3u) && sp >= ram_begin && sp < ram_end && ram_end - sp >= 32u &&
        !(cfsr & ((1u << 4) | (1u << 12)))) {
        const volatile uint32_t *frame = (const volatile uint32_t *)sp;
        r->lr = frame[5];
        r->pc = frame[6];
        r->xpsr = frame[7];
    }
    r->check = WT_CortexCheck(r);
    __DSB();
    r->tag = UINT32_C(0x57545231);
    __DSB();
}

/* Read from task context after reset. Clear the tag only after transport succeeds. */
static inline int WT_CortexRead(const volatile WT_CortexCrash *r, WT_Fault *fault) {
    if (!r || !fault || r->tag != UINT32_C(0x57545231) || r->check != WT_CortexCheck(r))
        return 0;
    fault->task_id = r->task_id;
    fault->pc = r->pc;
    fault->lr = r->lr;
    fault->sp = r->sp;
    fault->xpsr = r->xpsr;
    fault->cfsr = r->cfsr;
    fault->hfsr = r->hfsr;
    fault->mmfar = r->mmfar;
    fault->bfar = r->bfar;
    fault->reason = "HardFault";
    return 1;
}
#endif
#endif
