"""Exercise Smart IO graphics on the ROM and the supplied Digger under DOS."""
import unittest
from unittest.mock import patch

from test_sd_boot import CardBoard, IMAGE, VideoBoard, fw, pc

DIGGER = IMAGE.with_name('digger.img')


class Graphics:
    """Track only confirmed graphics words, leaving text and SD to their models."""
    page = None
    held = frames = 0
    fast = False
    packet = None
    bursts = 0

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

    def output(self, cpu, port, size, value, user):
        if (self.fast and port == 0xc0 and self.mode == 'video'
                and (self.packet is not None or value >> 4 == 11)):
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
            self.fast = data == 0x4e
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
        self.assertEqual(b.words[start:start+10], [
            (14, 0x4c), (14, 0xd0), (14, 0xbf), (10, 0x3f), (14, 0x7f),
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


@unittest.skipUnless(IMAGE.exists() and DIGGER.exists(), 'build with make msdos digger')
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
        b = CardBoard.boot_game(image, writable=True)
        self.assertIn(b'!', b.command('digger'))
        self.assertIn(b'DIGGER  SCO', b.image_b[pc.ROOT])
        self.assertEqual(b.image, IMAGE.read_bytes())
        self.assertNotIn((7, 39 * 36), b.requests)

    def test_digger_from_sd_and_exit(self):
        board = GraphicsCard.boot_game(DIGGER.read_bytes())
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
        board.run_until(b'MS-DOS Version  2.00')
