#include "../src/debugger.h"
#include <cassert>
#include <string>

int main() {
    Debugger d;
    TextScreen s;
    s.clear(true);
    s.accept(0xA1,0x9E,0);
    s.accept(0x84,0x91,0);
    s.accept(0xEA,0x97,0); // column 79
    s.accept(0xE4,0x90,0); // row 24
    s.accept(0xC5,0x9A,0); // literal Z in the last cell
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
    assert(d.active && !d.requested && s.cols == 40 && s.rows == 25);
    auto color = [&](int y,int x) { return s.page[y*s.cols+x].attr; };
    // The page is light. Only the bars, the current instruction and set
    // flags have a blue background.
    auto page = [&]() {
        for (int x=0; x<s.cols; ++x) assert(color(24,x)==0x1f || color(24,x)==0x1e);
        for (int y=1; y<24; ++y)
            for (int x=0; x<s.cols; ++x) assert(color(y,x)==0x1f || (color(y,x)>>4)==7);
        for (int y : {1,23}) assert(row(y)==std::string(40,' '));
    };
    page();
    assert(row(0).find("DEBUGGER")==1 && row(0).find("PAUSED")==33);
    assert(color(0,1)==0x1f && color(0,33)==0x1e);
    assert(row(2).find("AX 5678")==1 && color(2,1)==0x70 && color(2,4)==0x71);
    assert(row(2).find("DX 0000")==32);
    const std::string registers = row(2)+row(3)+row(4);
    assert(row(7).find("CURRENT INSTRUCTION")==1 && uint8_t(row(7)[21])==0xC4);
    assert(color(7,1)==0x70 && color(7,21)==0x78);
    assert(row(9).find("1000:0100")==1 && row(9).find("MOV AX, 1234h")==16);
    for (int x=0; x<s.cols; ++x) assert(color(9,x)==0x1f);
    assert(row(11).find("B8 34 12 ??")==16 && row(11)[38]=='?');
    assert(color(11,16)==0x71 && color(11,25)==0x78);
    assert(row(16).find("CF 0")==1 && color(16,4)==0x71);
    const std::string views = " F6 Code  F8 Data  F9 Stack   F10 Extra ";
    assert(row(22)==views && color(22,1)==0x71 && color(22,4)==0x70);
    assert(row(24)==" F5 Run      F7 Step           Esc BIOS ");
    for (int col : {1,13,31}) assert(color(24,col)==0x1e);
    assert(!d.backToCpu(0x1b));
    data[22]=1; // carry
    frame();
    assert(row(16).find("CF 1")==1 && color(16,4)==0x1f && color(16,3)==0x70);
    data[22]=0;
    d.keyLatched(0x19,s); // F8, same wire view as the initial frame
    frame();
    page();
    assert(row(2)+row(3)+row(4)==registers); // never moves between views
    assert(color(6,0)==0x1f && row(6).find("MOV AX, 1234h")==16);
    assert(row(8).find("DATA 0000:0000 ")==1 && row(8).find("ASCII")==34);
    assert(color(8,1)==0x70 && color(8,6)==0x71 && color(8,16)==0x78 && color(8,34)==0x71);
    for (int y : {7,9,20}) assert(row(y)==std::string(40,' '));
    assert(row(19).find("0048")==1);
    assert(row(21).find("Byte")==3 && row(21).find("G Goto")==19 && row(21).find("PgUp/Dn Page")==27);
    assert(row(22)==views);
    int first, length;
    while (s.nextSpan(0, first, length)) {}
    assert(s.top(24)==230 && s.top(25)==240);
    assert(row(10).find("5A ??")!=std::string::npos && row(10)[31]=='Z');
    assert(row(24)==" F5 Run      F7 Step           Esc Back ");
    assert(d.backToCpu(0x1b));
    d.keyLatched('g',s);
    for (int digit=0; digit<=8; ++digit) {
        data[29]=digit+1;
        frame();
        page();
        assert(row(8).find("GO TO 0000:0000")==1);
        for (int i=0; i<9; ++i) {
            bool cursor = digit<8 && i==digit+(digit>=4);
            assert(color(8,7+i)==(cursor ? 0x1f : 0x71));
        }
        assert(row(21)==std::string(40,' ') && row(22).find("Bksp Previous digit")==1);
        assert(row(24)==" Enter Go                    Esc Cancel ");
    }
    assert(!d.backToCpu(0x1b)); // Esc during address entry belongs to BIOS
    d.keyLatched(0x1b,s);
    data[29]=0;
    frame();
    assert(row(8).find("DATA 0000:0000")==1);
    assert(d.backToCpu(0x1b));
    d.keyLatched(0x1d,s); // F9
    data[28]=1|8|16;
    data[34]=1;
    frame();
    assert(row(0).find("INT 16h")==32);
    assert(row(6).find("DB B8h")==16);
    assert(row(8).find("STACK 0000:0000")==1);
    assert(row(9)==std::string(40,' ') && row(10)[31]=='Z');
    assert(row(24).find("F7")==std::string::npos);
    d.keyLatched(0x1b,s);
    page();
    assert(row(7).find("RETURN ADDRESS")==1);
    assert(row(20).find("Waiting for a key. F5 resumes input.")==1);
    assert(!d.backToCpu(0x1b));
    d.keyLatched(0x1b,s);
    // Leaving is a red two-item page like the BIOS confirmations. Cancel
    // comes first and the footer follows the choice.
    for (bool restart : {false,true}) {
        data[28]=4 | (restart ? 64 : 0);
        frame();
        assert(row(0).find("RETURN TO BIOS?")==1);
        for (int x=0; x<s.cols; ++x) assert(color(0,x)==0x4f);
        assert(row(2).find("Cancel")==3 && row(4).find("Restart")==3);
        for (int x=0; x<19; ++x)
            assert(color(2,x)==(restart ? 0x70 : 0x1f) && color(4,x)==(restart ? 0x1f : 0x70));
        assert(row(restart ? 4 : 2)[1]==0x10 && row(restart ? 2 : 4)[1]==' ');
        assert(uint8_t(row(12)[19])==0xB3 && row(4).find("work will be lost.")==21);
        assert(row(24)==(restart ? " Enter Restart               Esc Cancel "
                                 : " Enter Cancel                Esc Cancel "));
        while (s.nextSpan(restart ? 200 : 100, first, length)) {}
        assert(s.color((restart ? 5 : 1)*40)==0x70);
        assert(!d.backToCpu(0x1b));
    }
    send(0xfd,0xdd);
    assert(!d.active && !d.requested && d.enabled);
    s.save(after);
    assert(before.cols==80 && after.cols==before.cols);
    assert(row(24)[79]=='Z' && color(24,79)==0x1e);
    assert(!memcmp(before.cells,after.cells,sizeof before.cells));
    assert(before.x==after.x && before.y==after.y && before.attr==after.attr &&
           before.cursor==after.cursor);
}
