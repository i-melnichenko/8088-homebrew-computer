#include <Arduino.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include <atomic>
#include "esp_https_server.h"
#include "esp_ota_ops.h"
#include "mbedtls/sha256.h"
#include "ota.h"

namespace ota {
namespace {
namespace local {
#include "../.ota/config.h"
}

constexpr uint32_t window = 300000;
std::atomic<bool> writing{false}, done{false};

bool authorized(httpd_req_t *req) {
    char token[sizeof local::token];
    if (httpd_req_get_hdr_value_str(req, "X-SmartIO-Token", token, sizeof token) != ESP_OK ||
        strlen(token) != sizeof token - 1) return false;
    uint8_t different = 0;
    for (size_t i = 0; i < sizeof token - 1; ++i) different |= token[i] ^ local::token[i];
    return different == 0;
}

esp_err_t reject(httpd_req_t *req) {
    httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Request rejected");
    return ESP_FAIL; // close rather than consuming an untrusted request body
}

esp_err_t status(httpd_req_t *req) {
    if (!authorized(req)) return reject(req);
    return httpd_resp_sendstr(req, "Smart IO ready");
}

esp_err_t upload(httpd_req_t *req) {
    const esp_partition_t *next = esp_ota_get_next_update_partition(nullptr);
    char expected[65];
    if (done || !authorized(req) || !next || !req->content_len || req->content_len > next->size ||
        httpd_req_get_hdr_value_str(req, "X-SHA256", expected, sizeof expected) != ESP_OK ||
        strlen(expected) != 64) return reject(req);

    writing = true;
    esp_ota_handle_t handle;
    esp_err_t err = esp_ota_begin(next, OTA_WITH_SEQUENTIAL_WRITES, &handle);
    if (err == ESP_OK) {
        mbedtls_sha256_context sha;
        mbedtls_sha256_init(&sha);
        err = mbedtls_sha256_starts_ret(&sha, 0);
        char chunk[2048];
        uint32_t start = millis();
        size_t left = req->content_len;
        while (err == ESP_OK && left) {
            int n = httpd_req_recv(req, chunk, std::min(left, sizeof chunk));
            if (n <= 0 || millis() - start > 120000) {
                err = ESP_FAIL;
                break;
            }
            err = mbedtls_sha256_update_ret(&sha, reinterpret_cast<uint8_t *>(chunk), n);
            if (err == ESP_OK) err = esp_ota_write(handle, chunk, n);
            left -= n;
        }
        uint8_t hash[32];
        if (err == ESP_OK) err = mbedtls_sha256_finish_ret(&sha, hash);
        mbedtls_sha256_free(&sha);
        if (err == ESP_OK) {
            char actual[65];
            for (unsigned i = 0; i < sizeof hash; ++i)
                snprintf(actual + 2*i, 3, "%02x", hash[i]);
            if (strcmp(actual, expected)) err = ESP_FAIL;
        }
        if (err == ESP_OK) err = esp_ota_end(handle);
        else esp_ota_abort(handle);
        if (err == ESP_OK) err = esp_ota_set_boot_partition(next);
    }
    if (err != ESP_OK) {
        writing = false;
        Serial.printf("OTA rejected %d\n", err);
        return reject(req);
    }
    esp_err_t result = httpd_resp_sendstr(req, "OK");
    done = true;
    writing = false;
    return result;
}

bool serve(StatusPoll poll) {
    WiFi.persistent(false);
    if (local::ssid[0]) {
        WiFi.mode(WIFI_STA);
        WiFi.setHostname("smart-io");
        WiFi.begin(local::ssid, local::wifi_password);
        uint32_t start = millis();
        while (WiFi.status() != WL_CONNECTED && millis()-start < 20000) delay(100);
    }
    bool fallback = WiFi.status() != WL_CONNECTED;
    if (fallback) {
        WiFi.mode(WIFI_AP);
        if (!WiFi.softAP(local::ap, local::password, 1, false, 1)) return false;
    }
    if (MDNS.begin("smart-io")) MDNS.addService("https", "tcp", 443);
    httpd_ssl_config_t config = HTTPD_SSL_CONFIG_DEFAULT();
    config.httpd.max_open_sockets = 2;
    config.httpd.stack_size = 14336;
    config.cacert_pem = reinterpret_cast<const uint8_t *>(local::cert);
    config.cacert_len = sizeof local::cert;
    config.prvtkey_pem = reinterpret_cast<const uint8_t *>(local::key);
    config.prvtkey_len = sizeof local::key;
    httpd_handle_t server;
    if (httpd_ssl_start(&server, &config) != ESP_OK) return false;
    httpd_uri_t info = {};
    info.uri = "/status";
    info.method = HTTP_GET;
    info.handler = status;
    httpd_uri_t update = {};
    update.uri = "/update";
    update.method = HTTP_POST;
    update.handler = upload;
    if (httpd_register_uri_handler(server, &info) != ESP_OK ||
        httpd_register_uri_handler(server, &update) != ESP_OK) return false;
    uint32_t start = millis(), last = start - 1000;
    IPAddress address = fallback ? WiFi.softAPIP() : WiFi.localIP();
    uint8_t ip[] = {address[0], address[1], address[2], address[3]};
    while (!done && (writing || millis()-start < window)) {
        if (!writing) {
            poll(ip, fallback);
            if (Serial && millis()-last >= 1000) {
                last = millis();
                Serial.printf("OTA %s %s smart-io.local\n", fallback ? local::ap : "LAN",
                              address.toString().c_str());
            }
        }
        delay(2);
    }
    return true;
}
} // namespace

// Start with a clean heap and without BLE. Clear the one-shot request before
// starting Wi-Fi so a power cycle always leaves the updater after it starts.
void bootIfRequested(StatusPoll poll) {
    Preferences prefs;
    if (!prefs.begin("smart-ota", false)) return;
    bool requested = prefs.getBool("once", false);
    if (requested && !prefs.remove("once")) requested = false;
    prefs.end();
    if (!requested) return;
    if (!serve(poll)) Serial.println("OTA startup failed");
    delay(750);
    ESP.restart();
}

void request() {
    Preferences prefs;
    if (!prefs.begin("smart-ota", false) || !prefs.putBool("once", true)) {
        Serial.println("OTA request failed");
        return;
    }
    prefs.end();
    Serial.println("OTA starting. Reopen USB monitor after restart.");
    delay(200);
    ESP.restart();
}

bool command(uint8_t sample) {
    // Ignore repeats. The three-byte request is distinct from KBD polling.
    static uint8_t stage = 0;
    static uint32_t first = 0;
    if (millis() - first > 750) stage = 0;
    if (sample == 0xD9) {
        if (stage != 1) first = millis();
        stage = 1;
    } else if (stage && sample == 0x46) {
        stage = 2;
    } else {
        bool trigger = stage == 2 && sample == 0xBE;
        stage = 0;
        return trigger;
    }
    return false;
}
} // namespace ota
