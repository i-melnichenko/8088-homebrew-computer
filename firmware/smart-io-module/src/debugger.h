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
    static constexpr uint8_t restart = 64; // confirmation choice, Cancel when clear

    // Match the theme in bios/ui/menu.inc.
    static constexpr uint8_t text = 0x70, value = 0x71, rule = 0x78, absent = 0x78;
    static constexpr uint8_t bar = 0x1F, hotkey = 0x1E, selected = 0x1F, warning = 0x4F;

    static unsigned word(const uint8_t *p) { return p[0] | (p[1] << 8); }
    static void print(TextScreen &s, int row, int x, uint8_t attr, const char *str) {
        while (*str && x < s.cols) s.page[row*s.cols+x++] = {uint8_t(*str++), attr};
    }
    static void fill(TextScreen &s, int row, uint8_t color) {
        for (int i=0; i<s.cols; ++i) s.page[row*s.cols+i] = {' ',color};
    }
    static void caption(TextScreen &s, int row, const char *title, const char *right="") {
        const int rightX = s.cols-1-strlen(right);
        print(s,row,1,text,title);
        for (int i=2+strlen(title); i<rightX-(*right ? 1 : 0); ++i)
            s.page[row*s.cols+i] = {0xC4, rule};
        print(s,row,rightX,value,right);
    }
    static void action(TextScreen &s, int row, int x, const char *key, const char *name) {
        const bool footer = row==TextScreen::rows-1;
        print(s,row,x,footer ? hotkey : value,key);
        print(s,row,x+strlen(key)+1,footer ? bar : text,name);
    }
    // Esc is always the last shortcut, aligned with the state in the title.
    static void escape(TextScreen &s, const char *result) {
        action(s,TextScreen::rows-1,s.cols-5-strlen(result),"Esc",result);
    }
    static void dump(TextScreen &s, int row, int x, const uint8_t *line, bool ascii) {
        const char hex[] = "0123456789ABCDEF";
        for (int i=0; i<8; ++i) {
            bool valid = line[0] & (1 << i);
            uint8_t b = line[i+1];
            int pos = row*s.cols + x + 3*i;
            uint8_t color = valid ? value : absent;
            s.page[pos] = {uint8_t(valid ? hex[b>>4] : '?'),color};
            s.page[pos+1] = {uint8_t(valid ? hex[b&15] : '?'),color};
            if (ascii) s.page[row*s.cols+31+i] =
                {uint8_t(valid && b>=32 && b<127 ? b : '.'),text};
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
    // Same rows in both views, so stepping and switching never moves them.
    void registers(TextScreen &s) const {
        static const char *const names[] =
            {"AX","BX","CX","DX","SI","DI","BP","SP","CS","DS","ES","SS"};
        static const uint8_t offset[] = {14,12,10,8,6,4,16,24,20,2,0,26};
        static const uint8_t column[] = {1,11,22,32};
        for (int i=0; i<12; ++i) {
            char line[5];
            snprintf(line,sizeof line,"%04X",word(data+offset[i]));
            print(s,2+i/4,column[i%4],text,names[i]);
            print(s,2+i/4,column[i%4]+3,value,line);
        }
    }

    void current(TextScreen &s, int y) const {
        char line[41];
        fill(s,y,selected);
        snprintf(line,sizeof line,"%04X:%04X",word(data+20),word(data+18));
        print(s,y,1,selected,line);
        instruction(line);
        print(s,y,16,selected,line);
    }

    void views(TextScreen &s) const {
        action(s,22,1,"F6","Code");
        action(s,22,10,"F8","Data");
        action(s,22,19,"F9","Stack");
        action(s,22,30,"F10","Extra");
    }

    void overview(TextScreen &s) const {
        const uint8_t mode = data[28];
        caption(s,7,mode&waiting ? "RETURN ADDRESS" : "CURRENT INSTRUCTION");
        current(s,9);
        print(s,11,1,text,"Bytes");
        dump(s,11,16,data+34,false);
        const unsigned flags = word(data+22);
        char line[5];
        snprintf(line,sizeof line,"%04X",flags);
        caption(s,14,"FLAGS",line);
        static const char *const names[] = {"CF","PF","AF","ZF","SF","OF","TF","IF","DF"};
        static const uint8_t bits[] = {0,2,4,6,7,11,8,9,10};
        for (int i=0; i<9; ++i) {
            const bool set = flags & (1u<<bits[i]);
            const int y=16+i/3, x=1+17*(i%3);
            print(s,y,x,text,names[i]);
            print(s,y,x+3,set ? selected : value,set ? "1" : "0");
        }
        if (mode & waiting) print(s,20,1,text,"Waiting for a key. F5 resumes input.");
        else if (mode & noStep) print(s,20,1,text,"Single step unavailable here");
        views(s);
    }

    void memory(TextScreen &s) const {
        current(s,6);
        static const char *const names[] = {"DATA","STACK","CODE","EXTRA"};
        const unsigned offset = word(data+32);
        const char *title = data[29] ? "GO TO" : names[data[28]&3];
        const int addressX = 2+strlen(title);
        char line[41];
        snprintf(line,sizeof line,"%s %04X:%04X",title,word(data+30),offset);
        caption(s,8,line,"ASCII");
        print(s,8,addressX,value,line+addressX-1);
        for (int i=0; i<10; ++i) {
            snprintf(line,sizeof line,"%04X",(offset+8*i)&65535);
            print(s,10+i,1,text,line);
            dump(s,10+i,6,data+43+9*i,true);
        }
        if (data[29]) {
            const int digit = data[29]-1;
            if (digit<8) s.page[8*s.cols+addressX+digit+(digit>=4)].attr = selected;
            action(s,22,1,"Bksp","Previous digit");
        } else {
            action(s,21,1,"\x1D","Byte");
            action(s,21,10,"\x12","Row");
            action(s,21,19,"G","Goto");
            action(s,21,27,"PgUp/Dn","Page");
            views(s);
        }
    }

    // The BIOS owns the choice, see debugger.inc. Cancel comes first.
    void question(TextScreen &s) const {
        static const char *const choices[] = {"Cancel","Restart"};
        const int choice = data[28]&restart ? 1 : 0;
        fill(s,0,warning);
        print(s,0,1,warning,"RETURN TO BIOS?");
        for (int y=1; y<TextScreen::rows-1; ++y) s.page[y*s.cols+19] = {0xB3,rule};
        for (int i=0; i<2; ++i) {
            const int y = 2+2*i;
            const uint8_t color = i==choice ? selected : text;
            for (int x=0; x<19; ++x) s.page[y*s.cols+x].attr = color;
            if (i==choice) s.page[y*s.cols+1].ch = 0x10;
            print(s,y,3,color,choices[i]);
        }
        print(s,2,21,text,"The computer");
        print(s,3,21,text,"restarts. Unsaved");
        print(s,4,21,text,"work will be lost.");
        action(s,TextScreen::rows-1,1,"Enter",choices[choice]);
        escape(s,"Cancel");
    }

    void render(TextScreen &s) const {
        constexpr int footer = TextScreen::rows - 1;
        s.clear();
        s.attr = text;
        s.accept(0xE4,0x97,0); // cursor off
        s.accept(0xE4,0x9B,0); // fill with the text attribute
        const uint8_t mode = data[28];
        fill(s,footer,bar);
        if (mode & confirm) {
            question(s);
            return;
        }
        fill(s,0,bar);
        print(s,0,1,bar,"DEBUGGER");
        const char *state = mode&waiting ? "INT 16h" : mode&stepped ? "STEP" : "PAUSED";
        print(s,0,s.cols-1-strlen(state),hotkey,state);
        registers(s);
        if (inspecting) memory(s);
        else overview(s);
        if (data[29]) {
            action(s,footer,1,"Enter","Go");
            escape(s,"Cancel");
        } else {
            action(s,footer,1,"F5","Run");
            if (!(mode & noStep)) action(s,footer,13,"F7","Step");
            escape(s,inspecting ? "Back" : "BIOS");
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
