#pragma once
#include <stdio.h>
#include "text_screen.h"

// Private OS video extension, see bios/debugger.inc. Only commit after U8
// latched the reply. A partial packet must never appear on the display.
class Debugger {
    TextScreen::SavedPage guest;
    uint8_t data[34 + 11*9]; // 14 registers, mode, edit count, address, masked rows
    unsigned nibbles = 0;
    bool visible = false, inspecting = false;
    static constexpr uint8_t confirm = 4, noStep = 8, waiting = 16, stepped = 32;

    // Match bios/ui/tft.inc. Full-width bars with one cell of text padding,
    // cyan labels, white values, yellow actions and red warnings.
    static constexpr uint8_t blue = 0x1F, hotkey = 0x1E, section = 0x30;
    static constexpr uint8_t label = 0x0B, text = 0x0F, accent = 0x0E;
    static constexpr uint8_t highlight = 0x70, warning = 0x4F;

    static unsigned word(const uint8_t *p) { return p[0] | (p[1] << 8); }
    static void print(TextScreen &s, int row, int x, uint8_t attr, const char *str) {
        while (*str && x < s.cols) s.page[row*s.cols+x++] = {uint8_t(*str++), attr};
    }
    static void band(TextScreen &s, int row, uint8_t color, const char *title,
                     const char *right="") {
        for (int i=0; i<s.cols; ++i) s.page[row*s.cols+i] = {' ',color};
        print(s,row,1,color,title);
        print(s,row,s.cols-1-strlen(right),color,right);
    }
    static void action(TextScreen &s, int row, int x, const char *key, const char *name, bool enabled=true) {
        print(s,row,x,enabled ? hotkey : 0x18,key);
        print(s,row,x+strlen(key)+1,enabled ? blue : 0x18,name);
    }
    static void dump(TextScreen &s, int row, int x, const uint8_t *line, bool ascii) {
        const char hex[] = "0123456789ABCDEF";
        for (int i=0; i<8; ++i) {
            bool valid = line[0] & (1 << i);
            uint8_t b = line[i+1];
            int pos = row*s.cols + x + 3*i;
            uint8_t color = valid ? text : 0x08;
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
    void registers(TextScreen &s) const {
        const uint8_t mode = data[28];
        band(s,1,section,"CPU REGISTERS",
             mode&waiting ? "INT 16h" : mode&stepped ? "STEP" : "PAUSED");
        static const char *const names[] =
            {"AX","BX","CX","DX","SI","DI","BP","SP","CS","DS","ES","SS"};
        static const uint8_t offset[] = {14,12,10,8,6,4,16,24,20,2,0,26};
        for (int i=0; i<12; ++i) {
            char value[5];
            snprintf(value,sizeof value,"%04X",word(data+offset[i]));
            int y = 3+i/4, x = 1+10*(i%4);
            print(s,y,x,label,names[i]);
            print(s,y,x+4,text,value);
        }
    }

    void current(TextScreen &s, int y) const {
        char line[41];
        snprintf(line,sizeof line,"%04X:%04X",word(data+20),word(data+18));
        print(s,y,1,label,line);
        instruction(line);
        print(s,y,16,accent,line);
    }

    void overview(TextScreen &s) const {
        const uint8_t mode = data[28];
        band(s,7,section,mode&waiting ? "RETURN ADDRESS" : "CURRENT INSTRUCTION");
        current(s,9);
        print(s,10,1,label,"Bytes");
        dump(s,10,16,data+34,false);
        const unsigned flags = word(data+22);
        char value[5];
        snprintf(value,sizeof value,"%04X",flags);
        band(s,12,section,"FLAGS",value);
        static const char *const names[] = {"CF","PF","AF","ZF","SF","OF","TF","IF","DF"};
        static const uint8_t bits[] = {0,2,4,6,7,11,8,9,10};
        for (int i=0; i<9; ++i) {
            const bool set = flags & (1u<<bits[i]);
            int y=14+i/3, x=1+17*(i%3);
            print(s,y,x,label,names[i]);
            print(s,y,x+3,set ? accent : text,set ? "1" : "0");
        }
        if (mode & waiting) {
            print(s,20,1,accent,"Waiting for a key. F5 resumes input.");
        } else if (mode & noStep) {
            print(s,20,1,accent,"Single step unavailable here");
        }
    }

    void memory(TextScreen &s) const {
        current(s,7);
        static const char *const views[] = {"MEMORY","STACK","CODE","EXTRA"};
        unsigned offset = word(data+32);
        char line[41];
        constexpr int heading = 10, firstRow = heading + 2, hints = firstRow + 12;
        band(s,heading,section,data[29] ? "GO TO" : views[data[28]&3]);
        constexpr int addressX = 10;
        snprintf(line,sizeof line,"%04X:%04X",word(data+30),offset);
        print(s,heading,addressX,section,line);
        print(s,heading,31,section,"ASCII");
        for (int i=0; i<10; ++i) {
            snprintf(line,sizeof line,"%04X",(offset+8*i)&65535);
            print(s,firstRow+i,1,label,line);
            dump(s,firstRow+i,6,data+43+9*i,true);
        }
        if (data[29]) {
            const int digit = data[29]-1;
            if (digit<8) s.page[heading*s.cols+addressX+digit+(digit>=4)].attr = highlight;
        } else {
            band(s,hints,blue,"");
            band(s,hints+1,blue,"");
            action(s,hints,1,"\x1D","Byte");
            action(s,hints,14,"\x12","Row");
            action(s,hints,27,"PgUp/Dn","Page");
            action(s,hints+1,1,"F6","Code");
            action(s,hints+1,14,"F10","ES:DI");
            action(s,hints+1,27,"G","Address");
        }
    }

    void render(TextScreen &s) const {
        s.clear();
        s.accept(0xE4,0x97,0); // cursor off
        s.accept(0xE4,0x9B,0); // padded monitor bands
        const uint8_t mode = data[28];
        band(s,0,blue,"HOME 8088","DEBUGGER");
        band(s,29,blue,"");
        if (mode & confirm) {
            band(s,1,section,"RETURN TO BIOS");
            band(s,8,warning,"Unsaved work will be lost!");
            action(s,29,2,"Enter","Restart BIOS");
            action(s,29,26,"Esc","Cancel");
            return;
        }
        registers(s);
        if (inspecting) memory(s);
        else overview(s);
        if (data[29]) {
            action(s,29,2,"Enter","Go");
            action(s,29,13,"Bksp","Left");
            action(s,29,26,"Esc","Cancel");
        } else {
            action(s,29,1,"F5","Run");
            action(s,29,8,"F7","Step",!(mode & noStep));
            action(s,29,16,"F8","Mem");
            action(s,29,23,"F9","Stack");
            action(s,29,32,"Esc",inspecting ? "Back" : "BIOS");
        }
    }
public:
    // The existing ROM sends all registers and one memory window together.
    // Keep navigation local, including Esc back to the same paused frame.
    bool backToCpu(uint8_t key) const {
        return active && visible && inspecting && !data[29] && !(data[28]&confirm) && key==0x1B;
    }

    void keyLatched(uint8_t key, TextScreen &s) {
        if (!visible || data[29] || (data[28]&confirm)) return;
        if (backToCpu(key)) {
            inspecting = false;
            render(s);
        } else if (key==0x17 || key==0x19 || key==0x1D || key==0x1E || // F6, F8, F9, F10
                   key=='G' || key=='g' || (key>=5 && key<=7) || key==10 || key==14 || key==15) {
            inspecting = true; // BIOS will send the requested page
        }
    }

    bool enabled = false, requested = false, pulsed = false, active = false;

    bool canPoll() const { return !active || visible; }

    void close(TextScreen &s) {
        if (active) s.restore(guest);
        active = requested = pulsed = visible = inspecting = false;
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
