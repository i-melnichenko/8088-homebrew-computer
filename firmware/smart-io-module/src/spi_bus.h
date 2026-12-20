#pragma once

// Rev 1.0, write-only ILI9341 and microSD. Leave J1.9/10 and touch free.
// Called synchronously from loop(), never from an IRQ or BLE callback.
namespace tft {
constexpr auto oe = GPIO_NUM_0;  // active low, BOOT switch to ground
constexpr auto latch = GPIO_NUM_3;
constexpr auto serial = GPIO_NUM_8;
constexpr auto shift = GPIO_NUM_43;
constexpr auto clockPin = GPIO_NUM_1;
constexpr auto mosi = GPIO_NUM_2;
constexpr uint8_t cs = 1, sd = 2, dc = 4, rst = 8;
constexpr uint8_t idle = cs | sd | rst;

// QE goes through D2 to the IRQ selector. Keep it asserted across any
// background TFT refresh until the host replaces the wait command in U4.
inline uint8_t &irqBit() {
    static uint8_t value = 0;
    return value;
}

inline void control(uint8_t bits, bool nmi = false) {
    bits = (bits & 0x0F) | irqBit() | (nmi ? 0x20 : 0); // QG (HOLD), QH always low
    for (unsigned mask = 128; mask; mask >>= 1) {
        gpio_set_level(serial, (bits & mask) != 0);
        gpio_set_level(shift, 1);
        gpio_set_level(shift, 0);
    }
    gpio_set_level(latch, 1);
    gpio_set_level(latch, 0);
}

inline void begin() {
    // Preload safe outputs before enabling U2. If QE is already held,
    // leave the open drain alone so /OE cannot interrupt the request.
    control(idle);
    gpio_set_level(clockPin, 0);
    if (irqBit()) return;
    gpio_set_level(oe, 0);
    ESP_ERROR_CHECK(gpio_set_direction(oe, GPIO_MODE_INPUT_OUTPUT_OD));
    delayMicroseconds(1);
}

inline void end() {
    control(idle);
    if (irqBit()) return; // both devices deselected, U2 still driving QE
    ESP_ERROR_CHECK(gpio_set_direction(oe, GPIO_MODE_INPUT));
    // GPIO0 is released through R1, not actively driven high. SD can
    // immediately start a second SPI transaction or answer through U8.
    // A low sample here would otherwise cancel the entire disk request.
    // Bound the wait if BOOT is held. The caller still checks /OE.
    for (unsigned i = 0; i < 500 && !gpio_get_level(oe); ++i)
        delayMicroseconds(5);
    delayMicroseconds(2);
}

inline void setIrq(bool high) {
    if (high == bool(irqBit())) return;
    if (high) {
        begin();
        irqBit() = 0x10;
        control(idle);
    } else {
        irqBit() = 0;
        end();
    }
}

// Only the mailbox task may pulse QF. Both SPI devices stay deselected,
// QE retains its level, and the final idle word drops NMI before /OE.
inline void pulseNmi() {
    begin();
    control(idle, true);
    delayMicroseconds(10);
    end();
}

} // namespace tft
