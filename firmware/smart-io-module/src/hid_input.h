#pragma once
#include "esp_hidh.h"
#include "esp_hidh_gattc.h"

namespace hid_input {
// One BLE peer. The keyboard task owns open() and enable(). The HID open
// callback supplies the parsed report metadata before publishing connected.
void begin();
bool open(esp_bd_addr_t address, uint8_t type);
void remember(const esp_hid_report_item_t &item);

struct Result {
    const char *step;
    int status;
    uint16_t handle;
};
Result enable(esp_bd_addr_t address, bool boot);
bool hasBoot();
void resetNotifications();
unsigned notifications();
}
