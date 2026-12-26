#include "update_engine.h"
#include "flash.h"
#include "img_header.h"

static struct {
    int      active;
    uint32_t target_base;
    uint32_t total_len;
    uint32_t written;
} eng;

engine_status engine_begin (uint32_t total_len)
{
    if (eng.active) {
        return ENGINE_BUSY;
    }

    if ( total_len <= IMG_HEADER_SIZE ||total_len > APP_SLOT_SIZE) {
        return ENGINE_BAD_LENGTH;
    }

    uint32_t target = (boot_pointer_get() & 1) ? SLOT_A_ADDR : SLOT_B_ADDR;
    uint8_t sector = (target == SLOT_A_ADDR) ? SLOT_A_SECTOR : SLOT_B_SECTOR;

    if (flash_erase_sector(sector) != FLASH_SUCCESS) {
        return ENGINE_FLASH_ERROR;
    }

    eng.active = 1;
    eng.target_base = target;
    eng.total_len = total_len;
    eng.written = 0;

    return ENGINE_OK;
}

engine_status engine_chunk(const uint8_t *data, uint32_t len)
{
    if (!eng.active) {
        return ENGINE_NOT_ACTIVE;               //Engine not active
    }

    if (eng.written + len > eng.total_len) {
        return ENGINE_OVERRUN;
    }

    flash_error_status st = flash_program(eng.target_base + eng.written, data, len);
    if (st != FLASH_SUCCESS) {
        return ENGINE_FLASH_ERROR;
    }

    eng.written += len;

    return ENGINE_OK;
}

void engine_abort(void)
{
    eng.active = 0;
}