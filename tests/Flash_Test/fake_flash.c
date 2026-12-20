#include "fake_flash.h"
#include "flash.h"
#include <string.h>
#include <assert.h>

static  uint8_t   mem[FAKE_FLASH_SIZE];
volatile uint32_t g_fake_regs[8];
static  uint32_t  oob_writes;
static  uint32_t  oob_reads;

static int in_range(uint32_t addr)
{
    return ((addr >= FAKE_FLASH_BASE)  &&  addr < FAKE_FLASH_BASE + FAKE_FLASH_SIZE);
}

void fake_flash_reset(void)
{
    memset(mem, 0xFF, sizeof(mem));
    memset((void*)g_fake_regs, 0, sizeof(g_fake_regs));
    oob_writes = 0;
    oob_reads = 0;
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
}

void fake_flash_erase(uint32_t addr, uint32_t length)
{
    assert(length > 0);
    assert(in_range(addr));
    assert(in_range(addr + length - 1));
    memset(&mem[addr - FAKE_FLASH_BASE], 0xFF, length);
}