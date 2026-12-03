#include "device_config.h"

#if !defined(DEVICE_galaga)
#error "stage4 boot info hook is galaga-specific"
#endif

__attribute__((section(".text.main"))) void main(void) {
    ((void (*)(const char *))BOOT_INFO_PRINT_ADDR)(BOOT_INFO_ORIG_HEADER);
    ((void (*)(const char *))BOOT_INFO_PRINT_ADDR)(BOOT_INFO_CREDIT_LINE);
}