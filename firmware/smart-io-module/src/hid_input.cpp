#include <Arduino.h>
#include <atomic>
#include "hid_input.h"

namespace hid_input {
namespace {
// The bundled HID host discovers services, reads Report References and
// subscribes to *all* Report characteristics, in reverse discovery order.
// Save just enough metadata to prioritize keyboard input after open returns.
struct Service { uint16_t first, last; };
struct Reference { uint16_t handle; uint8_t id; };
struct Keyboard { uint8_t map, id; uint16_t size; };
struct Endpoint { uint16_t value, ccc, mode; };
struct Discovery {
    esp_gatt_if_t client;
    uint16_t conn;
    Service services[8];
    Reference inputs[40];
    Keyboard keyboards[16];
    uint16_t subscriptions[CONFIG_BT_GATTC_NOTIF_REG_MAX];
    unsigned nServices, nInputs, nKeyboards, nSubscriptions;
    Endpoint report, boot;
    bool inspected;
} link;

struct Reply { esp_gattc_cb_event_t event; uint16_t handle; int status; };
QueueHandle_t replies;
std::atomic<bool> opened{false}, alive{false};
std::atomic<uint16_t> selected{0};
std::atomic<unsigned> received{0};

void gatt(esp_gattc_cb_event_t event, esp_gatt_if_t client, esp_ble_gattc_cb_param_t *p) {
    // During discovery every completion belongs to esp_hidh and must reach
    // its internal semaphore. Later writes/registrations are ours alone.
    if (opened && client == link.client) {
        Reply r{event, 0, 0};
        switch (event) {
        case ESP_GATTC_REG_FOR_NOTIFY_EVT:
            r.handle = p->reg_for_notify.handle;
            r.status = p->reg_for_notify.status;
            break;
        case ESP_GATTC_UNREG_FOR_NOTIFY_EVT:
            r.handle = p->unreg_for_notify.handle;
            r.status = p->unreg_for_notify.status;
            break;
        case ESP_GATTC_WRITE_DESCR_EVT:
        case ESP_GATTC_WRITE_CHAR_EVT:
            r.handle = p->write.handle;
            r.status = p->write.status;
            break;
        default: break;
        }
        if (r.handle) {
            xQueueSend(replies, &r, 0);
            return;
        }
    }
    switch (event) {
    case ESP_GATTC_OPEN_EVT:
        if (p->open.status == ESP_GATT_OK) {
            link.client = client;
            link.conn = p->open.conn_id;
            alive = true;
        }
        break;
    case ESP_GATTC_SEARCH_RES_EVT: {
        const auto &s = p->search_res;
        if (s.srvc_id.uuid.len == ESP_UUID_LEN_16 &&
            s.srvc_id.uuid.uuid.uuid16 == ESP_GATT_UUID_HID_SVC &&
            link.nServices < sizeof(link.services)/sizeof(Service))
            link.services[link.nServices++] = {s.start_handle, s.end_handle};
        break;
    }
    case ESP_GATTC_READ_DESCR_EVT:
        if (p->read.status == ESP_GATT_OK && p->read.value_len == 2 && p->read.value &&
            p->read.value[1] == ESP_HID_REPORT_TYPE_INPUT &&
            link.nInputs < sizeof(link.inputs)/sizeof(Reference))
            link.inputs[link.nInputs++] = {p->read.handle, p->read.value[0]};
        break;
    case ESP_GATTC_REG_FOR_NOTIFY_EVT:
        if (p->reg_for_notify.status == ESP_GATT_OK &&
            link.nSubscriptions < CONFIG_BT_GATTC_NOTIF_REG_MAX)
            link.subscriptions[link.nSubscriptions++] = p->reg_for_notify.handle;
        break;
    case ESP_GATTC_NOTIFY_EVT:
        if (p->notify.handle == selected) ++received;
        break;
    case ESP_GATTC_CLOSE_EVT:
        alive = false;
        selected = 0;
        break;
    default: break;
    }
    esp_hidh_gattc_event_handler(event, client, p);
}

uint16_t descriptor(uint16_t value, uint16_t uuid) {
    esp_bt_uuid_t key{};
    key.len = ESP_UUID_LEN_16;
    key.uuid.uuid16 = uuid;
    esp_gattc_descr_elem_t item{};
    uint16_t n = 1;
    auto status = esp_ble_gattc_get_descr_by_char_handle(link.client, link.conn, value, key, &item, &n);
    return status == ESP_GATT_OK && n == 1 ? item.handle : 0;
}

void inspect() {
    // Resolve each Report Reference within its own HID service. A composite
    // device can reuse the same report ID on a different report map.
    link.inspected = true;
    bool standard = false;
    for (unsigned m = 0; m < link.nServices; ++m) {
        const Service &s = link.services[m];
        esp_gattc_char_elem_t chars[40];
        uint16_t n = sizeof(chars)/sizeof(chars[0]);
        if (esp_ble_gattc_get_all_char(link.client, link.conn, s.first, s.last, chars, &n, 0)
            != ESP_GATT_OK) continue;
        uint16_t mode = 0;
        for (unsigned i = 0; i < n; ++i) {
            auto &c = chars[i];
            if (c.uuid.len == ESP_UUID_LEN_16 && c.uuid.uuid.uuid16 == ESP_GATT_UUID_HID_PROTO_MODE &&
                (c.properties & ESP_GATT_CHAR_PROP_BIT_WRITE_NR)) mode = c.char_handle;
        }
        for (unsigned i = 0; i < n; ++i) {
            auto &c = chars[i];
            if (c.uuid.len != ESP_UUID_LEN_16 || !(c.properties & ESP_GATT_CHAR_PROP_BIT_NOTIFY)) continue;
            uint16_t uuid = c.uuid.uuid.uuid16;
            if (uuid != ESP_GATT_UUID_HID_BT_KB_INPUT && uuid != ESP_GATT_UUID_HID_REPORT) continue;
            uint16_t ccc = descriptor(c.char_handle, ESP_GATT_UUID_CHAR_CLIENT_CONFIG);
            if (!ccc) continue;
            Endpoint ep{c.char_handle, ccc, mode};
            if (uuid == ESP_GATT_UUID_HID_BT_KB_INPUT) {
                if (mode && !link.boot.value) link.boot = ep;
                continue;
            }
            uint16_t ref = descriptor(c.char_handle, ESP_GATT_UUID_RPT_REF_DESCR);
            for (unsigned j = 0; j < link.nInputs && !standard; ++j) {
                if (link.inputs[j].handle != ref) continue;
                for (unsigned k = 0; k < link.nKeyboards; ++k) {
                    auto &kb = link.keyboards[k];
                    if (kb.map == m && kb.id == link.inputs[j].id) {
                        link.report = ep;
                        standard = kb.size == 8;
                        break;
                    }
                }
            }
        }
    }
}

int waitFor(esp_err_t submitted, esp_gattc_cb_event_t event, uint16_t handle) {
    if (submitted != ESP_OK) return submitted;
    Reply r{};
    if (!xQueueReceive(replies, &r, pdMS_TO_TICKS(1600))) return ESP_ERR_TIMEOUT;
    if (r.event != event || r.handle != handle || !alive) return ESP_ERR_INVALID_STATE;
    return r.status;
}
} // namespace

void begin() {
    replies = xQueueCreate(4, sizeof(Reply));
    ESP_ERROR_CHECK(replies ? ESP_OK : ESP_ERR_NO_MEM);
    ESP_ERROR_CHECK(esp_ble_gattc_register_callback(gatt));
}

bool open(esp_bd_addr_t address, uint8_t type) {
    opened = false;
    alive = false;
    selected = 0;
    received = 0;
    link = {};
    xQueueReset(replies);
    if (!esp_hidh_dev_open(address, ESP_HID_TRANSPORT_BLE, type)) return false;
    opened = true;
    return true;
}

void remember(const esp_hid_report_item_t &item) {
    if (item.protocol_mode == ESP_HID_PROTOCOL_MODE_REPORT &&
        link.nKeyboards < sizeof(link.keyboards)/sizeof(Keyboard))
        link.keyboards[link.nKeyboards++] = {item.map_index, item.report_id, item.value_len};
}

Result enable(esp_bd_addr_t address, bool boot) {
    if (!opened || !alive) return {"link", ESP_ERR_INVALID_STATE, 0};
    if (!link.inspected) inspect();
    const Endpoint ep = boot ? link.boot : link.report;
    if (!ep.value) return {"missing", ESP_ERR_NOT_FOUND, 0};

    auto subscribe = [&]() {
        return waitFor(esp_ble_gattc_register_for_notify(link.client, address, ep.value),
                       ESP_GATTC_REG_FOR_NOTIFY_EVT, ep.value);
    };
    int status = subscribe();
    // Five local slots on this SDK. Release a non-keyboard registration
    // (normally battery level) only if the keyboard could not get a slot.
    if (status == ESP_GATT_NO_RESOURCES) {
        for (unsigned i = 0; i < link.nSubscriptions; ++i) {
            auto &h = link.subscriptions[i];
            if (!h || h == link.report.value || h == link.boot.value) continue;
            status = waitFor(esp_ble_gattc_unregister_for_notify(link.client, address, h),
                             ESP_GATTC_UNREG_FOR_NOTIFY_EVT, h);
            if (status) return {"release", status, h};
            h = 0;
            status = subscribe();
            break;
        }
    }
    if (status) return {"register", status, ep.value};

    // Require a remote acknowledgement for the notification descriptor.
    uint8_t on[] = {1, 0};
    status = waitFor(esp_ble_gattc_write_char_descr(link.client, link.conn, ep.ccc,
                     sizeof on, on, ESP_GATT_WRITE_TYPE_RSP, ESP_GATT_AUTH_REQ_NO_MITM),
                     ESP_GATTC_WRITE_DESCR_EVT, ep.ccc);
    if (status) return {"CCCD", status, ep.ccc};
    if (ep.mode) {
        uint8_t mode = boot ? ESP_HID_PROTOCOL_MODE_BOOT : ESP_HID_PROTOCOL_MODE_REPORT;
        status = waitFor(esp_ble_gattc_write_char(link.client, link.conn, ep.mode,
                         1, &mode, ESP_GATT_WRITE_TYPE_NO_RSP, ESP_GATT_AUTH_REQ_NO_MITM),
                         ESP_GATTC_WRITE_CHAR_EVT, ep.mode);
        if (status) return {"protocol", status, ep.mode};
    }
    received = 0;
    selected = ep.value;
    return {"ready", 0, ep.value};
}

bool hasBoot() { return link.boot.value != 0; }
void resetNotifications() { received = 0; }
unsigned notifications() { return received.load(); }
} // namespace hid_input
