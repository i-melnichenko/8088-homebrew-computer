// Smart I/O Rev 1.0. BLE keyboard, OTA and write-only TFT. SD MISO only on J2.
#include <Arduino.h>
#include "driver/gpio.h"
#include "soc/gpio_reg.h"
#include "ota.h"
#include "keyboard.h"
#include "tft.h"
#include "debugger.h"
#include "sd_link.h"

#if !CONFIG_IDF_TARGET_ESP32S3 || !ARDUINO_USB_MODE || !ARDUINO_USB_CDC_ON_BOOT
#error "Use ESP32-S3 hardware USB CDC. UART0 TX is U2 SRCLK."
#endif

namespace {
// R1 keeps U2 disabled outside SPI transfers and held keyboard requests.
constexpr auto controlDisable = tft::oe;
constexpr uint8_t irqOffer = 0x04, irqProbe = 0xF7, irqWait = 0xF9;

// U6 drives these inputs. RESET and HLDA are active high.
constexpr auto writeN = GPIO_NUM_12;
constexpr auto readN = GPIO_NUM_13;
constexpr auto reset = GPIO_NUM_14;
constexpr auto hlda = GPIO_NUM_21;
constexpr auto selectN = GPIO_NUM_38;

// D0..D7 through U5 to U8. D0..D2 double as SCK, MOSI and MISO.
constexpr gpio_num_t outputPins[] = {
    tft::clockPin, tft::mosi, GPIO_NUM_42, GPIO_NUM_41,
    GPIO_NUM_40, GPIO_NUM_39, GPIO_NUM_45, GPIO_NUM_48
};
constexpr auto sharedMiso = outputPins[2];
constexpr auto dataLatch = GPIO_NUM_46; // U8 LE, pulled down by R8
constexpr uint64_t bitOf(gpio_num_t pin) { return 1ULL << pin; }

void configure(uint64_t pins, gpio_mode_t mode, bool pullUp = false) {
    gpio_config_t c = {};
    c.pin_bit_mask = pins;
    c.mode = mode;
    c.pull_up_en = pullUp ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE;
    c.pull_down_en = (!pullUp && mode == GPIO_MODE_INPUT)
                         ? GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE;
    ESP_ERROR_CHECK(gpio_config(&c));
}

void holdLow(gpio_num_t pin) {
    ESP_ERROR_CHECK(gpio_set_level(pin, 0));
    configure(bitOf(pin), GPIO_MODE_OUTPUT);
}

uint8_t readU4() {
    // Sample all eight U7 outputs in one read. D0..3 = IO4..7, D4..7 = IO15..18.
    const uint32_t pins = REG_READ(GPIO_IN_REG);
    return ((pins >> 4) & 0x0F) | ((pins >> 11) & 0xF0);
}

floppy::Link disk;
Debugger debugger;
bool armed = false;

void endSession() {
    debugger.close(tft::screen);
    tft::closeGraphics();
    debugger.enabled = false;
    keyboard::capture(false);
    armed = false;
}

bool busStopped() {
    return gpio_get_level(reset) || gpio_get_level(hlda);
}

bool inhibited() {
    return !gpio_get_level(controlDisable) || busStopped();
}

bool selectedCycle() {
    return !gpio_get_level(selectN) && (!gpio_get_level(readN) || !gpio_get_level(writeN));
}

bool busReady() {
    static bool started = false;
    if (inhibited() || selectedCycle()) return false;
    if (!started) {
        floppy::begin();
        started = true;
    }
    return true;
}

bool loadU8(uint8_t reply) {
    // Only drive shared MISO during the latch operation. U3 alone controls U8 /OE.
    if (inhibited()) return false;
    for (unsigned i = 0; i < 8; ++i)
        gpio_set_level(outputPins[i], (reply >> i) & 1);
    ESP_ERROR_CHECK(gpio_set_direction(sharedMiso, GPIO_MODE_OUTPUT));
    delayMicroseconds(2);
    // Best effort only. The host must also leave time between OUT and IN.
    const bool blocked = inhibited();
    if (blocked) armed = false;
    const bool ready = !blocked && !selectedCycle();
    if (ready) {
        gpio_set_level(dataLatch, 1);
        delayMicroseconds(2);
        gpio_set_level(dataLatch, 0);
        delayMicroseconds(2);
    }
    ESP_ERROR_CHECK(gpio_set_direction(sharedMiso, GPIO_MODE_INPUT));
    return ready;
}

// Only available during the update window. Reply tags prevent a stale U8
// value from being mistaken for the next IP address nibble.
void otaStatus(const uint8_t ip[4], bool fallback) {
    static uint8_t previous = 0;
    uint8_t cmd = readU4();
    if (cmd == previous || cmd < 0xB0 || cmd > 0xB9 || !busReady()) return;
    delay(1);
    if (cmd != readU4()) return;
    uint8_t reply = 0x5D;
    if (cmd == 0xB1) reply = 0x10 | fallback;
    if (cmd >= 0xB2) {
        uint8_t part = ip[(cmd - 0xB2) / 2];
        reply = (cmd << 4) | ((cmd & 1) ? part & 15 : part >> 4);
    }
    if (loadU8(reply)) previous = cmd;
}

bool handleOta(uint8_t sample) {
    if (!ota::command(sample)) return false;
    if (loadU8(0xAC)) ota::request();
    return true;
}

void pollMailbox() {
    // U4 retains OUT until the next command. U8 retains our reply, so
    // duplicate reads and repeated OUTs cannot dequeue an extra character.
    static uint8_t previous = 0;
    static uint32_t lastPoll = 0;
    static bool pairingUI = false;
    static bool video = false;
    uint8_t cmd = readU4();
    // Short, stable samples during a sector burst. Yield regularly even if
    // the host stops halfway through a transaction.
    static uint32_t yielded;
    const bool burst = disk.active() || tft::graphics.active || tft::screen.painting() ||
                       (video && millis() - lastPoll < 8);
    if (burst && millis() - yielded < 12) delayMicroseconds(tft::graphics.receiving() ? 2 : 8);
    else { delay(1); yielded = millis(); }
    // Hold the request through INTA. No U8 or SD access until both CS
    // outputs are inactive and /OE has risen again. RESET/HLDA abort it.
    if (tft::irqBit()) {
        if (!busStopped() && (cmd == previous || selectedCycle() || cmd != readU4())) return;
        tft::setIrq(false);
    }
    // Disk boot and an explicit IRQ wait can outlive the text-mode lease.
    if (inhibited() || (debugger.active && millis() - lastPoll > 5000) ||
        (!video && !disk.active() && previous && previous != irqWait &&
         previous != irqProbe && millis() - lastPoll > 1000)) {
        previous = 0;
        disk.reset();
        video = false;
        endSession();
        return;
    }
    if (!busReady() || cmd != readU4()) return;
    uint8_t reply;
    if (!debugger.active && (disk.active() || cmd == 0xF6)) {
        if (disk.respond(cmd, millis(), reply)) {
            if (cmd != previous && loadU8(reply)) {
                disk.latched();
                previous = cmd;
                lastPoll = millis();
            }
            return;
        }
    }
    // Burst payloads can look like keyboard, OTA or video strobes.
    // A held U4 byte must never be decoded twice, including after EFh.
    if (armed && video && !debugger.active && cmd != previous &&
        tft::graphics.burstReply(cmd, reply)) {
        if (loadU8(reply)) {
            previous = cmd;
            lastPoll = millis();
            tft::graphics.burstLatched(cmd, lastPoll);
        }
        return;
    }
    if (!tft::graphics.receiving() && handleOta(cmd)) return;
    if (cmd == previous) {
        if (cmd == irqWait) {
            const uint8_t key = keyboard::peek();
            if (debugger.requested || key == 2 || key > 4) tft::setIrq(true);
        }
        return;
    }
    bool start = (cmd == 0xF1 || cmd == 0xF3 || cmd == 0xF5) && previous == 0xF0;
    const bool irqCommand = armed && !pairingUI && !debugger.active &&
                            (previous == 0x60 || previous == 0x61)
                            && (cmd == irqProbe || cmd == irqWait);
    const uint8_t group = cmd >> 4;
    const bool guestVideo = video && armed && !debugger.active;
    const bool high = guestVideo && (group == 8 || group == 10 || group == 12 || group == 14);
    const bool low = guestVideo && group == 9 && (previous & 0x90) == 0x80;
    // Each complete video word restarts the keyboard sequence at 60h.
    uint8_t bit = video && ((previous >> 4) == 9 || previous == 0x51 || previous == 0xFA)
                  ? 0 : (previous ^ 1) & 1;
    bool debugCommand = false;
    uint8_t key = 0;
    if (cmd == 0xF0) {
        endSession();
        video = false;
        reply = 0x4B;
    } else if (armed && video && debugger.respond(cmd, reply)) {
        debugCommand = true;
    } else if (start) {
        reply = cmd == 0xF5 ? 0xD5 : cmd == 0xF3 ? 0xC5 : 0xC2;
    } else if (irqCommand) {
        reply = cmd == irqProbe ? 0xD7 : 0xD9;
    } else if (high || low) {
        reply = high ? 0x7F : 0xD5;
        if (low && previous == 0xE4 && (cmd == 0x9C || cmd == 0x9E)) reply = 0xD6;
        if (low && previous == 0xE4 && cmd == 0x9F &&
            tft::graphics.active && tft::graphics.vga) reply = 0xDE;
        if (low && previous == 0xE4 && cmd == 0x9D && tft::graphics.active)
            reply = 0xA0 | keyboard::controls(tft::graphics.vga);
    } else if (armed && debugger.canPoll() && cmd >= 0x60 &&
               cmd <= (pairingUI ? 0x77 : 0x61) && (cmd & 1) == bit) {
        key = debugger.requested ? 0x1F : keyboard::peek();
        // Legacy ROMs ignore reserved status 04h. F3 uses it for notices.
        if (!pairingUI && !debugger.active && key <= 1) key = irqOffer;
        // Esc in a subview is local. Echo an idle poll so BIOS keeps waiting.
        reply = ((cmd & 1) << 7) | (debugger.backToCpu(key) ? 0 : key);
    } else {
        endSession();
        video = false;
        previous = 0;
        return;
    }
    if (!loadU8(reply)) return;
    if (debugCommand) {
        debugger.latched(cmd, tft::screen);
        if (tft::graphics.active && cmd == 0xFB) tft::screen.invalidate();
        if (tft::graphics.active && cmd == 0xFD) {
            tft::graphics.resetFps();
            tft::graphics.invalidate();
        }
        if (cmd == 0xFB || cmd == 0xFD) keyboard::debugInput(debugger.active);
    } else if (start) {
        pairingUI = cmd == 0xF3;
        video = cmd == 0xF5;
        keyboard::capture(true, pairingUI);
        armed = true;
    } else if (irqCommand) {
        if (cmd == irqProbe) tft::setIrq(true);
    } else if (high || low) {
        if (low && previous == 0xE4 && cmd == 0x9A) debugger.enabled = true;
        else if (low) tft::accept(previous, cmd, millis());
    } else if (armed) {
        // Never pop a key that arrived between an idle peek and the latch.
        if (debugger.active) debugger.keyLatched(key, tft::screen);
        if (!debugger.requested && (pairingUI || key != irqOffer)) keyboard::consume(key);
        // Dispatch only once, after the reply was actually latched.
        const char commands[] = " sd123456789";
        if (cmd >= 0x62) keyboard::console(commands[(cmd - 0x60) / 2]);
    }
    previous = cmd;
    lastPoll = millis();
}
} // namespace

void setup() {
    configure(bitOf(controlDisable), GPIO_MODE_INPUT, true);
    holdLow(tft::latch);
    holdLow(tft::serial);
    holdLow(tft::shift);
    holdLow(dataLatch);

    // With no U6 attached, RESET and HLDA read high and inhibit U8.
    configure(bitOf(reset) | bitOf(hlda) | bitOf(writeN) | bitOf(readN) | bitOf(selectN),
              GPIO_MODE_INPUT, true);
    configure((0xFULL << 4) | (0xFULL << 15), GPIO_MODE_INPUT);
    for (auto pin : outputPins) {
        if (pin == sharedMiso) configure(bitOf(pin), GPIO_MODE_INPUT);
        else holdLow(pin);
    }
    Serial.begin(115200);
    Serial.setTxTimeoutMs(20);
    ota::bootIfRequested(otaStatus);
    keyboard::begin();
}

void loop() {
    pollMailbox();
    if (keyboard::takeFpsToggle() && armed && !debugger.active && tft::graphics.active)
        tft::graphics.toggleFps();
    if (keyboard::takeBreak() && armed && debugger.enabled && !debugger.active)
        debugger.requested = true;
    if (armed && !disk.active() && !busStopped() && !selectedCycle() &&
        (tft::irqBit() || gpio_get_level(controlDisable))) {
        if (debugger.requested && !debugger.pulsed) {
            tft::pulseNmi();
            debugger.pulsed = true;
        }
        if (!tft::graphics.receiving()) tft::step(debugger.active);
    }
    if (Serial && Serial.available()) {
        int c = Serial.read();
        if (c == 'o') ota::request();
        else keyboard::console(c);
    }
}
