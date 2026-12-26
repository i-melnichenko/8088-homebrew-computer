"""Exercise Smart IO graphics on the ROM and the supplied Digger under DOS."""
import unittest
from unittest.mock import patch

from unicorn.x86_const import UC_X86_REG_EFLAGS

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

    def test_digger_from_sd_and_exit(self):
        board = GraphicsCard.boot_game(DIGGER.read_bytes(), system=IMAGE)
        vectors = [board.cpu.mem_read(n*4, 4) for n in (8, 9, 0x60)]
        board.command('digger', b'Press any key ...')
        self.assertEqual(board.cpu.mem_read(0x449, 1), b'\x04')

        def wait_for(condition):
            for _ in range(120):
                board.advance(50000)
                if condition():
                    return
            self.fail((board.frames, board.commands[-12:], board.tx[-80:]))

        board.keys.append(13)
        wait_for(lambda: board.page and sum(board.page) > 150000)
        board.advance(500000)
        title = bytes(board.page)
        board.keys.append(13)
        wait_for(lambda: board.frames >= 2)
        self.assertGreater(sum(a != b for a, b in zip(title, board.page)), 5000)
        data = board.cpu.reg_read(fw.UC_X86_REG_SS) * 16
        def game_word(offset):
            return int.from_bytes(board.cpu.mem_read(data+offset, 2), 'little')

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
        board.keys.append(13)
        before = board.frames
        wait_for(lambda: board.frames > before)
        board.keys.append(0x1e)  # F10
        board.run_until(b'\r\nB>')
        self.assertIsNone(board.page)
        self.assertEqual(board.cpu.mem_read(0x449, 1), b'\x03')
        self.assertEqual(vectors, [board.cpu.mem_read(n*4, 4) for n in (8, 9, 0x60)])
        self.assertFalse(board.absent_accesses)
        self.assertFalse(any(op in (4, 7) for op, _ in board.requests))
        board.tx.clear()
        board.keys.extend(b'ver\r')
        board.run_until(VERSION)
