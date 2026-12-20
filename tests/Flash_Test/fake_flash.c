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
}

uint8_t fake_flash_read(uint32_t addr)
{
    assert(in_range(addr));
    return mem[addr - FAKE_FLASH_BASE];
}

void fake_flash_write(uint32_t addr, uint8_t value)
{
    assert(in_range(addr));
    mem[addr - FAKE_FLASH_BASE] &= value;
    op_complete();
}

void fake_flash_erase(uint32_t addr, uint32_t length)
{
    assert(length > 0);
    assert(in_range(addr));
    assert(in_range(addr + length - 1));
    memset(&mem[addr - FAKE_FLASH_BASE], 0xFF, length);
    op_complete();
}