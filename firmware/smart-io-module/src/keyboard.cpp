#include <Arduino.h>
#include <Preferences.h>
#include <atomic>
#include "esp_bt_main.h"
#include "esp_gap_ble_api.h"
#include "esp_timer.h"
#include "ble_pairing.h"
#include "hid_input.h"
#include "keyboard_input.h"

namespace keyboard {
namespace {
Input input;
portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
struct Guard {
    Guard() { portENTER_CRITICAL(&lock); }
    ~Guard() { portEXIT_CRITICAL(&lock); }
};

QueueHandle_t banners;
SemaphoreHandle_t scanDone;
ble::Scan scan{};
bool scanOK;
ble::Candidate target{};
bool bondedPeer;
enum class Link { Closed, Opening, Open };
enum class Auth { Pending, Accepted, Rejected };
std::atomic<Link> link{Link::Closed};
std::atomic<Auth> auth{Auth::Pending};
std::atomic<bool> passkey{false}, received{false};
bool keyboardHid;

void show(const char *message, uint32_t duration = 3000) {
    Banner banner{};
    snprintf(banner.title, sizeof banner.title, "BLE  %s", target.name[0] ? target.name : "Keyboard");
    snprintf(banner.message, sizeof banner.message, "%s", message);
    banner.started = millis();
    banner.duration = duration;
    xQueueOverwrite(banners, &banner);
}

void success(const char *message, uint32_t duration) {
    auto badge = Banner::success(message, millis(), duration);
    xQueueOverwrite(banners, &badge);
}

// Only GAP writes the scan results between start_scanning and scanDone.
void consider(esp_ble_gap_cb_param_t *param) {
    const auto &r = param->scan_rst;
    ble::Candidate c{};
    memcpy(c.peer.address, r.bda, 6);
    c.peer.type = r.ble_addr_type;
    c.rssi = r.rssi;
    c.decode(r.ble_adv, r.adv_data_len);
    c.decode(r.ble_adv + r.adv_data_len, r.scan_rsp_len);
    scan.consider(c);
}

bool expected(const uint8_t *address) {
    return link != Link::Closed && !memcmp(address, target.peer.address, 6);
}

void gap(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *p) {
    switch (event) {
    case ESP_GAP_BLE_SCAN_PARAM_SET_COMPLETE_EVT:
        scanOK = p->scan_param_cmpl.status == ESP_BT_STATUS_SUCCESS;
        xSemaphoreGive(scanDone);
        break;
    case ESP_GAP_BLE_SCAN_START_COMPLETE_EVT:
        scanOK = p->scan_start_cmpl.status == ESP_BT_STATUS_SUCCESS;
        if (!scanOK) xSemaphoreGive(scanDone);
        break;
    case ESP_GAP_BLE_SCAN_RESULT_EVT:
        if (p->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_RES_EVT) consider(p);
        if (p->scan_rst.search_evt == ESP_GAP_SEARCH_INQ_CMPL_EVT) xSemaphoreGive(scanDone);
        break;
    case ESP_GAP_BLE_SEC_REQ_EVT: {
        auto addr = p->ble_security.ble_req.bd_addr;
        esp_ble_gap_security_rsp(addr, expected(addr));
        break;
    }
    case ESP_GAP_BLE_PASSKEY_NOTIF_EVT: {
        const auto &key = p->ble_security.key_notif;
        if (!expected(key.bd_addr)) break;
        char prompt[41];
        snprintf(prompt, sizeof prompt, "Type %06lu and press Enter", (unsigned long)key.passkey);
        passkey = true;
        show(prompt, 60000);
        break;
    }
    case ESP_GAP_BLE_AUTH_CMPL_EVT: {
        auto &a = p->ble_security.auth_cmpl;
        if (!expected(a.bd_addr)) break;
        if (ble::authorized(a.success, bondedPeer, passkey, a.auth_mode & ESP_LE_AUTH_REQ_MITM)) {
            auth = Auth::Accepted;
            if (passkey) show("Checking keyboard...");
        } else {
            auth = Auth::Rejected;
            if (passkey) show("Pairing failed. Try again.");
            esp_ble_gap_disconnect(a.bd_addr);
            // Do not keep a silent Just Works bond from a nearby HID device.
            if (a.success && !bondedPeer) esp_ble_remove_bond_device(a.bd_addr);
        }
        break;
    }
    default: break;
    }
}

// A HID advertisement alone can also be a mouse or a gamepad. Verify the
// opened device before remembering it, including composite keyboards.
bool hasKeyboardInput(esp_hidh_dev_t *dev) {
    size_t n = 0;
    esp_hid_report_item_t *reports = nullptr;
    bool keyboard = esp_hidh_dev_usage_get(dev) == ESP_HID_USAGE_KEYBOARD;
    if (esp_hidh_dev_reports_get(dev, &n, &reports) == ESP_OK) {
        for (size_t i = 0; i < n; ++i) {
            if (reports[i].report_type == ESP_HID_REPORT_TYPE_INPUT &&
                reports[i].usage == ESP_HID_USAGE_KEYBOARD) {
                keyboard = true;
                hid_input::remember(reports[i]);
            }
        }
        free(reports);
    }
    return keyboard;
}

void hid(void *, esp_event_base_t, int32_t event, void *data) {
    auto &p = *static_cast<esp_hidh_event_data_t *>(data);
    if (event == ESP_HIDH_OPEN_EVENT) {
        if (p.open.status != ESP_OK || !p.open.dev) {
            link = Link::Closed;
            return;
        }
        keyboardHid = hasKeyboardInput(p.open.dev);
        if (auth == Auth::Pending && !passkey)
            esp_ble_set_encryption(target.peer.address,
                                   bondedPeer ? ESP_BLE_SEC_ENCRYPT : ESP_BLE_SEC_ENCRYPT_MITM);
        link = Link::Open;
    } else if (event == ESP_HIDH_CLOSE_EVENT) {
        if (passkey && auth == Auth::Pending) show("Pairing interrupted. Try again.");
        Guard guard;
        input.reset(Disconnected);
        link = Link::Closed;
    } else if (event == ESP_HIDH_INPUT_EVENT && link == Link::Open &&
               auth == Auth::Accepted && p.input.usage == ESP_HID_USAGE_KEYBOARD) {
        Guard guard;
        if (input.report(p.input.data, p.input.length, millis())) received = true;
    }
}

bool bonded(const ble::Peer &peer) {
    esp_ble_bond_dev_t devices[CONFIG_BT_SMP_MAX_BONDS];
    int count = CONFIG_BT_SMP_MAX_BONDS;
    if (esp_ble_get_bond_device_list(&count, devices) == ESP_OK)
        for (int i = 0; i < count; ++i)
            if (!memcmp(devices[i].bd_addr, peer.address, 6)) return true;
    return false;
}

// Discovery and CCCD writes can block. Keep them off the 8088 mailbox task
// and off the HID event loop which completes the open and delivers reports.
void connect(Preferences &prefs) {
    target = scan.best;
    auto &peer = target.peer;
    bondedPeer = scan.hasSaved && scan.saved.same(peer) && bonded(peer);
    auth = Auth::Pending;
    passkey = received = false;
    link = Link::Opening;
    if (!hid_input::open(peer.address, peer.type)) {
        link = Link::Closed;
        if (passkey) show("Connection failed. Try again.");
        return;
    }
    uint32_t started = millis();
    while (link != Link::Closed && (link == Link::Opening || auth != Auth::Accepted)) {
        if (auth == Auth::Rejected || millis() - started >= 60000) {
            esp_ble_gap_disconnect(peer.address);
            return;
        }
        delay(50);
    }
    if (link != Link::Open) return;
    {
        Guard guard;
        if (link == Link::Open && !received) input.reset(Ready);
    }

    int status = hid_input::enable(peer.address, false);
    bool tryBoot = hid_input::hasBoot() && status != ESP_ERR_TIMEOUT;
    if (status && tryBoot && link == Link::Open) {
        status = hid_input::enable(peer.address, true);
        tryBoot = false;
    }
    if (link != Link::Open) return;
    bool remember = !bondedPeer || passkey;
    if (!received && (status || !keyboardHid)) show("Press Shift to test keyboard", 12000);
    else if (!remember) success("Keyboard connected", 1800);
    started = millis();
    while (link == Link::Open && auth == Auth::Accepted) {
        if (remember && (received || (keyboardHid && !status))) {
            remember = false;
            if (prefs.putBytes("peer", &peer, sizeof peer) == sizeof peer) {
                scan.saved = peer;
                scan.hasSaved = true;
                success("Keyboard saved", 3000);
            } else show("Connected. Cannot save keyboard.");
        }
        if (!received && millis() - started >= 12000) {
            if (tryBoot && (status || passkey || !keyboardHid)) {
                status = hid_input::enable(peer.address, true);
                tryBoot = false;
                started = millis();
            } else if (!keyboardHid) {
                show("No keyboard input found");
                esp_ble_gap_disconnect(peer.address);
                return;
            }
        }
        delay(100);
    }
}

void run(void *) {
    Preferences prefs;
    if (prefs.begin("smart-kbd", false)) {
        scan.hasSaved = prefs.getBytesLength("peer") == sizeof scan.saved &&
                        prefs.getBytes("peer", &scan.saved, sizeof scan.saved) == sizeof scan.saved;
    }
    esp_ble_scan_params_t params{};
    params.scan_type = BLE_SCAN_TYPE_ACTIVE;
    params.own_addr_type = BLE_ADDR_TYPE_PUBLIC;
    params.scan_interval = 0x80;
    params.scan_window = 0x50;
    if (esp_ble_gap_set_scan_params(&params) != ESP_OK ||
        !xSemaphoreTake(scanDone, pdMS_TO_TICKS(3000)) || !scanOK) {
        show("Scan setup failed");
        prefs.end();
        vTaskDelete(nullptr);
        return;
    }
    const int64_t started = esp_timer_get_time();
    if (!scan.hasSaved) show("Put keyboard in pairing mode", 10000);
    for (;;) {
        delay(250);
        if (link != Link::Closed) continue;
        scan.pairing = ble::pairingWindow(scan.hasSaved, (esp_timer_get_time() - started) / 1000);
        if (!scan.hasSaved && !scan.pairing) {
            show("Restart Smart IO to pair");
            prefs.end();
            vTaskDelete(nullptr);
            return;
        }
        scan.priority = 0;
        if (esp_ble_gap_start_scanning(2) != ESP_OK) continue;
        xSemaphoreTake(scanDone, portMAX_DELAY);
        if (scanOK && scan.priority) connect(prefs);
    }
}
} // namespace

bool readBanner(Banner &banner) {
    return banners && xQueueReceive(banners, &banner, 0);
}

void begin() {
    banners = xQueueCreate(1, sizeof(Banner));
    scanDone = xSemaphoreCreateBinary();
    ESP_ERROR_CHECK(banners && scanDone && btStart() ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(esp_bluedroid_init());
    ESP_ERROR_CHECK(esp_bluedroid_enable());
    ESP_ERROR_CHECK(esp_ble_gap_register_callback(gap));
    ESP_ERROR_CHECK(hid_input::begin() ? ESP_OK : ESP_FAIL);
    uint8_t auth = ESP_LE_AUTH_REQ_SC_MITM_BOND, io = ESP_IO_CAP_OUT;
    uint8_t mask = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
    ESP_ERROR_CHECK(esp_ble_gap_set_security_param(ESP_BLE_SM_AUTHEN_REQ_MODE, &auth, 1));
    ESP_ERROR_CHECK(esp_ble_gap_set_security_param(ESP_BLE_SM_IOCAP_MODE, &io, 1));
    ESP_ERROR_CHECK(esp_ble_gap_set_security_param(ESP_BLE_SM_SET_INIT_KEY, &mask, 1));
    ESP_ERROR_CHECK(esp_ble_gap_set_security_param(ESP_BLE_SM_SET_RSP_KEY, &mask, 1));
    esp_hidh_config_t config{};
    config.callback = hid;
    config.event_stack_size = 5120;
    ESP_ERROR_CHECK(esp_hidh_init(&config));
    ESP_ERROR_CHECK(xTaskCreate(run, "keyboard", 8192, nullptr, 2, nullptr) == pdPASS ? ESP_OK : ESP_FAIL);
}

bool takeBreak() {
    Guard guard;
    bool result = input.breakPending;
    input.breakPending = false;
    return result;
}

bool takeFpsToggle() {
    Guard guard;
    bool result = input.fpsPending;
    input.fpsPending = false;
    return result;
}

uint8_t controls(bool shiftAction) { Guard guard; return input.controls(shiftAction); }
void repeat(uint32_t now, bool osRunning, bool graphics) {
    Guard guard;
    input.repeat(now, osRunning, graphics);
}
void debugInput(bool on) { Guard guard; input.debugInput(on); }
void capture(bool on) { Guard guard; input.capture(on); }
uint8_t peek() { Guard guard; return input.peek(); }
void consume(uint8_t reply) { Guard guard; input.consume(reply); }
} // namespace keyboard
