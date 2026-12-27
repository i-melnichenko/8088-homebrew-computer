"""Exercise the actual ROM from reset through the single POST screen and drive A."""
import unittest
from unittest.mock import patch

from test_smart_keyboard import KeyboardIRQ, VideoBoard, fw
from test_sd_boot import CardBoard
from test_drives import floppy


class PostTest(unittest.TestCase):
    def first_frame(self, b):
        end = b.words.index((14, 0x58)) + 1
        with patch.object(b, 'words', b.words[:end]):
            page = b.tft()
        self.assertEqual(page[3].split(), ['▐███▌', '█', '█', '▐███▌', '▐███▌'])
        self.assertEqual(page[7].strip(), 'H O M E B R E W   C O M P U T E R')
        self.assertEqual(page[9], ' Power-On Self Test' + ('BIOS ' + fw.BIOS_VERSION + ' Rev2').rjust(20))
        self.assertEqual(page[23].strip(), 'Press F2 or DEL to enter BIOS Setup')
        self.assertEqual(b.colors[1*40+8], 0x0b)
        self.assertEqual(b.colors[23*40+9], 0x0b)
        self.assertLess(max(b.colors), 16)  # black background, no menu bars
        self.assertNotIn((14, 0x57), b.words[:end])  # no deferred presentation
        return page

    def test_complete_frame_waits_for_a_key_then_boots_a(self):
        class TimedBoard(CardBoard):
            def __init__(self):
                self.frames = []
                self.probes = {}
                super().__init__(image=floppy(''), saved=[(1, b'OLD.IMG'), (2, b'TEST.IMG')],
                                 lcd_present=False, wait_for_menu=False)

            def output(self, cpu, port, size, value, user):
                count = len(self.words)
                if port in (0x20, 0x43) or (port == 0x3fc and value == 0x1b):
                    self.probes.setdefault(port, count)
                super().output(cpu, port, size, value, user)
                if len(self.words) > count and self.words[-1] == (14, 0x58):
                    self.frames.append(self.irq0_epoch)

        b = TimedBoard()
        page = self.first_frame(b)
        for i in range(5):
            self.assertTrue(page[10+i].startswith(f' RAM{i} {i*0x20000:05X}-{(i+1)*0x20000-1:05X} '))
        self.assertTrue(page[15].endswith('640 KiB'))
        for row in (*range(10, 15), *range(17, 22)):
            self.assertTrue(page[row].endswith(' OK'))
            self.assertEqual(b.colors[row*40+38], 0x0a)
        self.assertFalse(page[22])
        self.assertEqual(page[24].strip(), 'Press any other key to boot')
        self.assertEqual(b.colors[24*40+9], 0x0b)
        # Replay the live output just before the PIC, PIT and UART probes.
        for port, last in ((0x20, 15), (0x43, 17), (0x3fc, 19)):
            with patch.object(b, 'words', b.words[:b.probes[port]]):
                self.assertEqual(b.tft(), page[:last+1] + ['']*(24-last))
        self.assertEqual(len(b.frames), 1)
        self.assertGreater(b.irq0_epoch - b.frames[0], 55)
        self.assertNotIn(0xf6, b.commands)
        self.assertEqual(b.transact(fw.PING), b'\0')
        b.navigate([ord(' ')], cycles=650000)
        self.assertEqual(b.requests[:2], [(5, 0), (11, 0)])  # query, packed read A:0
        self.assertEqual(b.text(), b'~')  # test boot sector executed with DL=0

    def test_reset_after_guest_with_keyboard_irq_waits_again(self):
        class IRQCard(KeyboardIRQ, CardBoard):
            pass

        # Leave guest data in the old monitor area and jump through RESET.
        image = floppy('''
            cli
            xor ax, ax
            mov es, ax
            mov di, 8500h
            mov cx, 180h
            mov ax, 0a5a5h
            rep stosw
            jmp 0ffffh:0
        ''')
        b = IRQCard(image=image, saved=[(1, b'OLD.IMG'), (0, b'')], wait_for_menu=False)
        original = self.first_frame(b)
        self.assertIn(0xf9, b.commands)
        b.words.clear()
        b.navigate([13], cycles=2200000)
        self.assertEqual(b.requests, [(5, 0), (11, 0)])
        self.assertEqual(self.first_frame(b), original)
        self.assertEqual(b.tft(), original)
        self.assertIn('SMART IO CONNECTED', b.screen()[2])
        b.navigate([0x13])
        self.assertEqual(b.tft()[0], ' BIOS SETUP')

    def test_gap_in_ram_and_no_timer_wait_without_blocking_uart(self):
        b = VideoBoard(ram_mask=0b1011, wait_for_menu=False)
        page = self.first_frame(b)
        self.assertTrue(page[15].endswith('256 KiB'))
        self.assertEqual([s.split()[-1] for s in page[10:15]],
                         ['OK', 'OK', 'FAIL/ABSENT', 'SKIP', 'EMPTY'])
        self.assertEqual(b.colors[13*40+38], 0x0e)
        self.assertEqual([s.split()[-1] for s in page[17:22]],
                         ['FAIL/ABSENT', 'FAIL/ABSENT', 'SKIP', 'SKIP', 'SKIP'])
        self.assertEqual(page[22].strip(), 'Disk boot requires IRQ0.')
        self.assertEqual(b.colors[22*40+8], 0x0c)
        self.assertEqual(b.transact(fw.PING), b'\0')
        self.assertIn(b'RAM mask 03', b.transact(fw.INFO))
        self.assertEqual(b.tft(), page)
        b.advance(1200000)
        self.assertEqual(b.tft(), page)
        self.assertNotIn(0xf6, b.commands)

    def test_home8088_boots_from_sd_with_consecutive_ram(self):
        for count in range(1, 6):
            with self.subTest(banks=count):
                b = CardBoard(ram_mask=(1 << count) - 1, saved=[(1, b'HOME8088.IMG'), (0, b'')])
                page = self.first_frame(b)
                self.assertEqual([s.split()[-1] for s in page[10:15]],
                                 ['OK'] * count + ['EMPTY'] * (5 - count))
                self.assertTrue(page[15].endswith(f'{count * 128} KiB'))
                self.assertFalse(page[22])
                self.assertEqual(page[24].strip(), 'Press any other key to boot')
                b.absent_accesses.clear()     # only POST may probe empty sockets
                b.keys.append(13)
                b.run_until(b'A> ')
                self.assertIn(b'HOME8088 OS', b.tx)
                self.assertIn(f'{count * 128 - 32} KiB'.encode(), b.command('mem', b'A> '))
                self.assertFalse(b.absent_accesses)

    def test_ram_gap_prevents_boot_but_keeps_setup_and_diagnostics(self):
        for mask in (0b00101, 0b10001, 0b01011, 0b10111):
            with self.subTest(mask=mask):
                b = CardBoard(ram_mask=mask, saved=[(1, b'HOME8088.IMG'), (0, b'')])
                page = self.first_frame(b)
                self.assertIn('RAM gap', page[22])
                self.assertFalse(page[24])
                b.navigate([ord('x'), 13, 27, 5])
                self.assertEqual(b.tft(), page)
                self.assertFalse(b.requests)
                self.assertEqual(b.transact(fw.KEYBOARD_MODE, b'\2'), b'\0\0')
                self.assertEqual(b.transact(fw.DISK_MOUNT), b'\0')
                self.assertEqual(b.transact(fw.DISK_BOOT), b'\x12')
                self.assertEqual(b.transact(fw.PING), b'\0')
                b.navigate([0x13])
                self.assertEqual(b.tft()[0], ' BIOS SETUP')

    def test_stopped_pit_and_uart_fallback_are_distinct(self):
        b = VideoBoard(pic=True, pit='stopped', irq_delivery='working', wait_for_menu=False)
        page = self.first_frame(b)
        self.assertEqual(b.tft(), page)
        self.assertEqual([s.split()[-1] for s in page[17:22]],
                         ['OK', 'OK', 'STOPPED', 'SKIP', 'OK'])
        b = VideoBoard(pic=True, pit='running', irq_delivery='timer-only', wait_for_menu=False)
        page = self.first_frame(b)
        self.assertEqual(b.tft(), page)
        self.assertTrue(page[20].endswith(' OK'))
        self.assertTrue(page[21].endswith(' FAIL'))
        self.assertEqual(page[22].strip(), 'POST failed. Boot paused.')
        self.assertNotIn(0xf6, b.commands)

    def test_running_counter_does_not_imply_irq_delivery(self):
        b = VideoBoard(pic=True, pit='running', irq_delivery='broken', wait_for_menu=False)
        page = self.first_frame(b)
        self.assertEqual([s.split()[-1] for s in page[17:22]],
                         ['OK', 'OK', 'OK', 'FAIL', 'FAIL'])
        self.assertEqual(b.colors[20*40+38], 0x0c)
        self.assertTrue(page[22])

    def test_failed_post_ignores_enter_and_reconnect_stays_in_menu(self):
        b = VideoBoard(wait_for_menu=False)
        page = self.first_frame(b)
        b.keys.extend([5, 6, 27, 13])
        b.advance(300000)
        self.assertEqual(b.tft(), page)
        self.assertNotIn(0xf6, b.commands)
        b.keys.append(0x11)  # Del
        b.advance(300000)
        self.assertIn('► Drive A', b.tft()[2])
        self.assertEqual(b.commands.count(0xf6), 2)  # the menu reads the drives and C
        b.online = False
        b.advance(300000)
        b.online = True
        b.advance(300000)
        self.assertEqual(b.tft()[0], ' BIOS SETUP')

    def test_f2_and_delete_enter_setup_on_pass_and_failure(self):
        class SetupBoard(VideoBoard):
            def output(self, cpu, port, size, value, user):
                count = len(self.words)
                super().output(cpu, port, size, value, user)
                if len(self.words) > count and self.words[-1] == (14, 0x58) and self.setup_key:
                    self.keys.append(self.setup_key)
                    self.setup_key = None

        for key, mask in ((0x13, 31), (0x11, 31), (0x13, 5), (0x11, 5)):
            with self.subTest(key=key, mask=mask):
                SetupBoard.setup_key = key
                b = SetupBoard(ram_mask=mask, pic=True, pit='running', irq_delivery='working',
                               wait_for_menu=False)
                self.assertEqual(b.words.count((14, 0x58)), 2)
                self.assertEqual(b.tft()[0], ' BIOS SETUP')
                self.assertIn('► Drive A', b.tft()[2])
                self.assertEqual(b.commands.count(0xf6), 2)

    def test_exit_confirmation_and_restart(self):
        b = CardBoard(image=floppy(''), saved=[(1, b'OLD.IMG'), (0, b'')])
        b.navigate([0x13])
        b.navigate([5, 13])
        self.assertEqual(b.tft()[0], ' RESTART COMPUTER?')
        self.assertEqual(b.colors[:40], b'\x4f'*40)
        self.assertIn('► Cancel', b.tft()[2])
        self.assertIn('Settings saved', b.tft()[2])
        b.navigate([13])
        self.assertIn('► Exit & restart', b.tft()[12])
        b.navigate([27, 6, 13])  # cannot confirm before the prompt reaches the display
        self.assertIn('► Restart', b.tft()[4])
        b.navigate([27])
        self.assertEqual(b.tft()[0], ' BIOS SETUP')
        b.navigate([27])
        self.assertIn('► Cancel', b.tft()[2])
        b.navigate([6])
        self.assertEqual(b.key(3), b'\0\0')  # UART acknowledgment precedes the reset
        b.advance(1600000)
        self.assertEqual(b.tft()[24].strip(), 'Press any other key to boot')
        self.assertEqual(b.requests, [(5, 0)])  # only the original Setup query
        b.navigate([13], cycles=650000)
        self.assertEqual(b.text(), b'~')

    def test_missing_a_reports_error_once_and_never_tries_b(self):
        b = CardBoard(saved=[(0, b''), (1, b'TEST.IMG')], wait_for_menu=False)
        self.assertFalse(b.requests)
        b.navigate([5])  # Up is also a boot key
        self.assertEqual(b.requests, [(5, 0)])
        self.assertTrue(b.tft()[0].endswith(' ERROR'))
        self.assertEqual(b.tft()[2][21:], 'No disk inserted')
        b.navigate([27])
        self.assertEqual(b.tft()[0], ' BIOS SETUP')

    def test_late_video_waits_for_a_setup_key(self):
        class LateBoard(VideoBoard):
            started = False

            def input(self, cpu, port, size, user):
                if port == 0xc0 and not self.started:
                    return 0xff
                return super().input(cpu, port, size, user)

        b = LateBoard(pic=True, pit='running', irq_delivery='working',
                      lcd_present=False, wait_for_menu=False)
        self.assertGreater(b.irq0_epoch, 55)
        self.assertFalse(b.words)
        self.assertEqual(b.transact(fw.PING), b'\0')
        b.started = True
        b.advance(1200000)
        self.assertEqual(b.tft(), self.first_frame(b))
        self.assertNotIn(0xf6, b.commands)
        self.assertEqual(b.transact(fw.KEYBOARD_MODE, b'\1')[0], 0)
        self.assertEqual(b.transact(fw.KEYBOARD_EVENT, b'\0\x3c')[0], 0)
        b.advance(700000)
        self.assertEqual(b.tft()[0], ' BIOS SETUP')

    def test_uart_delete_after_error_and_explicit_ram_test(self):
        b = VideoBoard(wait_for_menu=False)
        b.key(3)
        self.assertEqual(b.tft(), self.first_frame(b))
        self.assertEqual(b.transact(fw.KEYBOARD_EVENT, b'\0\x53')[0], 0)
        b.advance(300000)
        self.assertIn('► Drive A', b.tft()[2])
        b = VideoBoard(wait_for_menu=False)
        self.assertEqual(b.transact(fw.RAM_TEST, b'\1\xa5')[0], 0)
        b.advance(300000)
        self.assertTrue(b.tft()[0].startswith(' MEMORY TEST'))
