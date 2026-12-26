"""Run the real NMI/trace vectors against an independent C0h peer."""
from collections import deque
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch

import test_bios as fw
import test_pc as pc
from test_msdos import DOSSession, IMAGE
from test_smart_keyboard import KeyboardIRQ, SmartBoard, VideoBoard


class DebugBoard(VideoBoard):
    def __init__(self, *args, **kwargs):
        self.debug_keys = deque()
        self.snapshots = []
        self.packet = None
        self.drop_frame = False
        super().__init__(*args, **kwargs)

    def output(self, cpu, port, size, value, user):
        if port == 0xc0 and value == 0xf0:
            self.packet = None
        if port != 0xc0 or self.mode != 'video' or value == 0xf0:
            return super().output(cpu, port, size, value, user)
        if value == 0xfb:
            assert (14, 0x4a) in self.words and self.pending is None
            self.packet = []
            reply = 0xdb
        elif self.packet is None:
            return super().output(cpu, port, size, value, user)
        elif value == 0xfa:
            assert len(self.packet) == 266
            self.snapshots.append(bytes(h*16+l for h,l in zip(self.packet[::2],self.packet[1::2])))
            reply = 0xda
            self.next_cmd = 0x60
        elif value == 0xfd:
            self.packet = None
            reply = 0xdd
            self.next_cmd = 0x60
        elif value in (0x60, 0x61):
            assert value == self.next_cmd and len(self.packet) == 266
            self.next_cmd ^= 1
            reply = ((value & 1) << 7) | (self.debug_keys.popleft() if self.debug_keys else 0)
        else:
            assert value >> 4 == 2 + len(self.packet) % 2, hex(value)
            self.packet.append(value & 15)
            reply = 0xff if self.drop_frame else value + 0x90
        self.commands.append(value)
        self.previous, self.reply, self.stale = self.reply, reply, 3


class IRQ6DebugBoard(KeyboardIRQ, DebugBoard):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, irq_mask=0x40, **kwargs)


class DebugTest(fw.FirmwareTest):
    def boot(self, board_type=DebugBoard):
        with patch.object(fw, 'Board', board_type):
            session = pc.Session()
        self.board = session.board
        self.assertNotIn((14, 0x4a), self.board.words)
        session.boot()
        session.until()
        self.assertIn((14, 0x4a), self.board.words)
        return session

    def test_step_preserves_guest_stack_flags_and_vector(self):
        self.boot()
        b = self.board
        b.cpu.mem_write(4, b'VECT')
        b.debug_keys.extend([0x1d, 0x18, 0x18, 0x16])
        result = self.run_api('''
        cli
        mov ax, 1800h
        mov ss, ax
        mov sp, 4000h
        mov bp, 2468h
        mov word [ss:4000h], 0b00bh
        mov ax, 1234h
        mov bx, 5678h
        mov cx, 9abch
        mov dx, 0def0h
        mov si, 0
        mov di, 22h
        std
        stc
        int 2
        inc ax
        mov bx, ax
        mov [results], ax
        mov [results+2], bx
        mov [results+4], sp
        mov [results+6], bp
        pushf
        pop word [results+8]
        ''')
        self.assertEqual(struct.unpack_from('<4H',result), (0x1235,0x1235,0x4000,0x2468))
        self.assertEqual(struct.unpack_from('<H',result,8)[0] & 0x701, 0x401)
        self.assertEqual(len(b.snapshots),4)
        start,stack,step,again = b.snapshots
        regs = struct.unpack_from('<14H',start)
        self.assertEqual(regs[:9],(0x1000,0x1000,0x22,0,0xdef0,0x9abc,0x5678,0x1234,0x2468))
        self.assertEqual(regs[10],0x1000)
        self.assertEqual(regs[12:],(0x4000,0x1800))
        self.assertEqual(start[34:36],b'\xff\x40')
        self.assertEqual(stack[28],1)
        self.assertEqual(stack[43:46],b'\xff\x0b\xb0')
        self.assertEqual(step[28],32|1)
        self.assertEqual(b.commands.count(0xfd),1)  # F7 never drops the overlay
        self.assertEqual(struct.unpack_from('<H',step,18)[0],regs[9]+1)
        self.assertEqual(struct.unpack_from('<H',again,12)[0],0x1235)
        self.assertEqual(b.cpu.mem_read(4,4),b'VECT')
        self.assertEqual(b.interrupts.count(1),2)
        self.assertFalse(b.absent_accesses)

    def test_address_edit_unmapped_memory_and_cancel_reset(self):
        self.boot()
        b = self.board
        b.debug_keys.extend(b'\x17\x0fg40000000\r\x1b\x1b\x19\x18\x16')
        result = self.run_api('''
        int 2
        pushf
        pop word [results]
        ''')
        self.assertEqual(struct.unpack_from('<H',result)[0]&0x300,0x200)
        self.assertTrue(b.snapshots[0][28]&8)  # PUSHF must see original flags
        self.assertEqual(b.snapshots[1][28]&3,2)
        self.assertEqual(struct.unpack_from('<H',b.snapshots[2],32)[0],
                         struct.unpack_from('<H',b.snapshots[1],32)[0]+80)
        page = b.snapshots[-4]
        self.assertEqual(page[29:34],b'\0\0\x40\0\0')
        self.assertEqual(page[43:],bytes(90))
        self.assertTrue(b.snapshots[-3][28]&4)
        self.assertFalse(b.snapshots[-2][28]&4)
        self.assertEqual(b.snapshots[-1][28]&3,0)
        self.assertNotIn(1,b.interrupts)
        self.assertFalse(b.absent_accesses)

    def test_poll_break_at_blocking_keyboard_and_continue(self):
        s = self.boot(IRQ6DebugBoard)
        b = self.board
        b.type_keys([0x1f])
        for _ in range(10):
            b.advance(10000)
            if b.snapshots:
                break
        self.assertEqual(b.snapshots[0][28]&24,24)
        self.assertEqual(b.transact(fw.PING),b'\0')
        b.debug_keys.extend([0x18,0x16])
        b.keys.extend(b'mem\r')
        self.assertIn(b'224 KiB conventional RAM',s.until())
        self.assertEqual(len(b.snapshots),1)
        self.assertNotIn(1,b.interrupts)
        self.assertIn(0x0e,b.interrupts)

    def test_nmi_between_tft_strobes_defers_until_iret(self):
        self.boot()
        b = self.board
        b.debug_keys.extend([0x18,0x16])
        injected = []

        def inject(cpu, addr, size, user):
            if not injected and b.pending == 0x85:
                injected.append(addr)
                b.interrupt(cpu,2,None)

        hook = b.cpu.hook_add(fw.UC_HOOK_CODE,inject)
        result = self.run_api('''
        mov ax, 0e58h
        int 10h
        inc ax
        mov [results], ax
        pushf
        pop word [results+2]
        ''')
        b.cpu.hook_del(hook)
        self.assertTrue(injected)
        self.assertIn((8,ord('X')),b.words)
        self.assertEqual(len(b.snapshots),2)
        self.assertEqual(b.snapshots[0][35],0x40)
        self.assertEqual(b.snapshots[1][14:16],b'Y\x0e')
        self.assertEqual(result[:2],b'Y\x0e')
        self.assertEqual(struct.unpack_from('<H',result,2)[0]&0x300,0x200)

    def test_confirm_restarts_monitor(self):
        self.boot()
        b = self.board
        # Enter on Cancel and Esc return to the CPU view. Only Down selects
        # Restart, and the choice does not survive a cancelled prompt.
        b.debug_keys.extend([0x1b,13, 0x1b,6,5,13, 0x1b,6,0x1b, 0x1b,6,13])
        b.keys.append(0x1f)
        b.advance(4500000)
        self.assertEqual([s[28] & 0x44 for s in b.snapshots],
                         [0, 4,0, 4,0x44,4,0, 4,0x44,0, 4,0x44])
        self.assertEqual(b.transact(fw.PING),b'\0')
        # Restart re-enters the reset vector. This session has two banks,
        # so the first missing bank requires acknowledgement on each boot.
        self.assertIn('Power-On Self Test', b.tft()[9])
        self.assertTrue(b.tft()[15].endswith('256 KiB'))
        self.assertIn('F2 or DEL', b.tft()[23])
        b.keys.append(0x13)
        b.advance(300000)
        self.assertIn('► Boot','\n'.join(b.tft()))

    @unittest.skipUnless(IMAGE.exists(), 'requires local MS-DOS image')
    def test_msdos_f12_and_resume(self):
        with patch.object(fw,'Board',DebugBoard):
            session = DOSSession(IMAGE.read_bytes())
        session.boot()
        session.wait_output(b'MS-DOS Version  2.00\r\n\r\nA>')
        b = session.board
        b.debug_keys.append(0x16)
        b.keys.extend(b'\x1fver\r')
        self.assertIn(b'MS-DOS Version  2.00', session.wait_output(b'A>',len(session.output)))
        self.assertEqual(len(b.snapshots),1)
        self.assertFalse(b.absent_accesses)

    def test_failed_transfer_releases_cpu_and_rearms(self):
        self.boot()
        b = self.board
        b.drop_frame = True
        result = self.run_api('''
        int 2
        mov byte [results], 1
        ''')
        self.assertEqual(result[0],1)
        self.assertIsNone(b.packet)
        b.drop_frame = False
        b.keys.append(ord('a'))
        self.assertEqual(self.run_api('xor ah,ah\nint 16h\nmov [results],al')[0],ord('a'))
        self.assertGreaterEqual(b.words.count((14,0x4a)),2)

    def test_idle_status_and_disconnect_resume_without_a_guest_key(self):
        self.boot()
        b = self.board
        for status in (1, 3):
            with self.subTest(status=status):
                b.debug_keys.extend([0, 2, 4, status])
                head_tail = b.cpu.mem_read(0x41a, 4)
                self.run_api('int 2')
                self.assertFalse(b.debug_keys)
                self.assertIsNone(b.packet)
                self.assertEqual(b.commands[-1], 0xfd)
                self.assertEqual(b.cpu.mem_read(0x41a, 4), head_tail)

    def test_monitor_and_flasher_ignore_nmi(self):
        b = DebugBoard()
        b.interrupt(b.cpu,2,None)
        self.assertEqual(b.transact(fw.PING),b'\0')
        self.assertEqual(b.transact(fw.BIOS_FLASHER_MODE),b'\0')
        offset,segment = struct.unpack('<HH',b.cpu.mem_read(8,4))
        self.assertEqual(segment,fw.FLASHER_BASE//16)
        self.assertEqual(b.cpu.mem_read(16*segment+offset,1),b'\xcf')
        b.interrupt(b.cpu,2,None)
        self.assertEqual(b.transact(fw.PING),b'\0')
        self.assertNotIn(0xfb,b.commands)


# Bind a debugger that never uses the display session. Test ports report
# session boundaries and the actual mode byte of each completed frame.
TEST_DEBUGGER = """
debug_driver_arm:
    ret
debug_driver_available:
    cmp ax, ax
    ret
debug_driver_begin:
    mov al, 'B'
    jmp short report
debug_driver_draw:
    mov al, [es:DBG_MODE]
    jmp short report
debug_driver_step:
    mov al, 'S'
    jmp short report
debug_driver_resume:
    mov al, 'R'
    jmp short report
debug_driver_abort:
debug_driver_reset:
    mov al, '!'
report:
    out 0e0h, al
    clc
    ret
debug_driver_key:
    in al, 0e1h
    clc
    ret
"""


class IndependentDebuggerTest(fw.FirmwareTest):
    def test_keyboard_break_and_nmi_step_without_tft(self):
        class Board(SmartBoard):
            def input(self, cpu, port, size, user):
                if port == 0xe1:
                    return keys.popleft()
                return super().input(cpu, port, size, user)

            def output(self, cpu, port, size, value, user):
                if port == 0xe0:
                    events.append(value)
                else:
                    super().output(cpu, port, size, value, user)

        keys, events = deque([0x16, 0x18, 0x16]), bytearray()
        disk = fw.BIOS.with_name('home8088.img').read_bytes()
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            (path / 'debugger').mkdir()
            (path / 'debugger/smart_io.inc').write_text(TEST_DEBUGGER)
            image = path / 'bios.bin'
            subprocess.run(['nasm', '-f', 'bin', '-I', temp+'/', '-I', 'lib/', '-I', 'bios/',
                            '-D', 'BIOS_VERSION="test"', '-o', str(image), 'bios/main.asm'],
                           cwd=fw.BIOS.parent.parent, check=True)
            with patch.object(fw, 'BIOS', image), patch.object(fw, 'Board', Board):
                session = pc.Session(disk)
        session.boot()
        session.until()
        self.board = b = session.board
        # Inject a break through the keyboard-only peer. Rev 1 hardware
        # normally reserves this payload for an armed display session.
        b.keys.extend(b'\x1fmem\r')
        self.assertIn(b'224 KiB', session.until())
        self.assertIn(0xf1, b.commands)
        self.assertEqual(events, b'B\x18R')    # keyboard wait, stepping disabled
        events.clear()
        result = self.run_api('mov ax, 1234h\nint 2\ninc ax\nmov [results], ax')
        self.assertEqual(result[:2], b'\x35\x12')
        self.assertEqual(events, b'B\0S\x20R')  # one session across the trap
        self.assertFalse(keys)
        self.assertNotIn(0xfb, b.commands)
