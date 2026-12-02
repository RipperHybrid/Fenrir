#include "device_config.h"
#include "fastboot.h"
#include "debug.h"

void CUSTOM_FASTBOOT_HANDLER(const char *arg, void *data, unsigned int sz) {
    video_printf(CUSTOM_FASTBOOT_VIDEO);
    fastboot_info(CUSTOM_FASTBOOT_INFO);
    fastboot_okay("");
}

__attribute__((section(".text.main"))) void main(void) {
    // This payload executes right before LK notifies the system to enter
    // fastboot mode. This is the perfect spot to register custom fastboot
    // commands that will be available during the fastboot session.
    printf("Entered pre-notify_enter_fastboot() stage2 payload!\n");
    fastboot_register(CUSTOM_FASTBOOT_COMMAND, CUSTOM_FASTBOOT_HANDLER, true, false);
    notify_enter_fastboot();
}