/**
 * @file cbuf_check.c
 * @brief Cross-compile probe for examples/common/cbuf_cm.h: instantiates the
 *        producer and consumer side so that check.sh can verify that the
 *        atomics compile to inline instructions, without libatomic calls.
 *
 * SPDX-License-Identifier: MIT
 */

#include "cbuf_cm.h"

CBUF_DEFINE(probe_q, uint32_t, 8)

static probe_q_t s_q;

bool probe_push(uint32_t v);
bool probe_pop(uint32_t *out);
uint32_t *probe_peek_end(void);
bool probe_drop(void);
uint32_t probe_len(void);

bool probe_push(uint32_t v) { return probe_q_push(&s_q, v); }
bool probe_pop(uint32_t *out) { return probe_q_pop(&s_q, out); }
uint32_t *probe_peek_end(void) { return probe_q_peek_end(&s_q, 0U); }
bool probe_drop(void) { return probe_q_drop(&s_q); }
uint32_t probe_len(void) { return probe_q_len(&s_q); }
