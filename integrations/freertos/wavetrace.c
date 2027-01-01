/* SPDX-License-Identifier: GPL-3.0-only */
#include "wavetrace.h"
#include <string.h>

#if WT_TX_CAPACITY < 118 || WT_TX_CAPACITY > 16402
#error WT_TX_CAPACITY must be between 118 and 16402 bytes
#endif
#if WT_EVENT_CAPACITY < 1 || WT_EVENT_CAPACITY > 65535 || WT_EVENT_BATCH < 1 || WT_EVENT_BATCH > 1638
#error Invalid event queue or batch capacity
#endif

/* Never send native structures: padding, endian and pointer sizes vary across targets. */
typedef struct {
    uint8_t *data;
    size_t used, limit;
} Writer;

static void put8(Writer *w, uint8_t b) {
    if (w->used < w->limit) w->data[w->used] = b;
    ++w->used;
}

static void put16(Writer *w, uint16_t n) {
    put8(w, (uint8_t)n);
    put8(w, (uint8_t)(n >> 8));
}

static void put32(Writer *w, uint32_t n) {
    put16(w, (uint16_t)n);
    put16(w, (uint16_t)(n >> 16));
}

/* FreeRTOS can truncate a task name midway through a UTF-8 character. */
static void put_name(Writer *w, const char *text) {
    const unsigned char *p = (const unsigned char *)(text ? text : "");
    const size_t start = w->used;
    size_t n = 0;
    put8(w, 0);
    while (n < WT_NAME_MAX && *p != 0) {
        unsigned k, j;
        if (*p < 0x80u) k = 1;
        else if (*p >= 0xc2u && *p <= 0xdfu) k = 2;
        else if (*p >= 0xe0u && *p <= 0xefu) k = 3;
        else if (*p >= 0xf0u && *p <= 0xf4u) k = 4;
        else k = 0;
        if (n + k > WT_NAME_MAX) break;
        for (j = 1; j < k; ++j) {
            if ((p[j] & 0xc0u) != 0x80u) { k = 0; break; }
        }
        if (k >= 3 && ((p[0] == 0xe0u && p[1] < 0xa0u) || (p[0] == 0xedu && p[1] >= 0xa0u) ||
                       (p[0] == 0xf0u && p[1] < 0x90u) || (p[0] == 0xf4u && p[1] > 0x8fu)))
            k = 0;
        if (!k) {
            put8(w, '?');
            ++p;
            ++n;
        } else {
            for (j = 0; j < k; ++j) put8(w, *p++);
            n += k;
        }
    }
    if (start < w->limit) w->data[start] = (uint8_t)n;
}

static uintptr_t enter(WT_Stream *s) {
    return s->port.lock ? s->port.lock(s->port.user) : 0;
}

static void leave(WT_Stream *s, uintptr_t key) {
    if (s->port.unlock) s->port.unlock(s->port.user, key);
}

static Writer payload(WT_Stream *s) {
    Writer w = {s->tx, 16, sizeof s->tx - 2};
    return w;
}

static int finish(WT_Stream *s, Writer *w, uint8_t kind, uint32_t micros) {
    uint16_t crc = 0xffffu;
    Writer h = {s->tx, 0, 16};
    size_t i;
    if (w->used > w->limit) return WT_TOO_LARGE;
    memcpy(s->tx, "WTRT", 4);
    h.used = 4;
    put8(&h, 1);
    put8(&h, kind);
    put16(&h, (uint16_t)(w->used - h.limit));
    put32(&h, s->seq++);
    put32(&h, micros);
    for (i = 0; i < w->used; ++i) {
        unsigned bit;
        crc ^= s->tx[i];
        for (bit = 0; bit < 8; ++bit)
            crc = (uint16_t)((crc >> 1) ^ ((crc & 1u) ? 0xa001u : 0u));
    }
    w->limit += 2;
    put16(w, crc);
    s->offset = 0;
    s->length = (uint16_t)w->used;
    return WT_OK;
}

int WT_Init(WT_Stream *s, const WT_Port *port) {
    if (!s || !port || !port->write || (!!port->lock != !!port->unlock)) return WT_INVALID;
    s->port = *port;
    s->seq = s->dropped = 0;
    s->first = s->count = s->length = s->offset = 0;
    s->gap = s->gap_pending = 0;
    return WT_OK;
}

int WT_SendSnapshot(WT_Stream *s, uint32_t micros, const WT_Snapshot *snapshot) {
    Writer w;
    size_t i;
    uintptr_t key;
    uint32_t dropped;
    uint8_t gap_pending;
    if (!s || !s->port.write || !snapshot || snapshot->task_count > 128 || snapshot->object_count > 128 ||
        (snapshot->task_count && !snapshot->tasks) || (snapshot->object_count && !snapshot->objects))
        return WT_INVALID;
    if (s->length) return WT_BUSY;
    w = payload(s);
    put32(&w, snapshot->total_run_time);
    put32(&w, snapshot->heap_total);
    put32(&w, snapshot->heap_free);
    put32(&w, snapshot->heap_min_free);
    /* A snapshot can overtake queued events. Tell the reader that a precise
     * boundary is still in the queue, using a reserved bit of the first task. */
    key = enter(s);
    dropped = s->dropped;
    gap_pending = s->gap_pending;
    leave(s, key);
    put32(&w, dropped);
    put16(&w, snapshot->task_count);
    put16(&w, snapshot->object_count);
    for (i = 0; i < snapshot->task_count; ++i) {
        const WT_Task *t = &snapshot->tasks[i];
        size_t j;
        if (!t->id || t->state > WT_STATE_UNKNOWN) return WT_INVALID;
        for (j = 0; j < i; ++j)
            if (snapshot->tasks[j].id == t->id) return WT_INVALID;
        put32(&w, t->id);
        put32(&w, t->run_time);
        put32(&w, t->stack_total);
        put32(&w, t->stack_min_free);
        put8(&w, t->state);
        put8(&w, t->priority);
        put8(&w, (uint8_t)(t->flags | (!i && gap_pending ? 0x80u : 0u)));
        put8(&w, t->core);
        put_name(&w, t->name);
    }
    for (i = 0; i < snapshot->object_count; ++i) {
        const WT_Object *o = &snapshot->objects[i];
        size_t j;
        if (!o->id || o->type < WT_QUEUE || o->type > WT_TIMER) return WT_INVALID;
        for (j = 0; j < i; ++j)
            if (snapshot->objects[j].id == o->id) return WT_INVALID;
        put32(&w, o->id);
        put8(&w, o->type);
        put8(&w, o->flags);
        put32(&w, o->value);
        put32(&w, o->capacity);
        put32(&w, o->owner);
        put32(&w, o->sends);
        put32(&w, o->receives);
        put_name(&w, o->name);
    }
    return finish(s, &w, 1, micros);
}

int WT_SendFault(WT_Stream *s, uint32_t micros, const WT_Fault *f) {
    Writer w;
    if (!s || !s->port.write || !f) return WT_INVALID;
    if (s->length) return WT_BUSY;
    w = payload(s);
    put32(&w, f->task_id);
    put32(&w, f->pc);
    put32(&w, f->lr);
    put32(&w, f->sp);
    put32(&w, f->xpsr);
    put32(&w, f->cfsr);
    put32(&w, f->hfsr);
    put32(&w, f->mmfar);
    put32(&w, f->bfar);
    put_name(&w, f->reason);
    return finish(s, &w, 3, micros);
}

static int record(WT_Stream *s, WT_Micros clock_us, uint32_t micros, uint32_t id, uint8_t type, uint8_t core) {
    uintptr_t key;
    WT_Event *e;
    if (!s || !s->port.write || type < WT_SWITCH_IN || type > WT_ISR_EXIT ||
        (!id && type <= WT_SWITCH_OUT)) return WT_INVALID;
    key = enter(s);
    if (s->count >= WT_EVENT_CAPACITY) {
        ++s->dropped;
        s->gap = s->gap_pending = 1;
        leave(s, key);
        return WT_BUSY;
    }
    e = &s->events[((uint32_t)s->first + s->count) % WT_EVENT_CAPACITY];
    e->micros = clock_us ? clock_us(s->port.user) : micros;
    e->id = id;
    e->type = type;
    e->core = core;
    e->gap_before = s->gap;
    s->gap = 0;
    ++s->count;
    leave(s, key);
    return WT_OK;
}

int WT_Record(WT_Stream *s, uint32_t micros, uint32_t id, uint8_t type, uint8_t core) {
    return record(s, NULL, micros, id, type, core);
}

int WT_RecordNow(WT_Stream *s, WT_Micros clock_us, uint32_t id, uint8_t type, uint8_t core) {
    if (!clock_us) return WT_INVALID;
    return record(s, clock_us, 0, id, type, core);
}

uint32_t WT_Dropped(WT_Stream *s) {
    uint32_t total;
    uintptr_t key;
    if (!s) return 0;
    key = enter(s);
    total = s->dropped;
    leave(s, key);
    return total;
}

static int pending_events(WT_Stream *s) {
    uintptr_t key = enter(s);
    int pending = s->count != 0 || s->gap;
    leave(s, key);
    return pending;
}

/* Only dequeue a single record per critical section. CRC and output never run under the lock. */
static int pack_events(WT_Stream *s, uint32_t micros) {
    Writer w = payload(s);
    unsigned i;
    for (i = 0; i < WT_EVENT_BATCH && w.used + 10 <= w.limit; ++i) {
        WT_Event e;
        uintptr_t key = enter(s);
        /* Send the loss boundary by itself. A v1 reader predating WT_EVENT_GAP
         * can skip that frame without losing any real events. A full queue may
         * drain before the producer resumes, so also handle a trailing gap. */
        uint8_t *gap = s->count ? &s->events[s->first].gap_before : &s->gap;
        if (*gap) {
            uint32_t dropped = s->dropped;
            if (!i) *gap = s->gap_pending = 0;
            leave(s, key);
            if (i) break;
            put32(&w, micros);
            put32(&w, dropped);
            put8(&w, WT_EVENT_GAP);
            put8(&w, WT_NO_CORE);
            return finish(s, &w, 2, micros);
        }
        if (!s->count) { leave(s, key); break; }
        e = s->events[s->first];
        s->first = (uint16_t)((s->first + 1u) % WT_EVENT_CAPACITY);
        --s->count;
        leave(s, key);
        put32(&w, e.micros);
        put32(&w, e.id);
        put8(&w, e.type);
        put8(&w, e.core);
    }
    return i ? finish(s, &w, 2, micros) : WT_OK;
}

int WT_Poll(WT_Stream *s, uint32_t micros) {
    size_t sent, remain;
    if (!s || !s->port.write) return WT_INVALID;
    if (!s->length) {
        int result = pack_events(s, micros);
        if (result != WT_OK || !s->length) return result;
    }
    remain = s->length - s->offset;
    sent = s->port.write(s->port.user, s->tx + s->offset, remain);
    if (sent > remain) return WT_IO_ERROR;
    s->offset = (uint16_t)(s->offset + sent);
    if (s->offset < s->length) return WT_BUSY;
    s->length = s->offset = 0;
    return pending_events(s) ? WT_BUSY : WT_OK;
}
