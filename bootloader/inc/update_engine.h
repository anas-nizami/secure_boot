#ifndef UPDATE_ENGINE_H
#define UPDATE_ENGINE_H

#include <stdint.h>

typedef enum update_engine_status {
    ENGINE_OK = 0,
    ENGINE_BUSY = 1,           // begin while one is running
    ENGINE_NOT_ACTIVE = 2,      // chunk or finish without begin
    ENGINE_BAD_LENGTH = 3,      // total_len outside the slot bounds
    ENGINE_OVERRUN = 4,         // this chunk would pass total_len
    ENGINE_FLASH_ERROR = 5,
    ENGINE_INCOMPLETE = 6,       // finish before every byte arrived
    ENGINE_VERIFY_FAILED = 7,    // signature verification failed
}engine_status;

engine_status engine_begin (uint32_t total_len);
engine_status engine_chunk (const uint8_t *data, uint32_t len);
engine_status engine_finish(void);
void engine_abort (void);

#endif // UPDATE_ENGINE_H