#include "../src/ble_pairing.h"
#include <cassert>

using namespace keyboard::ble;

int main() {
    Candidate keyboard{};
    keyboard.peer = {{1,2,3,4,5,6},1};
    keyboard.rssi = -80;
    const uint8_t adv[] = {2,1,6, 5,3,0x0F,0x18,0x12,0x18, 3,0x19,0xC1,3};
    const uint8_t response[] = {6,9,'K','B',1,0xFF,'A', 0};
    keyboard.decode(adv, sizeof adv);
    keyboard.decode(response, sizeof response);
    assert(keyboard.hid && keyboard.priority() == 2);
    assert(!strcmp(keyboard.name, "KB??A"));
    for (size_t n = 0; n < sizeof adv; ++n) {
        Candidate partial{};
        partial.decode(adv, n);
        assert(partial.priority() != 2);
    }

    Scan scan{};
    scan.consider(keyboard);
    assert(!scan.priority); // new connections disabled
    scan.pairing = true;
    Candidate mouse{};
    const uint8_t mouseAdv[] = {3,2,0x12,0x18, 3,0x19,0xC2,3};
    mouse.decode(mouseAdv, sizeof mouseAdv);
    assert(mouse.hid);
    scan.consider(mouse);
    assert(!scan.priority);
    Candidate generic{};
    generic.hid = true;
    generic.rssi = -30;
    scan.consider(generic);
    scan.consider(keyboard);
    scan.consider(generic);
    assert(scan.best.peer.same(keyboard.peer)); // prefer explicit keyboard
    Candidate nearer = keyboard;
    nearer.peer.address[0] = 9;
    nearer.rssi = -40;
    scan.consider(nearer);
    assert(scan.best.peer.same(nearer.peer));

    scan.saved = keyboard.peer;
    scan.hasSaved = true;
    Candidate known{};
    known.peer = scan.saved;
    known.rssi = -99;
    known.peer.type = 2;
    scan.consider(known);
    assert(scan.best.peer.same(nearer.peer)); // public vs random
    known.peer.type = 3;
    scan.consider(known);
    assert(scan.best.peer.same(keyboard.peer)); // resolved identity, no name
    scan.priority = 0;
    scan.pairing = false;
    scan.consider(nearer);
    assert(!scan.priority); // identical name
    scan.consider(known);
    assert(scan.priority);

    assert(pairingWindow(false, 0));
    assert(!pairingWindow(true, 9999));
    assert(pairingWindow(true, 10000));
    assert(pairingWindow(true, 89999));
    assert(!pairingWindow(false, 90000) && !pairingWindow(true, 90000));
    assert(!authorized(false, true, true, true));
    assert(!authorized(true, false, false, false)); // no Just Works
    assert(!authorized(true, false, false, true));
    assert(!authorized(true, false, true, false));
    assert(authorized(true, false, true, true));
    assert(authorized(true, true, false, false)); // encrypted reconnect
}
