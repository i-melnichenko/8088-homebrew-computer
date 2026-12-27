"""Warm reset through the ROM and both keyboard transports."""
import struct
import unittest

from test_drives import CardBoard, floppy, fw, pc
from test_smart_keyboard import KeyboardIRQ, key_record, modifiers, module_page


class WarmBootTest(unittest.TestCase):
    def test_smart_io_restart_while_peeking_an_unread_key(self):
        class IRQCard(KeyboardIRQ, CardBoard):
            pass

        for func, framed in [(1, False), (0x11, True)]:
            with self.subTest(func=func, framed=framed):
                image = floppy(f'''
                    cmp byte [500h], 1
                    je rebooted
                    mov byte [500h], 1
                    mov ax, 0e3fh
                    int 10h
                wait_key:
                    mov ah, {func}
                    int 16h
                    jz wait_key
                    cmp ax, 1e61h
                    jne fail
                    mov ax, 0e2bh
                    int 10h
                peek:
                    mov ah, {func}
                    int 16h
                    jz fail
                    cmp ax, 1e61h     ; never consume the pending 'a'
                    jne fail
                    jmp peek
                rebooted:
                    mov ax, [41ah]
                    cmp ax, [41ch]
                    jne fail
                ''')
                board = IRQCard if framed else CardBoard
                b = board(image=image, saved=[(1, b'OLD.IMG'), (0, b'')])
                if framed:
                    self.assertEqual(b.transact(fw.KEYBOARD_MODE, b'\1'), b'\0\0')
                    b.tx.clear()
                b.navigate([13])
                b.run_until(b'?', 10)
                b.navigate(b'a')
                b.run_until(b'+', 10)
                if framed:
                    b.navigate(b'bcdefghijklmno')
                    head, tail = struct.unpack('<HH', b.cpu.mem_read(0x41a, 4))
                    self.assertEqual((tail - head) % 32, 30)
                    ring = b.cpu.mem_read(0x41e, 32)[::2]
                    start = (head - 0x1e) // 2
                    self.assertEqual((ring * 2)[start:start+15], b'abcdefghijklmno')
                b.navigate(modifiers(12, 3) + key_record(0x53ff))
                b.run_until(b'~', 10)
                self.assertEqual(b.tx, b'?+~')
                self.assertEqual(b.requests.count((11, 0)), 2)

    def test_smart_io_retry_after_boot_failure(self):
        image = floppy('''
            cmp byte [500h], 1
            je rebooted
            mov byte [500h], 1
            mov ax, 0e3fh
            int 10h
            xor ax, ax
            int 16h
            int 19h
            jmp fail
        rebooted:
        ''')
        for failure in ('read', 'signature'):
            with self.subTest(failure=failure):
                b = CardBoard(image=image, saved=[(1, b'OLD.IMG'), (0, b'')])
                b.keys.append(13)
                b.run_until(b'?', 10)
                if failure == 'read':
                    b.corrupt = 11
                    b.keys.extend(key_record(0x53ff))  # warm reset drops the video session
                else:
                    b.image[510:512] = b'XX'
                    b.keys.append(13)                  # INT 19h from a live session
                b.run_until(b'Ctrl+Alt+Del to retry\r\n', 12)
                message = b'BOOT FAILED - check disk image'
                retry = b'Ctrl+Alt+Del to retry'
                self.assertEqual(b.tx, b'?\r\n' + message + b'\r\n' + retry + b'\r\n')
                page = module_page(b.words, 80)[::2]
                self.assertEqual(page.strip(), message.ljust(80) + retry)
                self.assertIn(b'BOOT FAILED', b.lcd)
                self.assertIn(b'Ctrl+Alt+Del', b.lcd)

                b.corrupt = 0
                b.image[510:512] = image[510:512]
                b.keys.extend(b'x' + key_record(0x53ff))
                b.run_until(b'~', 15)
                self.assertEqual(b.requests.count((11, 0)), 3)
                self.assertEqual(module_page(b.words, 80)[::2].strip(), b'~')
                self.assertNotIn(b'BOOT FAILED', b.lcd)

    def test_warm_boot_takes_the_new_disk_in_a(self):
        class Swap(CardBoard):
            def configure(self):
                result = super().configure()
                if self.arg == 0x12:
                    self.image[:] = floppy("""
                        mov ax, 0e4eh
                        int 10h
                    """)
                return result

        b = Swap(image=floppy("""
            mov di, 1000h
            mov ax, 0b01h            ; a selection is an index in this list
            xor bx, bx
            int 60h
            jc fail
            mov ax, 0b05h
            mov bx, 0012h
            int 60h
            jc fail
            int 19h
        """), saved=[(1, b'OLD.IMG'), (0, b'')])
        b.keys.append(13)
        b.run_until(b'~', 20)
        self.assertEqual(b.tx[-2:], b'N~')
        self.assertNotIn(b'!', b.tx)
        self.assertEqual(b.saved[0], (2, b'ABC.IMG'))
        self.assertEqual(bytes(b.lcd[0x54:0x68]).rstrip(), b'ABC.IMG')

    def test_uart_retry_after_boot_failure(self):
        image = floppy('''
            mov ax, 0e7eh
            int 10h
            xor ax, ax
            int 16h
        ''')
        s = pc.Session(image[:510] + b'XX' + image[512:])
        s.boot()
        self.assertIn(b'BOOT FAILED', s.until(b'Ctrl+Alt+Del to retry'))
        s.image = image
        self.assertEqual(s.board.transact(fw.KEYBOARD_EVENT, b'\xff\x53'), b'\0\1')
        s.until(b'~', limit=30)
        self.assertEqual(s.sectors, [0, 0])

    def test_smart_io_delete_and_warm_boot(self):
        image = floppy('''
            cmp byte [500h], 1
            je rebooted
            mov cx, 53ffh            ; software insertion is still just a key
            mov ah, 5
            int 16h
            mov ah, 10h
            int 16h
            cmp ax, 53ffh
            jne fail
            mov byte [500h], 1
            mov word [413h], 64       ; guest reservation
            mov word [21h*4+2], 1111h ; guest handler
            mov word [1bh*4+2], 2222h
            mov ax, 0e3fh
            int 10h
            mov ah, 10h
            int 16h
            cmp ax, 53e0h             ; ordinary Delete stays a key
            jne fail
            mov ax, 0e2bh
            int 10h
            xor ax, ax
            int 16h                   ; reboot while waiting for input
            jmp fail
        rebooted:
            cmp word [472h], 0
            jne fail
            cmp word [417h], 0
            jne fail
            cmp word [21h*4+2], 0f800h
            jne fail
            cmp word [1bh*4+2], 0f800h
            jne fail
            int 12h
            cmp ax, 608
            jne fail
        ''')
        saved = [(2, b'OLD.IMG'), (1, b'TEST.IMG')]
        b = CardBoard(image=image, saved=saved.copy())
        b.keys.append(13)
        b.run_until(b'?', 15)
        b.tx.clear()
        # Current modifiers can overtake an older Delete in the mailbox.
        b.keys.extend(modifiers(12, 3) + b'\x11')
        b.run_until(b'+', 10)
        b.keys.extend(key_record(0x53ff))
        b.run_until(b'~', 15)
        self.assertEqual(b.tx, b'+~')
        self.assertEqual(b.saved, saved)
        self.assertEqual(b.requests.count((11, 0)), 2)
        self.assertEqual(b.cpu.mem_read(0x4f0, 2), b'\0\x90')

    def test_reset_vector_consumes_flag_without_repeating_post(self):
        image = floppy('''
            cmp byte [500h], 1
            je rebooted
            mov byte [500h], 1
            cli
            mov word [46eh], 3       ; no RTC to restore the time
            mov word [472h], 1234h
            std
            jmp 0ffffh:0
        rebooted:
            cmp word [472h], 0
            jne fail
            cmp word [46eh], 3
            jne fail
        ''')
        b = CardBoard(image=image, saved=[(1, b'OLD.IMG'), (0, b'')])
        b.keys.append(13)
        b.run_until(b'~', 15)
        self.assertNotIn(b'RAM POST', b.tx)
        self.assertEqual(b.requests.count((11, 0)), 2)

    def test_uninitialized_ram_with_warm_flag_still_runs_post(self):
        ram = bytearray(0xa0000)
        struct.pack_into('<H', ram, 0x472, 0x1234)
        board = fw.Board(initial_ram=bytes(ram))
        self.assertIn(b'RAM POST', board.boot_output)
        self.assertEqual(board.cpu.mem_read(0x472, 2), b'\0\0')

    def test_uart_retries_keep_the_same_session_and_memory_size(self):
        session = pc.Session(mask=1)
        session.boot()
        session.until()
        b = session.board
        for _ in range(2):
            session.sectors.clear()
            seq = b.sequence
            for attempt in (None, seq):  # replay the event after a lost ACK
                self.assertEqual(b.transact(fw.KEYBOARD_EVENT, b'\xff\x53', sequence=attempt),
                                 b'\0\1')
            self.assertIn(b'HOME8088 OS', session.until())
            self.assertEqual(session.sectors.count(0), 1)
            self.assertIn(b'96 KiB', session.command('mem'))
            self.assertEqual(b.cpu.mem_read(0x4f0, 2), b'\0\x10')
        self.assertFalse(b.absent_accesses)

    def test_uart_reset_waits_for_write_ack(self):
        image = floppy('''
            cmp byte [500h], 1
            je rebooted
            mov byte [500h], 1
            mov bx, 7c00h
            mov ax, 0301h
            mov cx, 2
            xor dx, dx
            int 13h
            jmp fail                 ; no return to the original caller
        rebooted:
            mov ax, 0e2bh
            int 10h
            xor ax, ax
            int 16h
        ''')
        session = pc.Session(image, writable=True)
        session.boot()
        session.step()                # supply the boot sector
        b = session.board
        for _ in range(32):          # video setup can answer polls first
            request = b.transact(fw.DISK_POLL)
            if request[1]:
                break
        self.assertEqual(request[1], 2)
        self.assertEqual(b.transact(fw.KEYBOARD_EVENT, b'\xff\x53'), b'\0\1')
        self.assertEqual(b.transact(fw.DISK_POLL), request)
        session.until(b'+', limit=40)
        self.assertEqual(session.image[512:1024], image[:512])
        self.assertEqual(session.sectors, [0, 0])
