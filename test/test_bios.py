"""Execute the actual NASM image with emulated UART/LCD inside Docker.

Run via `make test`. This checks ROM code paths, not electrical timings.
"""
import binascii
import ctypes
import hashlib
from collections import deque
import mmap
import os
import re
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from unicorn import Uc, UC_ARCH_X86, UC_MODE_16, UC_HOOK_INSN, UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE, UC_HOOK_CODE, UC_HOOK_INTR
from unicorn.x86_const import (
    UC_X86_INS_IN, UC_X86_INS_OUT, UC_X86_REG_CS, UC_X86_REG_IP,
    UC_X86_REG_SS, UC_X86_REG_SP, UC_X86_REG_EFLAGS,
)

ROOT = Path(__file__).resolve().parents[1]
MAINBOARD = ROOT / "firmware/8088-mainboard"
BIOS = ROOT / os.environ.get("BUILD_DIR", "private/build") / "bios.bin"
# The tests build their own disks too.
sys.path.insert(0, str(ROOT / "build/8088-disk-builder/scripts"))
EEPROM_MONITOR = BIOS.with_name("flasher.bin")
BIOS_ADDRESS = 0xf8000
FLASHER_BASE = 0x8800
FLASHER_SIZE = 0xfc00 - FLASHER_BASE
BIOS_VERSION = os.environ.get("BIOS_VERSION", "dev")
SMART_IRQ_MASK = (1 << 1) | (1 << 5) | (1 << 6)

# Protocol v1 command values, grouped exactly as the wire specification.
PING = 0x01
INFO = 0x02
RESET = 0x03
BIOS_FLASHER_MODE = 0x04
BIOS_WRITE = 0x05
BIOS_READ = 0x06
MEMORY_READ = 0x07
MEMORY_WRITE = 0x08
KEYBOARD_MODE = 0x09
KEYBOARD_EVENT = 0x0a
RAM_INFO = 0x0b
RAM_TEST = 0x0c
TERMINAL_POLL = 0x0d
IRQ_TEST = 0x0e
DISK_MOUNT = 0x0f
DISK_BOOT = 0x10
DISK_POLL = 0x11
DISK_DATA = 0x12
DISK_WRITE_DATA = 0x13
DISK_WRITE_ACK = 0x14


def assemble(source):
    with tempfile.TemporaryDirectory() as directory:
        path = Path(directory)
        (path / "test.asm").write_text(
            'BITS 16\nCPU 8086\nORG 0\n%include "bios_api.inc"\n' + source)
        subprocess.run(["nasm", "-f", "bin", "-I", str(MAINBOARD / "lib") + "/",
                        "-o", str(path / "test.bin"), str(path / "test.asm")], check=True)
        return (path / "test.bin").read_bytes()


def encode(command, sequence, data=b""):
    raw = struct.pack("<BBBH", 2, command, sequence, len(data)) + data
    raw += struct.pack("<H", binascii.crc_hqx(raw, 0xffff))
    return cobs_packet(raw)


def cobs_packet(raw):
    out = bytearray([0])
    code_position, code = 0, 1
    for value in raw:
        if value:
            out.append(value)
            code += 1
        else:
            out[code_position] = code
            code_position, code = len(out), 1
            out.append(0)
    out[code_position] = code
    return bytes([0]) + out + bytes([0])


def decode(packet):
    assert packet[0] == packet[-1] == 0
    raw, position = bytearray(), 1
    while position < len(packet) - 1:
        code = packet[position]
        assert code
        position += 1
        raw.extend(packet[position:position + code - 1])
        position += code - 1
        if code != 255 and position < len(packet) - 1:
            raw.append(0)
    assert binascii.crc_hqx(raw[:-2], 0xffff) == struct.unpack("<H", raw[-2:])[0]
    version, command, sequence, length = struct.unpack("<BBBH", raw[:5])
    assert version == 2 and len(raw) == length + 7
    return command, sequence, bytes(raw[5:-2])


class Board:
    def __init__(self, initial_ram=None, ram_mask=0x1f, image=None, aliases=None, stuck_a16=False, pic=None, pit=None, irq_delivery=None, lcd_present=True):
        self.cpu = Uc(UC_ARCH_X86, UC_MODE_16)
        self.uart_base = 0x3f8
        self.lcd_port = 0x80
        self.lcd_present = lcd_present
        ram_size = 0xa0000
        self.sram = mmap.mmap(-1, ram_size)
        pointer = ctypes.addressof(ctypes.c_char.from_buffer(self.sram))
        self.ram_mask = ram_mask
        self.pic = pic  # None/constant/last-bus: absent, True: working IMR
        self.pit = pit  # running, stopped (GATE low), no-clock, or absent bus value
        self.pit_config = 0x30
        self.pit_null = True
        self.pit_pending = None
        self.pit_value = 0xffff
        self.pit_status_latch = None
        self.pit_count_latch = None
        self.pit_write_low = None
        self.pit_read_high = False
        self.irq_delivery = irq_delivery
        self.pic_pending = 0
        self.pic_in_service = False
        self.irq0_epoch = 0
        self.ier = 0
        self.mcr = 3
        self.fcr = 0
        self.pit_reload = 65536
        self.hardware_irqs = 0
        self.irq_instructions = self.irq_shadow = 0
        self.pic_init = 0
        self.pic_mask = 0
        self.uart_scratch = 0x39
        self.last_bus = 0
        self.io_writes = []
        self.lcd_reads = []
        self.absent_accesses = []
        aliases = aliases or {}
        for bank in range(5):
            physical = aliases.get(bank, bank) * 0x20000
            for half in range(2):
                offset = physical + (0 if stuck_a16 else half * 0x10000)
                self.cpu.mem_map_ptr(bank * 0x20000 + half * 0x10000,
                                     0x10000, 7, pointer + offset)
        self.cpu.mem_map(0xa0000, 0x60000)
        if initial_ram is not None:
            assert len(initial_ram) == ram_size
            self.cpu.mem_write(0, initial_ram)
        image = (image or BIOS).read_bytes()
        for address in range(0xe0000, 0x100000, 0x8000):
            self.cpu.mem_write(address, image)
        self.cpu.reg_write(UC_X86_REG_CS, 0xffff)
        self.cpu.reg_write(UC_X86_REG_IP, 0)
        self.rx, self.tx = deque(), bytearray()
        self.lcr, self.sequence, self.stop_on_reply = 0, 0, False
        self.uart_divisor = [None, None]
        self.reply_started, self.reply_length = False, 0
        self.tx_ready = True
        self.lcd, self.cursor = bytearray(b" " * 128), 0
        self.lcd_operations = None  # opt-in trace for the status panel
        self.cgram, self.cgram_cursor = bytearray(64), None
        self.interrupts = []
        self.eeprom_writes = []
        self.cpu.hook_add(UC_HOOK_INSN, self.input, None, 1, 0, UC_X86_INS_IN)
        self.cpu.hook_add(UC_HOOK_INSN, self.output, None, 1, 0, UC_X86_INS_OUT)
        self.cpu.hook_add(UC_HOOK_MEM_WRITE, self.memory_write)
        for bank in range(5):
            if not ram_mask & (1 << bank):
                self.cpu.hook_add(UC_HOOK_MEM_READ, self.memory_read,
                                  begin=bank * 0x20000, end=(bank + 1) * 0x20000 - 1)
        self.cpu.hook_add(UC_HOOK_INTR, self.interrupt)
        if irq_delivery is not None:
            self.cpu.hook_add(UC_HOOK_CODE, self.irq_step)
        self.advance(700000)
        if pic is True:
            self.advance(2000000)
        self.boot_output = bytes(self.tx)
        self.tx.clear()

    def memory_read(self, cpu, access, address, size, value, user):
        if address < 0xa0000 and not self.ram_mask & (1 << (address // 0x20000)):
            # Empty socket/open bus: stable FF, independent of preceding writes.
            cpu.mem_write(address, b"\xff" * size)
            self.absent_accesses.append(("read", address, size))

    def memory_write(self, cpu, access, address, size, value, user):
        if address < 0xa0000 and not self.ram_mask & (1 << (address // 0x20000)):
            self.absent_accesses.append(("write", address, size))
        if (BIOS_ADDRESS <= address and address + size <= 0x100000
                and cpu.reg_read(UC_X86_REG_CS) == cpu.reg_read(UC_X86_REG_SS) + (FLASHER_BASE >> 4)):
            self.eeprom_writes.append((address, size, value))
            return
        assert 0 <= address and address + size <= 0xa0000, hex(address)

    def interrupt(self, cpu, number, user):
        # Unicorn reports software INT but does not perform real-mode IVT
        # dispatch. Reproduce only that CPU mechanism; actual ROM handlers
        # execute normally, including their real IRET instruction.
        flags = cpu.reg_read(UC_X86_REG_EFLAGS) & 0xffff
        cs, ip = cpu.reg_read(UC_X86_REG_CS), cpu.reg_read(UC_X86_REG_IP)
        ss, sp = cpu.reg_read(UC_X86_REG_SS), cpu.reg_read(UC_X86_REG_SP)
        for value in (flags, cs, ip):
            sp = (sp - 2) & 0xffff
            cpu.mem_write(ss * 16 + sp, struct.pack("<H", value))
        offset, segment = struct.unpack("<HH", cpu.mem_read(number * 4, 4))
        self.interrupts.append(number)
        cpu.reg_write(UC_X86_REG_SP, sp)
        cpu.reg_write(UC_X86_REG_EFLAGS, flags & ~0x300)
        cpu.reg_write(UC_X86_REG_CS, segment)
        cpu.reg_write(UC_X86_REG_IP, offset)

    def irq_step(self, cpu, address, size, user):
        self.irq_instructions += 1
        # Coarse functional IRQ clock; CPU state is read only for pending IRQs.
        if self.irq_instructions % 128 == 0:
            self.pit_tick(1024)
        if self.rx and self.ier & 1 and self.mcr & 8:
            self.pic_pending |= 0x10
        pending = self.pic_pending & ~self.pic_mask
        if self.irq_delivery in ("broken", "uart-only"):
            pending &= ~1
        if self.irq_delivery in ("broken", "timer-only"):
            pending &= ~0x10
        if self.irq_delivery in ("broken", "no-smart"):
            pending &= ~SMART_IRQ_MASK
        if (self.pic is True and pending and not self.pic_in_service and
                cpu.reg_read(UC_X86_REG_EFLAGS) & 0x200):
            if cpu.mem_read(address - 1, 1) == b"\xfb":
                return
            irq = (pending & -pending).bit_length() - 1
            self.pic_pending &= ~(1 << irq)
            self.pic_in_service = True
            self.hardware_irqs += 1
            if irq == 0:
                self.irq0_epoch += 1
            self.interrupt(cpu, 0x08 + irq, None)

    def pit_tick(self, amount=17):
        # Functional timer model: advance on I/O, not an electrical timing model.
        if self.pit not in ("running", "stopped"):
            return
        if self.pit_pending is not None:
            self.pit_value = self.pit_pending or 65536
            self.pit_reload = self.pit_value
            self.pit_pending = None
            self.pit_null = False
        elif not self.pit_null and self.pit == "running":
            self.pit_value -= amount
            if self.pit_config == 0x34 and self.pit_value <= 0:
                self.pit_value += self.pit_reload
                if self.irq_delivery != "once" or self.irq0_epoch == 0:
                    self.pic_pending |= 1
            else:
                self.pit_value = max(0, self.pit_value)

    def pit_write(self, port, value):
        if self.pit not in ("running", "stopped", "no-clock"):
            return
        if port == 0x43:
            if value == 0xe2:
                if self.pit_status_latch is None:
                    self.pit_status_latch = self.pit_config | (0x40 if self.pit_null else 0)
            elif value == 0:
                if self.pit_count_latch is None:
                    self.pit_count_latch = self.pit_value & 0xffff
                    self.pit_read_high = False
            else:
                assert value in (0x10, 0x30, 0x34), hex(value)
                self.pit_config = value
                self.pit_null = True
                self.pit_pending = None
                self.pit_write_low = None
                self.pit_status_latch = self.pit_count_latch = None
        elif port == 0x40:
            if self.pit_write_low is None:
                self.pit_write_low = value
            else:
                self.pit_pending = self.pit_write_low | (value << 8)
                self.pit_write_low = None

    def pit_read(self):
        if self.pit == "last-bus":
            return self.last_bus
        if isinstance(self.pit, int):
            return self.pit
        if self.pit not in ("running", "stopped", "no-clock"):
            return 0xff
        if self.pit_status_latch is not None:
            value, self.pit_status_latch = self.pit_status_latch, None
            return value
        value = self.pit_count_latch if self.pit_count_latch is not None else self.pit_value
        if self.pit_read_high:
            self.pit_read_high = False
            self.pit_count_latch = None
            return (value >> 8) & 0xff
        self.pit_read_high = True
        return value & 0xff

    def decode_port(self, port):
        # Rev. 2: U7 selects the UART on A7..A5 = 111, U14 sees only A2..A0.
        return self.uart_base + (port & 7) if port & 0xe0 == 0xe0 else port

    def input(self, cpu, port, size, user):
        port = self.decode_port(port)
        if port in (0x80,0x81):
            self.lcd_reads.append(port)
        self.pit_tick()
        if port == 0x40:
            return self.pit_read()
        if port == 0x20 and self.pic is True:
            return self.pic_pending  # IRR includes masked requests
        if port == 0x21:
            if self.pic is True:
                return self.pic_mask
            if self.pic == "last-bus":
                return self.last_bus
            return self.pic if isinstance(self.pic, int) else 0xff
        if port == self.uart_base + 3:
            return self.lcr
        if port == self.uart_base + 4:
            return self.mcr
        if port == self.uart_base + 7:
            self.last_bus = self.uart_scratch
            return self.uart_scratch
        if port == self.uart_base + 5:
            return (0x60 if self.tx_ready else 0) | bool(self.rx)
        if self.lcr & 0x80 and port in (self.uart_base, self.uart_base + 1):
            return self.uart_divisor[port - self.uart_base] or 0
        if port == self.uart_base + 1:
            return self.ier
        if port == self.uart_base and self.rx:
            return self.rx.popleft()
        return 0

    def output(self, cpu, port, size, value, user):
        self.pit_tick()
        self.io_writes.append((port, value))
        port = self.decode_port(port)
        if port in (0x40, 0x43):
            self.pit_write(port, value)
        self.last_bus = value
        if port == self.uart_base + 7:
            self.uart_scratch = value
        if self.pic is True:
            if port == 0x20 and value & 0x10:
                self.pic_pending = 0
                self.pic_in_service = False
                self.irq0_epoch = 0
                self.pic_init = 2  # single PIC: ICW2 and ICW4
            elif port == 0x20 and value == 0x20:
                self.pic_in_service = False
            elif port == 0x21:
                if self.pic_init:
                    self.pic_init -= 1
                else:
                    self.pic_mask = value

        if port in (self.lcd_port, self.lcd_port + 1) and self.lcd_operations is not None:
            self.lcd_operations.append((port, value))
        if port == self.uart_base + 3:
            self.lcr = value
        if port == self.uart_base + 4:
            self.mcr = value & 0x1f
        if port == self.uart_base + 1 and not self.lcr & 0x80:
            self.ier = value
        if self.lcr & 0x80 and port in (self.uart_base, self.uart_base + 1):
            self.uart_divisor[port - self.uart_base] = value
        if port == self.uart_base + 2:
            self.fcr = value & 0xc9  # trigger level, DMA mode, FIFO enable
            if value & 2:
                self.rx.clear()
        if port == self.uart_base and not self.lcr & 0x80 and self.mcr & 0x10:
            self.rx.append(value)
            return
        if port == self.uart_base and not self.lcr & 0x80:
            self.tx.append(value)
            if self.stop_on_reply:
                if value == 0:
                    if self.reply_started and self.reply_length:
                        cpu.emu_stop()
                    self.reply_started = True
                elif self.reply_started:
                    self.reply_length += 1
        if port in (self.lcd_port, self.lcd_port + 1) and not self.lcd_present:
            return  # unconnected write-only expansion module
        if port == self.lcd_port:
            if value == 1:
                self.lcd[:] = b" " * 128
                self.cgram_cursor = None
            elif value & 0x80:
                self.cursor = value & 0x7f
                self.cgram_cursor = None
            elif value & 0x40:
                self.cgram_cursor = value & 0x3f
        if port == self.lcd_port + 1:
            if self.cgram_cursor is not None:
                self.cgram[self.cgram_cursor] = value & 31
                self.cgram_cursor = (self.cgram_cursor + 1) & 63
            else:
                self.lcd[self.cursor] = value
                self.cursor = (self.cursor + 1) & 0x7f

    def advance(self, instructions):
        start = self.cpu.reg_read(UC_X86_REG_CS) * 16 + self.cpu.reg_read(UC_X86_REG_IP)
        self.cpu.emu_start(start, 0x100000, count=instructions)

    def transact(self, command, data=b"", address=None, sequence=None):
        # Test convenience only: command arguments become payload bytes,
        # never a field in the wire header.
        if address is not None:
            if False:
                ident = bytes([address]) if 0 <= address <= 255 else struct.pack("<I", address)
                data = ident + data
            else:
                data += struct.pack("<I", address)  # intentionally malformed request
        if sequence is None:
            sequence = self.sequence
            self.sequence = (self.sequence + 1) & 255
        self.tx.clear()
        self.reply_started, self.reply_length = False, 0
        self.rx.extend(encode(command, sequence, data=data))
        self.stop_on_reply = True
        self.advance(2000000)
        self.stop_on_reply = False
        # Programs may emit ASCII before their next INT 16h pumps an ACK.
        # The real host frame reader skips that text; do the same here.
        cmd, seq, result = decode(self.tx[self.tx.find(0):])
        assert cmd == command | 0x80 and seq == sequence
        return result

    def screen(self):
        # Synchronize with the renderer, then inspect the actual emulated LCD.
        # Finish the reply and let a pending render leave its initial state.
        self.advance(1000)
        bank = self.cpu.reg_read(UC_X86_REG_SS) * 16
        for _ in range(2000):
            dirty = self.cpu.mem_read(bank + 0x8688, 1)[0]
            position = self.cpu.mem_read(bank + 0x8696, 1)[0]
            if not dirty and position >= 80:
                # Check that all four DDRAM rows match the staged status.
                frame = bytes(self.cpu.mem_read(bank + 0x8620, 80))
                physical = b"".join(self.lcd[start:start + 20]
                                    for start in (0, 0x40, 0x14, 0x54))
                if frame == physical:
                    break
            self.advance(1000)
        else:
            raise AssertionError("LCD status rendering did not finish")
        rows = [self.lcd[start:start + 20].decode("ascii")
                for start in (0, 0x40, 0x14, 0x54)]
        return rows

    def eeprom_mode(self, sequence=None):
        result = self.transact(BIOS_FLASHER_MODE, sequence=sequence)
        assert result == b"\0", result
        return result

    def programs(self):
        data = self.transact(PROGRAM_LIST)
        assert data[0] == 0 and len(data) == 2 + data[1] * 23
        return [struct.unpack("<BIH16s", data[i:i+23]) for i in range(2, len(data), 23)]

    def key(self, key, sequence=None):
        assert self.transact(KEYBOARD_MODE, b"\1")[0] == 0
        data = {1: b"\0\x48", 2: b"\0\x50", 3: b"\r\x1c", 4: b"\x1b\1"}[key]
        return self.transact(KEYBOARD_EVENT, data, sequence=sequence)

    def menu_irq_result(self):
        for _ in range(3):
            self.key(2)
        self.key(3)  # Diagnostics
        self.key(2)
        self.key(3)  # IRQ test
        bank = self.cpu.reg_read(UC_X86_REG_SS) * 16
        for _ in range(40):
            self.advance(100000)
            if self.cpu.mem_read(bank + 0x867a, 1)[0] == 8:
                return [row.strip() for row in self.screen()]
        raise AssertionError('menu IRQ test did not finish within its software timeout')


class FirmwareTest(unittest.TestCase):
    # Test-only CPU harness. Applications are loaded by the OS, never by a ROM
    # upload/EXEC command. Enter assembled API clients directly in Unicorn.
    def run_api(self,source,data="",incoming=b"",**kwargs):
        from unicorn.x86_const import UC_X86_REG_DS,UC_X86_REG_ES
        payload=assemble(source+"\njmp finish\n"+data+"\nfinish: retf\nresults: times 128 db 0\n")
        address=0x10000
        result_address=address+len(payload)-128
        self.board.cpu.mem_write(address,payload)
        self.board.cpu.ctl_flush_tb()
        reached=[]
        def finish(cpu,addr,size,user):reached.append(addr);cpu.emu_stop()
        hook=self.board.cpu.hook_add(UC_HOOK_CODE,finish,begin=result_address-1,end=result_address-1)
        for reg,value in ((UC_X86_REG_CS,0x1000),(UC_X86_REG_IP,0),(UC_X86_REG_DS,0x1000),(UC_X86_REG_ES,0x1000),(UC_X86_REG_SS,0),(UC_X86_REG_SP,0xfdfe),(UC_X86_REG_EFLAGS,0x202)):
            self.board.cpu.reg_write(reg,value)
        self.board.rx.extend(incoming)
        self.board.advance(16000000)
        self.assertTrue(reached,"API client did not finish")
        self.board.cpu.hook_del(hook)
        return bytes(self.board.cpu.mem_read(result_address,128))


class BoardAPITest(FirmwareTest):
    def test_lcd_wrap_scroll_and_continue_in_caller_segment(self):
        self.board = Board()
        self.run_api("""
            bios_lcd_clear
            bios_print msg
        """, data="""
            msg: times 20 db '1'
                 times 20 db '2'
                 times 20 db '3'
                 times 20 db '4'
                 db 'end',0
        """)
        rows = [self.board.lcd[i:i+20] for i in (0, 0x40, 0x14, 0x54)]
        self.assertEqual(rows, [b'2'*20, b'3'*20, b'4'*20, b'end'.ljust(20)])

    def test_time_services_without_timer(self):
        self.board = Board(pic=False)
        result = self.run_api("""
            bios_runtime_info
            mov [results], ax
            mov [results+2], cx
            mov [results+4], dx
            bios_ticks
            mov [results+6], ah
            pushf
            pop ax
            and al, 1
            mov [results+7], al
        """)
        self.assertEqual(struct.unpack('<HHHBB', result[:8]), (0, 0, 0, 0x86, 1))


class UARTMirrorTest(FirmwareTest):
    # Reproduce the IO.SYS 3.31 port writes without requiring the DOS disk.
    probe = """
        mov dx, 02f2h
        mov al, 0ffh
        mov cx, 6
    probe:
        out dx, al
        inc dx
        loop probe
    """

    def test_dos_probe_then_serial_output(self):
        for irq in (False, True):
            with self.subTest(irq=irq):
                b = self.board = (Board(pic=True, pit='running', irq_delivery='working')
                                  if irq else Board())
                result = self.run_api(self.probe + """
                    mov dx, 03fbh
                    in al, dx
                    mov [results], al
                    xor dx, dx
                    mov ax, 0141h
                    int 14h
                    mov [results+1], ax
                    mov ax, 0e42h
                    int 10h
                """)
                self.assertEqual(result[:3], b'\xffA\x60')
                self.assertEqual(b.tx, b'AB')
                self.assertEqual((b.lcr, b.mcr, b.fcr), (3, 0x0b if irq else 3, 1))
                self.assertEqual(b.ier, int(irq))
                self.assertEqual(b.uart_divisor, [12, 0])

    def test_terminal_poll_retry_after_dos_clears_fifo(self):
        b = self.board = Board()  # No IRQ4 to move the request into the RX ring.
        self.assertEqual(b.transact(KEYBOARD_MODE, b'\x02'), b'\0\0')
        b.tx.clear()
        request = encode(TERMINAL_POLL, b.sequence)
        self.run_api(self.probe + """
            xor dx, dx
            mov ax, 0141h
            int 14h
        """, incoming=request)
        self.assertFalse(b.rx)
        self.assertFalse(b.tx)
        # boardctl repeats the identical frame after a timeout.
        self.run_api("mov ah, 1\nint 16h", incoming=request)
        self.assertEqual(decode(b.tx), (TERMINAL_POLL | 0x80, b.sequence, b'\0\0A'))

    def test_irq4_during_probe_does_not_read_divisor_or_flush_input(self):
        class PendingRX(Board):
            def output(self, cpu, port, size, value, user):
                super().output(cpu, port, size, value, user)
                if port == 0x2f3:
                    self.rx.append(ord('K'))

        b = self.board = PendingRX(pic=True, pit='running', irq_delivery='working')
        result = self.run_api("""
            cli
            mov dx, 02f2h
            mov al, 0ffh
            out dx, al
            inc dx
            out dx, al
            int 0ch                 ; DLAB set, MCR still normal
            in al, dx
            mov [results], al
            inc dx
            out dx, al
            int 0ch                 ; repair before the first BIOS call
            dec dx
            in al, dx
            mov [results+1], al
            xor dx, dx
            mov ah, 2
            int 14h
            mov [results+2], al
        """)
        self.assertEqual(result[:3], b'\xff\x03K')
        self.assertFalse(b.rx)


class MonitorV2Test(unittest.TestCase):
    def test_info_ram_status_and_strict_wire_version(self):
        board=Board(ram_mask=3,pic=True,pit="running",irq_delivery="working")
        self.assertEqual(board.transact(PING),b"\0")
        self.assertIn(b"protocol 2.0",board.transact(INFO))
        ram=board.transact(RAM_INFO)
        self.assertEqual(len(ram),11)
        self.assertEqual(struct.unpack('<I',ram[4:8])[0],256*1024)
        self.assertEqual(struct.unpack('<H',ram[8:10])[0],256)
        self.assertEqual([line.strip() for line in board.screen()],
                         ["8088 BIOS " + BIOS_VERSION, "RAM: 256 KiB",
                          "WAITING FOR SMART IO", "UART: 9600 8N1"])
        self.assertEqual(board.transact(0x7f),b"\1")
        raw=struct.pack('<BBBH',1,PING,99,0)
        raw+=struct.pack('<H',binascii.crc_hqx(raw,0xffff))
        board.tx.clear();board.rx.extend(cobs_packet(raw));board.advance(300000)
        self.assertEqual(board.tx,b'')
        self.assertEqual(board.transact(PING),b'\0')

    def test_status_panel_never_shows_menu_or_confirmations(self):
        for mask in (1, 3, 7, 15, 31):
            with self.subTest(mask=mask):
                board = Board(ram_mask=mask)
                status = board.screen()
                self.assertEqual(status[1].strip(), f'RAM: {mask.bit_count() * 128} KiB')
                board.lcd_operations = []
                for key in (1, 1, 3, 2, 2, 2, 2, 2, 3, 3, 3, 4):  # Info, RAM test, blind Enter, Esc
                    board.key(key)
                    self.assertEqual(board.screen(), status)
                self.assertEqual(board.transact(RAM_TEST, b'\0')[1], 0)
                board.advance(400000)
                self.assertEqual(board.lcd_operations, [])

    def test_info_pane_matches_uart_post_and_runtime_fields(self):
        from test_smart_keyboard import VideoBoard
        cases = (
            dict(ram_mask=3, pic=True, pit='running', irq_delivery='working'),
            dict(ram_mask=5),
            dict(ram_mask=15, pic=True, pit='running', irq_delivery='working'),
            dict(ram_mask=31, pic=True, pit='running', irq_delivery='timer-only'),
            dict(ram_mask=1, pic=True, pit='running', irq_delivery='uart-only'),
            dict(ram_mask=1, pic=True, pit='stopped', irq_delivery='working'),
        )
        for config in cases:
            with self.subTest(config=config):
                board = VideoBoard(**config)
                summary = board.transact(INFO)[1:].decode()
                flags = int(re.search(r';IRQ (\d+)', summary)[1])
                mask = int(re.search(r';RAM mask ([0-9A-F]+)', summary)[1], 16)
                work = int(re.search(r';work (\d)', summary)[1])
                board.key(1)  # wrap to Exit & restart
                board.key(1)  # Info
                board.advance(500000)
                page = board.tft()
                self.assertNotIn('LCD', ''.join(page))
                self.assertIn(';work 0;INT 1;', summary)
                lines = [' '.join(row[21:].split()) for row in page[2:23]]
                expected = [
                    'BIOS: ' + re.search(r'^BIOS ([^;]+)', summary)[1],
                    'Board: Rev 2', 'ROM at: F800:0000',
                    f'RAM: {mask.bit_count() * 128} KiB',
                    'UART: 9600 8N1', 'UART I/O: 3F8-3FF',
                    'Protocol: 2.0', 'API: 1',
                    'Banks: ' + ','.join(str(i) for i in range(5) if mask & (1 << i)),
                    f'Work bank: {work}',
                    'Soft INT: Available',
                    ('PIC: IRQ on' if flags else 'PIC: Masked')
                        if ';PIC 1;' in summary else 'PIC: Not detected',
                    ('PIT: Running' if ';CLK 1;' in summary else 'PIT: Stopped')
                        if ';PIT 1;' in summary else 'PIT: Not detected',
                    'Timer: IRQ0 18.2 Hz' if flags & 1 else 'Timer: Software',
                    'UART RX: IRQ4' if flags & 2 else 'UART RX: Polling',
                ]
                for line in expected:
                    self.assertIn(line.replace(': ', ' ', 1), lines, summary)
                self.assertEqual(board.transact(PING), b'\0')

    def test_menu_irq_pass_restores_runtime_and_status(self):
        board = Board(ram_mask=3, pic=True, pit='running', irq_delivery='working')
        panel = board.screen()
        vector = bytes(board.cpu.mem_read(8 * 4, 4))
        flags = bytes(board.cpu.mem_read(0x8000, 1))
        rows = board.menu_irq_result()
        self.assertEqual(rows[0:2], ['IRQ TEST', 'RESULT: PASS'])
        self.assertRegex(rows[2], r'^IRQS:0\d\d/008$')
        self.assertGreaterEqual(int(rows[2][5:8]), 8)
        self.assertEqual(rows[3], 'PIT -> PIC -> CPU')
        self.assertEqual(bytes(board.cpu.mem_read(8 * 4, 4)), vector)
        self.assertEqual(bytes(board.cpu.mem_read(0x8000, 1)), flags)
        self.assertEqual(board.transact(PING), b'\0')
        board.key(4)
        self.assertEqual(board.screen(), panel)
        self.assertEqual(board.transact(IRQ_TEST)[:2], b'\0\0')

    def test_menu_irq_missing_prerequisites_and_timeout(self):
        cases = (
            (dict(ram_mask=1), 'PIC NOT DETECTED'),
            (dict(ram_mask=1, pic=True), 'PIT NOT DETECTED'),
            (dict(ram_mask=1, pic=True, pit='stopped'), 'PIT NOT COUNTING'),
            (dict(ram_mask=1, pic=True, pit='running', irq_delivery='broken'), 'RESULT: TIMEOUT'),
        )
        for config, status in cases:
            with self.subTest(config=config):
                board = Board(**config)
                vector = bytes(board.cpu.mem_read(8 * 4, 4))
                rows = board.menu_irq_result()
                self.assertEqual(rows, ['IRQ TEST', status, 'IRQS:000/008', 'PIT -> PIC -> CPU'])
                self.assertEqual(bytes(board.cpu.mem_read(8 * 4, 4)), vector)
                self.assertEqual(board.transact(PING), b'\0')
                board.key(4)
                self.assertEqual(board.screen()[0].strip(), '8088 BIOS ' + BIOS_VERSION)

    def test_contiguous_ram_from_zero(self):
        for mask in range(32):
            with self.subTest(mask=mask):
                board = Board(ram_mask=mask, lcd_present=False)
                count = next((i for i in range(5) if not mask & (1 << i)), 5)
                self.assertEqual(board.boot_output.count(b' OK\r\n'), count)
                if count < 4:
                    self.assertNotIn(f'RAM{count+1} '.encode(), board.boot_output)
                if not count:
                    self.assertTrue(board.boot_output.endswith(b'RAM0 REQUIRED - HALTED\r\n'))
                    self.assertEqual(board.cpu.reg_read(UC_X86_REG_SP), 0)
                    continue
                if count < 5:
                    result = b'EMPTY' if mask == (1 << count) - 1 else b'RAM GAP'
                    self.assertIn(result + b'\r\n', board.boot_output)
                ram = board.transact(RAM_INFO)
                self.assertEqual(ram[1:3], bytes([(1 << count) - 1, 0]))
                size = count * 0x20000
                self.assertEqual(struct.unpack_from('<IH', ram, 4), (size, size // 1024))
                self.assertEqual(board.transact(MEMORY_READ, struct.pack('<IH', size-1, 1))[0], 0)
                self.assertEqual(board.transact(MEMORY_READ, struct.pack('<IH', size-1, 2)), b'\x0e')
                if count < 4:
                    # Even a populated bank above the first gap is off limits.
                    later = size + 0x20000
                    self.assertEqual(board.transact(MEMORY_READ, struct.pack('<IH', later, 1)), b'\x0e')
                self.assertEqual(board.transact(IRQ_TEST), b'\x15')

    def test_post_rejects_mirrored_ram(self):
        for options in (dict(stuck_a16=True), dict(aliases={1: 0})):
            with self.subTest(options=options):
                board = Board(**options)
                self.assertIn(b'RAM0 REQUIRED - HALTED', board.boot_output)
        board = Board(aliases={3: 1})
        self.assertEqual(board.transact(RAM_INFO)[1], 1)

    def test_ram_diagnostic_start_retry_cancel_and_preservation(self):
        board=Board(ram_mask=1)
        vectors=bytes(board.cpu.mem_read(0,0x400))
        self.assertEqual(board.transact(RAM_TEST,b'\1'),b'\5')
        start=board.transact(RAM_TEST,b'\1\xa5',sequence=20)
        retry=board.transact(RAM_TEST,b'\1\xa5',sequence=20)
        self.assertEqual(start[1],1);self.assertEqual(retry[1],1)
        for _ in range(20):board.transact(RAM_TEST,b'\0')
        result=board.transact(RAM_TEST,b'\2')
        self.assertEqual(result[1],3)
        self.assertEqual(bytes(board.cpu.mem_read(0,0x400)),vectors)
        self.assertEqual(board.transact(PING),b'\0')

    def test_irq_diagnostic_restores_active_runtime(self):
        board=Board(ram_mask=1,pic=True,pit="running",irq_delivery="working")
        before=bytes(board.cpu.mem_read(8*4,4))
        reply=board.transact(IRQ_TEST)
        self.assertEqual(reply[0:2],b'\0\0')
        self.assertGreaterEqual(struct.unpack('<H',reply[2:4])[0],8)
        self.assertEqual(reply[4],8)
        self.assertEqual(bytes(board.cpu.mem_read(8*4,4)),before)
        self.assertEqual(board.cpu.mem_read(0x8000,1),b'\3')

    def test_ram_final_bank_boundary_publishes_completed_snapshot(self):
        board=Board(ram_mask=1)
        board.transact(RAM_TEST,b'\1\xa5')
        board.cpu.mem_write(0x8680,struct.pack('<H',0xfff0))
        board.cpu.mem_write(0x8762,b'\1')
        board.cpu.mem_write(0x8682,b'\11')
        board.cpu.mem_write(0x8698,struct.pack('<I',655360-16))
        board.cpu.mem_write(0x8768,struct.pack('<I',81919))
        board.cpu.mem_write(0x1fff0,bytes((v&255)^((v>>8)&255)^1 for v in range(0xfff0,0x10000)))
        board.advance(200000)
        reply=board.transact(RAM_TEST,b'\0')
        self.assertEqual(reply[1],2)
        self.assertEqual(struct.unpack('<I',reply[9:13])[0],655360)
        self.assertEqual(struct.unpack('<I',reply[13:17])[0],0)

    def test_memory_ranges_and_flasher_readback(self):
        board=Board(ram_mask=1)
        self.assertEqual(board.transact(MEMORY_WRITE,struct.pack('<I',0x8500)+b'X'),b'\x0e')
        self.assertEqual(board.transact(MEMORY_WRITE,struct.pack('<I',0x9000)+b'test'),b'\0')
        self.assertEqual(board.transact(MEMORY_READ,struct.pack('<IH',0x9000,4)),b'\0test')
        board.eeprom_mode()
        self.assertEqual(board.transact(PING),b'\0')
        self.assertEqual(board.transact(BIOS_READ,struct.pack('<IH',0xf8000,127)),b'\0'+BIOS.read_bytes()[:127])
        self.assertEqual(board.transact(DISK_POLL),b'\x14')

    def test_flasher_full_transfer_verification_and_restart(self):
        board=Board(ram_mask=1, initial_ram=b'\xa5' * 0xa0000)
        image=BIOS.read_bytes()
        board.eeprom_mode()
        for offset in range(0,len(image),124):
            chunk=image[offset:offset+124]
            self.assertEqual(board.transact(BIOS_WRITE,struct.pack('<I',0xf8000+offset)+chunk),b'\0')
            if offset == 0:
                # Retry the largest block with dirty scratch RAM at handoff.
                count = len(board.eeprom_writes)
                request = struct.pack('<I', BIOS_ADDRESS) + chunk
                self.assertEqual(board.transact(BIOS_WRITE, request), b'\0')
                self.assertEqual(board.transact(BIOS_WRITE, request[:-1] + bytes([request[-1] ^ 1])), b'\x12')
                self.assertEqual(len(board.eeprom_writes), count)
        for offset in range(0,len(image),127):
            size=min(127,len(image)-offset)
            self.assertEqual(board.transact(BIOS_READ,struct.pack('<IH',0xf8000+offset,size)),b'\0'+image[offset:offset+size])
        self.assertEqual(board.transact(RESET),b'\0')
        board.advance(2800000)
        self.assertEqual(board.transact(PING),b'\0')

if __name__=='__main__':unittest.main()
