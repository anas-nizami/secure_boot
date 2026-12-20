
#include "fake_flash.h"
#include "flash.h"
#include <string.h>
#include <stdio.h>

int main()
{
    fake_flash_reset();
    flash_error_status status = unary_clear(BOOT_POINTER_BASE_ADDR, 8, 3);
    printf("Status: %d\n", status);
    printf("First 8 bytes at BOOT_POINTER_BASE_ADDR:\n");
    for (int i = 0; i < 8; i++) {
        printf("%02X ", fake_flash_read(BOOT_POINTER_BASE_ADDR + i));
    }
    printf("\n");
    return 0;
}