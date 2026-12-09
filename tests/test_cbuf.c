/**
 * @file test_cbuf.c
 * @brief Host tests for the example ring buffer examples/common/cbuf_cm.h:
 *        empty and full states, FIFO order, peek, drop, index wraparound,
 *        reuse after init, and struct and pointer element types.
 *
 * Single-threaded: these tests check the queue logic, not the memory
 * ordering between a producer and a consumer.
 *
 * SPDX-License-Identifier: MIT
 */

#include "cbuf_cm.h"

#include <stdio.h>
#include <string.h>

//==================== Checks ====================
static unsigned s_failed;

#define CHECK(expr)                                                    \
    do {                                                               \
        if (!(expr)) {                                                 \
            printf("%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,    \
                   #expr);                                             \
            s_failed++;                                                \
        }                                                              \
    } while (0)

#define CHECK_EQ(a, b) CHECK((a) == (b))

//==================== Queues under test ====================
typedef struct {
    uint16_t id;
    uint8_t  data[6];
} msg_t;

CBUF_DEFINE(u8q, uint8_t, 4)
CBUF_DEFINE(msgq, msg_t, 2)
CBUF_DEFINE(strq, char *, 2)
CBUF_DEFINE(cstrq, const char *, 2)

/* Puts both indices at `start`, as if `start` elements had passed through. */
static void u8q_seek(u8q_t *q, uint32_t start)
{
    atomic_store_explicit(&q->get_idx, start, memory_order_relaxed);
    atomic_store_explicit(&q->put_idx, start, memory_order_relaxed);
}

//==================== Tests ====================
static void test_zeroed_is_empty(void)
{
    static u8q_t q;   /* zero-initialized */
    uint8_t out = 0xAAU;

    CHECK_EQ(u8q_len(&q), 0U);
    CHECK(u8q_is_empty(&q));
    CHECK(!u8q_is_full(&q));
    CHECK(!u8q_pop(&q, &out));
    CHECK_EQ(out, 0xAAU);              /* untouched when empty */
    CHECK(u8q_peek(&q, 0) == NULL);
    CHECK(u8q_peek_end(&q, 0) == NULL);
    CHECK(!u8q_drop(&q));
}

static void test_fill_and_drain(void)
{
    static u8q_t q;
    uint8_t out = 0;

    for (uint8_t i = 0; i < 4U; i++) {
        CHECK(u8q_push(&q, (uint8_t)(10U + i)));
        CHECK_EQ(u8q_len(&q), (uint32_t)i + 1U);
    }
    CHECK(u8q_is_full(&q));
    CHECK(!u8q_push(&q, 99U));         /* full: rejected, no overwrite */
    CHECK_EQ(u8q_len(&q), 4U);

    for (uint8_t i = 0; i < 4U; i++) {
        CHECK(u8q_pop(&q, &out));
        CHECK_EQ(out, 10U + i);        /* FIFO order */
    }
    CHECK(u8q_is_empty(&q));
    CHECK(!u8q_pop(&q, &out));
}

static void test_peek_and_drop(void)
{
    static u8q_t q;
    uint8_t *p;

    CHECK(u8q_push(&q, 1U));
    CHECK(u8q_push(&q, 2U));
    CHECK(u8q_push(&q, 3U));

    p = u8q_peek(&q, 0);
    CHECK(p != NULL && *p == 1U);      /* oldest */
    p = u8q_peek(&q, 2);
    CHECK(p != NULL && *p == 3U);
    CHECK(u8q_peek(&q, 3) == NULL);    /* past the newest */

    p = u8q_peek_end(&q, 0);
    CHECK(p != NULL && *p == 3U);      /* newest */
    p = u8q_peek_end(&q, 2);
    CHECK(p != NULL && *p == 1U);
    CHECK(u8q_peek_end(&q, 3) == NULL);

    /* Zero copy: the slot can be used in place until it is dropped. */
    p = u8q_peek(&q, 0);
    CHECK(p != NULL);
    if (p != NULL) {
        *p = 7U;
    }
    p = u8q_peek(&q, 0);
    CHECK(p != NULL && *p == 7U);
    CHECK(u8q_drop(&q));
    p = u8q_peek(&q, 0);
    CHECK(p != NULL && *p == 2U);
    CHECK_EQ(u8q_len(&q), 2U);
}

/* The free-running 32-bit indices wrap past UINT32_MAX. */
static void test_index_wraparound(void)
{
    static u8q_t q;
    uint8_t out = 0;
    uint8_t *p;

    u8q_seek(&q, UINT32_MAX - 1U);
    for (uint8_t i = 0; i < 4U; i++) {
        CHECK(u8q_push(&q, (uint8_t)(20U + i)));
    }
    CHECK_EQ(atomic_load(&q.put_idx), 2U);   /* wrapped */
    CHECK_EQ(u8q_len(&q), 4U);
    CHECK(u8q_is_full(&q));
    CHECK(!u8q_push(&q, 99U));
    p = u8q_peek_end(&q, 0);
    CHECK(p != NULL && *p == 23U);

    for (uint8_t i = 0; i < 4U; i++) {
        CHECK(u8q_pop(&q, &out));
        CHECK_EQ(out, 20U + i);
    }
    CHECK(u8q_is_empty(&q));
}

/* Interleaved push/pop keep FIFO order across many laps of the slots. */
static void test_many_laps(void)
{
    static u8q_t q;
    uint8_t next_in = 0, next_out = 0, out = 0;

    for (unsigned round = 0; round < 1000U; round++) {
        unsigned n = 1U + round % 4U;
        for (unsigned i = 0; i < n; i++) {
            CHECK(u8q_push(&q, next_in));
            next_in++;
        }
        while (u8q_pop(&q, &out)) {
            CHECK_EQ(out, next_out);
            next_out++;
        }
    }
    CHECK_EQ(next_in, next_out);
}

static void test_init_resets(void)
{
    static u8q_t q;
    uint8_t *p;

    CHECK(u8q_push(&q, 1U));
    CHECK(u8q_push(&q, 2U));
    u8q_init(&q);
    CHECK(u8q_is_empty(&q));
    CHECK(u8q_peek(&q, 0) == NULL);
    CHECK(u8q_push(&q, 3U));
    p = u8q_peek(&q, 0);
    CHECK(p != NULL && *p == 3U);
}

static void test_struct_elements(void)
{
    static msgq_t q;
    msg_t in = {.id = 0x1234U, .data = {1, 2, 3, 4, 5, 6}};
    msg_t out;
    const msg_t *p;

    CHECK(msgq_push(&q, in));
    in.id = 0x5678U;
    CHECK(msgq_push(&q, in));
    CHECK(!msgq_push(&q, in));

    p = msgq_peek(&q, 0);
    CHECK(p != NULL && p->id == 0x1234U && p->data[5] == 6U);
    CHECK(msgq_drop(&q));
    memset(&out, 0, sizeof(out));
    CHECK(msgq_pop(&q, &out));
    CHECK_EQ(out.id, 0x5678U);
    CHECK(memcmp(out.data, in.data, sizeof(in.data)) == 0);
}

/* A pointer `type` must compile under -Werror (pop once used
   `const type *`, which became `const char **`). */
static void test_pointer_elements(void)
{
    static strq_t sq;
    static cstrq_t cq;
    static char buf[] = "rw";
    char *s = NULL;
    const char *c = NULL;

    CHECK(strq_push(&sq, buf));
    CHECK(strq_pop(&sq, &s));
    CHECK(s == buf);

    CHECK(cstrq_push(&cq, "ro"));
    CHECK(cstrq_pop(&cq, &c));
    CHECK(c != NULL && strcmp(c, "ro") == 0);
}

//==================== Runner ====================
typedef struct {
    const char *name;
    void (*fn)(void);
} test_case_t;

static const test_case_t s_tests[] = {
    {"zeroed_is_empty", test_zeroed_is_empty},
    {"fill_and_drain", test_fill_and_drain},
    {"peek_and_drop", test_peek_and_drop},
    {"index_wraparound", test_index_wraparound},
    {"many_laps", test_many_laps},
    {"init_resets", test_init_resets},
    {"struct_elements", test_struct_elements},
    {"pointer_elements", test_pointer_elements},
};

int main(void)
{
    const size_t count = sizeof(s_tests) / sizeof(s_tests[0]);

    for (size_t i = 0; i < count; i++) {
        unsigned before = s_failed;
        s_tests[i].fn();
        printf("%-20s %s\n", s_tests[i].name,
               s_failed == before ? "ok" : "FAIL");
    }
    printf("%zu tests, %u failed checks\n", count, s_failed);
    return s_failed == 0U ? 0 : 1;
}
