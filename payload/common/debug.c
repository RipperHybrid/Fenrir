#include "debug.h"
#include "device_config.h"

#define STRINGIFY_IMPL(value) #value
#define STRINGIFY(value) STRINGIFY_IMPL(value)

// Tail branches keep the argument registers and return address intact.
__attribute__((naked)) int printf(const char *format, ...) {
    __asm__("ldr x16, =" STRINGIFY(PRINTF_ADDR) "\nbr x16\n");
}

__attribute__((naked)) int video_printf(const char *format, ...) {
    __asm__("ldr x16, =" STRINGIFY(VIDEO_PRINTF_ADDR) "\nbr x16\n");
}
