// Smart I/O Rev 1.x. BLE keyboard, OTA and write-only TFT. SD MISO only on J2.
#include <Arduino.h>
#include "driver/dedic_gpio.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "hal/cpu_ll.h"
#include "soc/gpio_reg.h"
#include "ota.h"
#include "keyboard.h"
#include "tft.h"
#include "ota_panel.h"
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

inline __attribute__((always_inline)) uint8_t readU4() {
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

// WR# is low for about 360 ns on a 4.77 MHz host. Dedicated GPIO reads it
// and CS# together in one CPU cycle, unlike the GPIO registers on the APB.
struct FastBus {
    static constexpr uint32_t startLimit = 5000 * (F_CPU / 1000000);
    static constexpr uint32_t gapLimit = 100 * (F_CPU / 1000000);
    const uint32_t lines;
    inline __attribute__((always_inline)) bool strobe() const {
        return !(cpu_ll_read_dedic_gpio_in() & lines);
    }
    inline __attribute__((always_inline)) uint8_t data() const { return readU4(); }
    inline __attribute__((always_inline)) uint32_t clock() const { return cpu_ll_get_cycle_count(); }
};
uint32_t strobeLines;

// The inputs belong to the core that creates them, here the one of loop().
void beginStrobes() {
    const int pins[] = {writeN, selectN};
    dedic_gpio_bundle_config_t c = {};
    c.gpio_array = pins;
    c.array_size = 2;
    c.flags.in_en = 1;
    dedic_gpio_bundle_handle_t bundle;
    ESP_ERROR_CHECK(dedic_gpio_new_bundle(&c, &bundle));
    ESP_ERROR_CHECK(dedic_gpio_get_in_mask(bundle, &strobeLines));
}

enum class Rect { Busy, Rejected, Received };

// Up to 1.4 ms at 4.77 MHz with interrupts off on this core. The radio
// and its tasks run on the other one.
IRAM_ATTR __attribute__((noinline)) Rect receiveRect(RectPacket &rect, uint8_t start, bool vga) {
    static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
    FastBus bus = {strobeLines};
    Rect result = Rect::Busy;
    portENTER_CRITICAL(&lock);
    if (loadU8(RectPacket::started))
        result = rect.receive(bus, start, vga) ? Rect::Received : Rect::Rejected;
    portEXIT_CRITICAL(&lock);
    return result;
}

// The updater keeps F6 status alive without a keyboard or a video session.
void otaStatus(const network::Status &status) {
    static uint8_t previous = 0;
    if (!busReady()) return;
    uint8_t cmd = readU4();
    if (disk.active() || cmd == 0xF6) {
        uint8_t reply;
        if (cmd != readU4()) return;
        if (disk.respond(cmd, millis(), reply, &status)) {
            if (cmd != previous && loadU8(reply)) {
                disk.latched();
                previous = cmd;
            }
            return;
        }
    }
    // Optional rev 1 mirror. The BIOS reads status independently above.
    static uint8_t shown = 0;
    if (shown != status.state) {
        shown = status.state;
        drawOtaPanel(tft::screen, status, millis());
    }
    tft::step();
}

void pollMailbox() {
    // U4 retains OUT until the next command. U8 retains our reply, so
    // duplicate reads and repeated OUTs cannot dequeue an extra character.
    static uint8_t previous = 0;
    static uint32_t lastPoll = 0;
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
                ota::restartIfPrepared();
                previous = cmd;
                lastPoll = millis();
            }
            return;
        }
    }
    if (armed && video && !debugger.active && cmd != previous && tft::graphics.rectReady(cmd)) {
        static RectPacket rect;
        const Rect result = receiveRect(rect, cmd, tft::graphics.vga);
        if (result == Rect::Busy) return;
        const bool ok = result == Rect::Received;
        // The next keyboard poll is 60h, as after EFh of a burst. Sample U4
        // before the reply, which lets the host start the next packet.
        previous = ok ? RectPacket::commit : readU4();
        while (!loadU8(ok ? RectPacket::accepted : RectPacket::rejected))
            if (inhibited()) return;
        lastPoll = millis();
        if (ok) tft::graphics.writeRect(rect, lastPoll);
        return;
    }
    // Burst payloads can look like keyboard or video strobes.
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
    if (cmd == previous) {
        if (cmd == irqWait) {
            const uint8_t key = keyboard::peek();
            if (debugger.requested || key == keyboard::Overflow || key > irqOffer) tft::setIrq(true);
        }
        return;
    }
    bool start = (cmd == 0xF1 || cmd == 0xF5) && previous == 0xF0;
    const bool irqCommand = armed && !debugger.active &&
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
        reply = cmd == 0xF5 ? 0xD5 : 0xC2;
    } else if (irqCommand) {
        reply = cmd == irqProbe ? 0xD7 : 0xD9;
    } else if (high || low) {
        reply = high ? 0x7F : 0xD5;
        if (low && previous == 0xE4 && cmd == 0x9D && tft::graphics.active)
            reply = 0xA0 | keyboard::controls(tft::graphics.vga);
    } else if (armed && debugger.canPoll() && cmd >= 0x60 &&
               cmd <= 0x61 && (cmd & 1) == bit) {
        key = debugger.requested ? keyboard::debugKey : keyboard::peek();
        // Offer IRQ support even before a keyboard connects.
        if (!debugger.active && key <= keyboard::Disconnected) key = irqOffer;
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
        video = cmd == 0xF5;
        keyboard::capture(true);
        armed = true;
    } else if (irqCommand) {
        if (cmd == irqProbe) tft::setIrq(true);
    } else if (high || low) {
        if (low && previous == 0xE4 && cmd == 0x9A) debugger.enabled = true;
        else if (low) tft::accept(previous, cmd, millis());
    } else if (armed) {
        // Never pop a key that arrived between an idle peek and the latch.
        if (debugger.active) debugger.keyLatched(key, tft::screen);
        if (!debugger.requested && key != irqOffer) keyboard::consume(key);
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
    beginStrobes();
    for (auto pin : outputPins) {
        if (pin == sharedMiso) configure(bitOf(pin), GPIO_MODE_INPUT);
        else holdLow(pin);
    }
    // Neither the native USB port nor the U2 shift clock is a console.
    esp_log_level_set("*", ESP_LOG_NONE);
    ota::bootIfRequested(otaStatus);
    keyboard::begin();
    network::begin();
}

void loop() {
    pollMailbox();
    if (!disk.active()) network::poll();
    // The BIOS enables the debugger once an OS runs.
    static uint32_t repeated = 0;
    if (const uint32_t now = millis(); now != repeated)
        keyboard::repeat(repeated = now, debugger.enabled, tft::graphics.active);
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
        if (tft::graphics.receiving()) return;
        static uint32_t lastCheck;
        if (millis() - lastCheck >= 50) {
            lastCheck = millis();
            keyboard::Banner banner;
            if (keyboard::readBanner(banner)) {
                tft::screen.banner(banner);
                tft::graphics.banner(banner);
            }
        }
        tft::step(debugger.active);
    }
}
