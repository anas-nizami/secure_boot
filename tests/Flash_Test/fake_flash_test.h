#ifndef FLASH_TEST_H
#define FLASH_TEST_H

#include <stdint.h>

FAKE_FLASH_BASE   0x08000000        //real addresses, so flash.h's constants work unchanged
FAKE_FLASH_SIZE   (1024u * 1024u)   //1 MB

void fake_flash_reset(void);                  // whole array to 0xFF, registers to 0
uint8_t fake_flash_read(uint32_t addr);       // -> byte
void fake_flash_write(uint32_t addr, uint8_t value);
void fake_flash_erase(uint32_t addr, uint32_t length);
uint32_t fake_flash_oob_writes(void);         // -> count
extern volatile uint32_t g_fake_regs[8];

#endif // FLASH_TEST_H