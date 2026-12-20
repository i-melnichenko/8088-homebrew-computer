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
    auto color = [&](int y,int x) { return s.page[y*s.cols+x].attr; };
    assert(row(0).find(" HOME 8088")==0 && row(0).find("DEBUGGER")==31);
    for (int x=0; x<s.cols; ++x) {
        assert(color(0,x)==0x1f);
        for (int y : {1,7,12}) assert(color(y,x)==0x30);
    }
    assert(row(1).find("CPU REGISTERS")==1 && row(1).find("PAUSED")==33);
    assert(row(3).find("AX  5678")==1 && color(3,1)==0x0b && color(3,5)==0x0f);
    assert(row(3).find("DX  0000")==31);
    assert(row(9).find("1000:0100")==1 && row(9).find("MOV AX, 1234h")==16);
    assert(row(10).find("B8 34 12 ??")==16 && row(10)[38]=='?');
    assert(color(9,16)==0x0e && color(10,16)==0x0f && color(10,25)==0x08);
    assert(row(14).find("CF 0")!=std::string::npos);
    assert(row(29)==" F5 Run F7 Step F8 Mem F9 Stack Esc BIOS");
    for (int col : {1,8,16,23,32}) assert(color(29,col)==0x1e);
    assert(!d.backToCpu(0x1b));
    d.keyLatched(0x19,s); // F8, same wire view as the initial frame
    frame();
    assert(row(10).find("MEMORY")!=std::string::npos);
    for (int y : {8,9,11,22,23}) assert(row(y)==std::string(40,' '));
    assert(row(21).find("0048")==1 && row(24).find("Byte")!=std::string::npos);
    assert(row(25).find("F6 Code")==1);
    for (int y : {24,25}) {
        for (int x=0; x<s.cols; ++x) assert((color(y,x)>>4)==1);
        for (int x : {1,14,27}) assert(color(y,x)==0x1e);
    }
    assert(color(24,35)==0x1f && color(25,29)==0x1f);
    int first, length;
    while (s.nextSpan(0, first, length)) {}
    assert(s.top(24)==204 && s.top(25)==216 && s.top(26)==s.top(29));
    assert(row(12).find("5A ??")!=std::string::npos && row(12)[31]=='Z');
    assert(row(29)==" F5 Run F7 Step F8 Mem F9 Stack Esc Back");
    assert(d.backToCpu(0x1b));
    d.keyLatched('g',s);
    for (int digit=0; digit<=8; ++digit) {
        data[29]=digit+1;
        frame();
        assert(row(10).find("GO TO    0000:0000")==1);
        for (int i=0; i<9; ++i) {
            bool cursor = digit<8 && i==digit+(digit>=4);
            assert(color(10,10+i)==(cursor ? 0x70 : 0x30));
        }
        assert(row(25).find_first_not_of(' ')==std::string::npos);
    }
    assert(!d.backToCpu(0x1b)); // Esc during address entry belongs to BIOS
    assert(row(29).find("Esc Cancel")!=std::string::npos);
    d.keyLatched(0x1b,s);
    data[29]=0;
    frame();
    assert(row(10).find("MEMORY   0000:0000")==1);
    assert(d.backToCpu(0x1b));
    d.keyLatched(0x1d,s); // F9
    data[28]=1|8|16;
    data[34]=1;
    frame();
    assert(row(7).find("DB B8h")!=std::string::npos);
    assert(row(10).find("STACK")!=std::string::npos);
    assert(row(11)==std::string(40,' ') && row(12)[31]=='Z');
    assert(color(29,8)==0x18);
    d.keyLatched(0x1b,s);
    assert(row(7).find("RETURN ADDRESS")!=std::string::npos);
    assert(row(20).find("Waiting for a key. F5 resumes input.")==1);
    assert(row(21).find_first_not_of(' ')==std::string::npos);
    assert(!d.backToCpu(0x1b));
    d.keyLatched(0x1b,s);
    data[28]=4;
    frame();
    assert(row(8).find("Unsaved")!=std::string::npos && color(8,4)==0x4f);
    assert(row(29).find("Restart BIOS")!=std::string::npos && !d.backToCpu(0x1b));
    send(0xfd,0xdd);
    assert(!d.active && !d.requested && d.enabled);
    s.save(after);
    assert(!memcmp(before.cells,after.cells,sizeof before.cells));
    assert(before.x==after.x && before.y==after.y && before.attr==after.attr &&
           before.cursor==after.cursor);
}
