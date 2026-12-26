#include <flash.h>

#define MAX_VERSION_UPDATE_COUNT 256

#ifdef HOST_TEST
void fake_flash_unlock(void);
static void flash_unlock(void) { fake_flash_unlock(); }
static void flash_erase_start(uint8_t sector) { fake_flash_erase_sector(sector); }

#else

static void flash_unlock(void)
{ 
    FLASH_KEYR = 0x45670123; // Unlock key 1
    FLASH_KEYR = 0xCDEF89AB; // Unlock key 2 
}

static void flash_erase_start(uint8_t sector)
{
    (void)sector;
    FLASH_CR |= (1u << 16);     /* STRT */
}

#endif // HOST_TEST


static int flash_wait_bsy(uint32_t spins)
{
    while (FLASH_SR & (1u << 16)) {
        if (--spins == 0) return FLASH_BSY_TIMEOUT_ERROR;
    }
    return FLASH_SUCCESS;
}

flash_error_status flash_begin(flash_op_t op, uint8_t sector)
{
    uint8_t psize = 0u; // Default to x8 programming
    switch(op)
    {
    	case FLASH_OP_PROGRAM_X8:   psize = 0u; break;   /* 00 = x8  */
        case FLASH_OP_PROGRAM_X32:  psize = 2u; break;   /* 10 = x32 */
        case FLASH_OP_ERASE_SECTOR: psize = 2u; break;   /* 10 = x32, fastest legal erase at 3V */
        default:
        	return FLASH_BAD_ARG;
    }

    if(flash_wait_bsy(FLASH_BSY_TIMEOUT) == FLASH_BSY_TIMEOUT_ERROR)
    {
        // Flash is busy, and we have timed out, cannot proceed with programming
        return FLASH_BSY_TIMEOUT_ERROR;
    }

    flash_unlock(); // Unlock the flash for programming or erasing

    if(FLASH_CR & (1u<<31)) { // Check if the LOCK bit (LOCK -> 31) is set in the FLASH_CR register
        return FLASH_LOCKED; // Flash is locked, cannot proceed with programming
    }

    const uint32_t clear_error_mask = (1u<<7)       // Clear the PGSERR: Programming sequence error
                             | (1u<<6)       // Clear the PGPERR: Programming parallelism error
                             | (1u<<5)       // Clear the PGAERR: Programming alignment error
                             | (1u<<4)       // Clear the WRPERR: Write protection error
                             | (1u<<1)       // Clear the OPERR: Operation error
                             | (1u<<0);      // Clear the EOP: End of operation

    FLASH_SR = clear_error_mask; // Clear any existing error flags

    FLASH_CR &= ~(0x3u<<8); // Clear the Program size (PSIZE -> 9:8) bits to enable Program Parallelism. 0b00: x8
    FLASH_CR |= (psize<<8); // 0=x8, 2=x32

    if (op == FLASH_OP_ERASE_SECTOR) {
        FLASH_CR &= ~(0xFu << 3);      /* clear SNB */
        FLASH_CR |=  ((uint32_t)sector << 3);
        FLASH_CR |=  (1u << 1);        /* SER */
    } else {
        FLASH_CR |= (1u<<0); // Set the Programming (PG -> 0) bit to 1 to enable programming mode.
    }

    return FLASH_SUCCESS;
}

flash_error_status flash_erase_sector(uint8_t sector)
{
    flash_error_status st = flash_begin(FLASH_OP_ERASE_SECTOR, sector);
    if (st != FLASH_SUCCESS) return st;        /* nothing acquired */

    flash_erase_start(sector);                 /* STRT — fires the erase */

    if (flash_wait_bsy(FLASH_ERASE_BSY_TIMEOUT) != FLASH_SUCCESS) {
        st = FLASH_BSY_TIMEOUT_ERROR; goto exit;
    }
    if (FLASH_SR & ((1u<<7)|(1u<<6)|(1u<<5)|(1u<<4)|(1u<<1))) {
        st = FLASH_ERASE_FAILED; goto exit;
    }

exit:
    FLASH_CR &= ~(0x3u << 0);   /* PG, SER */
    FLASH_CR |=  (1u << 31);    /* LOCK */
    return st;
}

flash_error_status flash_program(uint32_t addr, const uint8_t *src, uint32_t len)
{
    flash_error_status st = flash_begin(FLASH_OP_PROGRAM_X8, 0);
    if (st != FLASH_SUCCESS) return st;

    for (uint32_t i = 0; i < len; i++) {
        uint32_t target = addr + i;
        FLASH_WRITE_8(target, src[i]);

        if (flash_wait_bsy(FLASH_BSY_TIMEOUT) != FLASH_SUCCESS) {
            st = FLASH_BSY_TIMEOUT_ERROR; goto exit;
        }
        if (FLASH_SR & ((1u<<7)|(1u<<6)|(1u<<5)|(1u<<4)|(1u<<1))) {
            st = FLASH_PROGRAMMING_ERROR; goto exit;
        }
        if (FLASH_READ_8(target) != src[i]) {
            st = FLASH_WRITE_FAILED; goto exit;
        }
    }

exit:
    FLASH_CR &= ~(0x3u << 0);
    FLASH_CR |=  (1u << 31);
    return st;
}

uint32_t unary_count (uint32_t base, uint32_t size)
{
    uint32_t count = 0;

    for (uint32_t i = 0; i < size; i++) {
        if (FLASH_READ_8(base + i) == 0xFF) {
            break;  /* first non-cleared byte */
        }
        count++;
    }
    return count;
}

flash_error_status unary_clear(uint32_t base, uint32_t size, uint32_t n)
{
    uint32_t count  = unary_count(base, size);
    uint32_t repair = 0;

    /* is the last cleared byte partial? */
    if (count > 0 && FLASH_READ_8(base + count - 1) != 0x00) repair = 1;

    if (n == 0 && repair == 0) return FLASH_SUCCESS;
    if (n > size - count)      return VERSION_UPDATE_COUNT_FULL;  /* cannot wrap:
                                                                     count <= size */

    flash_error_status st = flash_begin(FLASH_OP_PROGRAM_X8, 0);
    if (st != FLASH_SUCCESS) return st;          /* nothing acquired */

    uint32_t start = repair ? count - 1 : count;
    uint32_t end   = count + n;

    for (uint32_t i = start; i < end; i++) {
        uint32_t target = base + i;
        FLASH_WRITE_8(target, 0x00);

        if (flash_wait_bsy(FLASH_BSY_TIMEOUT) == FLASH_BSY_TIMEOUT_ERROR) {
            st = FLASH_BSY_TIMEOUT_ERROR; goto exit;
        }
        if (FLASH_SR & ((1u<<7)|(1u<<6)|(1u<<5)|(1u<<4)|(1u<<1))) {
            st = FLASH_PROGRAMMING_ERROR; goto exit;
        }
        if (FLASH_READ_8(target) != 0x00) {
            st = FLASH_WRITE_FAILED; goto exit;
        }
    }

exit:
    FLASH_CR &= ~(0x3u << 0);    /* PG and SER */
    FLASH_CR |=  (1u << 31);     /* LOCK */
    return st;
}

/* A byte interrupted mid-program reads as neither 0xFF nor 0x00.
   It is already counted as cleared, so finish the write to make the
   region unambiguous. Only the highest cleared byte can be partial,
   because writes go in ascending order. */
flash_error_status unary_repair(uint32_t base, uint32_t size)
{
    uint32_t count = unary_count(base, size);
    if (count == 0) return FLASH_SUCCESS;

    if (FLASH_READ_8(base + count - 1) == 0x00) return FLASH_SUCCESS;   /* nothing to do — the
                                                    common case, no unlock */

    return unary_clear(base, size, 0);           /* n == 0 → repair only */
}

uint32_t rollback_get_count(void)
{
    return unary_count(ROLLBACK_COUNTER_BASE_ADDR, ROLLBACK_SECTOR_BYTES);
}

int rollback_increment(uint32_t n)
{
    if (n == 0)                        return FLASH_SUCCESS;
    if (n > MAX_VERSION_UPDATE_COUNT)  return VERSION_MAX_EXCEEDED;
    return unary_clear(ROLLBACK_COUNTER_BASE_ADDR, ROLLBACK_SECTOR_BYTES, n);

}

uint32_t boot_pointer_get(void)
{
    return unary_count(BOOT_POINTER_BASE_ADDR, BOOT_POINTER_SECTOR_BYTES);
}

int boot_pointer_switch(void)
{
    if (boot_pointer_get() >= BOOT_POINTER_SECTOR_BYTES) return BOOT_POINTER_FULL;
    return unary_clear(BOOT_POINTER_BASE_ADDR, BOOT_POINTER_SECTOR_BYTES, 1);
}
