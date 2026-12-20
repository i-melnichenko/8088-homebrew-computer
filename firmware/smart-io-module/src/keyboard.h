#pragma once
#include <stdint.h>

namespace keyboard {
void begin();
void console(int cmd);
void capture(bool on, bool pairingUI = false);
bool takeBreak();
bool takeFpsToggle();
uint8_t controls(bool shiftAction);
void debugInput(bool on);
// 0 idle, 1 disconnected, 2 overflow, 3 unsupported, 4..CR notice, else ASCII.
uint8_t peek();
void consume(uint8_t reply);
}
