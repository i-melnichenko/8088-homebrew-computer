"""Run the SRAM updater over UART and inspect its presented video frames."""
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
from unittest.mock import patch

from test_network import TEST_VIDEO, ExternalDisplay
from test_smart_keyboard import VideoBoard, fw


def write(board, offset, data):
    return board.transact(fw.BIOS_WRITE, struct.pack('<I', fw.BIOS_ADDRESS + offset) + data)


def read(board, offset, count):
    return board.transact(fw.BIOS_READ, struct.pack('<IH', fw.BIOS_ADDRESS + offset, count))


class FlasherTest(unittest.TestCase):
    def page(self, b, badge, status, written=0, received=0):
        b.advance(180000)
        page = b.tft()
        self.assertEqual(page[0], ' BIOS UPDATE' + badge.rjust(27))
        self.assertEqual(page[2], ' Status' + status.rjust(32))
        self.assertEqual(page[1], '')
        self.assertEqual(page[23:], ['', ''])
        self.assertEqual(b.colors[-40:], bytes([0x1f])*40)
        color = {'READY': 0x1e, 'BUSY': 0x1e, 'DONE': 0x2f, 'ERROR': 0x4f}[badge]
        self.assertEqual(b.colors[38], color)
        self.assertEqual(b.colors[2*40+38], 0x74 if badge == 'ERROR' else 0x71)
        self.assertIn('1 KiB per cell', page[7])
        self.assertEqual(page[18], f' ██ Written    {written:3}%  ██ Read back  {received:3}%')
        self.assertEqual(b.colors[18*40+1:18*40+3], b'\x71'*2)
        self.assertEqual(b.colors[18*40+21:18*40+23], b'\x72'*2)
        for row, address in zip((9, 11, 13, 15), ('F8000', 'FA000', 'FC000', 'FE000')):
            self.assertTrue(page[row].startswith(' ' + address + '  '))
            self.assertEqual(len(page[row]), 39)
        return page

    def check_map(self, b, page, written, green):
        for cell in range(32):
            row, col = 9 + 2*(cell//8), 8 + 4*(cell%8)
            index = 40*row + col
            self.assertEqual(page[row][col:col+3], '███' if cell < max(written, green) else '░░░')
            self.assertEqual(b.colors[index:index+3], bytes([0x72 if cell < green else 0x71])*3)

    def test_write_and_readback_without_lcd_or_rom_services(self):
        b = VideoBoard(lcd_present=False, ram_mask=1)
        b.eeprom_mode()
        # Even the first paint must work with all of the original ROM gone.
        b.cpu.mem_write(fw.BIOS_ADDRESS, b'\xf4'*32768)
        page = self.page(b, 'READY', 'Waiting for host')
        self.assertTrue(page[4].endswith(' -'))
        self.assertIn('Keep power on', page[22])
        self.check_map(b, page, 0, 0)
        image = bytes(range(256))*128
        for offset in range(0, len(image), 64):
            block = image[offset:offset+64]
            self.assertEqual(write(b, offset, block), b'\0')
            if offset+64 == 512:
                page = self.page(b, 'BUSY', 'Writing BIOS', 1)
                self.assertEqual(page[9][8:11], '█▒░')
            if offset+64 == 16384:
                self.assertEqual(write(b, offset, block), b'\0')  # lost ACK
                self.assertEqual(len(b.eeprom_writes), 16384)
                page = self.page(b, 'BUSY', 'Writing BIOS', 50)
                self.assertTrue(page[4].endswith('FBFC0 - FBFFF'))
                self.check_map(b, page, 16, 0)
        page = self.page(b, 'READY', 'Write complete', 100)
        self.check_map(b, page, 32, 0)
        for start in (0, 16384):
            for offset in range(start, start+16384, 127):
                count = min(127, start+16384-offset)
                self.assertEqual(read(b, offset, count), b'\0'+image[offset:offset+count])
            if not start:
                page = self.page(b, 'BUSY', 'Reading EEPROM', 100, 50)
                self.check_map(b, page, 32, 16)
        self.assertEqual(read(b, offset, count), b'\0'+image[offset:])  # final retry
        page = self.page(b, 'DONE', 'Read complete', 100, 100)
        self.check_map(b, page, 32, 32)
        self.assertIn('Check the result on the host', page[20])
        self.assertTrue(page[4].endswith('FFFFF'))
        self.assertEqual(write(b, 0, image[:64]), b'\0')
        page = self.page(b, 'BUSY', 'Writing BIOS')
        self.assertEqual(page[9][8:11], '▒░░')
        self.assertEqual(b.colors[9*40+8], 0x71)
        self.assertEqual(page[15][-3:], '░░░')

    def test_read_ranges_retry_and_blocked_reset(self):
        b = VideoBoard()
        b.eeprom_mode()
        data = fw.BIOS.read_bytes()
        self.assertEqual(read(b, 32767, 1), b'\0'+data[-1:])
        self.page(b, 'BUSY', 'Reading EEPROM')
        for offset in range(0, 512, 64):
            self.assertEqual(read(b, offset, 64), b'\0'+data[offset:offset+64])
        for _ in range(5):
            self.assertEqual(read(b, 448, 64), b'\0'+data[448:512])
        self.page(b, 'BUSY', 'Reading EEPROM', 0, 1)
        self.assertEqual(read(b, 32767, 2), b'\x12')
        self.page(b, 'ERROR', 'Invalid read', 0, 1)
        self.assertEqual(write(b, 0, data[:64]), b'\0')
        self.assertEqual(write(b, 65, data[65:70]), b'\x12')
        self.page(b, 'ERROR', 'Invalid write')
        self.assertEqual(b.transact(fw.RESET), b'\x12')
        page = self.page(b, 'ERROR', 'Reset blocked')
        self.assertIn('Finish writing', page[20])
        self.assertEqual(b.screen()[3].strip(), 'KEEP POWER ON')
        self.assertEqual(b.transact(fw.PING), b'\0')
        for offset in range(0, 32768, 127):
            block = data[offset:offset+127]
            self.assertEqual(read(b, offset, len(block)), b'\0'+block)
        self.page(b, 'ERROR', 'Write incomplete', 0, 100)
        self.assertEqual(b.transact(fw.RESET), b'\x12')

    def test_cell_turns_green_only_after_its_last_byte(self):
        b = VideoBoard()
        b.eeprom_mode()
        data = fw.BIOS.read_bytes()
        for offset in range(0, 1023, 127):
            block = data[offset:min(1023, offset+127)]
            self.assertEqual(read(b, offset, len(block)), b'\0'+block)
        page = self.page(b, 'BUSY', 'Reading EEPROM', 0, 3)
        self.check_map(b, page, 0, 0)
        self.assertEqual(read(b, 1023, 1), b'\0'+data[1023:1024])
        page = self.page(b, 'BUSY', 'Reading EEPROM', 0, 3)
        self.check_map(b, page, 0, 1)

    def test_failed_programming_stays_visible_until_retry(self):
        b = VideoBoard()
        b.eeprom_mode()
        # Emulate write protection by returning the old byte on each poll.
        def protected(cpu, access, address, size, value, user):
            cpu.mem_write(address, b'\xff')

        hook = b.cpu.hook_add(fw.UC_HOOK_MEM_READ, protected,
                              begin=fw.BIOS_ADDRESS, end=fw.BIOS_ADDRESS)
        self.assertEqual(write(b, 0, b'\x55'), b'\x13')
        b.cpu.hook_del(hook)
        self.assertEqual(b.transact(fw.RESET), b'\x12')
        self.assertEqual(read(b, 0, 1), b'\0\xff')
        page = self.page(b, 'ERROR', 'Write failed')
        self.assertIn('SW1', page[20])
        self.assertEqual(page[9][8:11], '█!█')
        self.assertEqual(b.colors[9*40+8], 0x74)
        self.assertIn('F8000 - F8000', page[4])
        self.assertEqual(b.screen()[1].strip(), 'WRITE FAILED')
        self.assertEqual(write(b, 0, b'\x55'), b'\0')
        page = self.page(b, 'BUSY', 'Writing BIOS')
        self.assertEqual(page[9][8:11], '▒░░')
        self.assertEqual(b.colors[9*40+8], 0x71)

    def test_interrupted_write_continues_only_at_the_next_block(self):
        b = VideoBoard()
        b.eeprom_mode()
        block = bytes(range(64))
        for offset in (0, 64):
            self.assertEqual(write(b, offset, block), b'\0')
        count = len(b.eeprom_writes)
        # boardctl searches for the next block with these requests.
        for offset in (0, 192, 32704):
            self.assertEqual(write(b, offset, block), b'\x12')
        self.assertEqual(write(b, 64, block[::-1]), b'\x12')
        self.assertEqual(write(b, 64, block), b'\0')
        self.assertEqual(len(b.eeprom_writes), count)
        self.assertEqual(write(b, 128, block), b'\0')
        self.assertEqual(len(b.eeprom_writes), count + 64)
        self.assertEqual(b.transact(fw.RESET), b'\x12')

    def test_lost_display_does_not_block_serial_or_lcd(self):
        b = VideoBoard()
        b.eeprom_mode()
        self.page(b, 'READY', 'Waiting for host')
        b.online = False
        self.assertEqual(write(b, 0, b'abc'), b'\0')
        self.assertEqual(b.transact(fw.PING), b'\0')
        self.assertEqual(b.screen()[1:3], ['WRITE OK'.ljust(20), 'ROM: F8000-F8002'.ljust(20)])
        b.online = True
        b.advance(350000)
        page = self.page(b, 'BUSY', 'Writing BIOS')
        self.assertIn('F8000 - F8002', page[4])

    def test_standalone_driver_on_external_monitor(self):
        root = fw.BIOS.parent.parent
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            (path / 'video').mkdir()
            (path / 'build').mkdir()
            (path / 'video/smart_flasher.inc').write_text('video_text_start:\n    clc\n    ret\n' + TEST_VIDEO)
            nasm = ['nasm', '-f', 'bin', '-I', str(root/'lib')+'/', '-I', str(root/'bios')+'/']
            subprocess.run(nasm + ['-I', str(root/'bios/programs/flasher')+'/',
                           '-o', 'build/flasher.bin', root/'bios/programs/flasher/main.asm'],
                           cwd=path, check=True)
            subprocess.run(nasm + ['-D', 'BIOS_VERSION="test"', '-o', 'bios.bin', root/'bios/main.asm'],
                           cwd=path, check=True)
            with patch.object(fw, 'BIOS', path/'bios.bin'):
                b = ExternalDisplay()
        b.eeprom_mode()
        b.commands.clear()
        self.assertEqual(write(b, 0, b'abc'), b'\0')
        b.advance(160000)
        self.assertIn(b'BIOS UPDATE', b.monitor)
        self.assertIn(b'Writing BIOS', b.monitor)
        self.assertIn(b'F8000 - F8002', b.monitor)
        self.assertFalse(b.commands)
