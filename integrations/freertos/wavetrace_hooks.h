/* SPDX-License-Identifier: GPL-3.0-only
 * Optional. Include at the end of FreeRTOSConfig.h. Rebuild the kernel too.
 * Existing trace macros can be chained explicitly; never redefine them silently.
 */
#ifndef WAVETRACE_HOOKS_H
#define WAVETRACE_HOOKS_H
#if !defined(__ASSEMBLER__) && !defined(__ASSEMBLY__)
#ifdef __cplusplus
extern "C" {
#endif
void WT_OnSwitch(void *task, int entering, unsigned core);
void WT_OnObject(void *object, int sent);
#ifdef __cplusplus
}
#endif

#ifndef WT_HOOK_CORE
#if defined(configNUMBER_OF_CORES) && configNUMBER_OF_CORES > 1
#define WT_HOOK_CORE() portGET_CORE_ID()
#else
#define WT_HOOK_CORE() 0u
#endif
#endif
#ifndef WT_NO_SWITCH_HOOKS
#if defined(traceTASK_SWITCHED_IN) || defined(traceTASK_SWITCHED_OUT)
#error Chain WT_OnSwitch manually with WT_NO_SWITCH_HOOKS if another tracer is installed
#endif
#define traceTASK_SWITCHED_IN()  WT_OnSwitch((void *)pxCurrentTCB, 1, WT_HOOK_CORE())
#define traceTASK_SWITCHED_OUT() WT_OnSwitch((void *)pxCurrentTCB, 0, WT_HOOK_CORE())
#endif

#ifndef WT_NO_OBJECT_HOOKS
#if defined(traceQUEUE_SEND) || defined(traceQUEUE_RECEIVE) || defined(traceQUEUE_SEND_FROM_ISR) || \
    defined(traceQUEUE_RECEIVE_FROM_ISR) || defined(traceTIMER_EXPIRED)
#error Chain WT_OnObject manually with WT_NO_OBJECT_HOOKS if another tracer is installed
#endif
#define WT_HAS_OBJECT_HOOKS 1
#define traceQUEUE_SEND(q)              WT_OnObject((void *)(q), 1)
#define traceQUEUE_SEND_FROM_ISR(q)     WT_OnObject((void *)(q), 1)
#define traceQUEUE_RECEIVE(q)           WT_OnObject((void *)(q), 0)
#define traceQUEUE_RECEIVE_FROM_ISR(q)  WT_OnObject((void *)(q), 0)
#define traceTIMER_EXPIRED(t)           WT_OnObject((void *)(t), 1)
#endif
#endif
#endif
