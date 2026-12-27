#pragma once
#include "esp_hidh.h"
#include "esp_hidh_gattc.h"

namespace hid_input {
// One BLE peer. The keyboard task owns open() and enable(). The HID open
// callback supplies the parsed report metadata before publishing connected.
bool begin();
bool open(esp_bd_addr_t address, uint8_t type);
void remember(const esp_hid_report_item_t &item);

int enable(esp_bd_addr_t address, bool boot);
bool hasBoot();
} // namespace hid_input
