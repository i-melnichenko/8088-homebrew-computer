"""Boot the user's DOS edition through the actual ROM and Smart IO latches."""
import unittest
from unicorn import UC_HOOK_MEM_READ

from test_digger import GraphicsCard, IMAGE


@unittest.skipUnless(IMAGE.exists() and b'PRINCE  EXE' in IMAGE.read_bytes()[35*512:49*512],
                     'build DOS with the supplied Prince of Persia 1.4 files')
class PrinceTest(unittest.TestCase):
    def test_level_one_from_sd_and_exit(self):
        board = GraphicsCard(image=IMAGE.read_bytes())
        board.choose()
        board.keys.append(13)
        board.run_until(b'MS-DOS Version  2.00\r\n\r\nA>', 220)
        cpu = board.cpu

        def vectors():
            return [cpu.mem_read(n*4, 4) for n in (0, 8, 9, 0x10, 0x16, 0x1c, 0x23, 0x24)]

        def absent(cpu, access, address, size, value, user):
            self.fail(f'read from unpopulated video memory at {address:x}')

        # Board.memory_write already rejects all writes above conventional RAM.
        cpu.hook_add(UC_HOOK_MEM_READ, absent, begin=0xa0000, end=0xbffff)
        before = vectors()
        board.tx.clear()
        board.keys.extend(b'prince\r')

        def wait_for(condition, limit=180):
            for _ in range(limit):
                board.advance(200000)
                if board.page and condition():
                    return
            self.fail((board.frames, len(board.words), board.tx[-120:]))

        wait_for(lambda: board.frames >= 5 and sum(board.page[:64000]) > 9500000)
        self.assertEqual(cpu.mem_read(0x449, 1), b'\x13')
        self.assertEqual(cpu.mem_read(0x44c, 2), b'\x00\xfa')
        board.keys.append(13)
        wait_for(lambda: sum(board.page[:64000]) < 500000)

        # The prince's white outfit uses palette entry 127. Follow it from
        # the starting ledge to the right, excluding the flickering torches.
        def white(left):
            return sum(board.page[y*320+left:y*320+left+20].count(127)
                       for y in range(90, 116))

        wait_for(lambda: board.frames > 36 and white(28) > 80)
        self.assertGreater(min(board.page[64000+127*3:64000+128*3]), 52)
        self.assertLess(white(59), 15)
        board.held = 1
        board.keys.append(10)
        wait_for(lambda: white(59) > 65 and white(28) < 35, 40)
        self.assertGreater(board.bursts, 100)
        board.held = 0
        board.keys.append(0x1e)  # F10
        board.run_until(b'\r\nA>', 100)
        self.assertIsNone(board.page)
        self.assertEqual(cpu.mem_read(0x449, 1), b'\x01')
        self.assertEqual(vectors(), before)
        self.assertFalse(any(op == 4 for op, _ in board.requests))
        board.tx.clear()
        board.keys.extend(b'ver\r')
        board.run_until(b'MS-DOS Version  2.00')
