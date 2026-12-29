#pragma once
#include "network.h"
#include "text_screen.h"

// Rev 1 loses the F5 video session when the ESP32 boots the updater.
// Draw the same status record that programs read through INT 60h.
inline void drawOtaPanel(TextScreen &s, const network::Status &status, uint32_t now) {
    static constexpr uint8_t text = 0x70, value = 0x71, error = 0x74, rule = 0x78, bar = 0x1F;
    static constexpr uint8_t active = 0x1E, passed = 0x2F, alert = 0x4F;
    const char *message, *badge = " BUSY ";
    uint8_t color = active;
    switch (status.state) {
    case network::OtaStarting: message = "Connecting to Wi-Fi..."; break;
    case network::OtaLan:
    case network::OtaAP:       message = "Ready for upload"; badge = " READY "; break;
    case network::OtaWriting:  message = "Writing firmware..."; break;
    case network::OtaFailed:   message = "OTA startup failed"; badge = " ERROR "; color = alert; break;
    case network::OtaDone:     message = "Update complete"; badge = " DONE "; color = passed; break;
    case network::OtaExpired:  message = "Update timed out"; badge = " ERROR "; color = alert; break;
    default: return;
    }
    auto pair = [&](int row, const char *name, const char *data) {
        s.label(1, row, text, name);
        s.label(s.cols - 1 - strlen(data), row, value, data);
    };
    s.clear();
    s.attr = text;
    s.accept(0xE4, 0x97, now); // hide cursor
    s.accept(0xE4, 0x9B, now); // fill with the text attribute
    s.label(0, 0, bar, " OTA UPDATE                             ");
    s.label(s.cols - strlen(badge), 0, color, badge);
    pair(2, "Status", message);
    if (status.state == network::OtaLan || status.state == network::OtaAP) {
        const bool fallback = status.state == network::OtaAP;
        pair(4, "IP address", status.address);
        pair(6, fallback ? "Network" : "Host", fallback ? "Fallback AP" : "smart-io.local");
        s.label(1, 9, text, "UPLOAD WITHIN 5 MINUTES");
        for (int x = 25; x < s.cols - 1; ++x) s.label(x, 9, rule, "\xC4");
        if (fallback) {
            s.label(1, 10, text, "Get the AP password, then connect");
            s.label(1, 11, value, "make smart-io-ap");
            s.label(1, 13, value, "SMART_IO_HOST=192.168.4.1 \\");
        }
        s.label(1, fallback ? 14 : 11, value, "make smart-io-ota");
    }
    if (status.state >= network::OtaFailed) s.label(1, 22, text, "Restarting Smart IO...");
    else s.label(1, 22, error, "Keep power on.");
    s.label(0, s.rows - 1, bar, "                                        ");
}
