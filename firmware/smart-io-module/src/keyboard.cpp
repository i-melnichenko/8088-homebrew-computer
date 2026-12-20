#include <Arduino.h>
#include <Preferences.h>
#include <atomic>
#include <cstdarg>
#include "esp_bt_main.h"
#include "esp_gap_ble_api.h"
#include "esp_hidh.h"
#include "hid_input.h"
#include "keyboard.h"
#include "hid_keys.h"

namespace keyboard {
namespace {
struct Peer {
    esp_bd_addr_t address;
    uint8_t type;
};
struct Candidate {
    Peer peer;
    char name[32];
    int rssi;
    bool hid;
};

QueueHandle_t keys;
QueueHandle_t debugKeys;
std::atomic<bool> debugging{false}, breakPending{false};
std::atomic<bool> fpsPending{false};
// Deliver entire lines from GAP/HID tasks. Only the bus loop advances
// the cursor, and only after U8 has actually accepted a byte.
struct Notice { char line[80]; };
QueueHandle_t notices;
std::atomic<bool> pairingUI{false};
Notice current{};
size_t cursor = 0;
SemaphoreHandle_t scanDone;
std::atomic<bool> active{false}, overflow{false}, connected{false}, encrypted{false};
std::atomic<bool> supported{false}, unsupported{false};
std::atomic<bool> keyboardHid{false}, saved{false}, autoConnect{false};
std::atomic<bool> sawOtherInput{false};
enum class InputPath { pending, report, boot, failed };
std::atomic<InputPath> inputPath{InputPath::pending};
std::atomic<const char *> failedStep{"setup"};
std::atomic<int> failedStatus{0};
std::atomic<unsigned> failedHandle{0};
// A BLE connection can outlive many KBD processes. An Esc that closed the
// previous process (or a wake-up key before capture) is not a typing test.
std::atomic<unsigned> captureId{0};
std::atomic<bool> sawText{false};
std::atomic<unsigned> reports{0};
std::atomic<unsigned> presses{0};
std::atomic<int> consoleCmd{-1};
std::atomic<bool> selectable{false};
HidKeys decoder;
std::atomic<uint8_t> heldControls{0};
Peer target{};
Candidate found[9];
unsigned count;
bool scanOK;

void notice(const char *format, ...) {
    Notice msg{};
    msg.line[0] = 4;
    va_list args;
    va_start(args, format);
    vsnprintf(msg.line+1, sizeof(msg.line)-1, format, args);
    va_end(args);
    if (pairingUI) xQueueSend(notices, &msg, 0);
    else if (Serial) Serial.println(msg.line+1);
}

// GAP owns the result list until it signals scanDone. Parse both advertising
// and scan-response records, respecting the length of each AD structure.
void decode(Candidate &c, const uint8_t *p, size_t n) {
    while (n && *p && *p < n) {
        size_t len = p[0] - 1;
        const uint8_t *value = p + 2;
        uint8_t type = p[1];
        if (type == ESP_BLE_AD_TYPE_NAME_CMPL || type == ESP_BLE_AD_TYPE_NAME_SHORT) {
            size_t i = 0;
            for (; i < len && i < sizeof(c.name)-1; ++i)
                c.name[i] = value[i] >= 32 && value[i] <= 126 ? value[i] : '?';
            c.name[i] = 0;
        } else if (type == ESP_BLE_AD_TYPE_APPEARANCE && len == 2) {
            c.hid |= (value[0] | value[1] << 8) == ESP_HID_APPEARANCE_KEYBOARD;
        } else if (type == ESP_BLE_AD_TYPE_16SRV_CMPL || type == ESP_BLE_AD_TYPE_16SRV_PART) {
            for (size_t i = 1; i < len; i += 2)
                c.hid |= value[i-1] == 0x12 && value[i] == 0x18;
        }
        n -= len + 2;
        p += len + 2;
    }
}

bool same(const Peer &a, const Peer &b) {
    // PUBLIC/RANDOM and the corresponding resolved identity have the same
    // low bit. Never choose a different address just because the name matches.
    return (a.type & 1) == (b.type & 1) && !memcmp(a.address, b.address, 6);
}

int rank(const Candidate &c) {
    return c.rssi + (c.hid ? 256 : 0) + (same(c.peer, target) ? 512 : 0);
}

void consider(esp_ble_gap_cb_param_t *param) {
    auto &r = param->scan_rst;
    Candidate c{};
    memcpy(c.peer.address, r.bda, 6);
    c.peer.type = r.ble_addr_type;
    c.rssi = r.rssi;
    decode(c, r.ble_adv, r.adv_data_len);
    decode(c, r.ble_adv + r.adv_data_len, r.scan_rsp_len);
    if (!c.hid && !c.name[0] && !same(c.peer, target)) return;
    unsigned least = 0;
    for (unsigned i = 0; i < count; ++i) {
        if (same(found[i].peer, c.peer)) {
            found[i].hid |= c.hid;
            if (c.name[0]) memcpy(found[i].name, c.name, sizeof c.name);
            return;
        }
        if (rank(found[i]) < rank(found[least])) least = i;
    }
    if (count < 9) found[count++] = c;
    else if (rank(c) > rank(found[least])) found[least] = c;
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
        esp_ble_gap_security_rsp(addr, !memcmp(addr, target.address, 6));
        break;
    }
    case ESP_GAP_BLE_PASSKEY_NOTIF_EVT:
        notice("Type %06lu on the BLE keyboard, then Enter.",
               (unsigned long)p->ble_security.key_notif.passkey);
        break;
    case ESP_GAP_BLE_AUTH_CMPL_EVT: {
        auto &a = p->ble_security.auth_cmpl;
        encrypted = a.success && !memcmp(a.bd_addr, target.address, 6);
        if (encrypted) notice("BLE auth OK.");
        else notice("BLE auth failed (%u). Check pairing mode and rescan.", a.fail_reason);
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
            encrypted = false;
            notice("BLE open failed (%d). Try scanning again.", int(p.open.status));
            return;
        }
        keyboardHid = hasKeyboardInput(p.open.dev);
        if (!keyboardHid) notice("No keyboard descriptor. Waiting for a keyboard report.");
        connected = true;
        if (!encrypted) esp_ble_set_encryption(target.address, ESP_BLE_SEC_ENCRYPT);
    } else if (event == ESP_HIDH_CLOSE_EVENT) {
        connected = false;
        notice("BLE disconnected (%d). %s", p.close.reason,
               autoConnect ? "Reconnecting..." : "Use scan to connect.");
        encrypted = false;
        keyboardHid = sawOtherInput = false;
        inputPath = InputPath::pending;
        sawText = false;
        reports = 0;
        supported = unsupported = false;
        decoder = HidKeys{};
        heldControls = 0;
        xQueueReset(keys);
    } else if (event == ESP_HIDH_INPUT_EVENT && connected && encrypted) {
        auto &in = p.input;
        if (in.usage != ESP_HID_USAGE_KEYBOARD) {
            if (!supported && !sawOtherInput.exchange(true))
                notice("Other HID input usage=%u id=%u bytes=%u", unsigned(in.usage),
                       unsigned(in.report_id), unsigned(in.length));
            return;
        }
        ++reports;
        bool ok = decoder.report(in.data, in.length, [](uint8_t c) {
            ++presses; // USB diagnostics only report counts, never typed text
            if (c == HidKeys::fpsKey) {
                if (active && !debugging) fpsPending = true;
                return;
            }
            if (c == 0x1F) {
                if (active && !debugging) breakPending = true;
                return;
            }
            if (debugging) {
                xQueueSend(debugKeys, &c, 0);
                return;
            }
            if (active && !xQueueSend(keys, &c, 0)) {
                overflow = true;
                return;
            }
            if (c >= 32 && !sawText.exchange(true)) notice("Keyboard input OK");
        }, active && !pairingUI);
        if (ok) {
            heldControls = decoder.controls();
            supported = true;
        }
        else if (!unsupported.exchange(true))
            notice("Unsupported keyboard report id=%u bytes=%u", in.report_id, in.length);
    }
}

void showInputPath() {
    switch (inputPath.load()) {
    case InputPath::report: notice("HID Report ready. Type abc on the BLE keyboard."); break;
    case InputPath::boot: notice("HID Boot ready. Type abc on the BLE keyboard."); break;
    case InputPath::failed:
        notice("HID %s error=%d handle=%u. Listening for default reports.",
               failedStep.load(), failedStatus.load(), failedHandle.load());
        break;
    default: break;
    }
}

void enableInput(bool boot) {
    auto result = hid_input::enable(target.address, boot);
    if (!connected || !encrypted) return;
    if (result.status) {
        if (!boot && hid_input::hasBoot() && result.status != ESP_ERR_TIMEOUT) {
            notice("HID Report %s error=%d. Trying Boot.", result.step, result.status);
            enableInput(true);
            return;
        }
        // Auto-connect can complete before RUN KBD starts.
        failedStep = result.step;
        failedStatus = result.status;
        failedHandle = result.handle;
        inputPath = InputPath::failed;
    } else {
        inputPath = boot ? InputPath::boot : InputPath::report;
    }
    showInputPath();
}

void run(void *) {
    Preferences prefs;
    if (!prefs.begin("smart-kbd", false)) {
        Serial.println("NVS error");
        vTaskDelete(nullptr);
        return;
    }
    saved = prefs.isKey("peer") && prefs.getBytesLength("peer") == sizeof target &&
            prefs.getBytes("peer", &target, sizeof target) == sizeof target;
    autoConnect = saved.load();
    esp_ble_scan_params_t params{};
    params.scan_type = BLE_SCAN_TYPE_ACTIVE;
    params.own_addr_type = BLE_ADDR_TYPE_PUBLIC;
    params.scan_interval = 0x80;
    params.scan_window = 0x50;
    ESP_ERROR_CHECK(esp_ble_gap_set_scan_params(&params));
    xSemaphoreTake(scanDone, portMAX_DELAY);
    ESP_ERROR_CHECK(scanOK ? ESP_OK : ESP_FAIL);
    bool saveAttempted = false;
    bool waitingForInput = false, silenceReported = false;
    unsigned watchedId = 0;
    uint32_t listeningSince = 0;
    uint32_t last = 0;
    for (;;) {
        delay(100);
        int cmd = consoleCmd.exchange(-1);
        if (Serial && millis()-last >= 2000) {
            last = millis();
            if (connected) Serial.printf("KBD link=%s reports=%s presses=%u\n",
                encrypted ? "encrypted" : "pending",
                supported ? "OK" : (unsupported ? "unsupported" : "press a letter"), presses.load());
            else Serial.println("KBD disconnected. s=scan, number=connect, o=OTA");
        }
        if (connected) {
            if (cmd == 'd' || cmd == 'D') {
                autoConnect = false;
                count = 0;
                esp_ble_gap_disconnect(target.address);
                continue;
            }
            if (!saved && !saveAttempted && encrypted && (keyboardHid || supported)) {
                saveAttempted = true;
                Peer check{};
                saved = prefs.putBytes("peer", &target, sizeof target) == sizeof target &&
                        prefs.getBytes("peer", &check, sizeof check) == sizeof check &&
                        same(check, target) && check.type == target.type;
                autoConnect = saved.load();
                notice(saved ? "Keyboard saved" : "NVS save failed. Auto-connect unavailable.");
            }
            if (!encrypted) continue;
            if (inputPath == InputPath::pending) {
                enableInput(false);
                waitingForInput = silenceReported = false;
            }
            const unsigned id = captureId.load();
            if (watchedId != id) {
                watchedId = id;
                waitingForInput = silenceReported = false;
            }
            if ((!active || !pairingUI) && !Serial) {
                waitingForInput = silenceReported = false;
            } else if (!waitingForInput) {
                waitingForInput = true;
                listeningSince = millis();
            } else if (!sawText && !silenceReported && millis() - listeningSince >= 12000) {
                notice("HID notifications=%u reports=%u. No text key yet.",
                       hid_input::notifications(), reports.load());
                if (inputPath == InputPath::report && hid_input::hasBoot()) {
                    enableInput(true);
                    listeningSince = millis();
                } else silenceReported = true;
            }
            continue;
        }
        const bool requested = cmd == 's' || cmd == 'S';
        if (requested) autoConnect = false;
        const bool manual = !autoConnect;
        if (!manual || requested) {
            cmd = -1;
            count = 0;
            selectable = false;
            if (manual) notice("Scanning BLE for 5 seconds...");
            if (esp_ble_gap_start_scanning(manual ? 5 : 2) != ESP_OK) {
                if (manual) notice("BLE scan failed. Try scanning again.");
                continue;
            }
            xSemaphoreTake(scanDone, portMAX_DELAY);
            if (!scanOK) {
                if (manual) notice("BLE scan failed. Try scanning again.");
                continue;
            }
            for (unsigned i = 0; i < count; ++i) {
                const auto &c = found[i];
                if (manual) notice("%u  %s  %d dBm  %s", i+1, c.hid ? "HID" : "---",
                                   c.rssi, c.name[0] ? c.name : "(unnamed)");
                else if (same(target, c.peer)) cmd = '1'+i;
            }
            if (manual) {
                selectable = count != 0;
                notice(count ? "Select keyboard number or scan again." : "No results. Try scanning again.");
                continue;
            }
            if (consoleCmd == 's' || consoleCmd == 'S') continue;
        }
        if (cmd < '1' || cmd >= int('1'+count)) {
            if (manual && cmd >= '1' && cmd <= '9') notice("No such device. Check the list.");
            continue;
        }
        if (manual) {
            if (!selectable.exchange(false)) continue;
            target = found[cmd-'1'].peer;
            saved = false;
            saveAttempted = false;
            count = 0;
        }
        encrypted = false;
        if (manual) notice("Connecting BLE...");
        // Discovery can block. Keep it off the Arduino loop that services U4.
        if (!hid_input::open(target.address, target.type)) {
            if (manual) notice("Open failed. Try scanning again.");
            delay(500);
        }
    }
}
} // namespace

void begin() {
    keys = xQueueCreate(64, sizeof(uint8_t));
    debugKeys = xQueueCreate(16, sizeof(uint8_t));
    notices = xQueueCreate(20, sizeof(Notice));
    scanDone = xSemaphoreCreateBinary();
    ESP_ERROR_CHECK(keys && debugKeys && notices && scanDone && btStart() ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(esp_bluedroid_init());
    ESP_ERROR_CHECK(esp_bluedroid_enable());
    ESP_ERROR_CHECK(esp_ble_gap_register_callback(gap));
    hid_input::begin();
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

void console(int cmd) {
    if (connected && cmd != 'd' && cmd != 'D') return;
    if (cmd == 's' || cmd == 'S' || cmd == 'd' || cmd == 'D') {
        selectable = false;
        consoleCmd = cmd;
    } else if (cmd >= '1' && cmd <= '9' && selectable) {
        consoleCmd = cmd;
    }
}

bool takeBreak() { return breakPending.exchange(false); }
bool takeFpsToggle() { return fpsPending.load() && fpsPending.exchange(false); }

uint8_t controls(bool shiftAction) {
    if (!connected || !encrypted || !active || debugging) return 0;
    const uint8_t held = heldControls.load();
    return (held & 31) | (shiftAction && (held & 32) ? 16 : 0);
}

void debugInput(bool on) {
    breakPending = false;
    fpsPending = false;
    if (debugging == on) return;
    xQueueReset(debugKeys);
    debugging = on;
}

void capture(bool on, bool ui) {
    if (active == on) return;
    active = false;
    debugInput(false);
    pairingUI = false;
    selectable = false;
    consoleCmd = -1;
    xQueueReset(keys);
    xQueueReset(notices);
    current = {};
    cursor = 0;
    overflow = false;
    if (on) {
        sawText = false;
        reports = 0;
        hid_input::resetNotifications();
        ++captureId;
    }
    pairingUI = on && ui;
    active = on;
    if (pairingUI) {
        if (saved && connected && encrypted) {
            notice("Saved keyboard connected.");
            showInputPath();
        }
        else if (autoConnect) notice("Auto-connect: wake the keyboard on its saved BT channel.");
        else if (!connected) notice("Manual pairing. Use scan to select a keyboard.");
    }
}
uint8_t peek() {
    if (pairingUI && (current.line[0] || xQueueReceive(notices, &current, 0)))
        return current.line[cursor] ? current.line[cursor] : 13;
    if (!connected || !encrypted) return 1;
    if (!supported && unsupported) return 3;
    if (!debugging && overflow) return 2;
    uint8_t c = 0;
    xQueuePeek(debugging ? debugKeys : keys, &c, 0);
    return c;
}
void consume(uint8_t reply) {
    if (current.line[0]) {
        if (reply == 13) {
            current = {};
            cursor = 0;
        } else ++cursor;
        return;
    }
    if (reply == 2) overflow = false;
    if (reply > 3) xQueueReceive(debugging ? debugKeys : keys, &reply, 0);
}
} // namespace keyboard
