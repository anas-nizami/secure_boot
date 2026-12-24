#ifndef FAKE_FLASH_H
#define FAKE_FLASH_H

#include <stdint.h>

#define FAKE_FLASH_BASE   0x08000000        //real addresses, so flash.h's constants work unchanged
#define FAKE_FLASH_SIZE   (1024u * 1024u)   //1 MB

void fake_flash_reset(void);                  // whole array to 0xFF, registers to 0
uint8_t fake_flash_read(uint32_t addr);       // -> byte
void fake_flash_write(uint32_t addr, uint8_t value);
void fake_flash_erase(uint32_t addr, uint32_t length);
void fake_flash_unlock(void);

/* --- observation --- */
uint32_t fake_flash_writes(void);             // completed byte programs since reset

/* --- power-loss injection ---
 * The write to `addr` lands partially: only the bits NOT set in `leftover`
 * are cleared, so programming 0x00 into an erased byte yields `leftover`
 * (0x0F and 0xF0 are the two realistic patterns). Every write after that is
 * ignored, because the supply is gone. Reads are unaffected, so a test can
 * still inspect the state flash would have held at the moment of the cut.
 */
void fake_flash_fail_at(uint32_t addr, uint8_t leftover);
void fake_flash_no_fail(void);

extern volatile uint32_t g_fake_regs[8];

#endif // FAKE_FLASH_H