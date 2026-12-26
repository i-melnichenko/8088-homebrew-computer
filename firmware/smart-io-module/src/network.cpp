#include "network.h"
#include "ota.h"
#include "rtc.h"
#include <Arduino.h>
#include <WiFi.h>
#include <atomic>
#include <esp_sntp.h>
#include <nvs.h>

namespace {
// The notification runs on the TCP/IP task. Keep the system clock usable
// after a disconnect, but never publish the power-on epoch as a real date.
std::atomic<bool> synchronizedClock{false};

void startClock() {
    sntp_set_time_sync_notification_cb([](struct timeval *) { synchronizedClock = true; });
    configTzTime("UTC0", "time.cloudflare.com", "time.google.com", "pool.ntp.org");
}
}

namespace network {
namespace {
namespace defaults {
#include "../.ota/config.h"
}
State state = Offline;
Profile pending = {};
Catalog catalog = {};
uint32_t started;
bool saveOnConnect;

// One NVS blob keeps SSID and password together. A saved empty profile
// suppresses the build-time defaults even across OTA firmware changes.
bool save(const Profile &profile) {
    nvs_handle_t handle;
    if (nvs_open("smart-wifi", NVS_READWRITE, &handle) != ESP_OK) return false;
    bool ok = nvs_set_blob(handle, "station", &profile, sizeof profile) == ESP_OK &&
              nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    return ok;
}

void disconnect() {
    pending = {};
    WiFi.disconnect(true, true);
    state = Offline;
}

void station() {
    WiFi.persistent(false);
    WiFi.setAutoReconnect(false);
}

void connectProfile(const Profile &target, bool persist) {
    // A previous IP must never validate an untested replacement password.
    disconnect();
    pending = target;
    saveOnConnect = persist;
    started = millis();
    state = Connecting;
    if (!WiFi.mode(WIFI_STA)) {
        pending = {};
        state = JoinFailed;
    } else {
        WiFi.begin(pending.ssid, pending.password);
    }
}
} // namespace

bool load(Profile &profile) {
    profile = {};
    nvs_handle_t handle;
    esp_err_t err = nvs_open("smart-wifi", NVS_READONLY, &handle);
    if (err == ESP_OK) {
        size_t length = sizeof profile;
        err = nvs_get_blob(handle, "station", &profile, &length);
        nvs_close(handle);
        if (err == ESP_OK)
            return length == sizeof profile && (!profile.ssid[0] || profile.valid());
    }
    if (err != ESP_ERR_NVS_NOT_FOUND) return false;
    if (sizeof defaults::ssid > sizeof profile.ssid ||
        sizeof defaults::wifi_password > sizeof profile.password) return false;
    memcpy(profile.ssid, defaults::ssid, sizeof defaults::ssid);
    memcpy(profile.password, defaults::wifi_password, sizeof defaults::wifi_password);
    return true;
}

void begin() {
    Profile target;
    if (!load(target) || !target.valid()) return;
    station();
    connectProfile(target, false);
}

bool submit(const Command &cmd) {
    if (cmd.action == Update) return ota::prepare();
    if (state == Scanning) return false;
    station();
    if (cmd.action == Disconnect || cmd.action == Forget) {
        disconnect();
        if (cmd.action == Forget && !save({})) state = SaveFailed;
        return true;
    }
    if (state == Connecting) return cmd.action == Connect && !saveOnConnect;
    if (cmd.action == Scan) {
        catalog = {};
        state = WiFi.scanNetworks(true) == WIFI_SCAN_RUNNING ? Scanning : ScanFailed;
        return true;
    }
    Profile target = cmd.profile;
    if (cmd.action != Join && !load(target)) return false;
    if (!target.ssid[0]) {
        state = NoSaved;
        return true;
    }
    connectProfile(target, cmd.action == Join);
    return true;
}

// The mailbox thread owns the UI state. The radio performs association,
// DHCP and channel scans asynchronously. No SPI or U8 access from callbacks.
void poll() {
    if (state == Scanning) {
        int n = WiFi.scanComplete();
        if (n == WIFI_SCAN_RUNNING) return;
        for (int i = 0; i < n && catalog.count < 12; ++i)
            catalog.add(WiFi.SSID(i).c_str(), WiFi.encryptionType(i) != WIFI_AUTH_OPEN);
        WiFi.scanDelete();
        state = n < 0 ? ScanFailed : catalog.count ? Results : NoNetworks;
    } else if (state == Connecting) {
        if (WiFi.status() == WL_CONNECTED && WiFi.SSID() == pending.ssid &&
            uint32_t(WiFi.localIP()) != 0) {
            state = saveOnConnect && !save(pending) ? SaveFailed : Connected;
            pending = {};
            startClock();
        } else if (millis() - started >= 20000) {
            disconnect();
            state = JoinFailed;
        }
    }
}

bool readStatus(uint8_t *dst) {
    Status s = {};
    const bool online = WiFi.status() == WL_CONNECTED;
    if (state == Connected || state == Offline) state = online ? Connected : Offline;
    s.state = state;
    if (state == Connecting) strcpy(s.ssid, pending.ssid);
    else if (online) {
        WiFi.SSID().toCharArray(s.ssid, sizeof s.ssid);
        WiFi.localIP().toString().toCharArray(s.address, sizeof s.address);
        snprintf(s.signal, sizeof s.signal, "%d dBm", int(WiFi.RSSI()));
    } else {
        Profile saved;
        if (!load(saved)) return false;
        strcpy(s.ssid, saved.ssid);
    }
    memcpy(dst, &s, sizeof s);
    if (state >= ScanFailed) state = Offline;
    return true;
}

bool readCatalog(uint8_t *dst) {
    if (state != Results) return false;
    memcpy(dst, &catalog, sizeof catalog);
    state = Offline;
    return true;
}
} // namespace network

rtc::State rtc::read(uint8_t *dst) {
    if (!synchronizedClock)
        return network::state == network::Connecting || WiFi.status() == WL_CONNECTED
               ? Pending : Unavailable;
    struct timeval now;
    return gettimeofday(&now, nullptr) == 0 && encode(dst, now.tv_sec, now.tv_usec)
           ? Ready : Unavailable;
}
