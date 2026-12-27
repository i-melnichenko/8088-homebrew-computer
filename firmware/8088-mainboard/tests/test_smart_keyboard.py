"""One ROM, with an optional Smart IO module at C0h."""
import binascii
from collections import deque
import random
import struct
import unittest
from unittest.mock import patch

import test_bios as fw
import test_pc as pc
from dos_session import DOSSession, IMAGE, VERSION


def key_record(code):
    """Payloads of a key that has no short form."""
    return bytes((0x1c, 0x20 + (code >> 12), 0x20 + (code >> 6 & 63), 0x20 + (code & 63)))


def repeat_record(code):
    """The same for a held key."""
    record = bytearray(key_record(code))
    record[1] |= 0x10
    return bytes(record)


def modifiers(low, high=0):
    """AL and AH of INT 16h/AH=12h, without the toggle keys held in AH."""
    return b'\x1a' + key_record(high << 8 | low)[1:]


class SmartBoard(fw.Board):
    """U4 retains OUT. U8 may still contain the previous reply for several INs."""
    def __init__(self, *args, **kwargs):
        self.keys = deque()
        self.commands = []
        self.reply = self.previous = 0xff
        self.stale = 0
        self.online = True
        self.mode = None
        self.record_left = 0
        super().__init__(*args, **kwargs)

    def next_key(self):
        if not self.keys:
            return 0
        payload = self.keys.popleft()
        if self.record_left and 0x20 <= payload < 0x60:
            self.record_left -= 1
        else:
            self.record_left = 3 if payload in (0x1a, 0x1c) else 0
        return payload

    def drop_record(self):
        """The module never continues a record in a new session."""
        while self.record_left and self.keys and 0x20 <= self.keys[0] < 0x60:
            self.next_key()
        self.record_left = 0

    def input(self, cpu, port, size, user):
        if port != 0xc0:
            return super().input(cpu, port, size, user)
        assert size == 1
        if not self.online:
            return 0xff
        if self.stale:
            self.stale -= 1
            return self.previous
        return self.reply

    def output(self, cpu, port, size, value, user):
        if port != 0xc0:
            return super().output(cpu, port, size, value, user)
        assert size == 1
        self.commands.append(value)
        self.previous, self.stale = self.reply, 3
        if value == 0xf0:
            self.drop_record()
            self.mode, self.reply = 'hello', 0x4b
        elif value == 0xf1 and self.mode == 'hello':
            self.mode, self.reply = 'bios', 0xc2
            self.next_cmd = 0x60
        elif value == 0xf2:
            self.mode = None
        elif self.mode == 'bios':
            assert value == self.next_cmd, (value, self.next_cmd)
            self.next_cmd ^= 1
            self.reply = ((value & 1) << 7) | self.next_key()


class SmartTest(fw.FirmwareTest):
    def test_raw_keyboard_filters_noise_without_changing_serial_reads(self):
        self.board = SmartBoard()
        result = self.run_api('''
            mov cx, 4
        .peek:
            mov ah, 1
            int 16h
            jnz .fail
            loop .peek
            xor ah, ah
            int 16h
            mov [results], ax
            xor dx, dx
            mov ah, 2
            int 14h
            mov [results+2], al
        .fail:
        ''', incoming=b'\x00\x80\xfc\xfeq\xfe')
        self.assertEqual(result[:3], b'q\x10\xfe')

    def test_empty_slot_keeps_uart_and_never_queues_phantom_keys(self):
        class EmptySlot(SmartBoard):
            def input(self, cpu, port, size, user):
                if port == 0xc0:
                    return self.level
                return super().input(cpu, port, size, user)

        for level in (0x00, 0xff, 0x4b, 0xc2):
            with self.subTest(level=level):
                EmptySlot.level = level
                self.board = EmptySlot()
                result = self.run_api('''
                xor ah, ah
                int 16h
                mov [results], ax
                mov cx, 500
        .check: mov ah, 1
                int 16h
                jnz .fail
                loop .check
                mov byte [results+2], 1
        .fail:
                ''', incoming=b'q')
                self.assertEqual(result[:3], b'q\x10\x01')
                if level != 0x4b:
                    self.assertEqual(self.board.commands, [0xf0])

    def test_keyboard_only_session_keeps_uart_video_and_lcd_status(self):
        board = SmartBoard()
        self.assertEqual(board.mode, 'bios')
        self.assertEqual(board.screen()[2].strip(), 'SMART IO CONNECTED')
        self.assertEqual(board.cpu.mem_read(0x449, 5), b'\x03\x50\0\xa0\x0f')
        self.assertEqual(board.cpu.mem_read(0x484, 1), b'\x18')
        board.keys.extend(b'\rwWsS\r\r')  # Enter at POST, then a burst while the error is up
        board.advance(180000)
        self.assertEqual(board.screen()[1].strip(), 'Need IRQ0 timer')
        self.assertEqual(board.transact(fw.PING), b'\0')

    def test_lcd_output_preserves_video_page_and_cursor(self):
        self.board = VideoBoard()
        result = self.run_api('''
            mov ax, 0200h
            xor bx, bx
            mov dx, 0609h
            int 10h
            mov ah, 1
            int 60h
            mov si, message
            mov ah, 5
            int 60h
            mov ah, 3
            int 10h
            mov [results], dx
            mov ah, 0fh
            int 10h
            mov [results+2], ax
        ''', data="message: db 'PRIVATE',0")
        self.assertEqual(result[:4], bytes([9, 6, 1, 40]))
        self.assertEqual(bytes(self.board.lcd[:7]), b'PRIVATE')
        self.assertNotIn(b'PRIVATE', self.board.text())
        self.assertNotIn(b'PRIVATE', self.board.tx)

    def test_peek_repeated_keys_and_empty_queue(self):
        self.board = SmartBoard()
        self.board.keys.extend(b'\x01\x02\x03aa\x05' + key_record(0x2e03) + key_record(0x2c1a) + b'\x1e')
        result = self.run_api('''
        mov di, results
.peek:  mov ah, 1
        int 16h
        jz .peek
        stosw
        mov ah, 1
        int 16h
        stosw
        mov cx, 6
.get:   xor ah, ah
        int 16h
        stosw
        loop .get
        mov cx, 40
.check: mov ah, 1
        int 16h
        jnz .fail
        loop .check
        mov byte [results+16], 1
.fail:
        ''')
        self.assertEqual(result[:17], b'a\x1e'*4+b'\x00\x48\x03\x2e\x1a\x2c\x00\x44\x01')

    def test_standard_and_enhanced_keys_match_the_ibm_bios(self):
        # Verified against KEYBRD.ASM of the PC/XT (01/10/86).
        def standard(code):
            high, low = code >> 8, code & 255
            if high == 0xe0:
                return (0x1c00 if low in (10, 13) else 0x3500) | low
            if high > 0x84 or high and low == 0xf0:
                return None
            return high << 8 if high and low == 0xe0 else code

        def enhanced(code):
            return code & 0xff00 if code >> 8 and code & 255 == 0xf0 else code

        codes = [0x1e61, 0x0221, 0x48e0, 0x4800, 0x4838, 0x53e0, 0x7800, 0x8400, 0x8500, 0x84e0,
                 0x85e0, 0xa500, 0x01f0, 0x0ef0, 0x00f0, 0x00e0, 0x00fe, 0xe00d, 0xe00a, 0xe02f,
                 0x3b00, 0x5400, 0x7200, 0x0300, 0x565c, 0x2e03]
        last = 0x1071  # q ends every ring
        for function, translate in ((0, standard), (0x10, enhanced)):
            expected = [k for k in map(translate, codes) if k is not None] + [last]
            for source in ('records', 'stored'):
                with self.subTest(function=function, source=source):
                    self.board = SmartBoard()
                    stored = ''
                    if source == 'records':
                        for code in codes:
                            self.board.keys.extend(key_record(code))
                        self.board.keys.extend(b'q')
                    else:  # fifteen at a time through AH=05h
                        stored = ', '.join(map(str, codes + [last]))
                    result = self.run_api(f"""
                        mov di, results
                        mov si, codes
                    .next:
                        cmp si, codes_end
                        jae .peek
                        lodsw
                        mov cx, ax
                        mov ah, 5
                        int 16h
                        test ax, ax
                        jz .next
                        cmp ax, 1                ; full, store it again later
                        jne .fail
                        sub si, 2
                    .peek:
                        mov ah, {function + 1}
                        int 16h
                        jz .peek
                        mov bx, ax
                        mov ah, {function}
                        int 16h
                        cmp ax, bx
                        jne .fail
                        stosw
                        cmp ax, {last}
                        jne .next
                        mov ah, {function + 1}
                        int 16h
                        jnz .fail
                        stosw
                    .fail:
                    """, data=f'codes: {"dw " + stored if stored else ""}\ncodes_end:')
                    got = struct.unpack(f'<{len(expected)}H', result[:2*len(expected)])
                    self.assertEqual([hex(k) for k in got], [hex(k) for k in expected])

    def test_repeats_never_pile_up_behind_an_unread_key(self):
        self.board = SmartBoard()
        program = '''
            mov cx, 200
        .collect:                        ; polls the module, reads no key
            mov ah, 11h
            int 16h
            loop .collect
            mov di, results
        .get:
            mov ah, 11h
            int 16h
            jz .done
            mov ah, 10h
            int 16h
            stosw
            jmp .get
        .done:
        '''
        # Pressing the same key twice is not a repeat.
        self.board.keys.extend(b'x' + repeat_record(0x2d78) + b'x' + repeat_record(0x8d00) +
                               repeat_record(0x48e0) + key_record(0x2e03) + b'q')
        self.assertEqual(self.run_api(program)[:10], b'x\x2dx\x2d\x03\x2eq\x10\0\0')
        for code in (0x2d78, 0x8d00, 0x48e0):
            self.board.keys.extend(repeat_record(code) * 3)
            self.assertEqual(self.run_api(program)[:4], struct.pack('<HH', code, 0))

    def test_a_record_needs_no_more_calls_than_a_short_key(self):
        for key in (b'a', key_record(0x7800), repeat_record(0x1e61)):
            with self.subTest(key=key):
                self.board = SmartBoard()
                self.board.keys.extend(key)
                result = self.run_api('''
                    xor cx, cx
                .peek:
                    inc cx
                    mov ah, 11h
                    int 16h
                    jz .peek
                    mov [results], cx
                    mov [results+2], ax
                ''')
                calls, code = struct.unpack_from('<HH', result)
                self.assertEqual(code, 0x7800 if key == key_record(0x7800) else 0x1e61)
                self.assertLess(calls, 16)

    def test_modifiers_overtake_waiting_keys(self):
        self.board = SmartBoard()
        # Right Alt and left Ctrl, Caps Lock on and held, while x waits.
        self.board.keys.extend(b'x' + modifiers(0x4c, 0x49) + b'y')
        result = self.run_api("""
            mov ah, 1
        .peek:
            int 16h
            jz .peek
            mov ah, 2
            int 16h
            mov [results], ax
            mov ah, 12h
            int 16h
            mov [results+2], ax
            xor ax, ax
            mov es, ax
            mov ax, [es:0417h]
            mov [results+4], ax
            mov al, [es:0496h]
            mov [results+6], al
            mov ah, 0
            int 16h
            mov [results+7], ax
            mov ah, 10h
            int 16h
            mov [results+9], ax
            mov ax, [es:0480h]
            mov [results+11], ax
            mov ax, [es:0482h]
            mov [results+13], ax
        """)
        self.assertEqual(result[:15], bytes.fromhex('4c00 4c49 4c41 18 782d 7915 1e00 3e00'))

    def test_break_calls_int_1b_and_empties_the_ring(self):
        self.board = SmartBoard()
        self.board.keys.extend(b'ab' + key_record(0) + b'c')
        result = self.run_api("""
            xor ax, ax
            mov es, ax
            mov word [es:1bh*4], handler
            mov [es:1bh*4+2], cs
        .wait:
            mov ah, 2                    ; takes every waiting key
            int 16h
            cmp byte [results], 0
            je .wait
            mov al, [es:0471h]
            mov [results+1], al
            mov ah, 0
            int 16h
            mov [results+2], ax
            mov ah, 0
            int 16h
            mov [results+4], ax
        """, data="""
        handler:
            inc byte [cs:results]
            iret
        """)
        self.assertEqual(result[:6], b'\x01\x80\0\0c\x2e')

    def test_broken_record_and_restarted_module(self):
        class RestartingBoard(SmartBoard):
            def output(self, cpu, port, size, value, user):
                if port == 0xc0 and value in (0x60, 0x61) and self.restart and not self.keys:
                    self.mode, self.restart = None, False
                super().output(cpu, port, size, value, user)

        RestartingBoard.restart = False
        self.board = b = RestartingBoard()
        b.restart = True
        # A lost payload ends the record at the next one that cannot belong to it.
        b.keys.extend(modifiers(2) + key_record(0x7800)[:3] + b'\x05' + key_record(0x7900) + b'q')
        result = self.run_api("""
            mov di, results
            mov cx, 3
        .get:
            mov ah, 0
            int 16h
            stosw
            loop .get
            mov ah, 2
            int 16h
            stosb
        .held:                           ; the new session clears the modifiers
            mov ah, 2
            int 16h
            test al, al
            jnz .held
            mov byte [di], 1
        """)
        self.assertEqual(result[:8], b'\0\x48\0\x79q\x10\x02\x01')
        self.assertEqual(b.commands.count(0xf1), 2)

    @patch.object(fw, 'Board', SmartBoard)
    def test_direct_boot_shell_uart_and_recovery(self):
        session = pc.Session()
        b = session.board
        self.assertEqual(b.transact(fw.KEYBOARD_MODE, b'\2'), b'\0\0')
        self.assertEqual(b.transact(fw.DISK_MOUNT), b'\0')
        self.assertEqual(b.transact(fw.DISK_BOOT), b'\0')
        b.advance(50000)
        session.until()
        b.keys.extend(b'mem\r')
        self.assertIn(b'224 KiB conventional RAM', session.until())
        b.online = False
        b.mode = None
        self.assertIn(b'CITY.COM', session.command('DIR'))
        b.advance(180000)
        b.online = True
        b.keys.extend(b'mem\r')
        self.assertIn(b'224 KiB conventional RAM', session.until(limit=800))
        self.assertFalse(b.absent_accesses)

    @unittest.skipUnless(IMAGE.exists(), 'requires local MS-DOS image')
    @patch.object(fw, 'Board', SmartBoard)
    def test_msdos_ver(self):
        session = DOSSession(IMAGE.read_bytes())
        session.boot()
        session.wait_output(b'\r\nA>')
        start = len(session.output)
        session.board.keys.extend(b'ver\r')
        self.assertIn(VERSION, session.wait_output(b'A>', start))
        self.assertFalse(session.board.absent_accesses)


class VideoBoard(SmartBoard):
    """Model the F5 extension with delayed U8 and independently decoded words."""
    def __init__(self, *args, wait_for_menu=True, **kwargs):
        self.words = []
        self.pending = None
        self.wait_for_menu = wait_for_menu
        super().__init__(*args, **kwargs)
        self.wait_for_menu = False

    def output(self, cpu, port, size, value, user):
        if port != 0xc0 or not self.online:
            return super().output(cpu, port, size, value, user)
        if value == 0xf5 and self.mode == 'hello':
            self.mode, self.pending, self.next_cmd = 'video', None, 0x60
            reply = 0xd5
        elif self.mode == 'video' and value >> 4 in (8, 10, 12, 14):
            assert self.pending is None
            self.pending = value
            reply = 0x7f
        elif self.mode == 'video' and value >> 4 == 9:
            assert self.pending is not None
            self.words.append((self.pending >> 4, (self.pending & 15)*16 + (value & 15)))
            self.pending, self.next_cmd = None, 0x60
            reply = 0xd5
            # Menu fixtures press F2 after the complete POST frame, pass or fail.
            if self.wait_for_menu and self.words[-1] == (14, 0x58) and 'F2 or DEL' in self.tft()[23]:
                self.keys.append(0x13)
                self.wait_for_menu = False
        elif self.mode == 'video' and value in (0x60, 0x61):
            assert self.pending is None and self.next_cmd == value
            self.next_cmd ^= 1
            reply = ((value & 1) << 7) | self.next_key()
        elif self.mode == 'video' and (value == 0xf6 or 0x10 <= value <= 0x51):
            reply = self.empty_drives(value)
        else:
            return super().output(cpu, port, size, value, user)
        self.commands.append(value)
        self.previous, self.reply, self.stale = self.reply, reply, 3

    def empty_drives(self, value):
        """Answer the queries of the main menu: no image in any drive."""
        self.next_cmd = 0x60
        if value == 0xf6:
            self.request = []
            return 0x7f
        if value < 0x50:
            self.request.append(value & 15)
            if len(self.request) < 4:
                return 0xa0 | len(self.request)
            if self.request == [15, 15, 5, 7]:
                return 0x5e  # no clock
            assert self.request in ([5, 0, 0, 0], [9, 0, 0, 0])
            data = bytes(36 if self.request[0] == 5 else 37)
            data += binascii.crc_hqx(data, 0xffff).to_bytes(2, 'little')
            self.record = iter([n for v in data for n in (0xb0 | v >> 4, 0xc0 | v & 15)])
            return 0x50
        return next(self.record)

    def text(self):
        return bytes(v for op, v in self.words if op == 8)

    def tft(self):
        # Replay the actual board-level video commands, including overwrites.
        cells = bytearray(b' ' * 1000)
        attr = 7
        colors = bytearray([attr] * 1000)
        x = y = 0
        corner = 0, 0
        # A partial page stays off the panel until the BIOS presents it.
        end = len(self.words)
        for i in range(end-1, -1, -1):
            if self.words[i] == (14, 0x58):
                break
            if self.words[i] == (14, 0x57):
                end = i
        for op, value in self.words[:end]:
            if op == 14:
                if value < 40:
                    x = value
                elif value < 65:
                    y = value - 40
                elif value == 70:
                    x = y = 0
                    attr = 7
                    cells[:] = b' ' * 1000
                    colors[:] = bytes([attr]) * 1000
                elif value == 0x4b:     # fill text cells in the current color
                    cells[:] = b' ' * 1000
                    colors[:] = bytes([attr]) * 1000
                elif value == 0x5a:
                    corner = x, y
                elif value >= 0xc0:     # scroll a window, 0 clears it
                    window = [(row*40 + corner[0], row*40 + x + 1) for row in range(corner[1], y + 1)]
                    move = value & 31
                    for page, blank in ((cells, 32), (colors, attr)):
                        rows = [page[a:b] for a, b in window]
                        new = [bytes([blank]) * (x + 1 - corner[0])] * (move or len(rows))
                        kept = rows[:-move] if value >= 0xe0 else rows[move:]
                        rows = (new if not move else new + kept if value >= 0xe0 else kept + new)
                        for (a, b), row in zip(window, rows):
                            page[a:b] = row
            elif op == 10:
                attr = value
            elif op == 12:
                cells[y*40+x] = value
                colors[y*40+x] = attr
                x += 1
        self.colors = colors
        # Python leaves the CP437 pointers as control characters.
        page = cells.decode('cp437').translate({0x10: '►', 0x1e: '▲', 0x1f: '▼'})
        return [page[i:i+40].rstrip() for i in range(0,1000,40)]


def module_page(words, cols):
    """Characters and attributes that text_screen.h holds after these words."""
    blank = bytes((32, 7))
    page = [blank] * (25 * cols)
    x = y = 0
    corner = 0, 0
    attr = 7
    for op, value in words:
        if op == 14:
            if value < 40:
                x = value
            elif value < 65:
                y = value - 40
            elif 128 <= value < 168:
                x = value - 88
            elif value in (0x46, 0x54):
                page = [blank] * (25 * cols)
                x = y = 0
                attr = 7
            elif value == 0x5a:
                corner = x, y
            elif value >= 0xc0:
                rows = range(corner[1], y + 1)
                old, move = list(page), value & 31
                for row in rows:
                    source = row - move if value >= 0xe0 else row + move
                    for col in range(corner[0], x + 1):
                        page[row*cols+col] = (old[source*cols+col] if move and source in rows
                                              else bytes((32, attr)))
        elif op == 10:
            attr = value
        elif op == 12:
            page[y*cols+x] = bytes((value, attr))
            if x + 1 < cols:
                x += 1
            elif y < 24:
                x, y = 0, y + 1
        elif op == 8 and value == 13:
            x = 0
        elif op == 8 and value == 8:
            x = max(0, x - 1)
        elif op == 8 and value != 7:
            if value != 10:
                page[y*cols+x] = bytes((value, page[y*cols+x][1]))
                x += 1
                if x < cols:
                    continue
                x = 0
            if y < 24:
                y += 1
            else:
                page = page[cols:] + [bytes((32, page[y*cols+x][1]))] * cols
    return b''.join(page)


class IBMPage:
    """The text page after INT 10h calls, following the IBM PC AT listing."""
    def __init__(self, cols):
        self.cols = cols
        self.cells = [[(32, 7)] * cols for _ in range(25)]
        self.x = self.y = 0

    def bytes(self):
        return bytes(value for row in self.cells for cell in row for value in cell)

    def scroll(self, down, lines, attr, left, top, right, bottom):
        right, bottom = min(right, self.cols - 1), min(bottom, 24)
        height = bottom - top + 1
        window = [row[left:right+1] for row in self.cells[top:bottom+1]]
        lines = height if lines == 0 or lines > height else lines
        blank = [[(32, attr)] * (right - left + 1)] * lines
        window = blank + window[:height-lines] if down else window[lines:] + blank
        for row, cells in zip(self.cells[top:bottom+1], window):
            row[left:right+1] = cells

    def repeat(self, char, count, attr=None):
        at = self.y * self.cols + self.x
        for i in range(at, min(at + count, 25 * self.cols)):
            row, col = divmod(i, self.cols)
            self.cells[row][col] = char, self.cells[row][col][1] if attr is None else attr

    def feed(self):
        if self.y < 24:
            self.y += 1
        else:
            fill = self.cells[self.y][self.x][1]
            self.scroll(False, 1, fill, 0, 0, self.cols - 1, 24)

    def write(self, char, attr=None):
        """AH=0Eh, or one character of AH=13h with an attribute."""
        if char == 13:
            self.x = 0
        elif char == 8:
            self.x = max(0, self.x - 1)
        elif char == 10:
            self.feed()
        elif char != 7:
            self.repeat(char, 1, attr)
            if self.x + 1 < self.cols:
                self.x += 1
            elif attr is None:
                self.x = 0
                self.feed()
            else:                        # AH=13h scrolls before it moves the cursor
                self.feed()
                self.x = 0


def text_calls(rng, cols, page):
    """AX, BX, CX, DX and BP for random text calls, also applied to the page."""
    calls, strings = [], bytearray()

    def call(ax, bx=0, cx=0, dx=0, bp=0):
        calls.append((ax, bx, cx, dx, bp))

    def write(count):
        for _ in range(count):
            char = rng.choice(b'AZaz09#' + bytes((7, 8, 10, 13)))
            page.write(char)
            call(0x0e00 + char)

    for _ in range(90):
        kind = rng.choice(('up', 'down', 'up', 'down', 'color', 'keep', 'keep', 'string',
                           'string', 'string', 'teletype', 'move', 'page'))
        x, y = rng.randrange(cols), rng.choice((rng.randrange(25), 24))
        char, attr = rng.randrange(33, 256), rng.randrange(256)
        if kind in ('up', 'down'):
            left, top = rng.choice((0, rng.randrange(cols))), rng.randrange(25)
            right = rng.choice((rng.randrange(left, cols), cols - 1, 79, 255))
            bottom = rng.choice((rng.randrange(top, 25), 23, 24, 255))
            bottom = max(top, bottom)
            lines = rng.choice((0, 1, 1, 2, 5, 24, 25, 200))
            page.scroll(kind == 'down', lines, attr, left, top, right, bottom)
            call((0x700 if kind == 'down' else 0x600) + lines, attr << 8,
                 top << 8 | left, bottom << 8 | right)
        elif kind in ('color', 'keep'):
            count = rng.choice((0, 1, 3, cols + 7, 3000 if y == 24 else 2))
            call(0x200, dx=y << 8 | x)
            page.x, page.y = x, y
            page.repeat(char, count, attr if kind == 'color' else None)
            call((0x900 if kind == 'color' else 0xa00) + char, attr, count)
        elif kind == 'string':
            option, count, data = rng.randrange(4), rng.choice((0, 1, 9, 30)), bytearray()
            old, color = (page.x, page.y), attr
            if count:
                page.x, page.y = x, y
            for _ in range(count):
                char = rng.choice((7, 8, 10, 13, rng.randrange(33, 256), 65, 176))
                data.append(char)
                if option & 2 and char not in (7, 8, 10, 13):
                    color = rng.choice((color, rng.randrange(256)))
                    data.append(color)
                page.write(char, color)
            if not option & 1:
                page.x, page.y = old
            call(0x1300 + option, attr, count, y << 8 | x, f'strings+{len(strings)}')
            strings += data
        elif kind == 'teletype':
            write(12)
        elif kind == 'move':
            page.x, page.y = x, y
            call(0x200, dx=y << 8 | x)
        else:
            call(0x500)
    return calls, strings


class KeyboardIRQ:
    """Optional ESP32 extension, independent of the video/disk model."""
    def __init__(self, *args, irq_mask=0x20, **kwargs):
        self.irq_mask = irq_mask
        self.held = False
        super().__init__(*args, **kwargs)

    def request_irq(self):
        if self.irq_mask and not self.held:
            self.held = True
            self.pic_pending |= self.irq_mask

    def type_keys(self, keys):
        self.keys.extend(keys)
        if self.commands[-1] == 0xf9:
            self.request_irq()

    def output(self, cpu, port, size, value, user):
        if port != 0xc0:
            return super().output(cpu, port, size, value, user)
        assert not self.pic_in_service  # no mailbox access from the ISR
        if self.held:
            self.held = False
            self.pic_pending &= ~self.irq_mask
        if value in (0xf7, 0xf9):
            assert self.mode in ('bios', 'video') and self.commands[-1] in (0x60, 0x61)
            assert self.reply & 0x7f == 4
            self.commands.append(value)
            self.previous, self.reply, self.stale = self.reply, value - 0x20, 3
            self.next_cmd = 0x60
            if value == 0xf7 or self.keys:
                self.request_irq()
            return
        super().output(cpu, port, size, value, user)
        if value in (0x60, 0x61) and self.mode in ('bios', 'video') and not self.reply & 0x7f:
            self.reply |= 4


class IRQBoard(KeyboardIRQ, VideoBoard):
    pass


class SmartIRQTest(fw.FirmwareTest):
    def test_wake_info_and_diagnostic_restore(self):
        for jumper, irq in [('JP5', 1), ('JP3', 5), ('JP4', 6)]:
            with self.subTest(jumper=jumper, irq=irq):
                self.check_irq_route(irq)

    def check_irq_route(self, irq):
        b = IRQBoard(pic=True, pit='running', irq_delivery='working', irq_mask=1 << irq)
        vector = 0x08 + irq
        mask = 0xee & ~(1 << irq)  # timer, UART and just the selected keyboard line
        self.assertEqual(b.commands.count(0xf7), 1)
        self.assertEqual(b.interrupts.count(vector), 1)
        self.assertEqual(b.pic_mask, mask)
        self.assertEqual(b.transact(fw.IRQ_TEST)[:2], b'\0\0')
        self.assertEqual(b.pic_mask, mask)
        b.advance(50000)
        count = len(b.commands)
        b.advance(100000)
        self.assertLess(len(b.commands) - count, 12)  # only watchdog polls
        b.type_keys(b'\x05\x05')
        b.advance(270000)
        self.assertEqual(b.tft()[22][21:].split(), ['Keyboard', f'IRQ{irq}'])
        self.assertEqual(b.interrupts.count(vector), 2)
        self.assertEqual(b.transact(fw.PING), b'\0')
        # A disconnected jumper after a good probe cannot strand a key.
        b.irq_mask = 0
        b.type_keys(b'\x06\x06')
        b.advance(260000)
        self.assertIn('► Drive A', b.tft()[2])
        self.assertEqual([v for v in b.interrupts if v in (9, 0x0d, 0x0e)], [vector]*2)

    def test_no_route_no_delivery_or_no_timer_stays_polling(self):
        for mask, pit, delivery in [(0, 'running', 'working'),
                                    (0x22, 'running', 'working'),
                                    (0x42, 'running', 'working'),
                                    (0x60, 'running', 'working'),
                                    (0x62, 'running', 'working'),
                                    (0x02, 'running', 'no-smart'),
                                    (0x20, 'running', 'no-smart'),
                                    (0x20, None, 'working')]:
            with self.subTest(mask=mask, pit=pit, delivery=delivery):
                b = IRQBoard(pic=True, pit=pit, irq_delivery=delivery, irq_mask=mask)
                self.assertEqual(b.commands.count(0xf7), int(bool(pit)))
                self.assertNotIn(0xf9, b.commands)
                self.assertEqual(b.pic_mask & fw.SMART_IRQ_MASK, fw.SMART_IRQ_MASK)
                self.assertNotIn(0x09, b.interrupts)
                self.assertNotIn(0x0d, b.interrupts)
                self.assertNotIn(0x0e, b.interrupts)
                b.type_keys(b'\x05\x05')
                b.advance(270000)
                self.assertEqual(b.tft()[22][21:].split(), ['Keyboard','Polling'])

    def test_early_irq_edge_delivers_repeated_keys(self):
        class EarlyIRQ(IRQBoard):
            inject = False

            def output(self, cpu, port, size, value, user):
                super().output(cpu, port, size, value, user)
                if port == 0xc0 and value == 0xf9 and self.inject:
                    self.inject = False
                    self.type_keys(b'aa')  # before the first D9h sample

        self.board = b = EarlyIRQ(pic=True, pit='running', irq_delivery='working')
        b.inject = True
        result = self.run_api('''
            mov di, results
            mov cx, 2
        .get:
            xor ah, ah
            int 16h
            stosw
            loop .get
            in al, 21h
            stosb
        ''')
        self.assertEqual(result[:5], b'a\x1ea\x1e\xce')
        self.assertEqual(b.interrupts.count(0x0d), 2)  # probe + one early edge

    def test_modifier_changes_raise_an_interrupt(self):
        class Typist(IRQBoard):
            events = []

            def output(self, cpu, port, size, value, user):
                super().output(cpu, port, size, value, user)
                if port == 0xc0 and value == 0xf9 and self.events:
                    self.type_keys(self.events.pop(0))

        self.board = b = Typist(pic=True, pit='running', irq_delivery='working', irq_mask=2)
        polls = b.commands.count(0x60) + b.commands.count(0x61)
        b.events = [modifiers(2), modifiers(0), key_record(0x1e00)]
        result = self.run_api('''
            mov di, results
        .down:
            mov ah, 2
            int 16h
            test al, al
            jz .down
            stosb
        .up:
            mov ah, 2
            int 16h
            test al, al
            jnz .up
            stosb
            xor ah, ah
            int 16h
            stosw
        ''')
        self.assertEqual(result[:4], b'\2\0\0\x1e')
        self.assertEqual(b.interrupts.count(9), 4)  # probe and three events
        # Two records of modifiers and one key, each with an idle reply, not a busy loop.
        self.assertLess(b.commands.count(0x60) + b.commands.count(0x61) - polls, 40)

    @patch.object(fw, 'Board', IRQBoard)
    def test_renegotiate_after_relocation(self):
        session = pc.Session()
        b = session.board
        session.boot()
        session.until()
        b.advance(50000)
        self.assertEqual(b.commands.count(0xf7), 2)
        self.assertEqual(b.pic_mask, 0xce)
        b.type_keys(b'mem\r')
        self.assertIn(b'224 KiB', session.until())
        self.assertGreaterEqual(b.interrupts.count(0x0d), 3)
        self.assertFalse(b.absent_accesses)


class MonitorVideoTest(unittest.TestCase):
    def test_tft_colors_hints_and_footer(self):
        b = VideoBoard()
        page = b.tft()
        self.assertIn((14, 0x4b), b.words)
        self.assertNotIn((14, 0x59), b.words)  # no display-side menu layout

        def ink(row, label, expected):
            pos = 40*row + page[row].index(label)
            self.assertEqual(b.colors[pos:pos+len(label)], bytes([expected])*len(label))

        self.assertEqual(page[0], ' BIOS SETUP')
        self.assertEqual(b.colors[:40], bytes([0x1f])*40)
        self.assertTrue(all(c in (0x1e, 0x1f) for c in b.colors[-40:]))
        self.assertFalse(page[1].strip(' │'))
        self.assertTrue(all(line[19]=='│' for line in page[1:24]))
        # One light background, blue only for the selected item.
        for r in range(1, 24):
            for c in range(40):
                chosen = r == 2 and c < 19
                self.assertEqual(b.colors[r*40+c] >> 4, 1 if chosen else 7)
        ink(2, '► Drive A', 0x1f)
        ink(4, 'Drive B', 0x70)
        ink(6, 'Drive C', 0x70)
        ink(2, '│', 0x78)
        ink(2, 'Image', 0x70)
        ink(3, 'Empty', 0x71)
        self.assertEqual(page[2].index('Image'), 21)
        self.assertEqual(page[24], ' Enter Open' + ' '*20 + 'Esc Exit')
        ink(24, 'Enter', 0x1e)
        ink(24, 'Open', 0x1f)
        b.keys.extend([6,6,6])
        b.advance(150000)
        page = b.tft()
        ink(6, 'Drive C', 0x70)
        ink(8, '► Diagnostics', 0x1f)
        ink(2, 'Hardware tests', 0x71)
        ink(2, '  Drive A', 0x70)
        self.assertNotIn('Memory test', ''.join(page))
        self.assertNotIn('IRQ test', ''.join(page))
        b.keys.append(13)
        b.advance(300000)
        page = b.tft()
        self.assertEqual(page[0], ' DIAGNOSTICS')
        ink(2, '► Memory test', 0x1f)
        ink(4, 'IRQ test', 0x70)
        ink(2, 'Erases RAM', 0x74)
        ink(3, 'Checks each byte', 0x70)
        self.assertEqual(page[24], ' Enter Open' + ' '*20 + 'Esc Back')
        b.keys.append(13)
        b.advance(300000)
        page = b.tft()
        self.assertEqual(b.colors[:40], bytes([0x4f])*40)
        self.assertEqual(page[24], ' Enter Cancel' + ' '*16 + 'Esc Cancel')
        ink(24, 'Esc', 0x1e)

    def test_footer_names_what_the_keys_do(self):
        # Every visible hint works and no other key leaves the page.
        b = VideoBoard()
        for row, verb in ((2, 'Open'), (4, 'Open'), (6, 'Open'), (8, 'Open'), (10, ''), (12, 'Exit')):
            page = b.tft()
            self.assertTrue(page[row].startswith(' ► '))
            self.assertEqual(sum('►' in line for line in page), 1)
            self.assertEqual(page[24], (' Enter ' + verb if verb else '').ljust(31) + 'Esc Exit')
            b.keys.append(6)
            b.advance(300000)
        self.assertIn('► Drive A', b.tft()[2])     # wraps around
        page = b.tft()
        b.keys.append(27)
        b.advance(300000)
        self.assertEqual(b.tft()[0], ' RESTART COMPUTER?')
        b.keys.append(27)
        b.advance(300000)
        self.assertEqual(b.tft(), page)

    def test_without_lcd_or_timer_and_fast_selection(self):
        b = VideoBoard(lcd_present=False)
        page = b.tft()
        self.assertEqual(page[0], ' BIOS SETUP')
        self.assertEqual(page[3][21:], 'Empty')
        self.assertEqual(page[2][:19].strip(), '► Drive A')
        self.assertEqual(b.colors[2*40], 0x1f)
        start = len(b.words)
        b.keys.extend([5, 5])
        b.advance(60000)
        self.assertEqual(b.tft(), page)  # long Info pane is still arriving
        self.assertNotIn((14,70), b.words[start:])
        b.advance(290000)
        page = b.tft()
        self.assertEqual([r[:19].strip() for r in page if '►' in r], ['► Info'])
        self.assertEqual(page[0], ' BIOS SETUP')
        lines = [r[21:].split() for r in page[2:23]]
        self.assertEqual([i for i, line in enumerate(lines) if not line], [6, 10, 15])
        self.assertTrue(all(len(r) == 39 for r in page[2:23] if r[21:]))
        self.assertEqual(lines[0], ['BIOS', fw.BIOS_VERSION])
        self.assertEqual(lines[1], ['Board', 'Rev', '2'])
        self.assertEqual(lines[4], ['ROM', 'at', 'F800:0000'])
        self.assertEqual(lines[7], ['RAM', '640', 'KiB'])
        self.assertEqual(lines[8], ['Banks', '0,1,2,3,4'])
        self.assertEqual(lines[14], ['Soft', 'INT', 'Available'])
        self.assertEqual(lines[18], ['UART', 'RX', 'Polling'])
        self.assertEqual(page[23][19:], '│')
        self.assertEqual(page[24], ' '*31 + 'Esc Exit')
        self.assertEqual(b.colors[9*40+21], 0x70)
        self.assertEqual(b.colors[9*40+38], 0x71)
        b.keys.append(13)            # no second page on the display
        b.advance(80000)
        self.assertEqual(b.tft(), page)
        b.keys.extend([6,6,6,6,6])   # replace the hint while erasing the long pane
        b.advance(300000)
        page = b.tft()
        self.assertIn('► Diagnostics', page[8])
        self.assertIn('Hardware tests', page[2])
        self.assertTrue(all(line[19:] == '│' for line in page[6:24]))
        self.assertEqual(page[24], ' Enter Open' + ' '*20 + 'Esc Exit')
        self.assertNotIn((14,70), b.words[start:])
        self.assertEqual(b.transact(fw.PING), b'\0')

    def test_f2_from_smart_io_and_uart_does_not_switch_panels(self):
        b = VideoBoard()
        panel = b.screen()
        self.assertEqual(panel[2].strip(), 'SMART IO CONNECTED')
        self.assertEqual(panel[3].strip(), 'UART: 9600 8N1')
        b.keys.extend([5, 5, 0x13, 13])  # Info, F2, Enter
        b.advance(350000)
        page = b.tft()
        self.assertIn('► Info', page[10])
        self.assertIn('Keyboard', page[22])
        self.assertEqual(b.screen(), panel)
        b.transact(fw.KEYBOARD_MODE, b'\1')
        b.transact(fw.KEYBOARD_EVENT, b'\0\x3c')
        b.advance(230000)
        self.assertEqual(b.tft(), page)
        self.assertEqual(b.screen(), panel)
        b.keys.extend([6, 6])
        b.advance(300000)
        self.assertIn('► Drive A', b.tft()[2])
        self.assertNotIn('Keyboard', ''.join(b.tft()))

    def test_delayed_esp32_with_only_ram0(self):
        class LateVideo(VideoBoard):
            started = False

            def input(self, cpu, port, size, user):
                if port == 0xc0 and not self.started:
                    return 0xff
                return super().input(cpu, port, size, user)

        b = LateVideo(ram_mask=1)
        self.assertEqual(b.commands, [0xf0])
        for _ in range(3):
            b.key(2)
        self.assertIn('WAITING FOR SMART IO', b.screen()[2])
        b.started = True
        b.advance(300000)
        self.assertIn('► Diagnostics', b.tft()[8])
        self.assertIn('Hardware tests', b.tft()[2])
        b.keys.append(6)
        b.advance(500000)
        self.assertEqual(b.tft()[9][21:].split(), ['RAM', '128', 'KiB'])
        self.assertEqual(b.tft()[16][21:].split(), ['Soft', 'INT', 'Available'])
        self.assertEqual(b.transact(fw.PING), b'\0')

    def test_drop_and_late_hello_restore_current_page(self):
        b = VideoBoard()
        b.keys.extend([6, 6])
        b.advance(150000)
        b.online = False
        b.advance(300000)
        self.assertEqual(b.screen()[2].strip(), 'WAITING FOR SMART IO')
        self.assertEqual(b.cpu.mem_read(0x449, 3), b'\3\x50\0')
        b.key(2)
        b.key(3)
        self.assertNotIn('Memory test', ''.join(b.screen()))
        self.assertEqual(b.transact(fw.PING), b'\0')
        b.online = True
        b.advance(300000)
        self.assertIn('► Memory test', b.tft()[2])
        self.assertIn('Erases RAM', b.tft()[2])
        self.assertIn('Enter Open', b.tft()[24])
        self.assertIn('SMART IO CONNECTED', b.screen()[2])
        self.assertEqual(b.cpu.mem_read(0x449, 3), b'\1\x28\0')

    def test_uart_mount_keeps_drive_a_menu_and_direct_handoff(self):
        with patch.object(fw, 'Board', VideoBoard):
            session = pc.Session()
        b = session.board
        page = b.tft()
        b.transact(fw.KEYBOARD_MODE, b'\2')
        b.transact(fw.DISK_MOUNT, b'\1')
        b.advance(120000)
        self.assertEqual(b.tft(), page)
        self.assertIn('Enter Open', page[24])
        self.assertEqual(b.transact(fw.DISK_BOOT), b'\0')
        self.assertIn(b'HOME8088 OS', session.until())
        self.assertIn(b'HOME8088 OS', b.text())

    def test_diagnostics_navigation(self):
        b = VideoBoard()
        b.keys.extend([6,6,6,13,6])
        b.advance(300000)
        page = b.tft()
        self.assertEqual(page[0], ' DIAGNOSTICS')
        self.assertIn('► IRQ test', page[4])
        self.assertIn('Timer IRQ0', page[2])
        self.assertEqual(page[24], ' Enter Test' + ' '*20 + 'Esc Back')
        b.keys.append(27)
        b.advance(300000)
        self.assertEqual(b.tft()[0], ' BIOS SETUP')
        self.assertIn('► Diagnostics', b.tft()[8])
        b.keys.append(13)
        b.advance(300000)
        self.assertIn('► Memory test', b.tft()[2])

    def test_memory_confirmation_progress_and_stop(self):
        b = VideoBoard()
        b.keys.extend([6,6,6,13,13])
        b.advance(300000)
        page = b.tft()
        self.assertEqual(page[0], ' ERASE RAM?')
        self.assertEqual(b.colors[:40], bytes([0x4f])*40)
        self.assertEqual(b.screen()[0].strip(), '8088 BIOS ' + fw.BIOS_VERSION)
        self.assertIn('► Cancel', page[2])
        self.assertIn('Test RAM', page[4])
        self.assertIn('The test writes to', page[2])
        self.assertEqual(b.transact(fw.RAM_TEST, b'\0')[1], 0)
        for keys in ([27], [13]):    # both leave the memory alone
            b.keys.extend(keys)
            b.advance(300000)
            self.assertIn('► Memory test', b.tft()[2])
            self.assertEqual(b.transact(fw.RAM_TEST, b'\0')[1], 0)
            b.keys.append(13)        # reopen, always on Cancel
            b.advance(300000)
            self.assertEqual(b.tft(), page)
        b.keys.append(6)
        b.advance(100000)
        self.assertIn('► Test RAM', b.tft()[4])
        self.assertIn(' Enter Test RAM', b.tft()[24])
        b.keys.append(13)
        b.advance(420000)
        page = b.tft()
        self.assertTrue(page[0].startswith(' MEMORY TEST') and page[0].endswith(' RUNNING'))
        self.assertEqual(b.screen()[0], 'MEMORY TEST'.ljust(20))
        self.assertEqual(b.colors[38], 0x1e)
        self.assertEqual(page[2].split(), ['Pass','1','/','10','Write','00'])
        self.assertRegex(page[4], r' Bank 0 +[0-9A-F]{4}0 - [0-9A-F]{4}F$')
        self.assertEqual(page[7], ' RAM MAP ' + '─'*14 + ' 16 KiB per cell')
        self.assertEqual(b.colors[7*40+9], 0x78)
        self.assertEqual(b.colors[7*40+38], 0x70)
        for bank in range(5):
            row = 9 + 2*bank
            self.assertEqual(page[row][:7], f' {bank*2}0000 ')
            self.assertEqual(page[row][11:], ' ░░░'*7)
            self.assertEqual(b.colors[row*40+8], 0x71)
        self.assertIn('▒', page[9][8:11])
        self.assertEqual(page[19].split(), ['RAM','640','KiB','░'*20,'0%'])
        self.assertEqual(page[21].split(), ['Passed','0','Errors','0'])
        self.assertEqual(page[24].strip(), 'Esc Stop test')
        self.assertEqual(len(page[24]), 39)
        self.assertEqual(b.transact(fw.PING), b'\0')
        b.keys.append(27)
        b.advance(300000)
        self.assertIn('► Memory test', b.tft()[2])
        self.assertEqual(b.transact(fw.RAM_TEST, b'\0')[1], 3)

    def test_memory_sparse_banks_and_cancelled_snapshot(self):
        b = VideoBoard(ram_mask=11)
        b.transact(fw.RAM_TEST, b'\1\xa5')
        # Four passes over two 128 KiB banks. Unpopulated banks carry no weight.
        b.cpu.mem_write(0x8680, struct.pack('<HB', 0, 4))
        b.cpu.mem_write(0x8768, struct.pack('<I', 4*2*8192))
        b.cpu.mem_write(0x8698, struct.pack('<I', 2*2*131072))
        b.advance(380000)
        page = b.tft()
        self.assertEqual(page[2].split(), ['Pass','5','/','10','Write','55'])
        self.assertEqual(page[11], ' 20000 ' + ' ░░░'*8)
        self.assertFalse(any(page[12:19]))
        self.assertEqual(page[19].split(), ['RAM','256','KiB','█'*8+'░'*12,'40%'])
        self.assertEqual(page[21].split(), ['Passed','524,288','Errors','0'])
        self.assertEqual(b.transact(fw.RAM_TEST, b'\2')[1], 3)
        b.advance(350000)
        page = b.tft()
        self.assertTrue(page[0].endswith(' STOPPED'))
        self.assertTrue(page[19].endswith('40%'))
        self.assertIn('▒', page[9])
        self.assertFalse(any(page[12:19]))
        self.assertEqual(page[24].strip(), 'Esc Back')

    def test_memory_map_verification_and_fault_history(self):
        b = VideoBoard()
        b.transact(fw.RAM_TEST, b'\1\xa5')

        def resume(phase, address):
            b.cpu.mem_write(0x8680, struct.pack('<HB', address & 65535, phase))
            b.cpu.mem_write(0x8762, bytes([address >> 16]))
            b.cpu.mem_write(0x8768, struct.pack('<I', (phase*655360 + address)//16))

        # In a verify pass only fully checked cells turn green.
        b.cpu.mem_write(0x49000, b'\x55'*0x7000)
        resume(5, 0x49000)
        b.advance(500000)
        page = b.tft()
        self.assertIn('Verify 55', page[2])
        self.assertEqual(page[13], ' 40000 ' + ' ███'*8)
        self.assertEqual(b.colors[11*40+38], 0x72)
        self.assertEqual(b.colors[13*40+8], 0x72)
        self.assertEqual(b.colors[13*40+12], 0x72)
        self.assertEqual(b.colors[13*40+36], 0x71)
        self.assertEqual(b.colors[15*40+8], 0x71)

        # Mismatches either side of a 16 KiB boundary survive the next write.
        b.cpu.mem_write(0x53ff0, b'\x55'*15 + b'\xaa\xaa' + b'\x55'*0x8000)
        resume(5, 0x53ff0)
        b.advance(500000)
        resume(6, 0)
        b.advance(500000)
        page = b.tft()
        self.assertIn('Write AA', page[2])
        self.assertEqual(page[13], ' 40000 ' + ' ░░░'*4 + ' █!█'*2 + ' ░░░'*2)
        self.assertIn('53FFF: got AA, not 55', page[23])
        self.assertEqual(b.colors[13*40+24], 0x74)
        self.assertEqual(b.colors[13*40+28], 0x74)
        self.assertEqual(b.colors[13*40+32], 0x71)
        b.transact(fw.RAM_TEST, b'\2')
        b.advance(400000)
        self.assertEqual(b.tft()[13], page[13])
        b.transact(fw.RAM_TEST, b'\1\xa5')
        b.advance(500000)
        self.assertEqual(b.tft()[13], ' 40000 ' + ' ░░░'*8)
        self.assertFalse(b.tft()[23])

    def test_running_memory_error_stays_visible(self):
        b = VideoBoard()
        b.transact(fw.RAM_TEST, b'\1\xa5')
        # Verify FF over a bank that was never written.
        b.cpu.mem_write(0x20000, bytes(65536))
        b.cpu.mem_write(0x8680, struct.pack('<HB', 0, 3))
        b.cpu.mem_write(0x8762, b'\x02')
        b.cpu.mem_write(0x8768, struct.pack('<I', (3*655360 + 0x20000)//16))
        b.advance(900000)
        page = b.tft()
        self.assertTrue(page[0].endswith(' RUNNING'))
        self.assertEqual(page[11][8:11], '█!█')
        self.assertEqual(b.colors[11*40+8:11*40+11], bytes([0x74])*3)
        self.assertEqual(page[23].split(), ['First', 'error', '20000:', 'got', '00,', 'not', 'FF'])
        self.assertEqual((b.colors[21*40+38], b.colors[23*40+38]), (0x74, 0x74))
        b.keys.append(27)
        b.advance(400000)
        self.assertIn('► Drive A', b.tft()[2])

    def test_memory_result_and_first_mismatch(self):
        for fail in (False, True):
            with self.subTest(fail=fail):
                b = VideoBoard()
                b.transact(fw.RAM_TEST, b'\1\xa5')
                # Resume at the final 16 bytes. Let the ROM verify real SRAM.
                b.cpu.mem_write(0x8680, struct.pack('<HB', 0xfff0, 9))
                b.cpu.mem_write(0x8762, b'\x09')
                b.cpu.mem_write(0x8698, struct.pack('<I', 3276800-16))
                b.cpu.mem_write(0x8768, struct.pack('<I', 409599))
                tail = bytearray((i & 255) ^ 0xff ^ 9 for i in range(0xfff0, 0x10000))
                if fail:
                    tail[4:6] = b'\xab\xcd'
                b.cpu.mem_write(0x9fff0, bytes(tail))
                b.advance(400000)
                page = b.tft()
                self.assertTrue(page[0].endswith(' FAIL' if fail else ' PASS'))
                self.assertEqual(b.colors[33:40], b'\x1f' + bytes([0x4f if fail else 0x2f])*6)
                self.assertNotIn('Verify address pattern', ''.join(page))
                self.assertEqual(page[2].split(), ['Checks','passed','3,276,798' if fail else '3,276,800'])
                self.assertEqual(page[4].split(), ['Errors','2' if fail else '0'])
                self.assertEqual(b.colors[4*40+38], 0x74 if fail else 0x71)
                self.assertTrue(page[19].endswith('█'*20 + ' 100%'))
                for row in range(9, 18, 2):
                    for col in range(8, 39, 4):
                        bad = fail and (row, col) == (17, 36)
                        self.assertEqual(page[row][col:col+3], '█!█' if bad else '███')
                        pos = 40*row + col
                        self.assertEqual(b.colors[pos:pos+3], bytes([0x74 if bad else 0x72])*3)
                if fail:
                    self.assertEqual(page[21], ' FIRST ERROR ' + '─'*26)
                    self.assertEqual(page[23].split(), ['Address','9FFF4:', 'got','AB,','not','02'])
                    self.assertEqual(b.colors[23*40+38], 0x74)
                else:
                    self.assertFalse(any(page[20:24]))
                self.assertEqual(page[24].strip(), 'Esc Back')

    def test_irq_wait_and_delivery(self):
        for mode, status, received in [('working', 'PASS', '8'), ('broken', 'TIMEOUT', '0')]:
            with self.subTest(mode=mode):
                b = VideoBoard(pic=True, pit='running', irq_delivery=mode)
                vector = bytes(b.cpu.mem_read(8*4,4))
                b.keys.extend([6,6,6,13,6,13])
                b.advance(800000 if mode == 'working' else 2700000)
                # The last clear separates the waiting screen from the result.
                end = len(b.words)-1-b.words[::-1].index((14,70))
                with patch.object(b, 'words', b.words[:end]):
                    waiting = b.tft()
                    self.assertTrue(waiting[0].endswith(' RUNNING'))
                    self.assertEqual(waiting[6].split(), ['Interrupts', 'received', 'Waiting...'])
                    self.assertFalse(waiting[24])
                    self.assertEqual(waiting[9], ' HARDWARE ' + '─'*29)
                page = b.tft()
                self.assertEqual(page[0].split(), ['IRQ', 'TEST', status])
                self.assertEqual(b.colors[38], 0x2f if received == '8' else 0x4f)
                self.assertTrue(page[4].endswith('Channel 0, 18.2 Hz'))
                self.assertTrue(page[11].endswith('Available'))
                self.assertTrue(page[13].endswith('Running'))
                self.assertTrue(page[15].endswith('Detected'))
                self.assertEqual(page[6].split(), ['Interrupts', 'received', received, '/', '8'])
                self.assertEqual(b.colors[6*40+38], 0x71 if received == '8' else 0x74)
                self.assertEqual(page[24].strip(), 'Esc Back')
                self.assertEqual(bytes(b.cpu.mem_read(8*4,4)), vector)
                self.assertEqual(b.transact(fw.PING), b'\0')

    def test_irq_prerequisites(self):
        for config, row, label, detail in [
                ({}, 15, 'Controller (PIC)', 'Not detected'),
                (dict(pic=True), 13, 'Timer (PIT)', 'Not detected'),
                (dict(pic=True, pit='stopped'), 13, 'Timer (PIT)', 'Stopped')]:
            with self.subTest(config=config):
                b = VideoBoard(**config)
                b.keys.extend([6,6,6,13,6,13])
                b.advance(600000)
                page = b.tft()
                self.assertTrue(page[0].endswith(' NOT RUN'))
                self.assertEqual(page[row].split(), (label+' '+detail).split())
                self.assertEqual(b.colors[row*40+38], 0x74)
                self.assertEqual(page[6].split(), ['Interrupts', 'received', '-'])
                self.assertNotIn(' / 8', ''.join(page))
                b.keys.append(27)
                b.advance(250000)
                self.assertIn('► IRQ test', b.tft()[4])
                self.assertIn('Enter Test', b.tft()[24])


@patch.object(fw, 'Board', VideoBoard)
class VideoTest(unittest.TestCase):
    def test_stream_across_queue_boundary_and_serial_hook(self):
        program = pc.com("""
            xor ax, ax
            mov es, ax
            cli
            push word [es:14h*4+2]
            push word [es:14h*4]
            mov word [es:14h*4], hook
            mov [es:14h*4+2], cs
            sti
            mov ax, 0e21h
            int 10h
            cli
            pop word [es:14h*4]
            pop word [es:14h*4+2]
            sti
            cmp byte [cs:seen], 1
            jne done
            mov cx, 200
            mov ax, 0e41h
        repeat:
            int 10h
            inc al
            cmp al, 'Z'+1
            jb next
            mov al, 'A'
        next:
            loop repeat
        done:
            ret
        hook:
            cmp ax, 0121h
            jne resume
            inc byte [cs:seen]
        resume:
            iret
        seen: db 0
        """)
        image = pc.image_builder.build(fw.BIOS.with_name('os-boot.bin').read_bytes(),
            fw.BIOS.with_name('os-kernel.bin').read_bytes(), [('STREAM.COM', program)])
        session = pc.Session(image)
        session.boot()
        session.until()
        output = session.command('RUN STREAM')
        expected = (b'ABCDEFGHIJKLMNOPQRSTUVWXYZ' * 8)[:200]
        self.assertIn(expected, output)
        self.assertNotIn(b'!' + expected, output)
        self.assertIn(b'!' + expected, session.board.text())

    def test_video_slow_ack_does_not_repeat_out(self):
        class BusyDisplay(VideoBoard):
            def output(self, cpu, port, size, value, user):
                super().output(cpu, port, size, value, user)
                if port == 0xc0 and self.mode == 'video' and value >> 4 in (8, 9):
                    self.stale = 36  # force transition to the slow wait

        with patch.object(fw, 'Board', BusyDisplay):
            session = pc.Session()
            session.boot()
            session.until()
            self.assertIn(b'HOME8088 OS 0.1', session.board.text())
            self.assertEqual(session.board.text().count(b'HOME8088 OS 0.1'), 1)

    def test_video_keyboard_fat12_and_dropout(self):
        s = pc.Session()
        b = s.board
        s.boot()
        self.assertIn(b'HOME8088', s.until())
        self.assertEqual(bytes(b.cpu.mem_read(0x449, 5)), b'\3\x50\0\xa0\x0f')
        self.assertEqual(bytes(b.cpu.mem_read(0x484, 1)), b'\x18')
        self.assertIn(b'HOME8088 OS 0.1', b.text())
        b.keys.extend(b'mem\r')
        self.assertIn(b'224 KiB', s.until())
        self.assertIn(b'MEM\r\n224 KiB', b.text())
        b.online = False
        b.mode = None
        self.assertIn(b'CITY.COM', s.command('DIR'))
        b.advance(180000)
        reconnect = len(b.words)
        b.online = True
        b.keys.extend(b'help\r')
        self.assertIn(b'RUN name', s.until(limit=800))
        self.assertIn(b'RUN name', b.text())
        self.assertIn((14, 0x56), b.words[reconnect:])
        self.assertEqual(b.cpu.mem_read(0x449, 3), b'\x03\x50\0')

    def test_attributes_and_position(self):
        prog = pc.com("""
            mov ah, 0fh
            int 10h
            cmp ax, 5003h
            jne .fail
            xor bx, bx
            mov dx, 184eh
            mov ah, 2
            int 10h
            mov ax, 09dbh
            mov bl, 0e1h
            mov cx, 3
            int 10h
            mov ah, 3
            int 10h
            cmp dx, 184eh
            jne .fail
            mov ax, 0e21h
            int 10h
        .fail:
            ret
        """)
        image = pc.image_builder.build(fw.BIOS.with_name('os-boot.bin').read_bytes(),
            fw.BIOS.with_name('os-kernel.bin').read_bytes(), [('SHOW.COM', prog)])
        s = pc.Session(image)
        s.boot()
        s.until()
        self.assertIn(b'!', s.command('RUN SHOW'))
        words = s.board.words
        start = words.index((14,0xa6))
        self.assertEqual(words[start:start+9], [(14,0xa6),(14,64),(10,225),
            (12,219),(12,219),(10,7),(14,0xa6),(14,64),(8,33)])

    def test_read_back_matches_the_module_page(self):
        # Fill, wrap, scroll and color the page, then read all of it back.
        for mode, cols in ((3, 80), (1, 40)):
            with self.subTest(columns=cols):
                program = pc.com(f"""
                    mov ax, {mode}
                    int 10h
                    mov cx, {cols * 27 + 11}  ; past the last row, no line breaks
                    mov ax, 0e21h
                .fill:
                    int 10h
                    inc al
                    cmp al, 7fh
                    jb .next
                    mov al, 21h
                .next:
                    loop .fill
                    mov si, text
                .text:
                    lodsb
                    test al, al
                    jz .color
                    mov ah, 0eh
                    int 10h
                    jmp .text
                .color:
                    std                      ; the BIOS sets its own direction
                    mov dx, {(3 << 8) + cols - 5}
                    mov cx, {cols + 12}      ; three rows
                    mov bx, 1eh
                    call paint
                    mov dx, {(24 << 8) + cols - 3}
                    mov cx, 200              ; clipped at the end of the page
                    mov bx, 4fh
                    call paint
                    mov dx, 0a02h
                    xor cx, cx               ; nothing to draw
                    call paint
                    cld
                    push cs
                    pop es
                    mov di, page
                    xor dx, dx
                    xor bx, bx
                    mov ds, bx
                .read:
                    mov [0450h], dx          ; AH=02h would also fill the UART
                    mov ax, 08a5h
                    clc
                    int 10h
                    jc .failed
                    stosw
                    inc dl
                    cmp dl, {cols}
                    jb .read
                    xor dl, dl
                    inc dh
                    cmp dh, 25
                    jb .read
                    mov bh, 1                ; only page zero exists
                    mov ax, 08a5h
                    int 10h
                    jnc .failed
                    cmp ah, 86h
                    jne .failed
                    mov ax, 3
                    int 10h
                    mov ah, 8                ; a mode change clears the page
                    xor bx, bx
                    int 10h
                    cmp ax, 0720h
                    jne .failed
                    mov ax, 0e2bh
                    int 10h
                .failed:
                    ret
                paint:
                    mov ah, 2
                    push bx
                    xor bh, bh
                    int 10h
                    pop bx
                    mov ax, 09b1h
                    int 10h
                    ret
                text: db 13, 'AB', 8, 'C', 10, 'D', 7, 13, 10, 10, 'E', 13, 8, 'F', 0
                    db 'READBACK'
                page: times 2000 dw 0
                """)
                image = pc.image_builder.build(fw.BIOS.with_name('os-boot.bin').read_bytes(),
                    fw.BIOS.with_name('os-kernel.bin').read_bytes(), [('READ.COM', program)])
                s = pc.Session(image)
                s.boot()
                s.until()
                s.board.words.clear()
                s.type(b'RUN READ\r')
                self.assertIn(b'+', s.until(limit=1500)[-12:])
                words = s.board.words
                start, end = [i for i, word in enumerate(words)
                              if word in ((14, 0x46), (14, 0x54))][:2]
                memory = bytes(s.board.cpu.mem_read(0x500, 0x37b00))
                copies = [part[:50*cols] for part in memory.split(b'READBACK')[1:]]
                self.assertTrue(module_page(words[start:end], cols) in copies)

    def test_text_calls_match_the_ibm_page(self):
        # Random calls. The expected page, the copy in the BIOS and the page of
        # the module must agree on every character, attribute and the cursor.
        for mode, cols in ((3, 80), (1, 40)):
            with self.subTest(columns=cols):
                expected = IBMPage(cols)
                calls, strings = text_calls(random.Random(cols), cols, expected)
                records = '\n'.join('dw ' + ','.join(map(str, call)) for call in calls)
                program = pc.com(f"""
                    mov ax, {mode}
                    int 10h
                    mov si, calls
                .call:
                    mov ax, [si]
                    mov bx, [si + 2]
                    mov cx, [si + 4]
                    mov dx, [si + 6]
                    mov bp, [si + 8]
                    mov di, 0a55ah
                    clc                      ; 0Eh returns the caller's CF
                    int 10h
                    jc .failed
                    cmp di, 0a55ah
                    jne .failed
                    cmp bx, [si + 2]
                    jne .failed
                    cmp cx, [si + 4]
                    jne .failed
                    cmp dx, [si + 6]
                    jne .failed
                    cmp bp, [si + 8]
                    jne .failed
                    add si, 10
                    cmp si, calls.end
                    jb .call
                    xor bx, bx
                    mov ah, 3
                    int 10h
                    mov [cursor], dx
                    push cs
                    pop es
                    mov di, page
                    xor dx, dx
                    mov ds, bx
                .read:
                    mov [0450h], dx
                    mov ah, 8
                    int 10h
                    stosw
                    inc dl
                    cmp dl, {cols}
                    jb .read
                    xor dl, dl
                    inc dh
                    cmp dh, 25
                    jb .read
                    mov ax, 3
                    int 10h
                    mov ax, 0e2bh
                    int 10h
                    ret
                .failed:
                    mov ax, 0e3fh
                    int 10h
                    ret
                calls:
                {records}
                .end:
                strings: db {','.join(map(str, strings))}
                    db 'READBACK'
                cursor: dw 0
                page: times 2000 dw 0
                """)
                s = self.run_native(program, b'TEXT')
                words = s.board.words
                start, end = [i for i, word in enumerate(words)
                              if word in ((14, 0x46), (14, 0x54))][:2]
                self.assertTrue(module_page(words[start:end], cols) == expected.bytes())
                memory = bytes(s.board.cpu.mem_read(0x500, 0x37b00))
                copies = [part[:2+50*cols] for part in memory.split(b'READBACK')[1:]]
                self.assertTrue(bytes((expected.x, expected.y)) + expected.bytes() in copies)

    def run_native(self, program, name):
        image = pc.image_builder.build(fw.BIOS.with_name('os-boot.bin').read_bytes(),
            fw.BIOS.with_name('os-kernel.bin').read_bytes(), [(name.decode()+'.COM', program)])
        s = pc.Session(image)
        s.boot()
        s.until()
        s.board.words.clear()
        s.type(b'RUN ' + name + b'\r')
        self.assertIn(b'+', s.until(limit=1500)[-12:])
        return s

    def test_window_on_the_terminal_and_unsupported_calls(self):
        s = self.run_native(pc.com("""
        %macro expect 2
            cmp %1, %2
            je %%equal
            jmp .failed
        %%equal:
        %endmacro
            xor ax, ax
            mov es, ax
            mov ax, 2                ; 80 columns without color burst
            int 10h
            jc .failed
            expect word [es:0449h], 5002h
            mov ax, 0
            int 10h
            jc .failed
            expect word [es:0449h], 2800h
            expect word [es:044ah], 40
            mov ax, 3
            int 10h
            expect byte [es:0466h], 30h
            mov bh, 0
            mov ah, 3
            int 10h
            expect cx, 0607h
            mov cx, 2607h            ; hidden, then restored from AH=03h
            mov ah, 1
            int 10h
            xor cx, cx
            mov ah, 3
            int 10h
            expect cx, 2607h
            mov cx, 0307h
            mov ah, 1
            int 10h
            mov dx, 1900h            ; a row after the page hides the cursor
            mov ah, 2
            int 10h
            mov ah, 3
            int 10h
            expect dx, 1900h
            mov ax, 08a5h
            int 10h
            expect ax, 0720h
            mov ax, 0941h            ; invisible
            mov bx, 4fh
            mov cx, 3
            int 10h
            xor bx, bx
            mov ax, 0e5ah            ; continues on the last row
            int 10h
            mov ah, 3
            int 10h
            expect dx, 1801h
            expect cx, 0307h
            mov bh, 1                ; other pages only have a cursor
            mov dx, 0203h
            mov ah, 2
            int 10h
            mov ah, 3
            int 10h
            expect dx, 0203h
            mov bh, 0
            mov ah, 3
            int 10h
            expect dx, 1801h
            mov ah, 4                ; the light pen is never triggered
            int 10h
            expect ah, 0
            mov ax, 0b00h            ; the border color stays in the BDA
            mov bx, 0ffe5h
            int 10h
            expect byte [es:0466h], 30h
            mov bx, 0025h
            int 10h
            expect byte [es:0466h], 25h
            mov ax, 0e3ch            ; marks the end of the cursor checks
            int 10h
            mov dx, 0a04h
            xor bx, bx
            mov ah, 2
            int 10h
            mov ax, 0601h            ; rows 0..23, as GW-BASIC scrolls
            mov bh, 7
            xor cx, cx
            mov dx, 174fh
            stc                      ; flags are returned unchanged, as on the IBM PC
            int 10h
            jnc .failed
            mov ax, 0702h            ; the terminal cannot scroll part of a row
            mov cx, 0101h
            clc
            int 10h
            jc .failed
            mov ax, 0700h
            mov cx, 0500h
            mov dx, 0ffffh
            clc
            int 10h
            jc .failed
            mov ax, 0500h
            clc
            int 10h
            jc .failed
            mov ax, 0a41h
            xor bx, bx
            xor cx, cx
            clc
            int 10h
            jc .failed
            mov ax, 1300h
            clc
            int 10h
            jc .failed
            mov si, bad
        .bad:
            mov ax, [si]
            mov bx, [si + 2]
            mov cx, [si + 4]
            mov dx, [si + 6]
            mov di, buffer
            mov bp, di
            int 10h
            jnc .failed
            cmp ah, 86h              ; AL=1Bh would announce a VGA adapter
            jne .failed
            cmp al, [si]
            jne .failed
            add si, 8
            cmp si, buffer
            jb .bad
            cmp word [buffer], 1234h
            jne .failed
            mov ax, 4                ; no text calls in graphics
            int 10h
            mov ax, 0600h
            xor cx, cx
            mov dx, 184fh
            int 10h
            jnc .failed
            mov ax, 0a41h
            xor bx, bx
            inc cx
            int 10h
            jnc .failed
            mov ax, 1300h
            mov bp, buffer
            int 10h
            jnc .failed
            mov ax, 0c01h            ; the page in BH does not matter for pixels
            mov bh, 0ffh
            mov dx, cx
            clc
            int 10h
            jc .failed
            expect byte [es:0466h], 30h
            mov ax, 3
            int 10h
            mov ax, 0e2bh
            int 10h
        .failed:
            ret
        bad: dw 0501h, 0, 0, 0
            dw 0601h, 700h, 0500h, 044fh   ; bottom above top
            dw 0601h, 700h, 0005h, 1804h   ; right before left
            dw 0841h, 100h, 1, 0
            dw 0941h, 100h, 1, 0
            dw 0a41h, 100h, 1, 0
            dw 1300h, 100h, 1, 0
            dw 1304h, 7, 1, 0
            dw 1300h, 7, 1, 1900h
            dw 1300h, 7, 1, 0050h
            dw 1b00h, 0, 0, 0
        buffer: dw 1234h
        """), b'WINDOW')
        words = s.board.words
        end = words.index((8, ord('<')))
        cursor = [v for op, v in words[:end] if op == 14 and v in (0x47, 0x48)]
        # hidden, shown, hidden after the page, shown again
        self.assertEqual(cursor, [0x47, 0x48, 0x47, 0x48])
        start = max(i for i in range(end) if words[i] == (14, 0x54))
        page = module_page(words[start:end], 80)[::2]
        self.assertEqual(page.strip(), b'Z')
        self.assertEqual(page.index(b'Z'), 24 * 80)
        text = bytes(s.output)
        self.assertIn(b'\x1b[11;05H\x1b[01;24r\x1b[01S\x1b[r\x1b[11;05H'
                      b'\x1b[06;25r\x1b[25T\x1b[r\x1b[11;05H\x1b[2J', text)

    @unittest.skipUnless(IMAGE.exists(), 'requires local MS-DOS image')
    def test_dos_video(self):
        s = DOSSession(IMAGE.read_bytes())
        s.boot()
        s.wait_output(b'\r\nA>')
        self.assertIn(VERSION, s.board.text())
        s.board.keys.extend(b'ver\r')
        s.wait_output(b'A>', len(s.output))
        self.assertGreaterEqual(s.board.text().count(VERSION), 2)
