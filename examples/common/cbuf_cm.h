/**
 * @file cbuf_cm.h
 * @brief Single-producer / single-consumer (SPSC) lock-free ring buffer,
 *        header-only, C11.
 *
 * An example of the task-owned mailbox described in docs/design.zh-CN.md
 * section 8; it is not part of the OSAL core. It needs C11 <stdatomic.h>,
 * while osal.c/osal.h stay C99.
 *
 * Usage: CBUF_DEFINE(name, type, size) at file scope generates the type
 * name_t and a set of static inline functions name_xxx(). `size` must be a
 * power of two. A static or zeroed name_t is an empty queue; call
 * name_init() to reuse one while the system runs.
 *
 *     CBUF_DEFINE(rxq, uint8_t, 128)
 *     static rxq_t s_rxq;
 *
 *     // RX interrupt (the only producer): store, then post an event
 *     if (rxq_push(&s_rxq, ch)) {
 *         (void)osal_task_send_evt(&s_task, EVT_RX);
 *     } else {
 *         // count the overflow
 *     }
 *
 *     // consumer task: drain the queue
 *     uint8_t ch;
 *     while (rxq_pop(&s_rxq, &ch)) { handle ch }
 *
 *     // zero copy: use the object in its slot, then release the slot
 *     const Msg_t *p = msgq_peek(&s_msgq, 0);
 *     if (p != NULL) { handle_msg(p); (void)msgq_drop(&s_msgq); }
 *
 * Concurrency contract:
 * - One producer (push, is_full) and one consumer (pop, peek, peek_end,
 *   drop, is_empty), for example an RX ISR writes and a task reads, or a
 *   task writes and a TX ISR reads. Several ISRs writing one queue, or a
 *   task and an ISR both reading it, need a caller-side critical section.
 * - Call init only while neither side accesses the queue.
 * - The indices are C11 atomics: the peer's index is loaded with acquire,
 *   the own index is stored with release. On Armv8-M (M23/M33/M52/M55)
 *   compilers emit LDA/STL; on Armv6-M/Armv7-M (M0/M0+/M3/M4/M7) plain
 *   LDR/STR with DMB. No CMSIS or OSAL port macro is involved.
 * - When DMA reads or writes the slots directly, the caller maintains
 *   D-cache coherency.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef CBUF_CM_H
#define CBUF_CM_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The functions are expanded in the user's .c file: mark them unused so
   that -Wunused-function stays quiet for the ones it does not call. */
#if defined(__GNUC__)
#define CBUF_UNUSED __attribute__((unused))
#else
#define CBUF_UNUSED
#endif

//==================== CBUF_DEFINE ====================
/*
 * CBUF_DEFINE(name, type, size) generates:
 *
 *   name_t                                     queue type
 *   void      name_init(name_t *q)             empty it (both sides idle)
 *   uint32_t  name_len(const name_t *q)        number of elements
 *   bool      name_is_empty(const name_t *q)   for the consumer
 *   bool      name_is_full(const name_t *q)    for the producer
 *   bool      name_push(name_t *q, type v)     false when full, no overwrite
 *   bool      name_pop(name_t *q, type *out)   false when empty, *out kept
 *   type     *name_peek(name_t *q, idx)        idx-th oldest, NULL if none
 *   type     *name_peek_end(name_t *q, idx)    idx-th newest, NULL if none
 *   bool      name_drop(name_t *q)             release the oldest slot,
 *                                              false when empty
 *
 * A pointer from peek / peek_end stays valid until its slot is dropped or
 * popped. `type` must be usable as `type *`: give array types a typedef.
 */
#define CBUF_DEFINE(name, type, size)                                       \
                                                                            \
_Static_assert((size) > 0 && (size) <= 0x80000000UL                         \
               && ((size) & ((size) - 1)) == 0,                             \
               #name ": size must be a power of two");                      \
                                                                            \
typedef struct {                                                            \
    _Atomic uint32_t get_idx;   /* written by the consumer only */          \
    _Atomic uint32_t put_idx;   /* written by the producer only */          \
    type entry[(size)];                                                     \
} name##_t;                                                                 \
                                                                            \
static inline CBUF_UNUSED void name##_init(name##_t *q)                     \
{                                                                           \
    atomic_store_explicit(&q->get_idx, 0U, memory_order_relaxed);           \
    atomic_store_explicit(&q->put_idx, 0U, memory_order_release);           \
}                                                                           \
                                                                            \
static inline CBUF_UNUSED uint32_t name##_len(const name##_t *q)            \
{                                                                           \
    uint32_t get = atomic_load_explicit(&q->get_idx, memory_order_acquire); \
    uint32_t put = atomic_load_explicit(&q->put_idx, memory_order_acquire); \
    return put - get;                                                       \
}                                                                           \
                                                                            \
static inline CBUF_UNUSED bool name##_is_empty(const name##_t *q)           \
{                                                                           \
    return name##_len(q) == 0U;                                             \
}                                                                           \
                                                                            \
static inline CBUF_UNUSED bool name##_is_full(const name##_t *q)            \
{                                                                           \
    return name##_len(q) >= (uint32_t)(size);                               \
}                                                                           \
                                                                            \
static inline CBUF_UNUSED bool name##_push(name##_t *q, type v)             \
{                                                                           \
    /* acquire: the consumer has finished reading a slot before it is      \
       overwritten */                                                       \
    uint32_t get = atomic_load_explicit(&q->get_idx, memory_order_acquire); \
    uint32_t put = atomic_load_explicit(&q->put_idx, memory_order_relaxed); \
    if ((uint32_t)(put - get) >= (uint32_t)(size)) {                        \
        return false;                                                       \
    }                                                                       \
    q->entry[put & ((uint32_t)(size) - 1U)] = v;                            \
    /* release: the data is visible to the consumer before the index */     \
    atomic_store_explicit(&q->put_idx, put + 1U, memory_order_release);     \
    return true;                                                            \
}                                                                           \
                                                                            \
static inline CBUF_UNUSED type *name##_peek(name##_t *q, uint32_t idx)      \
{                                                                           \
    /* acquire: read the data only after seeing the index that covers it */ \
    uint32_t put = atomic_load_explicit(&q->put_idx, memory_order_acquire); \
    uint32_t get = atomic_load_explicit(&q->get_idx, memory_order_relaxed); \
    if (idx >= (uint32_t)(put - get)) {                                     \
        return NULL;                                                        \
    }                                                                       \
    return &q->entry[(get + idx) & ((uint32_t)(size) - 1U)];                \
}                                                                           \
                                                                            \
static inline CBUF_UNUSED type *name##_peek_end(name##_t *q, uint32_t idx)  \
{                                                                           \
    uint32_t put = atomic_load_explicit(&q->put_idx, memory_order_acquire); \
    uint32_t get = atomic_load_explicit(&q->get_idx, memory_order_relaxed); \
    if (idx >= (uint32_t)(put - get)) {                                     \
        return NULL;                                                        \
    }                                                                       \
    return &q->entry[(put - idx - 1U) & ((uint32_t)(size) - 1U)];           \
}                                                                           \
                                                                            \
static inline CBUF_UNUSED bool name##_drop(name##_t *q)                     \
{                                                                           \
    uint32_t put = atomic_load_explicit(&q->put_idx, memory_order_acquire); \
    uint32_t get = atomic_load_explicit(&q->get_idx, memory_order_relaxed); \
    if (put == get) {                                                       \
        return false;                                                       \
    }                                                                       \
    /* release: the slot has been read before the producer may reuse it */  \
    atomic_store_explicit(&q->get_idx, get + 1U, memory_order_release);     \
    return true;                                                            \
}                                                                           \
                                                                            \
static inline CBUF_UNUSED bool name##_pop(name##_t *q, type *out)           \
{                                                                           \
    /* not `const type *`: for a pointer `type` that would be               \
       `const char **`, incompatible with `char **` */                      \
    type *p = name##_peek(q, 0U);                                           \
    if (p == NULL) {                                                        \
        return false;                                                       \
    }                                                                       \
    *out = *p;                                                              \
    return name##_drop(q);                                                  \
}

#endif /* CBUF_CM_H */
