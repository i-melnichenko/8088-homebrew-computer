"""Run Zork I from drive B: with the MS-DOS system disk protected in A:."""
import unittest
from test_msdos3 import IMAGE, VERSION
from test_sd_boot import CardBoard, pc

ZORK = IMAGE.with_name('zork.img')


@unittest.skipUnless(IMAGE.exists() and ZORK.exists(), 'build with make msdos3 zork')
class ZorkTest(unittest.TestCase):
    def test_exe_loader_fcb_paging_gameplay_and_return_to_dos(self):
        board = CardBoard.boot_game(ZORK.read_bytes(), system=IMAGE)
        board.requests.clear()
        opening = board.command('ZORK1', b'\r\n>')
        self.assertIn(b'ZORK I: The Great Underground Empire', opening)
        self.assertIn(b'Release 119 / Serial number 880429', opening)
        self.assertIn(b'West of House', opening)
        self.assertIn(b'small mailbox', opening)
        self.assertLessEqual(len(board.requests), 80)
        self.assertLessEqual(board.requests.count((8, 1)), 1)
        board.requests.clear()
        self.assertIn(b'West of House', board.command('look', b'\r\n>'))
        self.assertLessEqual(len(board.requests), 14)
        self.assertLessEqual(board.requests.count((8, 1)), 1)
        self.assertIn(b'small mailbox', board.text())
        self.assertIn(b'reveals a leaflet', board.command('open mailbox', b'\r\n>'))
        self.assertIn(b'WELCOME TO ZORK!', board.command('read leaflet', b'\r\n>'))
        self.assertIn(b'North of House', board.command('north', b'\r\n>'))
        board.command('quit', b'(Y is affirmative): >')
        board.command('y')
        self.assertIn(VERSION, board.command('VER'))
        self.assertFalse(board.absent_accesses)

    def test_save_restore_and_restore_after_reboot(self):
        board = CardBoard.boot_game(ZORK.read_bytes(), writable=True, system=IMAGE)
        board.command('ZORK1', b'\r\n>')
        self.assertIn(b'North of House', board.command('north', b'\r\n>'))
        board.command('save', b'SAV): ')
        self.assertIn(b'Ok.', board.command('', b'\r\n>'))
        self.assertIn(b'West of House', board.command('west', b'\r\n>'))
        board.command('restore', b'SAV): ')
        self.assertIn(b'Ok.', board.command('', b'\r\n>'))
        self.assertIn(b'North of House', board.command('look', b'\r\n>'))
        board.command('quit', b'(Y is affirmative): >')
        board.command('y')
        self.assertIn(b'ZORK1', board.command('DIR *.SAV'))
        self.assertIn(b'ZORK1   SAV', board.image_b[pc.ROOT])
        self.assertEqual(board.image, IMAGE.read_bytes())
        reboot = CardBoard.boot_game(board.image_b, system=IMAGE)
        reboot.command('ZORK1', b'\r\n>')
        reboot.command('restore', b'SAV): ')
        self.assertIn(b'Ok.', reboot.command('', b'\r\n>'))
        self.assertIn(b'North of House', reboot.command('look', b'\r\n>'))
        self.assertFalse(board.absent_accesses)
        self.assertFalse(reboot.absent_accesses)
