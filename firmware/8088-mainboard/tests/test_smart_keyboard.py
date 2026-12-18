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
        self.assertEqual(board.screen()[1][:19].strip(), '> Default boot')
        for letter in b'wWsS':
            board.keys.append(letter)
            board.advance(20000)
            self.assertEqual(board.screen()[1][:19].strip(), '> Default boot')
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
        b.keys.extend(b'\r')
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
