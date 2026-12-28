"""Smart IO records for programs through INT 60h, and an independent display driver."""
import binascii
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from test_drives import floppy
from test_sd_boot import CardBoard, UTC_CLOCK, fw
from test_smart_keyboard import KeyboardIRQ


def status(state=0, ssid=b'', ip=b'', signal=b''):
    return (bytes([state]) + ssid.ljust(33, b'\0') + ip.ljust(16, b'\0')
            + signal.ljust(14, b'\0'))


class NetworkBoard(CardBoard):
    def __init__(self, **options):
        self.network = status()
        self.networks = [(b'Guest', 0), (b'Home Wi-Fi', 1)]
        self.actions = []
        self.failure = 0
        super().__init__(**options)

    def submit(self, record):
        """Status of a complete command."""
        self.actions.append(record)
        return 0

    def output(self, cpu, port, size, value, user):
        if port == 0xc0 and getattr(self, 'op', 0) in (12, 13, 14):
            if self.stage == 4 and 0x40 <= value <= 0x4f:
                self.arg = (self.arg << 4) + (value & 15)
                assert self.arg == 0xf57
                self.requests.append((self.op, self.arg))
                self.stage, self.index = 5, 0
                self.previous, self.reply, self.stale = self.reply, 0x50 | self.failure, 1
                if self.failure:
                    self.stage = 0
                elif self.op == 13:
                    self.stream = bytearray()
                else:
                    if self.op == 12:
                        data = self.network
                    else:
                        data = bytes([len(self.networks)]) + b''.join(
                            n.ljust(33, b'\0') + bytes([locked]) for n, locked in self.networks)
                        data = data.ljust(409, b'\0')
                    crc = binascii.crc_hqx(data, 0xffff) ^ (self.corrupt == self.op)
                    self.stream = data + crc.to_bytes(2, 'little')
                return
            if self.op == 13 and self.stage == 5 and 0x20 <= value <= 0x51:
                if self.index == 200:
                    assert value == 0x51
                    crc = binascii.crc_hqx(b'\x57\x0f' + self.stream[:-2], 0xffff)
                    assert self.stream[-2:] == crc.to_bytes(2, 'little')
                    self.stage = 0
                    self.next_cmd = 0x60
                    reply = 0xd0 | self.submit(bytes(self.stream[:-2]))
                else:
                    assert value >> 4 == 2 + self.index % 2
                    if self.index % 2:
                        self.stream[-1] |= value & 15
                    else:
                        self.stream.append((value & 15) << 4)
                    self.index += 1
                    reply = value + 0x90
                self.previous, self.reply, self.stale = self.reply, reply, 1
                return
        return super().output(cpu, port, size, value, user)


class SwapBoard(NetworkBoard):
    """Give a drive other contents along with another image."""
    def configure(self):
        result = super().configure()
        if self.arg & 0xf0 == 0x10 and not result[0]:
            image = self.image_b if self.arg >> 8 else self.image
            image[:512] = bytes([self.arg & 15]) * 512
        return result


BUFFER = 0x1000  # below the boot sector, whose data labels need + 7b00h


class SmartRequestTest(unittest.TestCase):
    def run_program(self, code, board=NetworkBoard, **options):
        options.setdefault('saved', [(1, b'OLD.IMG'), (1, b'TEST.IMG')])
        b = board(image=floppy(code), **options)
        b.keys.append(13)
        self.assertNotIn(b'!', b.tx)
        b.run_until(b'~', limit=20)
        self.assertNotIn(b'!', b.tx)
        self.assertFalse(b.absent_accesses)
        return b

    def test_clock_pending_then_ready_and_manual_ticks(self):
        b = self.run_program("""
            cmp word [046eh], 0ch    ; initialized before boot sector entry
            jne fail
            mov ax, 02a5h
            mov bx, 1234h
            stc
            int 1ah
            jc fail
            cmp ax, 00a5h
            jne fail
            cmp bx, 1234h
            jne fail
            cmp cx, 1234h
            jne fail
            test dx, dx
            jnz fail
            mov cx, 2
            xor dx, dx
            mov ah, 1
            int 1ah
            jc fail
            mov ah, 4
            int 1ah
            jc fail
            cmp cx, 2024h
            jne fail
            cmp dx, 0229h
            jne fail
            xor ah, ah
            int 1ah
            cmp cx, 2
            jne fail
        """, clock=UTC_CLOCK, clock_pending=2)
        self.assertEqual(b.clock_reads, 5)

    def test_clock_unavailable_or_bad_crc(self):
        class BadCRC(NetworkBoard):
            def __init__(self, **options):
                super().__init__(clock=UTC_CLOCK, **options)
                self.corrupt = 15

        for board, pending, reads in [(NetworkBoard, 0, 3), (NetworkBoard, 99, 12),
                                      (BadCRC, 0, 3)]:
            with self.subTest(board=board, pending=pending):
                b = self.run_program("""
                    mov cx, 1234h
                    mov dx, 5678h
                    mov ah, 2
                    int 1ah
                    jnc fail
                    cmp ah, 86h
                    jne fail
                    mov ah, 4
                    int 1ah
                    jnc fail
                    cmp cx, 1234h
                    jne fail
                    cmp dx, 5678h
                    jne fail
                    cmp word [046eh], 0
                    jne fail
                """, board=board, clock_pending=pending)
                self.assertEqual(b.clock_reads, reads)

    def test_drive_b_changes_in_a_running_program(self):
        b = self.run_program(f"""
            mov di, {BUFFER}
            mov ax, 0b05h
            xor bx, bx
            int 60h
            jc fail
            cmp word [di], 4f01h     ; read only, O
            jne fail
            cmp word [di+18], 5401h  ; read only, T
            jne fail
            call read                ; cached from here on
            jc fail
            mov ax, 0301h
            int 13h
            jnc fail
            cmp ah, 3
            jne fail
            mov ax, 0b01h
            xor bx, bx               ; the floppies
            int 60h
            jc fail
            cmp word [di], 4f04h     ; four names, O
            jne fail
            mov ax, 0b05h
            mov bx, 0112h
            int 60h
            jc fail
            cmp bx, 0112h            ; the registers survive
            jne fail
            cmp word [di+18], 4102h  ; writable, A
            jne fail
            call read                ; reports the change once, as on the AT
            jnc fail
            cmp ah, 6
            jne fail
            call read
            jc fail
            cmp byte [2000h], 2      ; not the cached sector
            jne fail
            mov ax, 0301h
            int 13h
            jc fail
            mov ax, 0b05h            ; there is no fourth drive
            mov bx, 0340h
            int 60h
            jnc fail
            cmp ax, 8605h
            jne fail
            mov ax, 0b05h            ; the image in A
            mov bx, 0110h
            int 60h
            jnc fail
            cmp ax, 0a05h
            jne fail
            mov ax, 0b05h
            mov bx, 0120h
            int 60h
            jc fail
            mov ax, 0301h
            mov bx, 2000h
            int 13h
            jnc fail
            cmp ah, 3
            jne fail
            mov ax, 0b05h
            mov bx, 0140h
            int 60h
            jc fail
            cmp byte [di+18], 0
            jne fail
            call read
            jnc fail
            cmp ah, 80h
            jne fail
            jmp passed
        read:
            mov ax, 0201h
            mov bx, 2000h
            mov cx, 1
            mov dx, 1
            int 13h
            ret
        passed:
        """, board=SwapBoard)
        self.assertEqual(b.saved, [(1, b'OLD.IMG'), (0, b'')])
        self.assertEqual([r for r in b.requests if r[0] not in (8, 11)],
                         [(5, 0), (5, 0), (1, 0), (5, 0x112), (7, 0), (5, 0x110),
                          (5, 0x120), (5, 0x140)])

    def test_drive_a_changes_in_a_running_program(self):
        b = self.run_program(f"""
            mov dl, 0
            call read                ; the boot sector of the first disk
            jc fail
            mov ax, [2000h]
            mov [2200h], ax
            mov di, {BUFFER}
            mov ax, 0b01h            ; a selection is an index in this list
            xor bx, bx
            int 60h
            jc fail
            mov ax, 0b05h
            mov bx, 0012h
            int 60h
            jc fail
            cmp word [di], 4102h     ; writable, A
            jne fail
            cmp word [di+18], 5401h  ; read only, T
            jne fail
            mov dl, 1
            call read                ; only A reports a change
            jc fail
            mov ax, 0301h
            mov bx, 2000h
            mov cx, 1
            mov dx, 0
            int 13h
            jnc fail
            cmp ah, 6
            jne fail
            mov dl, 0
            call read
            jc fail
            cmp word [2000h], 0202h  ; not the cached sector
            jne fail
            mov ax, 0301h
            mov bx, 2000h
            mov cx, 2
            mov dx, 0
            int 13h
            jc fail
            mov ax, 0b05h
            mov bx, 0020h
            int 60h
            jc fail
            mov ax, 0301h
            mov bx, 2000h
            int 13h
            jnc fail
            cmp ah, 3                ; write protected
            jne fail
            mov ax, 0b05h
            mov bx, 0040h
            int 60h
            jc fail
            cmp byte [di], 0
            jne fail
            mov dl, 0
            call read
            jnc fail
            cmp ah, 80h
            jne fail
            jmp passed
        read:
            mov ax, 0201h
            mov bx, 2000h
            mov cx, 1
            mov dh, 0
            int 13h
            ret
        passed:
        """, board=SwapBoard)
        self.assertEqual(b.saved, [(0, b''), (1, b'TEST.IMG')])
        self.assertEqual(b.image[512:1024], b'\2' * 512)

    # Subroutines for the change line tests. AX on return as INT 13h left it.
    CHANGE = f"""
            jmp passed
        list:
            mov ax, 0b01h
            xor bx, bx
            jmp send
        select:                      ; BX=action for B
            mov ax, 0b05h
        send:
            mov di, {BUFFER}
            int 60h
            jc fail
            ret
        line:                        ; AX=expected status word of AH=16h
            mov si, ax
            mov dl, 1
            jmp check
        line_a:
            mov si, ax
            mov dl, 0
        check:
            mov ax, 1600h
            int 13h
            pushf
            cmp ah, 0
            je unchanged
            popf
            jnc fail
            jmp compare
        unchanged:
            popf
            jc fail
        compare:
            mov al, 0
            cmp ax, si
            jne fail
            ret
        transfer:                    ; AX=operation and count, first sector of B
            mov bx, 2000h
            mov cx, 1
            mov dx, 1
            int 13h
            ret
        passed:
    """

    def test_change_line_status(self):
        b = self.run_program("""
            mov dl, 0                ; both drives have a change line
            mov ax, 1500h
            int 13h
            jc fail
            cmp ah, 2
            jne fail
            mov dl, 1
            mov ax, 1500h
            int 13h
            jc fail
            cmp ah, 2
            jne fail
            mov ax, 0                ; no change since boot
            call line
            mov ax, 0
            call line_a
            mov dl, 2
            mov ax, 1600h
            int 13h
            jnc fail
            cmp ah, 1
            jne fail
            call list
            mov bx, 0110h | 2
            call select
            mov ax, 0600h            ; reported once
            call line
            mov ax, 0
            call line
            mov bx, 0120h            ; the same disk with a new access mode
            call select
            mov bx, 0130h
            call select
            mov bx, 0110h | 2        ; and the same image again
            call select
            mov bx, 0
            call select
            mov ax, 0
            call line
            mov bx, 0140h
            call select
            mov ax, 8000h            ; an empty drive keeps the change
            call line
            mov ax, 8000h
            call line
            mov ax, 0201h
            call transfer
            jnc fail
            cmp ah, 80h
            jne fail
            mov bx, 0110h | 2
            call select
            mov ax, 0600h
            call line
            mov ax, 0
            call line
            mov ax, 0
            call line_a
        """ + self.CHANGE, board=SwapBoard)
        self.assertEqual(b.saved, [(1, b'OLD.IMG'), (2, b'ABC.IMG')])
        self.assertFalse(any(op == 8 for op, _ in b.requests))

    def test_first_transfer_reports_a_change_and_touches_nothing(self):
        b = self.run_program("""
            call list
            mov ax, 0201h
            call transfer            ; cached
            jc fail
            mov bx, 0110h | 2
            call select
            mov byte [2000h], 5ah
            mov ax, 0301h            ; a stale buffer must not reach the disk
            call transfer
            jnc fail
            cmp ax, 0600h
            jne fail
            mov dl, 1
            mov ah, 1
            int 13h
            jnc fail
            cmp ah, 6
            jne fail
            mov ax, 0
            call line
            mov ax, 0201h
            call transfer
            jc fail
            cmp word [2000h], 0202h
            jne fail
            mov bx, 0110h | 3
            call select
            mov ax, 0213h            ; a bad request does not use up the event
            call transfer
            jnc fail
            cmp ah, 4
            jne fail
            mov ax, 0201h
            call transfer
            jnc fail
            cmp ah, 6
            jne fail
            mov ax, 0201h
            call transfer
            jc fail
            cmp word [2000h], 0303h
            jne fail
        """ + self.CHANGE, board=SwapBoard)
        self.assertFalse(any(op == 7 for op, _ in b.requests))

    def test_lost_reply_counts_as_a_change(self):
        class LostReply(SwapBoard):
            def output(self, cpu, port, size, value, user):
                if port == 0xe0:
                    self.corrupt = value
                    return
                super().output(cpu, port, size, value, user)

        self.run_program(f"""
            call list
            mov al, 5
            out 0e0h, al
            mov di, {BUFFER}
            mov bx, 0                ; a failed query changes nothing
            mov ax, 0b05h
            int 60h
            jnc fail
            cmp ah, 80h
            jne fail
            mov ax, 0
            call line
            mov bx, 0110h | 2
            mov ax, 0b05h
            int 60h
            jnc fail
            cmp ah, 80h
            jne fail
            mov al, 0
            out 0e0h, al
            mov ax, 0600h
            call line
        """ + self.CHANGE, board=LostReply)

    def test_unsupported_operations_and_wrapping_buffer(self):
        b = self.run_program(f"""
            mov byte [{BUFFER}], 5ah
            mov si, operations + 7b00h
        next:
            lodsb
            cmp al, 0ffh
            je wrap
            mov ah, 0bh
            mov di, {BUFFER}
            xor bx, bx
            int 60h
            jnc fail
            cmp ah, 86h
            jne fail
            jmp next
        wrap:
            mov di, -63              ; one byte short of a status
            mov ax, 0b0ch
            int 60h
            jnc fail
            cmp ah, 86h
            jne fail
            cmp byte [{BUFFER}], 5ah
            jne fail
            dec di                   ; the last byte of the segment is fine
            push ds
            mov cx, 2000h
            mov es, cx
            mov ax, 0b0ch
            int 60h
            jc fail
            mov ax, 0a00h
            int 60h
            mov ah, 0
            int 60h
            cmp dx, 01ffh
            jne fail
            jmp passed
        operations: db 0, 2, 3, 4, 6, 7, 8, 9, 10, 11, 16, 85h, 0ffh
        passed:
        """)
        self.assertEqual(b.requests, [(5, 0), (11, 0), (12, 0xf57)])

    def test_network_records_and_password(self):
        class ScanBoard(NetworkBoard):
            def __init__(self, **options):
                super().__init__(**options)
                self.network = status(3, b'Workshop', b'10.0.0.2', b'-52 dBm')

        command = b'\5' + b'Home Wi-Fi'.ljust(33, b'\0') + b'secret42'.ljust(64, b'\0')
        b = self.run_program(f"""
            mov di, {BUFFER}
            mov ax, 0b0ch
            int 60h
            jc fail
            mov di, {BUFFER + 64}
            mov ax, 0b0eh
            int 60h
            jc fail
            mov si, command + 7b00h  ; the image on disk holds no password
            mov di, {BUFFER + 512}
            mov cx, 98
        decode:
            lodsb
            not al
            stosb
            loop decode
            mov di, {BUFFER + 512}
            mov ax, 0b0dh
            int 60h
            jc fail
            jmp passed
        command: db {','.join(str(v ^ 255) for v in command)}
        passed:
        """, board=ScanBoard)
        data = bytes(b.cpu.mem_read(BUFFER, 64 + 409))
        self.assertEqual(data[:64], b.network)
        self.assertEqual(data[64:], (b'\2' + b'Guest'.ljust(34, b'\0')
                                     + b'Home Wi-Fi'.ljust(33, b'\0') + b'\1').ljust(409, b'\0'))
        self.assertEqual(b.actions, [command])
        memory = bytes(b.cpu.mem_read(0, 0xa0000))
        found = [i for i in range(len(memory)) if memory.startswith(b'secret42', i)]
        self.assertEqual(found, [BUFFER + 512 + 34])  # only the program's own copy

    def test_module_error_bad_reply_and_no_answer(self):
        class Broken(NetworkBoard):
            def output(self, cpu, port, size, value, user):
                if port == 0xe0:
                    self.failure, self.corrupt, self.online = [
                        (6, 0, True), (0, 12, True), (0, 0, False), (0, 0, True)][value]
                    return
                super().output(cpu, port, size, value, user)

        self.run_program(f"""
            mov si, results + 7b00h
        next:
            lodsb
            mov ah, 0
            mov cx, ax
            lodsb                    ; expected AH, 0bh on success
            xchg ax, cx
            out 0e0h, al
            push ax
            mov byte [{BUFFER}], 5ah
            mov di, {BUFFER}
            mov ax, 0b0ch
            int 60h
            pushf
            cmp ah, cl
            jne fail
            popf
            jnc copied
            cmp byte [di], 5ah       ; an error leaves the buffer alone
            jne fail
            pop ax
            jmp next
        copied:
            pop ax
            cmp al, 3
            jne fail
            cmp byte [di], 0
            jne fail
            jmp passed
        results: db 0, 6, 1, 80h, 2, 80h, 3, 0bh
        passed:
        """, board=Broken)

    def test_requests_do_not_lose_keys(self):
        class IRQBoard(KeyboardIRQ, NetworkBoard):
            pass

        text = b'smart io keeps every key'
        for board, options in [(NetworkBoard, {}), (IRQBoard, {'irq_mask': 2}),
                               (IRQBoard, {'irq_mask': 0x20})]:
            with self.subTest(**options):
                b = board(image=floppy(f"""
                    mov ax, 0e3fh
                    int 10h
                    mov si, {BUFFER + 512}
                    mov cx, {len(text)}
                next:
                    mov ah, 1        ; leaves a poll in flight
                    int 16h
                    pushf
                    mov di, {BUFFER}
                    mov ax, 0b0ch
                    int 60h
                    jc fail
                    popf
                    jz next
                    mov ah, 0
                    int 16h
                    mov [si], al
                    inc si
                    loop next
                """), saved=[(1, b'OLD.IMG'), (0, b'')], **options)
                b.navigate([13], 700000)
                self.assertIn(b'?', b.tx)
                (b.type_keys if options else b.keys.extend)(text)
                b.run_until(b'~', limit=20)
                self.assertEqual(b.cpu.mem_read(BUFFER + 512, len(text)), text)


# Bind only the monitor functions to a second output. No F5 handshake,
# panel, Smart IO cursor or keyboard poll is needed to paint the menu.
TEST_VIDEO = """
video_monitor_init:
video_driver_resume:
video_menu_end:
video_attr:
    ret
video_driver_poll:
    mov al, 1
    ret
video_menu_ready:
    cmp ax, ax
    ret
video_menu_begin:
    cmp al, UI_UPDATE
    je video_menu_end
    out 0e0h, al
    ret
video_position:
    push ax
    mov al, dh
    out 0e1h, al
    mov al, dl
    out 0e2h, al
    pop ax
    ret
video_literal:
    out 0e3h, al
    ret
"""


class ExternalDisplay(NetworkBoard):
    def __init__(self):
        self.monitor = bytearray(b' ' * 1000)
        self.post = None
        super().__init__(image=bytes(1474560), lcd_present=False)

    def output(self, cpu, port, size, value, user):
        if port == 0xe0:
            if self.monitor.strip() and self.post is None:
                self.post = bytes(self.monitor)
            self.monitor[:] = b' ' * 1000
        elif port == 0xe1:
            self.row = value
        elif port == 0xe2:
            self.pos = self.row * 40 + value
        elif port == 0xe3:
            self.monitor[self.pos] = value
            self.pos += 1
            if self.pos == 23*40 + 39 and b'F2 or DEL' in self.monitor:
                self.keys.append(0x11)  # Del on the keyboard-only session
        else:
            super().output(cpu, port, size, value, user)


class IndependentVideoTest(unittest.TestCase):
    def test_keyboard_only_session_then_drives_without_tft(self):
        root = fw.MAINBOARD
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            (path / 'video').mkdir()
            # Keep the original driver's OS entry points for the rest of the ROM.
            symbols = [s[:-1] for s in TEST_VIDEO.splitlines() if s.endswith(':')]
            driver = ('\n'.join(f'%define {s} old_{s}' for s in symbols)
                      + '\n%include "bios/video/smart_io.inc"\n'
                      + '\n'.join(f'%undef {s}' for s in symbols) + '\n' + TEST_VIDEO)
            (path / 'video/smart_io.inc').write_text(driver)
            image = path / 'bios.bin'
            subprocess.run(['nasm', '-f', 'bin', '-I', temp+'/', '-I', 'lib/', '-I', 'bios/',
                            '-I', str(fw.BIOS.parent)+'/',
                            '-D', 'BIOS_VERSION="test"', '-o', str(image), 'bios/main.asm'],
                           cwd=root, check=True)
            with patch.object(fw, 'BIOS', image):
                b = ExternalDisplay()
        self.assertIn(b'Power-On Self Test', b.post)
        self.assertIn(b'IRQ0 timer delivery', b.post)
        self.assertIn(b'H O M E B R E W   C O M P U T E R', b.post)
        self.assertIn(b'Press F2 or DEL to enter BIOS Setup', b.post)
        self.assertIn(b'BIOS SETUP', b.monitor)
        self.assertEqual(b.requests, [(5, 0)])
        b.navigate([13])
        b.navigate([13])
        self.assertIn(b'DRIVE A: SELECT IMAGE', b.monitor)
        b.navigate([6, 13])
        self.assertIn(b'TEST.IMG', b.monitor)
        self.assertIn(b'Read / write', b.monitor)
        b.navigate([27, 5])
        self.assertIn(b'Exit & restart', b.monitor)
        self.assertEqual(b.saved[0], (2, b'TEST.IMG'))
        self.assertIn(0xf1, b.commands)
        self.assertNotIn(0xf5, b.commands)
        self.assertFalse(b.words)
