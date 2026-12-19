#pragma once
#include <stdio.h>
#include "text_screen.h"

// Private OS video extension, see bios/debugger.inc. Only commit after U8
// latched the reply. A partial packet must never appear on the display.
class Debugger {
    TextScreen::SavedPage guest;
    uint8_t data[34 + 11*9]; // 14 registers, mode, edit count, address, masked rows
    unsigned nibbles = 0;
    bool visible = false;

    static unsigned word(const uint8_t *p) { return p[0] | (p[1] << 8); }
    static void print(TextScreen &s, int row, int x, uint8_t attr, const char *str) {
        while (*str && x < s.cols) s.page[row*s.cols+x++] = {uint8_t(*str++), attr};
    }
    static void bar(TextScreen &s, int row, uint8_t color, const char *title) {
        for (int i=0; i<s.cols; ++i) s.page[row*s.cols+i] = {' ',color};
        print(s,row,1,color,title);
    }
    static void dump(TextScreen &s, int row, int x, const uint8_t *line, bool ascii) {
        const char hex[] = "0123456789ABCDEF";
        for (int i=0; i<8; ++i) {
            bool valid = line[0] & (1 << i);
            uint8_t b = line[i+1];
            int pos = row*s.cols + x + 3*i;
            uint8_t color = valid ? (ascii ? 0x0F : 0x0E) : 0x08;
            s.page[pos] = {uint8_t(valid ? hex[b>>4] : '?'),color};
            s.page[pos+1] = {uint8_t(valid ? hex[b&15] : '?'),color};
            if (ascii) s.page[row*s.cols+31+i] =
                {uint8_t(valid && b>=32 && b<127 ? b : '.'),0x07};
        }
    }

    // Only decode complete, recognized instructions. Keep the raw bytes
    // visible even when the opcode or addressing mode is unknown.
    void instruction(char (&line)[41]) const {
        static const char *const regs[] = {
            "AX","CX","DX","BX","SP","BP","SI","DI","AL","CL","DL","BL","AH","CH","DH","BH"
        };
        static const char *const ops[] = {"INC","DEC","PUSH","POP"};
        static const char *const jumps[] = {
            "JO","JNO","JB","JAE","JE","JNE","JBE","JA","JS","JNS","JP","JNP","JL","JGE","JLE","JG"
        };
        const uint8_t *p = data+35;
        const unsigned op = p[0], mask = data[34];
        const bool two = (mask & 3) == 3, three = (mask & 7) == 7;
        unsigned ip = word(data+18);
        if (!(mask & 1)) snprintf(line,sizeof line,"Unmapped");
        else if (op>=0x40 && op<0x60)
            snprintf(line,sizeof line,"%s %s",ops[(op-0x40)/8],regs[op&7]);
        else if (op>=0xB0 && op<=0xB7 && two)
            snprintf(line,sizeof line,"MOV %s, %02Xh",regs[8+(op&7)],p[1]);
        else if (op>=0xB8 && op<=0xBF && three)
            snprintf(line,sizeof line,"MOV %s, %04Xh",regs[op&7],word(p+1));
        else if ((op==0xEB || (op>=0x70 && op<=0x7F)) && two)
            snprintf(line,sizeof line,"%s %04Xh",op==0xEB ? "JMP" : jumps[op&15],
                     (ip+2+int8_t(p[1])) & 65535);
        else if ((op==0xE8 || op==0xE9) && three)
            snprintf(line,sizeof line,"%s %04Xh",op==0xE8 ? "CALL" : "JMP",(ip+3+word(p+1))&65535);
        else if (op==0xCD && two) snprintf(line,sizeof line,"INT %02Xh",p[1]);
        else if (((op<0x40 && !(op&4)) || (op>=0x88 && op<=0x8B)) && two && p[1]>=0xC0) {
            static const char *const alu[] = {"ADD","OR","ADC","SBB","AND","SUB","XOR","CMP"};
            unsigned base = op&1 ? 0 : 8;
            const char *reg = regs[base+((p[1]>>3)&7)], *rm = regs[base+(p[1]&7)];
            snprintf(line,sizeof line,"%s %s, %s",op>=0x88 ? "MOV" : alu[op>>3],
                     op&2 ? reg : rm,op&2 ? rm : reg);
        } else {
            static const struct { uint8_t op; const char *name; } single[] = {
                {0x90,"NOP"},{0x9C,"PUSHF"},{0x9D,"POPF"},{0xC3,"RET"},{0xCB,"RETF"},
                {0xCC,"INT 3"},{0xCF,"IRET"},{0xF4,"HLT"},{0xFA,"CLI"},{0xFB,"STI"},
                {0xFC,"CLD"},{0xFD,"STD"}
            };
            for (auto &item : single)
                if (op==item.op) { snprintf(line,sizeof line,"%s",item.name); return; }
            snprintf(line,sizeof line,"DB %02Xh",op);
        }
    }
    void render(TextScreen &s) const {
        s.clear();
        s.accept(0xE4,0x97,0); // cursor off
        const uint8_t mode = data[28];
        bar(s,0,0x1F,mode&16 ? "8088 DEBUG             INT 16h WAIT" :
                     mode&32 ? "8088 DEBUG              SINGLE STEP" : "8088 DEBUG                    BREAK");
        static const char *const names[] =
            {"ES","DS","DI","SI","DX","CX","BX","AX","BP","IP","CS","FL","SP","SS"};
        static const uint8_t order[] = {7,6,5,4,3,2,8,12,10,1,0,13,9,11};
        char line[41];
        for (int i=0; i<14; ++i) {
            int r = order[i];
            snprintf(line,sizeof line,"%s %04X",names[r],word(data+2*r));
            print(s,2+i/4,1+10*(i%4),0x0F,line);
        }
        const unsigned flags = word(data+22);
        static const uint8_t bits[] = {11,10,9,8,7,6,4,2,0};
        for (int i=0; i<9; ++i)
            s.page[5*s.cols+21+i*2] = {uint8_t("ODITSZAPC"[i]),
                                       uint8_t(flags & (1<<bits[i]) ? 0x0E : 0x08)};
        snprintf(line,sizeof line,"%04X:%04X",word(data+20),word(data+18));
        print(s,7,1,0x0B,line);
        dump(s,7,12,data+34,false);
        instruction(line);
        print(s,8,12,0x0E,line);
        static const char *const views[] = {"MEMORY","STACK","CODE","EXTRA"};
        unsigned offset = word(data+32);
        snprintf(line,sizeof line,"%-7s  %04X:%04X            ASCII",views[mode&3],word(data+30),offset);
        bar(s,10,0x30,line);
        for (int i=0; i<10; ++i) {
            snprintf(line,sizeof line,"%04X",(offset+8*i)&65535);
            print(s,11+i,1,0x0B,line);
            dump(s,11+i,6,data+43+9*i,true);
        }
        print(s,22,1,0x07,"F6 Code    F8 Memory    F9 Stack");
        print(s,23,1,0x07,"F10 ES:DI  G Address    PgUp/Dn Page");
        print(s,24,1,0x07,"Up/Dn Row  Left/Right Byte");
        if (mode & 4) {
            bar(s,27,0x4F,"Restart BIOS? Unsaved work is lost.");
            bar(s,28,0x4F,"Enter Restart      Esc Cancel");
        } else if (data[29]) {
            snprintf(line,sizeof line,"Go to %04X:%04X   Enter Go  Esc Cancel",word(data+30),offset);
            bar(s,27,0x1F,line);
            int digit = data[29]-1;
            if (digit<8) s.page[27*s.cols+7+digit+(digit>=4)].attr = 0x70;
        } else {
            if (mode&8) print(s,26,1,0x0E,mode&16 ? "Waiting for a key in the program" :
                                                     "Step unavailable at this instruction");
            bar(s,28,0x1F,mode&8 ? "F5 Continue                Esc BIOS" :
                                     "F5 Continue    F7 Step     Esc BIOS");
        }
    }
public:
    bool enabled = false, requested = false, pulsed = false, active = false;

    bool canPoll() const { return !active || visible; }

    void close(TextScreen &s) {
        if (active) s.restore(guest);
        active = requested = pulsed = visible = false;
    }
    bool respond(uint8_t cmd, uint8_t &reply) const {
        if (cmd==0xFB && enabled) reply = 0xDB;
        else if (!active) return false;
        else if (cmd==0xFD) reply = 0xDD;
        else if (visible) return false;
        else if (cmd==0xFA && nibbles==2*sizeof data) reply = 0xDA;
        else if (nibbles<2*sizeof data && (cmd>>4)==2+(nibbles&1)) reply = cmd+0x90;
        else return false;
        return true;
    }
    void latched(uint8_t cmd, TextScreen &s) {
        if (cmd==0xFB) {
            if (!active) s.save(guest);
            active = true;
            requested = pulsed = visible = false;
            nibbles = 0;
        } else if (cmd==0xFD) close(s);
        else if (cmd==0xFA) {
            render(s);
            visible = true;
        } else {
            if (nibbles&1) data[nibbles/2] |= cmd&15;
            else data[nibbles/2] = cmd<<4;
            ++nibbles;
        }
    }
};
