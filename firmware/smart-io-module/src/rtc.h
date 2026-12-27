#pragma once
#include <stdint.h>
#include <time.h>

namespace rtc {
constexpr unsigned size = 12;
enum State { Unavailable, Pending, Ready };
State read(uint8_t *dst);

inline uint8_t bcd(unsigned value) {
    return (value / 10) << 4 | (value % 10);
}

// Both INT 1Ah replies and the BDA clock come from the same UTC instant.
inline bool encode(uint8_t *dst, time_t seconds, unsigned micros) {
    struct tm utc;
    if (!gmtime_r(&seconds, &utc) || micros >= 1000000) return false;
    const int year = utc.tm_year + 1900;
    if (year < 1980 || year > 2099) return false;
    dst[0] = bcd(utc.tm_hour);
    dst[1] = bcd(utc.tm_min);
    dst[2] = bcd(utc.tm_sec);
    dst[3] = 0; // UTC, no daylight saving
    dst[4] = bcd(year / 100);
    dst[5] = bcd(year % 100);
    dst[6] = bcd(utc.tm_mon + 1);
    dst[7] = bcd(utc.tm_mday);
    const unsigned ms = ((utc.tm_hour * 60 + utc.tm_min) * 60 + utc.tm_sec) * 1000
                        + micros / 1000;
    const uint32_t ticks = uint64_t(ms) * 0x1800b0 / 86400000;
    for (unsigned i = 0; i < 4; ++i) dst[8+i] = ticks >> (8*i);
    return true;
}
} // namespace rtc
