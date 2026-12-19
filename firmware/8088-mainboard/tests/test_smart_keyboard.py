"""One ROM, with an optional Smart IO Rev 1.0 at C0h."""
from collections import deque
import unittest
from unittest.mock import patch

import test_bios as fw
import test_pc as pc
from test_msdos import DOSSession, IMAGE


class SmartBoard(fw.Board):
    """U4 retains OUT. U8 may still contain the previous reply for several INs."""
    def __init__(self, *args, **kwargs):
        self.keys = deque()
        self.commands = []
        self.reply = self.previous = 0xff
        self.stale = 0
        self.online = True
        self.mode = None
        super().__init__(*args, **kwargs)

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
            self.mode, self.reply = 'hello', 0x4b
        elif value in (0xf1, 0xf3) and self.mode == 'hello':
            self.mode = 'bios' if value == 0xf1 else 'app'
            self.reply = 0xc2 if value == 0xf1 else 0xc5
            self.next_cmd = 0x60
        elif value == 0xf2:
            self.mode = None
        elif self.mode in ('bios', 'app'):
            assert value == self.next_cmd, (value, self.next_cmd)
            self.next_cmd ^= 1
            self.reply = ((value & 1) << 7) | (self.keys.popleft() if self.keys else 0)


class SmartTest(fw.FirmwareTest):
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

    def test_menu_without_uart_or_timer(self):
        board = SmartBoard()
        board.keys.extend(b'\x05\r')
        board.advance(40000)
        self.assertEqual(board.screen()[0].strip(), 'INFO')
        board.keys.extend(b'\x1b\x06')
        board.advance(40000)
        self.assertEqual(board.screen()[1][:19].strip(), '> Boot')
        for letter in b'wWsS':
            board.keys.append(letter)
            board.advance(20000)
            self.assertEqual(board.screen()[1][:19].strip(), '> Boot')
        self.assertEqual(board.transact(fw.PING), b'\0')

    def test_peek_repeated_keys_and_app_port_ownership(self):
        self.board = SmartBoard()
        self.board.keys.extend(b'\x01\x02\x03aa\x05\x1c\x1a\x1e')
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
        mov bx, 5349h
        mov dx, 0c0h
        mov ax, 0b01h
        int 60h
        jc .fail
        mov cx, 40
.check: mov ah, 1
        int 16h
        jnz .fail
        loop .check
        mov ax, 0b00h
        int 60h
        jc .fail
        mov cx, 40
.resume: mov ah, 1
        int 16h
        loop .resume
        mov byte [results+16], 1
.fail:
        ''')
        self.assertEqual(result[:17], b'a\x1e'*4+b'\x00\x48\x03\x2e\x1a\x2c\x00\x44\x01')
        commands = self.board.commands
        self.assertEqual(commands[commands.index(0xf2):][:3], [0xf2, 0xf0, 0xf1])

    @patch.object(fw, 'Board', SmartBoard)
    def test_menu_boot_shell_uart_and_recovery(self):
        session = pc.Session()
        b = session.board
        self.assertEqual(b.transact(fw.KEYBOARD_MODE, b'\2'), b'\0\0')
        self.assertEqual(b.transact(fw.DISK_MOUNT), b'\0')
        b.keys.extend(b'\r\r')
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
        session.wait_output(b'MS-DOS Version  2.00\r\n\r\nA>')
        start = len(session.output)
        session.board.keys.extend(b'ver\r')
        self.assertIn(b'MS-DOS Version  2.00', session.wait_output(b'A>', start))
        self.assertFalse(session.board.absent_accesses)


class VideoBoard(SmartBoard):
    """Model the F5 extension with delayed U8 and independently decoded words."""
    def __init__(self, *args, **kwargs):
        self.words = []
        self.pending = None
        super().__init__(*args, **kwargs)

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
        elif self.mode == 'video' and value in (0x60, 0x61):
            assert self.pending is None and self.next_cmd == value
            self.next_cmd ^= 1
            reply = ((value & 1) << 7) | (self.keys.popleft() if self.keys else 0)
        else:
            return super().output(cpu, port, size, value, user)
        self.commands.append(value)
        self.previous, self.reply, self.stale = self.reply, reply, 3

    def text(self):
        return bytes(v for op, v in self.words if op == 8)

    def tft(self):
        # Replay the actual board-level video commands, including overwrites.
        cells = bytearray(b' ' * 1200)
        attr = 7
        colors = bytearray([attr] * 1200)
        x = y = 0
        for op, value in self.words:
            if op == 14:
                if value < 40:
                    x = value
                elif value < 70:
                    y = value - 40
                elif value == 70:
                    x = y = 0
                    attr = 7
                    cells[:] = b' ' * 1200
                    colors[:] = bytes([attr]) * 1200
            elif op == 10:
                attr = value
            elif op == 12:
                cells[y*40+x] = value
                colors[y*40+x] = attr
                x += 1
        self.colors = colors
        return [cells[i:i+40].decode('cp437').rstrip() for i in range(0,1200,40)]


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
    def test_irq5_wake_info_and_diagnostic_restore(self):
        b = IRQBoard(pic=True, pit='running', irq_delivery='working')
        self.assertEqual(b.commands.count(0xf7), 1)
        self.assertEqual(b.interrupts.count(0x0d), 1)
        self.assertEqual(b.pic_mask, 0xce)
        self.assertEqual(b.transact(fw.IRQ_TEST)[:2], b'\0\0')
        self.assertEqual(b.pic_mask, 0xce)
        b.advance(50000)
        count = len(b.commands)
        b.advance(100000)
        self.assertLess(len(b.commands) - count, 12)  # only watchdog polls
        b.type_keys(b'\x05\r')
        b.advance(270000)
        self.assertIn('SMART KBD: IRQ5', b.tft()[26])
        self.assertEqual(b.interrupts.count(0x0d), 2)
        self.assertEqual(b.transact(fw.PING), b'\0')
        # A disconnected jumper after a good probe cannot strand a key.
        b.irq_mask = 0
        b.type_keys(b'\x1b')
        b.advance(260000)
        self.assertIn('> Info', b.tft()[18])
        self.assertEqual(b.interrupts.count(0x0d), 2)

    def test_jp4_selects_only_irq6(self):
        b = IRQBoard(pic=True, pit='running', irq_delivery='working', irq_mask=0x40)
        self.assertEqual(b.pic_mask, 0xae)
        b.type_keys(b'\x05\r')
        b.advance(270000)
        self.assertIn('SMART KBD: IRQ6', b.tft()[26])
        self.assertNotIn(0x0d, b.interrupts)
        self.assertGreaterEqual(b.interrupts.count(0x0e), 2)

    def test_no_route_no_delivery_or_no_timer_stays_polling(self):
        for mask, pit, delivery in [(0, 'running', 'working'),
                                    (0x60, 'running', 'working'),
                                    (0x20, 'running', 'no-smart'),
                                    (0x20, None, 'working')]:
            with self.subTest(mask=mask, pit=pit, delivery=delivery):
                b = IRQBoard(pic=True, pit=pit, irq_delivery=delivery, irq_mask=mask)
                self.assertEqual(b.commands.count(0xf7), int(bool(pit)))
                self.assertNotIn(0xf9, b.commands)
                self.assertEqual(b.pic_mask & 0x60, 0x60)
                self.assertNotIn(0x0d, b.interrupts)
                self.assertNotIn(0x0e, b.interrupts)
                b.type_keys(b'\x05\r')
                b.advance(270000)
                self.assertIn('SMART KBD: POLLING', b.tft()[26])

    def test_utility_masks_irq_then_resumes_with_early_edge(self):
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
            mov bx, 5349h
            mov dx, 0c0h
            mov ax, 0b01h
            int 60h
            jc .fail
            in al, 21h
            mov [results], al
            mov cx, 50
        .paused:
            mov ah, 1
            int 16h
            jnz .fail
            loop .paused
            mov ax, 0b00h
            int 60h
            jc .fail
            mov di, results+1
            mov cx, 2
        .get:
            xor ah, ah
            int 16h
            stosw
            loop .get
            in al, 21h
            stosb
        .fail:
        ''')
        self.assertEqual(result[:6], b'\xeea\x1ea\x1e\xce')
        self.assertEqual(b.commands[b.commands.index(0xf2):][:3], [0xf2, 0xf0, 0xf5])
        self.assertEqual(b.interrupts.count(0x0d), 3)  # two probes + one edge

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
    def test_auto_without_lcd_or_timer_and_fast_selection(self):
        b = VideoBoard(lcd_present=False)
        page = b.tft()
        self.assertIn('HOME 8088', page[1])
        self.assertIn('F2 LCD', page[28])
        self.assertIn('RAM: 640 KiB', page[7])
        self.assertEqual(page[15].strip(), '> Boot')
        self.assertEqual(b.colors[15*40+6], 0x70)
        start = len(b.words)
        b.keys.extend([6,6,6])
        b.advance(100000)
        page = b.tft()
        self.assertEqual([r.strip() for r in page if '>' in r], ['> Info'])
        self.assertNotIn((14,70), b.words[start:])
        b.keys.append(13)
        b.advance(250000)
        page = b.tft()
        self.assertIn('BIOS:', page[6])
        self.assertIn('UART RX: POLLING', page[25])
        self.assertEqual(b.transact(fw.PING), b'\0')

    def test_f2_from_ble_and_uart_preserves_selection(self):
        b = VideoBoard()
        self.assertEqual(b.screen()[2].strip(), 'SMART IO CONNECTED')
        b.keys.extend([6,0x13])
        b.advance(130000)
        self.assertEqual(b.screen()[2][:19].strip(), '> Memory check')
        self.assertIn('20x4 LCD', b.tft()[13])
        b.transact(fw.KEYBOARD_MODE, b'\1')
        b.transact(fw.KEYBOARD_EVENT, b'\0\x3c')
        b.advance(230000)
        self.assertIn('> Memory check', b.tft()[16])
        self.assertIn('F2 SWITCH DISPLAY', b.screen()[3])

    def test_delayed_esp32_without_ram0(self):
        class LateVideo(VideoBoard):
            started = False

            def input(self, cpu, port, size, user):
                if port == 0xc0 and not self.started:
                    return 0xff
                return super().input(cpu, port, size, user)

        b = LateVideo(ram_mask=2)
        self.assertEqual(b.commands, [0xf0])
        b.key(2)
        self.assertIn('> Memory check', b.screen()[2])
        b.started = True
        b.advance(300000)
        self.assertIn('> Memory check', b.tft()[16])
        self.assertIn('RAM: 128 KiB', b.tft()[7])
        self.assertEqual(b.transact(fw.PING), b'\0')

    def test_drop_and_late_hello_restore_current_page(self):
        b = VideoBoard()
        b.keys.append(13)
        b.advance(150000)
        b.online = False
        b.advance(300000)
        self.assertEqual(b.screen()[0].strip(), 'BOOT')
        b.key(2)
        self.assertIn('> microSD images', b.screen()[2])
        self.assertEqual(b.transact(fw.PING), b'\0')
        b.online = True
        b.advance(200000)
        self.assertIn('> microSD images', b.tft()[10])
        self.assertIn('SMART IO CONNECTED', b.screen()[2])

    def test_uart_mount_status_and_handoff(self):
        with patch.object(fw, 'Board', VideoBoard):
            session = pc.Session()
        b = session.board
        b.keys.append(13)
        b.advance(180000)
        self.assertIn('Not mounted', b.tft()[14])
        b.transact(fw.KEYBOARD_MODE, b'\2')
        b.transact(fw.DISK_MOUNT, b'\1')
        b.advance(120000)
        self.assertIn('Read / write', b.tft()[14])
        self.assertEqual(b.transact(fw.KEYBOARD_EVENT, b'\r\x1c'), b'\0\1')
        self.assertIn(b'HOME8088 OS', session.until())
        self.assertIn(b'HOME8088 OS', b.text())

    def test_diagnostics(self):
        b = VideoBoard()
        b.keys.extend([6,13])
        b.advance(160000)
        self.assertIn('RAM WILL BE ERASED!', b.tft()[11])
        self.assertIn('Esc  Cancel', b.tft()[28])
        b.keys.append(13)
        b.advance(360000)
        self.assertIn('RAM: ', b.tft()[12])
        self.assertIn('OK:', b.tft()[13])
        b.keys.extend([27,6,13])
        b.advance(400000)
        self.assertIn('PIC NOT DETECTED', b.tft()[11])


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
        self.assertEqual(bytes(b.cpu.mem_read(0x449, 5)), b'\1\x28\0\x60\x09')
        self.assertEqual(bytes(b.cpu.mem_read(0x484, 1)), b'\x1d')
        self.assertIn(b'HOME8088 OS 0.1', b.text())
        b.keys.extend(b'mem\r')
        self.assertIn(b'224 KiB', s.until())
        self.assertIn(b'MEM\r\n224 KiB', b.text())
        b.online = False
        b.mode = None
        self.assertIn(b'CITY.COM', s.command('DIR'))
        b.advance(180000)
        b.online = True
        b.keys.extend(b'help\r')
        self.assertIn(b'RUN name', s.until(limit=800))
        self.assertIn(b'RUN name', b.text())

    def test_attributes_and_position(self):
        prog = pc.com("""
            mov ah, 0fh
            int 10h
            cmp ax, 2801h
            jne .fail
            xor bx, bx
            mov dx, 1d26h
            mov ah, 2
            int 10h
            mov ax, 09dbh
            mov bl, 0e1h
            mov cx, 3
            int 10h
            mov ah, 3
            int 10h
            cmp dx, 1d26h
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
        start = words.index((14,38))
        self.assertEqual(words[start:start+9], [(14,38),(14,69),(10,225),
            (12,219),(12,219),(10,7),(14,38),(14,69),(8,33)])

    @unittest.skipUnless(IMAGE.exists(), 'requires local MS-DOS image')
    def test_dos_video(self):
        s = DOSSession(IMAGE.read_bytes())
        s.boot()
        s.wait_output(b'MS-DOS Version  2.00\r\n\r\nA>')
        self.assertIn(b'MS-DOS Version  2.00', s.board.text())
        s.board.keys.extend(b'ver\r')
        s.wait_output(b'A>', len(s.output))
        self.assertGreaterEqual(s.board.text().count(b'MS-DOS Version  2.00'), 2)
