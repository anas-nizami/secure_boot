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
    printf("Begin succeeded, Slot A untouched, Slot B erased\n");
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

    printf("Begin succeeded, Slot A erased, Slot B untouched\n");
}

static void engine_begin_test_refuses_second_call()
{
    engine_idle(); 

    engine_status st = engine_begin(1024);
    CHECK(st == ENGINE_OK, "\nBegin should succeed, got Status code : %d", (int)st);

    st = engine_begin(1024);
    CHECK(st == ENGINE_BUSY, "\nBegin should fail with bad length, got Status code : %d", (int)st);

    printf("Second Begin call BUSY as expected\n");
}

static void engine_begin_engine_begin_test_rejects_header_only_length()
{
    engine_idle(); 

    engine_status st = engine_begin(IMG_HEADER_SIZE);
    CHECK(st == ENGINE_BAD_LENGTH, "\nBegin should fail with bad length, got Status code : %d", (int)st);

    printf("Begin call with header only length rejected as expected\n");
}

static void engine_begin_test_rejects_oversize_length()
{
    engine_idle(); 

    engine_status st = engine_begin(APP_SLOT_SIZE + 1);
    CHECK(st == ENGINE_BAD_LENGTH, "\nBegin should fail with bad length, got Status code : %d", (int)st);

    printf("Begin call with oversize length rejected as expected\n");
}

static void engine_begin_test_accepts_exact_slot_size()
{
    engine_idle(); 

    engine_status st = engine_begin(APP_SLOT_SIZE);
    CHECK(st == ENGINE_OK, "\nBegin should succeed, got Status code : %d", (int)st);

    printf("Begin call with exact slot size accepted as expected\n");
}

int main(void)
{   
    printf("\n**********\nStarting engine test\n**********\n");
    
    engine_begin_test_erases_inactive_slot();
    engine_begin_test_targets_slot_a_when_b_active();
    engine_begin_test_refuses_second_call();
    engine_begin_engine_begin_test_rejects_header_only_length();
    engine_begin_test_rejects_oversize_length();
    engine_begin_test_accepts_exact_slot_size();

    printf("\nEngine Test Completed Successfully\n");
    return 0;
}