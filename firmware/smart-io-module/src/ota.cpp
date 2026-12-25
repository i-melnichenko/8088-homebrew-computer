#include <Arduino.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include "esp_https_server.h"
#include "esp_ota_ops.h"
#include "mbedtls/sha256.h"
#include "ota.h"

namespace ota {
namespace {
namespace local {
#include "../.ota/config.h"
}

bool prepared = false;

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
    auto &window = *static_cast<UploadWindow *>(req->user_ctx);
    if (!authorized(req) || window.poll(millis()) != UploadWindow::Waiting) return reject(req);
    return httpd_resp_sendstr(req, "Smart IO ready");
}

esp_err_t upload(httpd_req_t *req) {
    auto &window = *static_cast<UploadWindow *>(req->user_ctx);
    const esp_partition_t *next = esp_ota_get_next_update_partition(nullptr);
    char expected[65];
    if (!authorized(req) || !next || !req->content_len || req->content_len > next->size ||
        httpd_req_get_hdr_value_str(req, "X-SHA256", expected, sizeof expected) != ESP_OK ||
        strlen(expected) != 64 || !window.begin(millis())) return reject(req);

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
        window.finish(false);
        return reject(req);
    }
    esp_err_t result = httpd_resp_sendstr(req, "OK");
    window.finish(true);
    return result;
}

network::State serve(StatusPoll poll) {
    network::Status snapshot = {};
    snapshot.state = network::OtaStarting;
    WiFi.persistent(false);
    network::Profile profile;
    if (network::load(profile) && profile.ssid[0]) {
        WiFi.mode(WIFI_STA);
        WiFi.setHostname("smart-io");
        WiFi.begin(profile.ssid, profile.password);
        uint32_t start = millis();
        while (WiFi.status() != WL_CONNECTED && millis()-start < 20000) {
            poll(snapshot);
            delay(3);
        }
    }
    bool fallback = WiFi.status() != WL_CONNECTED;
    if (fallback) {
        WiFi.mode(WIFI_AP);
        if (!WiFi.softAP(local::ap, local::password, 1, false, 1)) return network::OtaFailed;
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
    if (httpd_ssl_start(&server, &config) != ESP_OK) return network::OtaFailed;
    // The server lives through the final status screen until ESP.restart().
    static UploadWindow window(millis());
    httpd_uri_t info = {};
    info.user_ctx = &window;
    info.uri = "/status";
    info.method = HTTP_GET;
    info.handler = status;
    httpd_uri_t update = {};
    update.user_ctx = &window;
    update.uri = "/update";
    update.method = HTTP_POST;
    update.handler = upload;
    if (httpd_register_uri_handler(server, &info) != ESP_OK ||
        httpd_register_uri_handler(server, &update) != ESP_OK) return network::OtaFailed;
    IPAddress address = fallback ? WiFi.softAPIP() : WiFi.localIP();
    address.toString().toCharArray(snapshot.address, sizeof snapshot.address);
    for (;;) {
        auto phase = window.poll(millis());
        if (phase == UploadWindow::Expired) return network::OtaExpired;
        if (phase == UploadWindow::Done) return network::OtaDone;
        bool writing = phase == UploadWindow::Writing;
        snapshot.state = writing ? network::OtaWriting : fallback ? network::OtaAP : network::OtaLan;
        poll(snapshot);
        delay(2);
    }
}
} // namespace

// Start with a clean heap before keyboard setup. Clear the one-shot request before
// starting Wi-Fi so a power cycle always leaves the updater after it starts.
void bootIfRequested(StatusPoll poll) {
    Preferences prefs;
    if (!prefs.begin("smart-ota", false)) return;
    bool requested = prefs.getBool("once", false);
    if (requested && !prefs.remove("once")) requested = false;
    prefs.end();
    if (!requested) return;
    network::Status snapshot = {};
    snapshot.state = serve(poll);
    const bool failed = snapshot.state == network::OtaFailed;
    uint32_t start = millis();
    while (millis() - start < (failed ? 4000u : 1500u)) {
        poll(snapshot);
        delay(3);
    }
    ESP.restart();
}

bool prepare() {
    Preferences prefs;
    if (!prefs.begin("smart-ota", false) || !prefs.putBool("once", true)) {
        return false;
    }
    prefs.end();
    prepared = true;
    return true;
}

void restartIfPrepared() {
    if (!prepared) return;
    delay(200);
    ESP.restart();
}

} // namespace ota
