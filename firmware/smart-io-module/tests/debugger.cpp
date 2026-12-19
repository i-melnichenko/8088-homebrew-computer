#include "../src/debugger.h"
#include <cassert>
#include <string>

int main() {
    Debugger d;
    TextScreen s;
    s.clear();
    s.accept(0xA1,0x9E,0);
    s.accept(0x84,0x91,0);
    s.accept(0xE4,0x97,0);
    TextScreen::SavedPage before, after;
    s.save(before);
    auto row = [&](int y) {
        std::string r;
        for (int x=0; x<s.cols; ++x) r += s.page[y*s.cols+x].ch;
        return r;
    };
    uint8_t reply;
    auto send = [&](uint8_t cmd, uint8_t expected) {
        // The bus can retry a blocked U8 load.
        for (int i=0; i<2; ++i) assert(d.respond(cmd,reply) && reply==expected);
        d.latched(cmd,s);
    };
    uint8_t data[133] = {};
    auto frame = [&]() {
        send(0xfb,0xdb);
        assert(!d.canPoll());
        assert(!d.respond(0xfa,reply));
        assert(!d.respond(0x30,reply));
        for (uint8_t b : data) {
            send(0x20 | (b>>4),0xb0 | (b>>4));
            send(0x30 | (b&15),0xc0 | (b&15));
        }
        assert(!d.respond(0x20,reply));
        send(0xfa,0xda);
        assert(d.canPoll());
        assert(!d.respond(0xfa,reply));
    };
    assert(!d.respond(0xfb,reply));
    d.enabled = d.requested = true;
    data[14]=0x78; data[15]=0x56;
    data[19]=1; data[21]=0x10;
    data[34]=7; data[35]=0xB8; data[36]=0x34; data[37]=0x12;
    data[43]=1; data[44]='Z';
    frame();
    assert(d.active && !d.requested);
    assert(row(2).find("AX 5678")!=std::string::npos);
    assert(row(7).find("1000:0100  B8 34 12 ??")!=std::string::npos);
    assert(row(8).find("MOV AX, 1234h")!=std::string::npos);
    assert(row(11).find("5A ??")!=std::string::npos && row(11)[31]=='Z');
    data[28]=1|8|16;
    data[34]=1;
    frame();
    assert(row(8).find("DB B8h")!=std::string::npos);
    assert(row(10).find("STACK")!=std::string::npos);
    assert(row(28).find("F7")==std::string::npos);
    data[28]=4;
    frame();
    assert(row(27).find("Unsaved")!=std::string::npos);
    send(0xfd,0xdd);
    assert(!d.active && !d.requested && d.enabled);
    s.save(after);
    assert(!memcmp(before.cells,after.cells,sizeof before.cells));
    assert(before.x==after.x && before.y==after.y && before.attr==after.attr &&
           before.cursor==after.cursor);
}
