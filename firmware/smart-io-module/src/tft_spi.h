#pragma once
#include "spi_bus.h"
#include "text_screen.h"

#ifdef ARDUINO_ARCH_ESP32
#include "driver/spi_master.h"
#include "esp_rom_gpio.h"
#include "soc/gpio_sig_map.h"
#endif

namespace tft {
// SCK and MOSI also drive U8. Route them to SPI2 only while drawing a
// row. The software SD driver and mailbox always see ordinary GPIOs.
// There is no hardware CS and no connection to the shared MISO pin.
class RowSPI {
public:
    static constexpr int rowBytes = TextScreen::cols * 8 * 8 * 2;
    bool available = false;

#ifdef ARDUINO_ARCH_ESP32
    void init() {
        spi_bus_config_t bus = {};
        bus.sclk_io_num = clockPin;
        bus.mosi_io_num = mosi;
        bus.miso_io_num = bus.quadwp_io_num = bus.quadhd_io_num = -1;
        bus.data4_io_num = bus.data5_io_num = bus.data6_io_num = bus.data7_io_num = -1;
        bus.flags = SPICOMMON_BUSFLAG_GPIO_PINS;
        bus.max_transfer_sz = rowBytes;
        spi_device_interface_config_t dev = {};
        dev.clock_speed_hz = 10000000;
        dev.spics_io_num = -1;
        dev.queue_size = 1;
        dev.flags = SPI_DEVICE_HALFDUPLEX;
        if (spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO) == ESP_OK) {
            available = spi_bus_add_device(SPI2_HOST, &dev, &device) == ESP_OK;
            if (!available) spi_bus_free(SPI2_HOST);
        }
        // spi_bus_free resets its pins. Restore U8 output capability even
        // on the fallback path before the next mailbox or SD operation.
        gpio_set_direction(clockPin, GPIO_MODE_OUTPUT);
        gpio_set_direction(mosi, GPIO_MODE_OUTPUT);
        detach();
    }

    void attach() {
        esp_rom_gpio_connect_out_signal(mosi, FSPID_OUT_IDX, false, false);
        esp_rom_gpio_connect_out_signal(clockPin, FSPICLK_OUT_IDX, false, false);
    }

    void detach() {
        gpio_set_level(clockPin, 0);
        esp_rom_gpio_connect_out_signal(clockPin, SIG_GPIO_OUT_IDX, false, false);
        esp_rom_gpio_connect_out_signal(mosi, SIG_GPIO_OUT_IDX, false, false);
    }

    bool send(const uint8_t *data, unsigned len) {
        spi_transaction_t tx = {};
        tx.length = len * 8;
        if (len <= sizeof tx.tx_data) {
            tx.flags = SPI_TRANS_USE_TXDATA;
            memcpy(tx.tx_data, data, len);
        } else {
            tx.tx_buffer = data;
        }
        return spi_device_polling_transmit(device, &tx) == ESP_OK;
    }
private:
    spi_device_handle_t device = nullptr;
#else
    void init() {}
    void attach() {}
    void detach() {}
    bool send(const uint8_t *, unsigned) { return false; }
#endif
};
} // namespace tft
