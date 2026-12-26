#include "update_engine.h"
#include "img_header.h"
#include "fake_flash.h"
#include "flash.h"
#include <stdio.h>
#include <stdint.h>

static unsigned checks_run;
static unsigned checks_failed;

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

static void engine_idle(void)          /* known starting point */
{
    fake_flash_reset();
    engine_abort();
}

static void dirty_slots(void)          /* so "erased" is observable */
{
    fake_flash_write(SLOT_A_ADDR, 0x00);
    fake_flash_write(SLOT_B_ADDR, 0x00);
}

static void engine_begin_test_erases_inactive_slot()
{
    engine_idle(); 
    dirty_slots();
    engine_status st = engine_begin(1024);

    CHECK(st == ENGINE_OK, "\nBegin should succeed, got Status code : %d", (int)st);

    uint8_t slot_a_byte = fake_flash_read(SLOT_A_ADDR);
    uint8_t slot_b_byte = fake_flash_read(SLOT_B_ADDR);
    CHECK(slot_a_byte == 0x00, "Slot A should be untouched, got %02X", slot_a_byte);
    CHECK(slot_b_byte == 0xFF, "Slot B should be erased, got %02X", slot_b_byte);
}

static void engine_begin_test_targets_slot_a_when_b_active()
{
    engine_idle(); 
    boot_pointer_switch();
    dirty_slots();
    engine_status st = engine_begin(1024);

    CHECK(st == ENGINE_OK, "\nBegin should succeed, got Status code : %d", (int)st);

    uint8_t slot_a_byte = fake_flash_read(SLOT_A_ADDR);
    uint8_t slot_b_byte = fake_flash_read(SLOT_B_ADDR);

    CHECK(slot_a_byte == 0xFF, "Slot A should be erased, got %02X", slot_a_byte);
    CHECK(slot_b_byte == 0x00, "Slot B should be untouched, got %02X", slot_b_byte);
}

static void engine_begin_test_refuses_second_call()
{
    engine_idle(); 

    engine_status st = engine_begin(1024);
    CHECK(st == ENGINE_OK, "\nBegin should succeed, got Status code : %d", (int)st);

    st = engine_begin(1024);
    CHECK(st == ENGINE_BUSY, "second begin should be BUSY, got Status code : %d", (int)st);
}

static void engine_begin_test_rejects_header_only_length()
{
    engine_idle(); 

    engine_status st = engine_begin(IMG_HEADER_SIZE);
    CHECK(st == ENGINE_BAD_LENGTH, "\nBegin should fail with bad length, got Status code : %d", (int)st);
}

static void engine_begin_test_rejects_oversize_length()
{
    engine_idle(); 

    engine_status st = engine_begin(APP_SLOT_SIZE + 1);
    CHECK(st == ENGINE_BAD_LENGTH, "\nBegin should fail with bad length, got Status code : %d", (int)st);
}

static void engine_begin_test_accepts_exact_slot_size()
{
    engine_idle(); 

    engine_status st = engine_begin(APP_SLOT_SIZE);
    CHECK(st == ENGINE_OK, "\nBegin should succeed, got Status code : %d", (int)st);
}

static void engine_chunk_test_refuses_without_begin()
{
    engine_idle(); 

    uint8_t data[16] = {0};
    engine_status st = engine_chunk(data, sizeof(data));
    CHECK(st == ENGINE_NOT_ACTIVE, "\nChunk should fail without begin, got Status code : %d", (int)st);
}

static void engine_chunk_test_writes_at_offset_zero()
{
    engine_idle(); 
    engine_begin(1024);

    uint8_t data[1] = {0xAB};

    engine_status st = engine_chunk(data, sizeof(data));
    CHECK(st == ENGINE_OK, "\nChunk should succeed, got Status code : %d", (int)st);

    uint8_t read_byte = fake_flash_read(SLOT_B_ADDR + 0);
    CHECK(read_byte == data[0], "Byte 0 mismatch: expected %02X, got %02X", data[0], read_byte);
}

static void engine_chunk_test_appends_at_written_offset()
{
    engine_idle(); 
    engine_begin(1024);

    uint8_t first[2]  = { 0xAB, 0xCD };
    uint8_t second[2] = { 0x12, 0x34 };

    engine_chunk(first,  2);
    engine_status st = engine_chunk(second, 2);
    CHECK(st == ENGINE_OK, "second chunk should succeed, got %d", (int)st);

    CHECK(fake_flash_read(SLOT_B_ADDR + 2) == 0x12, "second chunk should land at +2, got %02X", fake_flash_read(SLOT_B_ADDR + 2));
    CHECK(fake_flash_read(SLOT_B_ADDR + 3) == 0x34, "second chunk byte 1 should land at +3, got %02X", fake_flash_read(SLOT_B_ADDR + 3));
    CHECK(fake_flash_read(SLOT_B_ADDR + 0) == 0xAB, "first chunk should survive, got %02X", fake_flash_read(SLOT_B_ADDR + 0));
}

static void engine_chunk_test_rejects_overrun()
{
    engine_idle(); 
    engine_begin(1024);

    uint8_t data[2] = {0xAB, 0xCD};
    
    engine_status st = engine_chunk(data, 2000);
    CHECK(st == ENGINE_OVERRUN, "Chunk should fail with overrun, got Status code : %d", (int)st);
}

static void engine_chunk_test_accepts_exact_fill(void)
{
    engine_idle();
    engine_begin(1024);

    uint8_t data[1024] = {0};
    data[0]    = 0xAB;
    data[1023] = 0xCD;

    engine_status st = engine_chunk(data, 1024);
    CHECK(st == ENGINE_OK, "exact fill should succeed, got %d", (int)st);

    CHECK(fake_flash_read(SLOT_B_ADDR + 0) == 0xAB,
          "first byte should land, got %02X", fake_flash_read(SLOT_B_ADDR + 0));
    CHECK(fake_flash_read(SLOT_B_ADDR + 1023) == 0xCD,
          "last byte should land, got %02X", fake_flash_read(SLOT_B_ADDR + 1023));

    CHECK(engine_chunk(data, 1) == ENGINE_OVERRUN,
          "slot is full, a further chunk must refuse");
}

static void engine_chunk_test_rejects_one_past_end()
{
    engine_idle(); 
    engine_begin(1024);

    uint8_t data[2] = {0xAB, 0xCD};
    
    engine_status st = engine_chunk(data, 1025);
    CHECK(st == ENGINE_OVERRUN, "Chunk should fail with one past end, got Status code : %d", (int)st);
}

int main(void)
{   
    printf("\n1. Starting engine_begin test\n");
    
    engine_begin_test_erases_inactive_slot();
    engine_begin_test_targets_slot_a_when_b_active();
    engine_begin_test_refuses_second_call();
    engine_begin_test_rejects_header_only_length();
    engine_begin_test_rejects_oversize_length();
    engine_begin_test_accepts_exact_slot_size();

    printf("2. Starting engine_chunk Test\n");
    engine_chunk_test_refuses_without_begin();
    engine_chunk_test_writes_at_offset_zero();
    engine_chunk_test_appends_at_written_offset();
    engine_chunk_test_rejects_overrun();
    engine_chunk_test_accepts_exact_fill();
    engine_chunk_test_rejects_one_past_end();
    
    printf("\033[38;5;208m\n%u checks, %u failures\n\033[0m\n", checks_run, checks_failed);

    if (checks_failed == 0) {
        printf("\033[1;32m");
        printf("**ALL ENGINE TESTS PASSED!**\n\n\n");
        printf("\033[0m");
        return 0;
    }else
    {
        printf("\033[1;31m");
        printf("**ONE OR MORE ENGINE TESTS FAILED!**\n\n\n");
        printf("\033[0m");
        return 1;
    }
}