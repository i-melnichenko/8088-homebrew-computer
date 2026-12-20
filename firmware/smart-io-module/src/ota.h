#pragma once
#include <stdint.h>

namespace ota {
using StatusPoll = void (*)(const uint8_t ip[4], bool fallback);
void bootIfRequested(StatusPoll poll);
void request();
// Input is a stable U4 sample. A single byte never enters update mode.
bool command(uint8_t sample);
}
