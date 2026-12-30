"""Exercise Smart IO graphics on the ROM and the supplied Digger under DOS."""
import random
import struct
import unittest
from unittest.mock import patch

from unicorn import Uc, UC_ARCH_X86, UC_MODE_16, UC_HOOK_INSN, UC_HOOK_INTR
from unicorn.x86_const import (
    UC_X86_INS_IN, UC_X86_REG_AX, UC_X86_REG_BP, UC_X86_REG_BX, UC_X86_REG_CS, UC_X86_REG_CX,
    UC_X86_REG_DI, UC_X86_REG_DS, UC_X86_REG_DX, UC_X86_REG_EFLAGS, UC_X86_REG_ES, UC_X86_REG_IP,
    UC_X86_REG_SI, UC_X86_REG_SP, UC_X86_REG_SS,
)

from test_msdos3 import IMAGE, VERSION
from test_sd_boot import CardBoard, VideoBoard, fw, pc

DIGGER = IMAGE.with_name('digger.img')


class Graphics:
    """Track only confirmed graphics words, leaving text and SD to their models."""
    page = None
    held = frames = 0
    fast = False                        # rectangles, and bursts in mode 13h
    packet = rect = None
    bursts = rects = rejects = 0
    reaction = None                     # samples of U8 since a rejection

    def __init__(self, *args, **kwargs):
        self.reactions = []
        super().__init__(*args, **kwargs)

    def input(self, cpu, port, size, user):
        if port == 0xc0 and self.reaction is not None:
            self.reaction += 1
        return super().input(cpu, port, size, user)

    def burst(self, value):
        if self.packet is None:
            self.packet = [value]
            return 0x7f
        assert value != self.packet[-1] and value < 0xf0
        self.packet.append(value)
        if len(self.packet) == 2:
            assert value < 128
            return 0x70
        if value == 0xef:
            high, mid, low, *encoded = self.packet[:-1]
            assert 0xc0 <= low < 0xe0
            dest = ((high & 15) << 12) | (mid << 5) | (low & 31)
            data = bytearray()
            payload = iter(encoded)
            for code in payload:
                if code < 0xc0:
                    data.append(code)
                elif code <= 0xde:
                    data.extend([data[-1]] * (code - 0xbf))
                else:
                    assert 0xe0 <= code <= 0xe3
                    suffix = next(payload)
                    assert 0xd0 <= suffix <= 0xdf
                    data.append(0xc0 + (code-0xe0)*16 + (suffix-0xd0))
            assert 0 < len(data) <= 256 and dest + len(data) <= len(self.page)
            self.page[dest:dest+len(data)] = data
            self.packet = None
            self.bursts += 1
            self.next_cmd = 0x60
        return value

    def rectangle(self, cpu, value):
        """Bytes between the start and EFh arrive without waiting for a reply."""
        if self.rect is None:
            assert value != self.commands[-1] and self.next_cmd == 0x60
            self.commands.append(value)
            self.rect = [value]
            self.previous, self.stale, self.reply = self.reply, 3, 0x7f
            if self.reaction is not None:
                self.reactions.append(self.reaction)
                self.reaction = None
            return
        assert not self.stale, 'data before the receiver was ready'
        assert not cpu.reg_read(UC_X86_REG_EFLAGS) & 0x200, 'interruptible packet'
        self.rect.append(value)
        start, *body = self.rect
        if len(body) < 5:
            return
        crc = 0
        for byte in [start] + body[:4]:
            crc ^= byte
            for _ in range(8):
                crc = (crc << 1 ^ (crc >> 7) * 0x107) & 0xff
        assert body.pop(4) == crc
        dest, width, rows = body[0] << 8 | body[1], (start & 1) << 8 | body[2], body[3]
        size = width * rows
        pitch, end = (80, 16000) if len(self.page) == 16384 else (320, len(self.page))
        assert 0 < size <= (320 if rows == 1 else 256) and width <= pitch
        assert dest + (rows-1)*pitch + width <= end
        if len(body) < size + 7:
            return
        total = dest + width + rows*256
        for y in range(rows):
            row = body[4+y*width:4+(y+1)*width]
            if width & 1:               # a single byte, then words
                total += row.pop(0)
            total += sum(row[::2]) + sum(row[1::2])*256
        assert body[-3:] == [total & 255, total >> 8 & 255, 0xef]
        self.rect = None
        self.commands.append(value)
        self.previous, self.stale, self.reply = 0x7f, 3, 0xa5
        if self.rejects:
            self.rejects -= 1
            self.reply = 0x5a
            self.reaction = 0
            return
        for y in range(rows):
            row = bytes(body[4+y*width:4+(y+1)*width])
            if pitch == 320:
                self.page[dest+y*320:dest+y*320+width] = row
                continue
            for at, pixels in enumerate(row, dest + y*80):  # the page is interlaced
                line, x = divmod(at, 80)
                self.page[(line & 1)*8192 + (line >> 1)*80 + x] = pixels
        self.rects += 1

    def output(self, cpu, port, size, value, user):
        if port == 0xc0 and value == 0xf0 and (self.rect is None or not self.online):
            self.page = self.packet = self.rect = None   # a new session
            self.fast = False
        if (self.fast and port == 0xc0 and self.mode == 'video' and self.online
                and (self.rect is not None or self.packet is None and value & 0xfc == 0x10)):
            self.rectangle(cpu, value)
            return
        if port == 0xc0 and self.page is not None and self.commands and value == self.commands[-1]:
            return                                      # U4 holds a level, so the module sees no change
        if (self.fast and port == 0xc0 and self.mode == 'video'
                and (self.packet is not None or value >> 4 == 11 and len(self.page) == 0xfd00)):
            self.commands.append(value)
            self.previous, self.stale = self.reply, 3
            self.reply = self.burst(value)
            assert self.reply != self.previous
            return
        super().output(cpu, port, size, value, user)
        if port != 0xc0 or self.mode != 'video' or value >> 4 != 9:
            return
        op, data = self.words[-1]
        if op == 14 and data in (0x4c, 0x4e):
            self.fast = True
            self.page = bytearray(16384 if data == 0x4c else 0xfd00)
            self.address = 0
        elif self.page is not None:
            if op == 14 and data in (0x46, 0x54):
                self.last_page = self.page
                self.fast = False
                self.page = None
            elif (op, data) == (14, 0x4d):
                self.reply = 0xa0 | self.held
                self.frames += 1
            elif op == 14 and data >> 5 == 3:           # one pixel in mode 4, bit 4 for XOR
                shift = 6 - 2*(data >> 2 & 3)
                old = self.page[self.address] & (255 if data & 16 else 255 ^ 3 << shift)
                self.page[self.address] = old ^ (data & 3) << shift
            elif op == 14 and data >> 6 == 2:
                self.address = (data & 63) << 8
            elif op == 8 and len(self.page) == 0xfd00:
                self.address = data << 8
            elif op == 10:
                self.address |= data
            elif op == 12:
                self.page[self.address] = data
                self.address += 1


class GraphicsBoard(Graphics, VideoBoard):
    pass


class GraphicsCard(Graphics, CardBoard):
    pass


class GameCard(GraphicsCard):
    """An absent module ignores the rest of a packet. Pixels may look like disk commands."""
    def output(self, cpu, port, size, value, user):
        if port != 0xc0 or self.online or value == 0xf0:
            super().output(cpu, port, size, value, user)


def without_interlace(page):
    """The rows of mode 4 one after another."""
    return b''.join(bytes(page[(y & 1)*8192 + (y >> 1)*80:][:80]) for y in range(200))


class GraphicsTest(unittest.TestCase):
    def run_program(self, board, code):
        image = pc.image_builder.build(fw.BIOS.with_name('os-boot.bin').read_bytes(),
            fw.BIOS.with_name('os-kernel.bin').read_bytes(), [('SHOW.COM', pc.com(code))])
        with patch.object(fw, 'Board', board):
            s = pc.Session(image)
        s.boot()
        s.until()
        self.assertIn(b'!', s.command('RUN SHOW'))
        return s.board

    def test_text_geometry_and_cursor_bounds(self):
        b = self.run_program(GraphicsBoard, """
            xor ax,ax
            mov es,ax
            xor bx,bx
        %macro check_page 2
            mov ax,%1
            int 10h
            jc .fail
            mov ah,0fh
            int 10h
            cmp ax,(%2 << 8) | %1
            jne .fail
            cmp word [es:044ah],%2
            jne .fail
            cmp word [es:044ch],%2*25*2
            jne .fail
            cmp byte [es:0484h],24
            jne .fail
            cmp word [es:0450h],0
            jne .fail
            mov dx,1800h+%2-1
            mov ah,2
            int 10h
            inc dl                   ; outside the page
            mov ah,2
            int 10h
            mov ah,3
            int 10h
            cmp dx,1800h+%2
            jne .fail
            dec dl
            mov ah,2
            int 10h
            mov ax,0e58h
            int 10h
            cmp word [es:0450h],1800h
            jne .fail
        %endmacro
            check_page 1,40
            check_page 3,80
            mov ax,5
            int 10h
            jnc .fail
            cmp byte [es:0449h],3
            jne .fail
            mov ax,0e21h
            int 10h
        .fail:
            ret
        """)
        index = b.words.index((14, 0x54))
        for col in (39, 0xa7):  # back on the page, the cursor is visible again
            index = b.words.index((8, ord('X')), index + 1)
            self.assertEqual(b.words[index-3:index], [(14, col), (14, 0x40), (14, 0x48)])

    def test_video_demo_from_sd(self):
        b = GraphicsCard()
        b.choose()
        b.keys.append(13)
        b.run_until(b'A> ')
        for key, mode, cols in [(b'run video\r', 1, 40), (b'2', 3, 80),
                                (b'3', 4, 40), (b'1', 1, 40)]:
            b.tx.clear()
            b.keys.extend(key)
            b.run_until(b'Esc Exit')
            self.assertEqual(b.cpu.mem_read(0x449, 3), bytes([mode, cols, 0]))
            if mode == 4:
                for bank in (0, 0x2000):
                    start = bank + 16 * 80 + 4
                    self.assertEqual(b.page[start:start+72],
                                     b'\x55'*18 + b'\xaa'*18 + b'\xff'*18 + bytes(18))
            else:
                self.assertIsNone(b.page)
                self.assertIn(b'%dx25' % cols, b.tx)
                self.assertEqual(bytes(b.lcd[0x40:0x54]).rstrip(), b'VIDEO + UART %dX25' % cols)
        b.keys.append(27)
        b.run_until(b'A> ')
        self.assertEqual(b.cpu.mem_read(0x449, 3), b'\x03\x50\0')

    def test_graphics_timeout_restores_last_text_page_size(self):
        class LostLink(GraphicsBoard):
            def output(self, cpu, port, size, value, user):
                if port == 0xc0 and self.page is not None and value == 0xe8:
                    self.online = False  # first address strobe after mode 04h
                super().output(cpu, port, size, value, user)

        self.run_program(LostLink, """
            mov ax,1
            int 10h
            jc .fail
            mov ax,4
            int 10h
            jc .fail
            xor bx,bx
            xor cx,cx
            xor dx,dx
            mov ax,0c01h
            int 10h
            jnc .fail
            mov ah,0fh
            int 10h
            cmp ax,2801h
            jne .fail
            xor ax,ax
            mov es,ax
            cmp word [es:044ch],2000
            jne .fail
            mov ax,0e21h
            int 10h
        .fail:
            ret
        """)

    def test_graphics_bounds_palette_and_text_restore(self):
        b = self.run_program(GraphicsBoard, """
            mov ax,4
            int 10h
            jc .fail
            mov ah,0fh
            int 10h
            cmp ax,2804h
            jne .fail
            mov ah,8                 ; there is no text page to read
            xor bx,bx
            int 10h
            jnc .fail
            mov ax,0b00h
            mov bx,100h
            int 10h
            mov ax,0c83h
            xor bx,bx
            mov dx,199
            mov cx,319
            int 10h
            jc .fail
            inc cx
            int 10h
            jnc .fail
            mov ah,80h
            mov dx,3fffh
            mov cx,2
            mov si,pixels
            int 10h
            jnc .fail
            dec dx
            mov ah,80h
            mov si,0ffffh
            int 10h
            jnc .fail
            mov ah,80h
            mov si,pixels
            int 10h
            jc .fail
            mov ax,3
            int 10h
            mov ah,0fh
            int 10h
            cmp ax,5003h
            jne .fail
            mov ax,0e21h
            int 10h
        .fail:
            ret
        pixels: db 055h,0aah
        """)
        start = b.words.index((14, 0x4c))
        self.assertEqual(b.words[start:start+11], [
            (14, 0x4c), (14, 0x49), (14, 0xd0), (14, 0xbf), (10, 0x3f), (14, 0x7f),
            (14, 0xbf), (10, 0xfe), (12, 0x55), (12, 0xaa), (14, 0x54)])
        self.assertIsNone(b.page)

    def test_indexed_page_and_dac(self):
        b = self.run_program(GraphicsBoard, """
            mov ax,13h
            int 10h
            jc .fail
            mov ah,0fh
            int 10h
            cmp ax,2813h
            jne .fail
            mov ax,0c01h
            xor bx,bx
            int 10h
            jnc .fail
            mov ah,80h
            mov cx,3
            mov si,pixels
            mov dx,0fcfeh
            int 10h
            jnc .fail
            mov ah,80h
            dec dx
            int 10h
            jc .fail
            mov cx,1
            mov dx,0f9ffh
            int 10h
            jc .fail
            mov ax,3
            int 10h
            mov ax,0e21h
            int 10h
        .fail:
            ret
        pixels: db 255,0,31
        """)
        start = b.words.index((14, 0x4e))
        self.assertEqual(b.words[start:start+2], [(14, 0x4e), (14, 0x54)])
        self.assertEqual(b.bursts, 2)
        self.assertEqual(b.last_page[0xfcfd:], bytes([255, 0, 31]))
        self.assertEqual(b.last_page[0xf9ff], 255)
        self.assertIsNone(b.page)

    def test_uart_only_rejects_local_modes(self):
        self.run_program(fw.Board, """
            mov ax,1
            int 10h
            jnc .fail
            mov ax,4
            int 10h
            jnc .fail
            mov ax,13h
            int 10h
            jnc .fail
            mov ax,0e21h
            int 10h
        .fail:
            ret
        """)

    def test_vga_burst_all_colors_runs_and_dac(self):
        b = self.run_program(GraphicsBoard, """
            mov ax,13h
            int 10h
            jc .failed
            mov ah,80h
            mov si,colors
            mov cx,256
            mov dx,1234h
            int 10h
            jc .failed
            mov si,solid
            mov dx,0fc00h
            int 10h
            jc .failed
            mov dx,0fc01h
            int 10h
            jnc .failed
            mov ax,0e21h
            int 10h
        .failed:
            ret
        colors:
        %assign i 0
        %rep 256
            db i
        %assign i i+1
        %endrep
        solid: times 256 db 42
        """)
        self.assertEqual(b.bursts, 2)
        # HOME8088 restores the text console at program exit.
        self.assertEqual(b.last_page[0x1234:0x1334], bytes(range(256)))
        self.assertEqual(b.last_page[0xfc00:], bytes([42])*256)
        start = b.commands.index(0x9e) + 1
        self.assertIn(bytes([0xbf, 0x60, 0xc0] + [42, 0xde]*8 + [0xef]),
                      bytes(b.commands[start:]))

    def run_rectangles(self, code, rejects=0, mode=0x13):
        class Board(GraphicsBoard):
            pass
        Board.rejects = rejects
        return self.run_program(Board, f"""
            mov ax,{mode}
            int 10h
            jc .failed
        %macro rect 5                   ; source, stride, width, rows, destination
            mov ax,8100h
            mov si,%1
            mov di,%2
            mov cx,%3
            mov bx,%4
            mov dx,%5
            int 10h
        %endmacro
        """ + code + """
            mov ax,0e21h
            int 10h
        .failed:
            ret
        colors:
        %assign i 0
        %rep 1024
            db (i + i/256) & 255
        %assign i i+1
        %endrep
        """)

    def test_rectangles(self):
        b = self.run_rectangles("""
            rect colors, 256, 256, 4, 1234h     ; four packets
            jc .failed
            cmp cx,256
            jne .failed
            cmp di,256
            jne .failed
            rect colors, 100, 17, 9, 320*150+303 ; clipped source, last columns
            jc .failed
            rect colors, 1, 1, 200, 7
            jc .failed
            rect colors, 0, 320, 3, 320*197     ; one source row three times
            jc .failed
            rect colors, 0, 256, 1, 0fc00h      ; palette, ends at the limit
            jc .failed
        """)
        colors = bytes((i + i//256) & 255 for i in range(1024))
        page = bytearray(0xfd00)
        for y in range(4):
            page[0x1234+y*320:0x1234+y*320+256] = colors[y*256:(y+1)*256]
        for y in range(9):
            page[320*150+303+y*320:320*151+y*320] = colors[y*100:y*100+17]
        for y in range(200):
            page[7+y*320] = colors[y]
        for y in range(197, 200):
            page[y*320:(y+1)*320] = colors[:320]
        page[0xfc00:] = colors[:256]
        self.assertEqual(b.last_page, page)
        self.assertEqual(b.rects, 4 + 1 + 1 + 3 + 1)

    def test_rectangle_bounds(self):
        b = self.run_rectangles("""
        %macro bad 5
            rect %1, %2, %3, %4, %5
            jnc .failed
            cmp ah,86h
            jne .failed
        %endmacro
            bad colors, 320, 0, 1, 0
            bad colors, 320, 321, 1, 0
            bad colors, 320, 1, 0, 0
            bad colors, 320, 1, 201, 0
            bad colors, 320, 2, 1, 0fcffh
            bad colors, 320, 320, 200, 0301h    ; ends one byte past the palette
            bad colors, 320, 1, 2, 0ffffh
            bad 0ffffh, 320, 2, 1, 0            ; source wraps in the segment
            bad 0ff00h, 256, 1, 2, 0
            bad 0, 0ffffh, 1, 3, 0
            push ds
            xor ax,ax
            mov ds,ax
            bad 04ffh, 320, 1, 1, 0             ; vectors and BDA
            mov ax,0a000h
            mov ds,ax
            bad 0, 320, 1, 1, 0
            pop ds
            mov ax,3
            int 10h
            bad colors, 320, 1, 1, 0            ; text mode
        """)
        self.assertEqual(b.rects, 0)
        self.assertEqual(b.last_page, bytes(0xfd00))

    def test_rectangles_in_mode_4(self):
        b = self.run_rectangles("""
            rect colors, 80, 80, 12, 80*21      ; four packets
            jc .failed
            cmp cx,80
            jne .failed
            cmp di,80
            jne .failed
            rect colors+3, 100, 17, 9, 80*150+63 ; clipped source, last columns
            jc .failed
            rect colors, 1, 1, 200, 7
            jc .failed
            rect colors, 0, 80, 2, 80*198       ; ends at the limit
            jc .failed
            mov ax,0c02h                        ; other calls still work between them
            mov cx,2
            xor dx,dx
            int 10h
            jc .failed
            mov ah,80h
            mov si,colors+1
            mov cx,2
            mov dx,2000h+80*50+10               ; an offset in the interlaced page
            int 10h
            jc .failed
            rect colors+9, 3, 3, 1, 80*101+14
            jc .failed
        """, mode=4)
        colors = bytes((i + i//256) & 255 for i in range(1024))
        lines = [bytearray(80) for _ in range(200)]
        for y in range(12):
            lines[21+y][:] = colors[y*80:(y+1)*80]
        for y in range(9):
            lines[150+y][63:] = colors[3+y*100:3+y*100+17]
        for y in range(200):
            lines[y][7] = colors[y]
        for y in 198, 199:
            lines[y][:] = colors[:80]
        lines[0][0] = 2 << 2
        lines[101][10:12] = colors[1:3]
        lines[101][14:17] = colors[9:12]
        page = bytearray(16384)
        for y, line in enumerate(lines):
            page[(y & 1)*8192 + (y >> 1)*80:(y & 1)*8192 + (y >> 1)*80 + 80] = line
        self.assertEqual(b.last_page, page)
        self.assertEqual(b.rects, 4 + 1 + 1 + 1 + 1)

    def test_background_after_a_rectangle(self):
        """The words for colors 30h..3Fh start with EFh, the end of a rectangle."""
        b = self.run_rectangles("""
            rect colors, 80, 80, 2, 0
            jc .failed
            mov ax,0b00h
            mov bx,001ch                        ; background 12 with bright colors
            int 10h
            jc .failed
            mov ax,0b00h
            mov bx,0010h
            int 10h
            jc .failed
            rect colors, 80, 80, 1, 80*5
            jc .failed
            mov ax,0b00h
            mov bx,0010h
            int 10h
            jc .failed
            mov ah,0fh
            int 10h
            cmp al,4                            ; the link and the picture are still there
            jne .failed
        """, mode=4)
        self.assertEqual([w for w in b.words if w[0] == 14 and w[1] >= 0xc0][-3:],
                         [(14, 0xfc), (14, 0xf0), (14, 0xf0)])
        self.assertEqual(b.rects, 2)

    def test_rectangle_bounds_in_mode_4(self):
        b = self.run_rectangles("""
        %macro bad 5
            rect %1, %2, %3, %4, %5
            jnc .failed
            cmp ah,86h
            jne .failed
        %endmacro
            bad colors, 80, 0, 1, 0
            bad colors, 80, 81, 1, 0
            bad colors, 80, 320, 1, 0
            bad colors, 80, 1, 0, 0
            bad colors, 80, 1, 201, 0
            bad colors, 80, 1, 1, 80*200        ; past the last scan line
            bad colors, 80, 80, 3, 80*197+1
            bad colors, 80, 80, 200, 1
            bad colors, 80, 1, 2, 0ffffh
            bad 0ffffh, 80, 2, 1, 0             ; source wraps in the segment
        """, mode=4)
        self.assertEqual(b.rects, 0)
        self.assertEqual(b.last_page, bytes(16384))

    def test_rectangle_retries_and_lost_link(self):
        b = self.run_rectangles("""
            rect colors, 256, 256, 2, 0
            jc .failed
        """, rejects=3)
        self.assertEqual(b.rects, 2)
        starts = [c for c in b.commands if c & 0xfc == 0x10]
        self.assertEqual(starts, [0x11, 0x13, 0x11, 0x13, 0x11])
        # Each retry follows the rejection at once, not after a timeout.
        self.assertEqual(len(b.reactions), 3)
        self.assertLess(max(b.reactions), 12)
        b = self.run_rectangles("""
            rect colors, 256, 256, 2, 0
            jnc .failed
            mov ah,0fh
            int 10h
            cmp al,13h
            je .failed
        """, rejects=4)
        self.assertEqual(b.rects, 0)


@unittest.skipUnless(IMAGE.exists() and DIGGER.exists(), 'build with make msdos3 digger')
class DiggerTest(unittest.TestCase):
    def test_score_io_uses_dos_file(self):
        # Exercise both hooked entry points without playing to a high score.
        # Substitute a caller for main in a private copy of the test floppy.
        image = bytearray(DIGGER.read_bytes())
        entry = pc.root_entry(image, b'DIGGER  COM')
        offset = pc.first_sector(image, entry) * 512 + 0x8181 - 0x100
        caller = pc.com("""
            times 8181h-100h db 0
            mov word [46h],4153h
            call 2c7h
            mov word [46h],0
            call 29dh
            cmp word [46h],4153h
            jne .exit
            mov ax,0e21h
            int 10h
        .exit:
            mov ax,4c00h
            int 21h
        """)[0x8181-0x100:]
        image[offset:offset+len(caller)] = caller
        b = CardBoard.boot_game(image, writable=True, system=IMAGE)
        self.assertIn(b'!', b.command('digger'))
        self.assertIn(b'DIGGER  SCO', b.image_b[pc.ROOT])
        self.assertEqual(b.image, IMAGE.read_bytes())
        self.assertNotIn((7, 39 * 36), b.requests)

    def start(self):
        """Play the game from the title on. Return the vectors from before."""
        self.board = board = GameCard.boot_game(DIGGER.read_bytes(), system=IMAGE)
        vectors = self.vectors()
        board.command('digger', b'Press any key ...')
        self.assertEqual(board.cpu.mem_read(0x449, 1), b'\x04')
        # The BIOS has drawn this text on the display. It is not in the game's
        # page, so nothing may be sent over it before a key is pressed.
        board.advance(1000000)
        self.assertEqual(board.rects, 0)
        board.keys.append(13)
        self.wait_for(lambda: board.page and sum(board.page) > 150000)
        board.advance(500000)
        title = bytes(board.page)
        board.keys.append(13)
        self.wait_for(lambda: board.frames >= 2)
        self.assertGreater(sum(a != b for a, b in zip(title, board.page)), 5000)
        return vectors

    def vectors(self):
        return [self.board.cpu.mem_read(n*4, 4) for n in (8, 9, 0x1c, 0x60)]

    def wait_for(self, condition, limit=120, step=50000):
        board = self.board
        for _ in range(limit):
            board.advance(step)
            if condition():
                return
        self.fail((board.frames, board.commands[-12:], board.tx[-80:]))

    def test_digger_from_sd_and_exit(self):
        vectors = self.start()
        board, cpu, wait_for = self.board, self.board.cpu, self.wait_for
        data = cpu.reg_read(UC_X86_REG_SS) * 16

        def game_word(offset):
            return int.from_bytes(cpu.mem_read(data+offset, 2), 'little')

        # Original game variables, DS=SS. Check real movement and a shot.
        start = game_word(0x3fd0)
        board.held = 2
        board.keys.append(7)  # left
        wait_for(lambda: game_word(0x3fd0) <= start - 8)
        board.held = 0
        board.keys.append(0x12)  # F1
        wait_for(lambda: game_word(0x3fe8) == 0)
        board.keys.append(32)
        wait_for(lambda: game_word(0x64b) & 255 == 0 and not board.keys)
        self.assertGreater(board.rects, 50)

        # During the pause the display holds the page of the game.
        ram = bytes(cpu.mem_read(0, 0xa0000))
        screen = ram.find(without_interlace(board.page))
        self.assertGreater(screen, data)

        # A lost link ends mode 4 and the module drops its page and colors. The
        # game waits, then sends everything.
        def colors():
            """The last word with the palette and the background."""
            return [word for op, word in board.words if op == 14 and word >= 0xc0][-1]

        before = colors()
        board.online = False
        wait_for(lambda: cpu.mem_read(0x449, 1) == b'\x03')
        board.advance(1000000)
        self.assertEqual(cpu.mem_read(0x449, 1), b'\x03')
        board.online = True
        wait_for(lambda: board.page and any(board.page))
        wait_for(lambda: cpu.mem_read(screen, 16000) == without_interlace(board.page))
        self.assertEqual(colors(), before)
        self.assertNotIn(b'B>', board.tx)

        board.keys.append(13)
        frames = board.frames
        wait_for(lambda: board.frames > frames)
        board.keys.append(0x1e)  # F10
        board.run_until(b'\r\nB>')
        self.assertIsNone(board.page)
        self.assertEqual(cpu.mem_read(0x449, 1), b'\x03')
        self.assertEqual(vectors, self.vectors())
        self.assertFalse(board.absent_accesses)
        self.assertFalse(any(op in (4, 7) for op, _ in board.requests))
        board.tx.clear()
        board.keys.extend(b'ver\r')
        board.run_until(VERSION)

    def test_exit_when_the_display_stays_away(self):
        vectors = self.start()
        self.wait_for(lambda: self.board.rect, 4000, 37)    # in the middle of a packet
        self.board.online = False
        self.board.tx.clear()
        self.board.run_until(b'\r\nB>', 200)
        self.assertIn(b'Digger requires Smart IO graphics.', self.board.tx)
        self.assertEqual(self.vectors(), vectors)
        self.assertEqual(self.board.cpu.mem_read(0x449, 1), b'\x03')


@unittest.skipUnless(DIGGER.exists(), 'build with make digger')
class DirectDiggerTest(unittest.TestCase):
    """Call single routines of the game with the adapter's page and no BIOS."""
    CODE, DATA, RETURN = 0x1000, 0x18e7, 0xfff0
    PAGE = CODE + 0x1900
    PIXELS, MASKS, BUFFERS = 0x8000, 0x9000, 0xa000     # in the game's data segment, for the tests
    PRESENT, LOOP, DRAW = 0x71e7, 0x88bd, 0x3d4e
    CREATE, PLACE, REMOVE, MOVE, PICTURE = 0x675, 0x6d2, 0x6f4, 0x705, 0x725
    UNCOVER, COVER, STAMP, CHARACTER, FILL = 0x770, 0x797, 0x7ce, 0x806, 0x44c

    def setUp(self):
        image = DIGGER.read_bytes()
        entry = pc.root_entry(image, b'DIGGER  COM')
        start, size = pc.first_sector(image, entry) * 512, struct.unpack_from('<I', image, entry + 28)[0]
        self.rnd = random.Random(1)
        self.cpu = cpu = Uc(UC_ARCH_X86, UC_MODE_16)
        cpu.mem_map(0, 0x100000)
        cpu.mem_write(self.CODE*16 + 0x100, image[start:start+size])
        cpu.mem_write(self.CODE*16 + 2, b'\0\xa0')
        self.mode, self.display, self.rectangles, self.clocks = 4, bytearray(16000), 0, 0
        cpu.hook_add(UC_HOOK_INTR, self.interrupt)
        cpu.hook_add(UC_HOOK_INSN, self.counter, aux1=UC_X86_INS_IN)
        for register, value in ((UC_X86_REG_CS, self.CODE), (UC_X86_REG_DS, self.CODE), (UC_X86_REG_ES, self.CODE),
                                (UC_X86_REG_SS, self.CODE), (UC_X86_REG_SP, 0xfffe), (UC_X86_REG_EFLAGS, 2)):
            cpu.reg_write(register, value)
        cpu.emu_start(self.CODE*16 + 0x100, self.CODE*16 + 0x104, count=100000)
        self.assertEqual(cpu.reg_read(UC_X86_REG_IP), 0x104)
        self.poke(0x618, 0x61a)                         # the numbers in reverse, sprites are drawn in this order
        self.order = list(range(15, -1, -1))
        self.poke(0x61a, *self.order)

    def poke(self, offset, *words):
        self.cpu.mem_write(self.DATA*16 + offset, struct.pack(f'<{len(words)}H', *words))

    def page(self):
        return bytes(self.cpu.mem_read(self.PAGE*16, 16000))

    def elapse(self, clocks):
        """Move the PIT and the BIOS ticks on."""
        self.clocks += clocks
        self.cpu.mem_write(0x46c, struct.pack('<I', self.clocks >> 16))

    def counter(self, cpu, port, size, user):
        self.assertEqual(port, 0x40)
        self.high = not getattr(self, 'high', True)
        if not self.high:
            self.latched = -self.clocks & 0xffff
        return self.latched >> 8 if self.high else self.latched & 255

    def interrupt(self, cpu, number, user):
        ax, flags = cpu.reg_read(UC_X86_REG_AX), cpu.reg_read(UC_X86_REG_EFLAGS) & ~0x41
        if number == 0x16:                              # no key, nothing held
            self.assertEqual(ax >> 8, 1)
            self.elapse(500)
            flags |= 0x40
        else:
            self.assertEqual(number, 0x10)
            if ax >> 8 == 0x0f:
                ax = 0x2800 | self.mode
            else:
                self.assertEqual(ax >> 8, 0x81)
                rows, width, stride, target = (cpu.reg_read(r) for r in (
                    UC_X86_REG_BX, UC_X86_REG_CX, UC_X86_REG_DI, UC_X86_REG_DX))
                self.assertTrue(rows and 0 < width <= 80 and target % 80 + width <= 80)
                self.assertLessEqual(target + (rows-1)*80 + width, 16000)
                source = cpu.reg_read(UC_X86_REG_DS)*16 + cpu.reg_read(UC_X86_REG_SI)
                for y in range(rows):
                    self.display[target+y*80:target+y*80+width] = cpu.mem_read(source + y*stride, width)
                self.rectangles += 1
        cpu.reg_write(UC_X86_REG_AX, ax)
        cpu.reg_write(UC_X86_REG_EFLAGS, flags)

    def call(self, offset, *words, stop=RETURN):
        cpu, sp = self.cpu, 0xe000 - 2*len(words) - 2
        self.poke(sp, self.RETURN, *words)
        saved = {UC_X86_REG_BP: 0x3333, UC_X86_REG_DS: self.DATA, UC_X86_REG_ES: self.DATA}
        for register, value in (*saved.items(), (UC_X86_REG_CS, self.CODE), (UC_X86_REG_SS, self.DATA),
                                (UC_X86_REG_SP, sp), (UC_X86_REG_EFLAGS, 2)):
            cpu.reg_write(register, value)
        cpu.emu_start(self.CODE*16 + offset, self.CODE*16 + stop, count=5000000)
        self.assertEqual(cpu.reg_read(UC_X86_REG_IP), stop)
        self.assertEqual({r: cpu.reg_read(r) for r in saved}, saved)
        self.assertFalse(cpu.reg_read(UC_X86_REG_EFLAGS) & 0x400)
        return cpu.reg_read(UC_X86_REG_AX)

    def picture(self, n, width, height):
        """Random pixels and mask at the addresses that belong to number n."""
        image, mask = self.PIXELS + n*96, self.MASKS + n*96
        pixels, keep = self.rnd.randbytes(width*height), self.rnd.randbytes(width*height)
        self.cpu.mem_write(self.DATA*16 + image, pixels)
        self.cpu.mem_write(self.DATA*16 + mask, keep)
        return image, mask, (width, height, pixels, keep)

    @staticmethod
    def stamp(page, x, y, picture):
        width, height, pixels, keep = picture
        for n in range(width*height):
            at = (y + n//width)*80 + x//4 + n%width
            if at < len(page):
                page[at] = page[at] & keep[n] | pixels[n]

    def test_sprites_and_changed_areas(self):
        rnd, ground = self.rnd, bytearray(self.rnd.randbytes(16000))
        self.cpu.mem_write(self.PAGE*16, bytes(ground))
        self.display[:] = ground
        shown, sizes = {}, {}
        for n in range(16):
            sizes[n] = (2, 7) if n == 15 else (4, 15)
            image, mask, _ = self.picture(n, *sizes[n])
            self.call(self.CREATE, n, image, mask, self.BUFFERS + n*64, *sizes[n], 0, 0)

        def touching(x, y, width, height, but=None):
            return sum(1 << n for n, (left, top, (wide, high, *_)) in shown.items()
                       if n != but and left < x + width*4 and x < left + wide*4 and top < y + height and y < top + high)

        def anywhere(width, height):                    # crowded, up to one row below the picture
            return rnd.randrange(30)*4, rnd.randrange(201 - 60, 202 - height)

        def expected():
            page = bytearray(ground)
            for n in self.order:
                if n in shown:
                    self.stamp(page, *shown[n])
            return page

        kinds = set()
        for turn in range(600):
            n = rnd.randrange(16)
            kind = rnd.choice(('ground', 'text') if rnd.random() < .2 else ('remove', 'move', 'move', 'move'))
            if kind == 'ground':                        # a tunnel or a bag's hole, 2 to 6 bytes wide
                width, height = rnd.randrange(2, 7), rnd.randrange(1, 19)
                x, y = anywhere(width, height)
                image, mask, picture = self.picture(16, width, height)
                self.call(self.UNCOVER, x, y, width, height)
                self.call(self.STAMP, x, y, image, mask, width, height)
                self.stamp(ground, x, y, picture)
                self.call(self.COVER)
            elif kind == 'text':                        # nothing moves up there
                color, x, y = rnd.randrange(4), rnd.randrange(77)*4, rnd.randrange(100)
                glyph = rnd.randbytes(36)
                self.cpu.mem_write(self.DATA*16 + self.PIXELS + 2000, b'\3\x0c' + glyph)
                self.call(self.CHARACTER, x + rnd.randrange(4), y, self.PIXELS + 2000, color)
                self.stamp(ground, x, y, (3, 12, bytes(b & color*0x55 for b in glyph), bytes(36)))
            elif kind == 'remove':
                self.call(self.REMOVE, n) if n in shown else None
                shown.pop(n, None)
            else:
                image, mask, picture = self.picture(n, *sizes[n]) if n not in shown or rnd.random() < .5 else (
                    self.PIXELS + n*96, self.MASKS + n*96, shown[n][2])
                x, y = anywhere(*sizes[n])
                if n in shown and rnd.random() < .7:    # one step
                    x = max(0, min(304, shown[n][0] + rnd.choice((-4, 0, 4))))
                    y = max(0, min(201 - sizes[n][1], shown[n][1] + rnd.choice((-3, 0, 3))))
                self.call(self.PICTURE, n, image, mask, *sizes[n], 0, 0)
                kind = 'move' if n in shown else 'place'
                hits = self.call(self.MOVE if n in shown else self.PLACE, n, x + rnd.randrange(4), y)
                self.assertEqual(hits, touching(x, y, *sizes[n], n), (turn, kind))
                shown[n] = x, y, picture
            kinds.add(kind)
            page = self.page()
            self.assertTrue(page == expected(), (turn, kind))
            if rnd.random() < .5:
                self.call(self.PRESENT)
                self.assertTrue(self.display == page, (turn, kind))
        self.assertEqual(kinds, {'ground', 'text', 'remove', 'place', 'move'})
        self.call(self.PRESENT)
        self.rectangles = 0
        self.call(self.PRESENT)                         # nothing has changed
        self.assertEqual(self.rectangles, 0)

    def test_more_areas_than_the_list_holds(self):
        image, mask, picture = self.picture(16, 2, 3)
        page = bytearray(16000)
        for n in range(40):
            x, y = n % 8 * 40, n // 8 * 40
            self.call(self.STAMP, x, y, image, mask, 2, 3)
            self.stamp(page, x, y, picture)
        self.call(self.PRESENT)
        self.assertEqual(self.display, page)
        self.assertLessEqual(self.rectangles, 16)
        self.call(self.FILL, 2)
        self.call(self.PRESENT)
        self.assertEqual(self.display, b'\xaa' * 16000)

    def test_wall_and_emerald_checks(self):
        page = self.rnd.randbytes(16000)
        self.cpu.mem_write(self.PAGE*16, page)
        for _ in range(200):
            x, y = self.rnd.randrange(320), self.rnd.randrange(200)
            self.assertEqual(self.call(0x55c7, x, y), page[y*80 + x//4])
        self.cpu.mem_write(self.DATA*16 + 0x4009, b'\xff' + bytes(150) + b'\xff')
        for player in 1, 2:
            self.poke(0x40a0, player)
            self.assertEqual(self.call(0x59b5), 0)
            for field in 0, 1, 74, 149:
                for value in 1, 2:
                    self.cpu.mem_write(self.DATA*16 + 0x400a + field, bytes([value]))
                    self.assertEqual(self.call(0x59b5) != 0, value == player)
                self.cpu.mem_write(self.DATA*16 + 0x400a + field, b'\0')

    def test_steps_start_every_eighth_of_a_second(self):
        step, poll = 1193182 // 8, 501
        self.elapse(12345678)
        starts = []
        # The loop of an animation runs up to the point where the game goes on.
        for work in (0, 0, 50000, step - 2000, step + 60000, 10000, 10000, 5*step, 10000, step + 100000, 0, 0):
            self.elapse(work)
            self.call(self.LOOP, stop=self.DRAW)
            starts.append(self.clocks)
        gaps = [b - a for a, b in zip(starts, starts[1:])]
        for gap, wanted in zip(gaps, (step, step, step, step + 60000, step - 60000, step, 5*step, step,
                                      step + 100000, step - 100000, step)):
            self.assertAlmostEqual(gap, wanted, delta=2*poll)
