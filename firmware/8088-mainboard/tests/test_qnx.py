"""QNX adapter checks. Only the integration tests need the local OS disk."""
import importlib.util
import unittest

import test_bios as fw
from test_pc import Session
from test_sd_boot import CardBoard
from test_smart_keyboard import KeyboardIRQ

IMAGE = fw.BIOS.with_name('qnx221.img')
ADAPTER = fw.BIOS.with_name('qnx-io.bin')
spec = importlib.util.spec_from_file_location(
    'qnx_image', fw.BIOS.parents[1] / 'scripts/make-qnx-image.py')
builder = importlib.util.module_from_spec(spec)
spec.loader.exec_module(builder)


class AdapterTest(unittest.TestCase):
    def test_require_exact_source(self):
        for size in (360 * 1024, builder.IMAGE_SIZE):
            with self.assertRaisesRegex(ValueError, 'SHA-256'):
                builder.build(bytes(size), ADAPTER.read_bytes())

    def test_reject_corrupt_records(self):
        record = builder.RECORD.pack(0x1e517, 1) + b'X'
        for bad in (b'', record[:-1], record + record, record[:-1] + b'\x9d',
                    builder.RECORD.pack(510, 2) + b'XX',
                    builder.RECORD.pack(0x2e200, 1) + b'X'):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                builder.apply_adapter(bytearray(builder.IMAGE_SIZE), bad)

    def test_low_memory_stops_before_loading_kernel(self):
        # Exercise the actual adapter through the ROM on a synthetic disk.
        disk = bytearray(builder.IMAGE_SIZE)
        disk[:2] = b'\xeb\x7e'
        disk[510:512] = b'\x55\xaa'
        builder.apply_adapter(disk, ADAPTER.read_bytes())
        session = Session(image=disk, mask=7)
        session.boot()
        session.until(b'QNX needs 512K')
        self.assertEqual(session.sectors, [0])
        self.assertFalse(session.board.absent_accesses)


@unittest.skipUnless(IMAGE.exists(), 'run make test-qnx with a local QNX 2.21 image')
class QNXBootTest(unittest.TestCase):
    def test_sd_irq1_keeps_rom_keyboard_vector(self):
        class IRQCard(KeyboardIRQ, CardBoard):
            pass

        board = IRQCard(image=IMAGE.read_bytes(), ram_mask=15, irq_mask=0x02, initial_ram=b'X' * 655360)
        vector = bytes(board.cpu.mem_read(9*4, 4))
        board.choose()
        board.absent_accesses.clear()  # POST probed RAM4, QNX must run in 512 KiB
        board.type_keys(b'\r')
        board.run_until(b'Login: ', 120)
        board.advance(60000)
        self.assertEqual(board.cpu.mem_read(9*4, 4), vector)
        self.assertEqual(board.pic_mask, 0xec)
        count = board.interrupts.count(9)
        board.type_keys(b'qnx\r')
        board.run_until(b'$ ')
        self.assertGreater(board.interrupts.count(9), count)
        self.assertIn(0x61, board.interrupts)
        self.assertFalse(board.absent_accesses)

    def test_uart_readonly_login_and_shell(self):
        session = Session(image=IMAGE.read_bytes(), mask=15)
        session.boot()
        self.assertIn(b'QNX Version 2.21', session.until(b'Login: ', limit=700))
        self.assertEqual(session.sectors[:3], [0, 241, 242])
        session.type(b'qnx\r')
        session.until(b'$ ', limit=400)
        session.type(b'ls /\r')
        listing = session.until(b'$ ', limit=400)
        for directory in (b'+cmds', b'+config', b'+netboot'):
            self.assertIn(directory, listing)
        self.assertEqual(session.board.pic_mask, 0xee)
        self.assertFalse(session.board.absent_accesses)
        self.assertFalse(any(port in (0x3f2, 0x3f5) for port, _ in session.board.io_writes))

    def test_sd_irq6_shell_and_write_survives_reboot(self):
        class IRQCard(KeyboardIRQ, CardBoard):
            pass

        image = IMAGE.read_bytes()
        for command in (b'cp /config/sys.init saved', b'cp saved'):
            board = IRQCard(image=image, irq_mask=0x40, initial_ram=b'X' * 655360)
            board.choose()
            board.type_keys(b'\r')
            board.run_until(b'Login: ', 120)
            self.assertIn(b'QNX Version 2.21', board.text())
            board.type_keys(b'qnx\r')
            board.run_until(b'$ ')
            self.assertEqual(board.pic_mask, 0xae)
            board.tx.clear()
            board.type_keys(command + b'\r')
            board.run_until(b'$ ')
            if command == b'cp saved':
                self.assertIn(b'type HOME8088', board.tx)
                board.tx.clear()
                board.type_keys(b'tsk\r')
                board.run_until(b'$ ')
                self.assertIn(b'/cmds/sh', board.tx)
                self.assertIn(b'/cmds/timer', board.tx)
                self.assertIn(b'/cmds/tsk', board.tx)
                board.tx.clear()
                board.type_keys(b'sleep 1\r')
                board.run_until(b'$ ')
                self.assertEqual(board.tx, b'sleep 1\r\n$ ')
            else:
                self.assertTrue(any(op == 4 for op, _ in board.requests))
                image = bytes(board.image)
