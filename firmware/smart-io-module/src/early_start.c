#include "esp_attr.h"
#include "esp_rom_sys.h"
#include "esp32s3/rom/rtc.h"
#include "soc/reset_reasons.h"

extern void call_start_cpu0(void) __attribute__((noreturn));

// ESP32-S3 application entry. The bootloader has loaded IRAM, but ESP-IDF
// has not initialized BSS, clocks or the scheduler. Use ROM calls only.
void IRAM_ATTR __attribute__((noreturn)) smart_io_start(void) {
    const int reason = esp_rom_get_reset_reason(0);
    if (reason == RESET_REASON_CHIP_POWER_ON ||
        reason == RESET_REASON_SYS_BROWN_OUT ||
        reason == RESET_REASON_CORE_PWR_GLITCH) {
        // Give the supply time to settle before repeating initialization.
        // The digital core reset reports RESET_REASON_CORE_SW, so both
        // that next boot and normal OTA restarts skip this block.
        esp_rom_delay_us(2000000);
        software_reset();
    }
    call_start_cpu0();
}
