#include "fake_flash.h"
#include "flash.h"
#include <string.h>
#include <assert.h>

/**
 * @brief 
    FAKE_SR   ->  g_fake_regs[3]
    FAKE_CR   ->  g_fake_regs[4]
    EOP_BIT   ->  1u << 0          // SR bit 0: end of operation
    LOCK_BIT  ->  1u << 31         // CR bit 31
 */
static  uint8_t   mem[FAKE_FLASH_SIZE];
volatile uint32_t g_fake_regs[8];

#define FAKE_SR   (g_fake_regs[3])
#define FAKE_CR   (g_fake_regs[4])
#define EOP_BIT   (1u << 0)          // SR bit 0: end of operation
#define LOCK_BIT  (1u << 31)         // CR bit 31

/* observation */
static uint32_t writes;

/* power-loss injection */
static uint32_t fail_addr;
static uint8_t  fail_leftover;
static int      armed;
static int      power_gone;

static void op_complete(){
    FAKE_SR = EOP_BIT;
}

void fake_flash_unlock(void)
{
    g_fake_regs[4] &= ~LOCK_BIT; // Clear the LOCK bit in FLASH_CR register
}

static int in_range(uint32_t addr)
{
    return ((addr >= FAKE_FLASH_BASE)  &&  addr < FAKE_FLASH_BASE + FAKE_FLASH_SIZE);
}

void fake_flash_reset(void)
{
    memset(mem, 0xFF, sizeof(mem));
    memset((void*)g_fake_regs, 0, sizeof(g_fake_regs));
    writes        = 0;
    fail_addr     = 0;
    fail_leftover = 0xFF;
    armed         = 0;
    power_gone    = 0;
}

uint32_t fake_flash_writes(void)
{
    return writes;
}

void fake_flash_fail_at(uint32_t addr, uint8_t leftover)
{
    fail_addr     = addr;
    fail_leftover = leftover;
    armed         = 1;
    power_gone    = 0;
}

void fake_flash_no_fail(void)
{
    armed      = 0;
    power_gone = 0;
}

uint8_t fake_flash_read(uint32_t addr)
{
    assert(in_range(addr));
    return mem[addr - FAKE_FLASH_BASE];
}

void fake_flash_write(uint32_t addr, uint8_t value)
{
    assert(in_range(addr));

    if (power_gone) {
        return;                     /* supply is gone; nothing reaches flash */
    }

    if (armed && addr == fail_addr) {
        /* interrupted mid-program: only some of the requested bits clear */
        mem[addr - FAKE_FLASH_BASE] &= (uint8_t)(value | fail_leftover);
        armed      = 0;
        power_gone = 1;
        return;                     /* no op_complete - nothing completed */
    }

    mem[addr - FAKE_FLASH_BASE] &= value;
    writes++;
    op_complete();
}

void fake_flash_erase(uint32_t addr, uint32_t length)
{
    assert(length > 0);
    assert(in_range(addr));
    assert(in_range(addr + length - 1));

    if (power_gone) {
        return;
    }

    memset(&mem[addr - FAKE_FLASH_BASE], 0xFF, length);
    op_complete();
}

void fake_flash_erase_sector(uint8_t sector)
{
    uint32_t base, size;

    assert(sector <= 11);

    if (sector <= 3) {                    /* 16 KB each from 0x08000000 */
        base = FAKE_FLASH_BASE + (uint32_t)sector * 16u * 1024u;
        size = 16u * 1024u;
    } else if (sector == 4) {             /* 64 KB at 0x08010000 */
        base = FAKE_FLASH_BASE + 0x10000u;
        size = 64u * 1024u;
    } else {                              /* 128 KB each from 0x08020000 */
        base = FAKE_FLASH_BASE + 0x20000u + ((uint32_t)sector - 5u) * 128u * 1024u;
        size = 128u * 1024u;
    }

    fake_flash_erase(base, size);
}