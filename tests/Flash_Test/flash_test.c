
#include "fake_flash.h"
#include "flash.h"
#include <stdint.h>
#include <stdio.h>

#define BP  BOOT_POINTER_BASE_ADDR
#define RB  ROLLBACK_COUNTER_BASE_ADDR

static unsigned checks_run;
static unsigned checks_failed;

/* Counts failures instead of aborting, so one run reports everything that is
   broken rather than only the first thing. */
#define CHECK(cond, ...)                        \
    do {                                        \
        checks_run++;                           \
        if (!(cond)) {                          \
            checks_failed++;                    \
            printf("  FAIL: ");                 \
            printf(__VA_ARGS__);                \
            printf("\n");                       \
        }                                       \
    } while (0)

/* Reset, clear n bytes from base, then optionally leave a partial byte at
   index n. Pass 0xFF for `partial` to leave the region clean. */
static void seed(uint32_t base, uint32_t n, uint8_t partial)
{
    fake_flash_reset();
    for (uint32_t i = 0; i < n; i++) {
        fake_flash_write(base + i, 0x00);
    }
    if (partial != 0xFF) {
        fake_flash_write(base + n, partial);
    }
}

/* ---------- 1-4: counting ---------- */

static void test_count_empty(void)
{
    fake_flash_reset();
    uint32_t n = unary_count(BP, 8);
    CHECK(n == 0, "erased region should count 0, got %u", (unsigned)n);
}

static void test_count_basic(void)
{
    seed(BP, 3, 0xFF);
    uint32_t n = unary_count(BP, 8);
    CHECK(n == 3, "three cleared bytes should count 3, got %u", (unsigned)n);
}

static void test_count_partial(void)
{
    seed(BP, 3, 0x0F);
    uint32_t n = unary_count(BP, 8);
    CHECK(n == 4, "a partial byte counts as cleared, expected 4, got %u", (unsigned)n);

    seed(BP, 3, 0xF0);
    n = unary_count(BP, 8);
    CHECK(n == 4, "0xF0 is also a partial byte, expected 4, got %u", (unsigned)n);
}

static void test_count_full(void)
{
    seed(BP, 8, 0xFF);
    uint32_t n = unary_count(BP, 8);
    CHECK(n == 8, "a full region should count 8, got %u", (unsigned)n);
}

static void test_count_hole(void)
{
    fake_flash_reset();
    fake_flash_write(BP + 0, 0x00);
    fake_flash_write(BP + 2, 0x00);          /* gap at index 1 */
    uint32_t n = unary_count(BP, 8);
    CHECK(n == 1, "counting stops at the first 0xFF, expected 1, got %u", (unsigned)n);
}


/* ---------- 6-13: unary_clear ---------- */

static void test_clear_basic(void)
{
    seed(BP, 2, 0xFF);
    flash_error_status st = unary_clear(BP, 8, 3);
    CHECK(st == FLASH_SUCCESS, "clear of 3 should succeed, got %d", (int)st);
    CHECK(unary_count(BP, 8) == 5, "count should advance to 5, got %u",
          (unsigned)unary_count(BP, 8));
}

static void test_clear_zero_is_noop(void)
{
    seed(BP, 3, 0xFF);
    uint32_t before = fake_flash_writes();
    flash_error_status st = unary_clear(BP, 8, 0);
    CHECK(st == FLASH_SUCCESS, "clear of 0 on a clean region should succeed, got %d", (int)st);
    CHECK(fake_flash_writes() == before, "clear of 0 should write nothing, wrote %u",
          (unsigned)(fake_flash_writes() - before));
}

static void test_clear_zero_repairs(void)
{
    seed(BP, 3, 0x0F);
    uint32_t before = fake_flash_writes();
    flash_error_status st = unary_clear(BP, 8, 0);
    CHECK(st == FLASH_SUCCESS, "clear of 0 with a partial should succeed, got %d", (int)st);
    CHECK(fake_flash_read(BP + 3) == 0x00, "partial byte should be finished, got %02X",
          fake_flash_read(BP + 3));
    CHECK(fake_flash_writes() - before == 1, "repair should cost exactly 1 write, cost %u",
          (unsigned)(fake_flash_writes() - before));
    CHECK(unary_count(BP, 8) == 4, "count should stay 4, got %u", (unsigned)unary_count(BP, 8));
}

static void test_clear_exact_fill(void)
{
    fake_flash_reset();
    flash_error_status st = unary_clear(BP, 8, 8);
    CHECK(st == FLASH_SUCCESS, "exact fill should be legal, got %d", (int)st);
    CHECK(unary_count(BP, 8) == 8, "count should be 8, got %u", (unsigned)unary_count(BP, 8));
}

static void test_clear_refuses_overflow(void)
{
    seed(BP, 8, 0xFF);
    uint32_t before = fake_flash_writes();
    flash_error_status st = unary_clear(BP, 8, 1);
    CHECK(st == VERSION_UPDATE_COUNT_FULL, "full region should refuse, got %d", (int)st);
    CHECK(fake_flash_writes() == before, "refusal should write nothing, wrote %u",
          (unsigned)(fake_flash_writes() - before));
}

static void test_clear_refuses_partial_overflow(void)
{
    seed(BP, 6, 0xFF);
    uint32_t before = fake_flash_writes();
    flash_error_status st = unary_clear(BP, 8, 3);
    CHECK(st == VERSION_UPDATE_COUNT_FULL, "3 into 2 remaining should refuse, got %d", (int)st);
    CHECK(fake_flash_writes() == before, "refusal must not half-fill, wrote %u",
          (unsigned)(fake_flash_writes() - before));
    CHECK(unary_count(BP, 8) == 6, "count should stay 6, got %u", (unsigned)unary_count(BP, 8));
}

static void test_clear_repairs_and_advances(void)
{
    seed(BP, 3, 0x0F);
    flash_error_status st = unary_clear(BP, 8, 2);
    CHECK(st == FLASH_SUCCESS, "repair + advance should succeed, got %d", (int)st);
    CHECK(fake_flash_read(BP + 3) == 0x00, "partial should be finished, got %02X",
          fake_flash_read(BP + 3));
    CHECK(unary_count(BP, 8) == 6, "count should be 6, got %u", (unsigned)unary_count(BP, 8));
}

static void test_clear_is_cumulative(void)
{
    fake_flash_reset();
    unary_clear(BP, 8, 3);
    unary_clear(BP, 8, 3);
    CHECK(unary_count(BP, 8) == 6, "two clears of 3 should give 6, got %u",
          (unsigned)unary_count(BP, 8));
}

/* ---------- 14-17: unary_repair ---------- */

static void test_repair_empty(void)
{
    fake_flash_reset();
    uint32_t before = fake_flash_writes();
    flash_error_status st = unary_repair(BP, 8);
    CHECK(st == FLASH_SUCCESS, "repair of an erased region should succeed, got %d", (int)st);
    CHECK(fake_flash_writes() == before, "nothing to repair, should write nothing");
}

static void test_repair_clean(void)
{
    seed(BP, 3, 0xFF);
    uint32_t before = fake_flash_writes();
    flash_error_status st = unary_repair(BP, 8);
    CHECK(st == FLASH_SUCCESS, "repair of a clean region should succeed, got %d", (int)st);
    CHECK(fake_flash_writes() == before, "clean region, should write nothing");
    CHECK(unary_count(BP, 8) == 3, "count unchanged, got %u", (unsigned)unary_count(BP, 8));
}

static void test_repair_finishes_partial(void)
{
    seed(BP, 3, 0xF0);
    flash_error_status st = unary_repair(BP, 8);
    CHECK(st == FLASH_SUCCESS, "repair should succeed, got %d", (int)st);
    CHECK(fake_flash_read(BP + 3) == 0x00, "partial should be 0x00, got %02X",
          fake_flash_read(BP + 3));
    CHECK(unary_count(BP, 8) == 4, "count unchanged at 4, got %u", (unsigned)unary_count(BP, 8));
}

static void test_repair_idempotent(void)
{
    seed(BP, 3, 0x0F);
    unary_repair(BP, 8);
    uint32_t before = fake_flash_writes();
    flash_error_status st = unary_repair(BP, 8);
    CHECK(st == FLASH_SUCCESS, "second repair should succeed, got %d", (int)st);
    CHECK(fake_flash_writes() == before, "second repair should write nothing, wrote %u",
          (unsigned)(fake_flash_writes() - before));
}

/* ---------- 18-25: wrappers ---------- */

static void test_pointer_starts_at_zero(void)
{
    fake_flash_reset();
    CHECK(boot_pointer_get() == 0, "erased pointer should read 0, got %u",
          (unsigned)boot_pointer_get());
}

static void test_pointer_switch_advances_by_one(void)
{
    fake_flash_reset();
    boot_pointer_switch();
    CHECK(boot_pointer_get() == 1, "one switch should give 1, got %u",
          (unsigned)boot_pointer_get());
    boot_pointer_switch();
    CHECK(boot_pointer_get() == 2, "two switches should give 2, got %u",
          (unsigned)boot_pointer_get());
}

static void test_pointer_full(void)
{
    fake_flash_reset();
    unary_clear(BP, BOOT_POINTER_SECTOR_BYTES, BOOT_POINTER_SECTOR_BYTES);
    int rc = boot_pointer_switch();
    CHECK(rc == BOOT_POINTER_FULL, "exhausted pointer should refuse, got %d", rc);
}

static void test_rollback_zero(void)
{
    fake_flash_reset();
    uint32_t before = fake_flash_writes();
    int rc = rollback_increment(0);
    CHECK(rc == FLASH_SUCCESS, "increment of 0 should succeed, got %d", rc);
    CHECK(fake_flash_writes() == before, "increment of 0 should write nothing");
}

static void test_rollback_advances(void)
{
    fake_flash_reset();
    int rc = rollback_increment(5);
    CHECK(rc == FLASH_SUCCESS, "increment of 5 should succeed, got %d", rc);
    CHECK(rollback_get_count() == 5, "counter should read 5, got %u",
          (unsigned)rollback_get_count());
}

static void test_rollback_max_exceeded(void)
{
    fake_flash_reset();
    int rc = rollback_increment(257);
    CHECK(rc == VERSION_MAX_EXCEEDED, "257 should exceed the cap, got %d", rc);
}

static void test_regions_independent(void)
{
    fake_flash_reset();
    unary_clear(BP, BOOT_POINTER_SECTOR_BYTES, 7);
    CHECK(rollback_get_count() == 0, "sector 3 writes must not touch sector 4, got %u",
          (unsigned)rollback_get_count());

    fake_flash_reset();
    rollback_increment(9);
    CHECK(boot_pointer_get() == 0, "sector 4 writes must not touch sector 3, got %u",
          (unsigned)boot_pointer_get());
}


/* ---------- 26-28: power loss ---------- */

/* bytes that are neither erased nor fully cleared */
static uint32_t partial_bytes(uint32_t base, uint32_t size)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < size; i++) {
        uint8_t b = fake_flash_read(base + i);
        if (b != 0xFF && b != 0x00) { n++; }
    }
    return n;
}

static void test_power_loss(void)
{
    const uint8_t patterns[2] = { 0x0F, 0xF0 };

    for (int p = 0; p < 2; p++) {
        for (uint32_t cut = 0; cut < 6; cut++) {
            fake_flash_reset();
            fake_flash_fail_at(BP + cut, patterns[p]);

            unary_clear(BP, 8, 6);        /* return value is fiction - the CPU
                                             would have stopped at the cut */

            uint32_t before  = unary_count(BP, 8);
            uint32_t stranded = partial_bytes(BP, 8);

            CHECK(stranded <= 1,
                  "cut %u/%02X: at most one byte may be left partial, found %u",
                  (unsigned)cut, patterns[p], (unsigned)stranded);

            fake_flash_no_fail();
            unary_repair(BP, 8);

            uint32_t after = unary_count(BP, 8);

            CHECK(after >= before,
                  "cut %u/%02X: repair lowered the count, %u -> %u",
                  (unsigned)cut, patterns[p], (unsigned)before, (unsigned)after);

            CHECK(partial_bytes(BP, 8) == 0,
                  "cut %u/%02X: region still ambiguous after repair, %u partial",
                  (unsigned)cut, patterns[p], (unsigned)partial_bytes(BP, 8));
        }
    }
}

int main(void)
{
    test_count_empty();
    test_count_basic();
    test_count_partial();
    test_count_full();
    test_count_hole();

    test_clear_basic();
    test_clear_zero_is_noop();
    test_clear_zero_repairs();
    test_clear_exact_fill();
    test_clear_refuses_overflow();
    test_clear_refuses_partial_overflow();
    test_clear_repairs_and_advances();
    test_clear_is_cumulative();

    test_repair_empty();
    test_repair_clean();
    test_repair_finishes_partial();
    test_repair_idempotent();

    test_pointer_starts_at_zero();
    test_pointer_switch_advances_by_one();
    test_pointer_full();
    test_rollback_zero();
    test_rollback_advances();
    test_rollback_max_exceeded();
    test_regions_independent();

    test_power_loss();

    printf("%u checks, %u failures\n", checks_run, checks_failed);
    return checks_failed != 0;
}