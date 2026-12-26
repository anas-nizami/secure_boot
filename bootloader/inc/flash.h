#ifndef FLASH_H
#define FLASH_H

#include <stdint.h>

#define ROLLBACK_COUNTER_BASE_ADDR 0x08010000
#define BOOT_POINTER_BASE_ADDR  0x0800C000
#define FLASH_INTERFACE_REGISTER_BASE_ADDR 0x40023C00

#define BOOT_POINTER_SECTOR_BYTES  (16u * 1024u)                     /* sector 3: 16 KB */
_Static_assert(BOOT_POINTER_BASE_ADDR + BOOT_POINTER_SECTOR_BYTES
               == ROLLBACK_COUNTER_BASE_ADDR, "sector 3/4 adjacency");

#define ROLLBACK_SECTOR_BYTES  (64u * 1024u)                          /* sector 4: 64 KB */
_Static_assert(ROLLBACK_SECTOR_BYTES == 0x10000, "sector 4 is 64 KB");

#define FLASH_BSY_TIMEOUT 1000000 // Timeout value for flash operations
#define FLASH_ERASE_BSY_TIMEOUT  50000000u   /* sector erase: seconds */

#ifdef HOST_TEST

extern volatile uint32_t g_fake_regs[8];
uint8_t fake_flash_read (uint32_t addr);
void fake_flash_write(uint32_t addr, uint8_t v);
void fake_flash_erase_sector(uint8_t sector);

#define FLASH_KEYR (g_fake_regs[1]) //  FLASH_KEYR Offset = 0x4
#define FLASH_SR (g_fake_regs[3]) // FLASH_SR Offset = 0xC
#define FLASH_CR (g_fake_regs[4]) // FLASH_CR Offset = 0x10

#define FLASH_READ_8(a)      fake_flash_read((uint32_t)(a))
#define FLASH_WRITE_8(a, v)   fake_flash_write((uint32_t)(a), (uint8_t)(v))

#else

#define FLASH_KEYR (*(volatile uint32_t *)(FLASH_INTERFACE_REGISTER_BASE_ADDR + 0x04)) //  FLASH_KEYR Offset = 0x4
#define FLASH_SR (*(volatile uint32_t *)(FLASH_INTERFACE_REGISTER_BASE_ADDR + 0x0C)) // FLASH_SR Offset = 0xC
#define FLASH_CR (*(volatile uint32_t *)(FLASH_INTERFACE_REGISTER_BASE_ADDR + 0x10)) // FLASH_CR Offset = 0x10

#define FLASH_READ_8(a)      (*(const volatile uint8_t *)(a))
#define FLASH_WRITE_8(a, v)   (*(volatile uint8_t *)(a) = (uint8_t)(v))

#endif // HOST_TEST
typedef enum {
    FLASH_SUCCESS = 0,
    NO_INCREMENT_NEEDED = 1,
    VERSION_UPDATE_COUNT_FULL = 2,
    VERSION_MAX_EXCEEDED = 3,
    FLASH_LOCKED = 4,
    FLASH_PROGRAMMING_ERROR = 5,
    FLASH_WRITE_FAILED = 6,
    FLASH_BSY_TIMEOUT_ERROR = 7,
	FLASH_BAD_ARG = 8,
    BOOT_POINTER_FULL = 9,
    FLASH_ERASE_FAILED = 10
}flash_error_status;

typedef enum {
    FLASH_OP_PROGRAM_X8,
    FLASH_OP_PROGRAM_X32,
    FLASH_OP_ERASE_SECTOR,
} flash_op_t;

/* one unary tally primitive, used by both the rollback counter and
   the boot pointer. A byte that is not 0xFF counts as cleared. */
uint32_t unary_count (uint32_t base, uint32_t size);
flash_error_status unary_repair(uint32_t base, uint32_t size);
flash_error_status unary_clear (uint32_t base, uint32_t size, uint32_t n);

flash_error_status flash_erase_sector(uint8_t sector);
flash_error_status flash_program(uint32_t addr, const uint8_t *src, uint32_t len);

uint32_t rollback_get_count(void);           /* scan sector 4 */
int rollback_increment(uint32_t n);          /* write n bytes of 0x00 */
uint32_t boot_pointer_get(void);             /* get the boot pointer value */
int boot_pointer_switch(void);        /* write 1 byte of 0x00 to mark the increment of sector.*/

#endif // FLASH_H
