"""SMARTIO.COM under MS-DOS 3.31: drive B, Wi-Fi and the module update."""
from collections import deque
import unittest

from test_dos_drives import double_density, file_bytes
from test_msdos3 import IMAGE, VERSION
from test_network import NetworkBoard, status
from test_sd_boot import KeyboardIRQ, UTC_CLOCK, pc
from test_smart_keyboard import key_record

ENTER, ESC, UP, DOWN = 13, 27, 5, 6
HOME = status(3, b'Home Wi-Fi', b'192.168.4.20', b'-50 dBm')
PROMPT = b'\r\nA>'


def action(code, ssid=b'', password=b''):
    return bytes([code]) + ssid.ljust(33, b'\0') + password.ljust(64, b'\0')


class ModuleBoard(KeyboardIRQ, NetworkBoard):
    """A card with several images for B and a module that can restart."""
    def __init__(self, **options):
        self.disks = {}
        self.coming = deque()        # statuses to report before the lasting one
        self.lasting = status()
        self.updater = False
        self.strays = []
        self.levels = []             # of a new image, as requested
        self.level = 0
        self.new_statuses = {}       # level -> statuses before it succeeds
        super().__init__(**options)

    @property
    def network(self):
        return self.coming.popleft() if self.coming else self.lasting

    @network.setter
    def network(self, value):
        self.lasting = value

    def submit(self, record):
        if record[0] != 7:
            return super().submit(record)
        level, kb, name = record[1], int.from_bytes(record[2:6], 'little'), record[6:23].rstrip(b'\0')
        self.levels.append(level)
        assert not any(record[23:])
        if (kb not in (360, 720, 1440) and not 5120 <= kb <= 262144) or not name[0] or b':' in name:
            return 6
        if self.new_statuses.get(level):
            return self.new_statuses[level].pop(0)
        if level == 1 and name in [*self.names, *self.hard_disks]:
            return 10
        assert level <= self.level + 1, (level, self.level)
        self.level, self.new = level, (kb, name)
        if level == 33:
            self.level = 0
            if kb >= 5120:
                self.hard_disks[name] = bytearray(5120 * 1024)  # enough here
            else:
                self.names.insert(1, name)       # the card is not sorted
                self.disks[name] = double_density(kb)
        return 0

    def configure(self):
        before = [name for _, name in self.saved]
        result = super().configure()
        for image, old, (_, new) in zip((self.image, self.image_b), before, self.saved):
            if new != old:
                self.disks[old] = bytes(image)
                image[:] = self.disks.get(new, bytes(1474560))
        return result

    def output(self, cpu, port, size, value, user):
        if self.updater and port == 0xc0:
            # The update firmware knows only status requests.
            if value != 0xf6 and not 0x10 <= value <= 0x51:
                self.strays.append(value)
                return
            if 0x10 <= value <= 0x1f and self.stage == 1:
                assert value == 0x1c, value
        super().output(cpu, port, size, value, user)


@unittest.skipUnless(IMAGE.exists(), 'build MS-DOS 3.31 with make msdos3')
class SmartIOUtilityTest(unittest.TestCase):
    def boot(self, b=(2, b'TEST.IMG'), **options):
        system = IMAGE.read_bytes()
        board = ModuleBoard(image=system, saved=[(1, b'OLD.IMG'), b], **options)
        for name in (b'TEST.IMG', b'ABC.IMG'):
            files = [(name.decode()[:-4] + '.TXT', name + b'\r\n')]
            board.disks[name] = pc.image_builder.build_fat12(system[:512], files)
        board.image_b[:] = board.disks.get(b[1], bytes(1474560))
        board.type_keys(b'\r')
        board.run_until(b'A>', 220)
        self.assertIn(VERSION, board.tx)
        return board

    def run_command(self, board, text, code=0):
        board.tx.clear()
        board.type_keys(text.encode() + b'\r')
        board.run_until(PROMPT, 220)
        output = bytes(board.tx)
        board.tx.clear()
        board.type_keys(b'IF ERRORLEVEL 1 ECHO ERR=1\r')
        board.run_until(PROMPT, 100)
        self.assertEqual(b'\r\nERR=1\r\n' in board.tx, bool(code), output)
        return output

    def menu(self, board):
        board.words.clear()
        board.type_keys(b'SMARTIO\r')
        for _ in range(30):
            board.advance(200000)
            if any(op == 12 for op, _ in board.words):
                break
        return self.press(board)

    def press(self, board, *keys, wait=500000):
        board.navigate(keys, wait)
        page = board.tft()
        self.assertFalse(board.absent_accesses)
        return page

    def right(self, page, rows):
        return [page[r][21:].strip() for r in rows]

    def test_set_dos_clock_after_late_sync(self):
        b = self.boot()
        self.assertIn(b'Clock unavailable', self.run_command(b, 'SMARTIO TIME', 1))
        b.clock = UTC_CLOCK
        self.assertIn(b'set to UTC', self.run_command(b, 'SMARTIO TIME'))
        self.assertIn(b'Thu  2-29-2024', self.run_command(b, 'DATE\r'))
        self.assertIn(b'Current time is 12:34:', self.run_command(b, 'TIME\r'))

    def test_status_list_and_usage(self):
        b = self.boot()
        b.network = HOME
        out = self.run_command(b, 'SMARTIO STATUS')
        self.assertIn(b'A: OLD.IMG           Read only\r\n', out)
        self.assertIn(b'B: TEST.IMG          Read / write\r\nC: -\r\n', out)
        self.assertIn(b'Wi-Fi: Connected to Home Wi-Fi, 192.168.4.20, -50 dBm\r\n', out)
        out = self.run_command(b, 'smartio list')
        self.assertIn(b'OLD.IMG           drive A\r\n', out)
        self.assertIn(b'TEST.IMG          drive B\r\n', out)
        self.assertIn(b'HOME8088.IMG', out)
        self.assertIn(b'SMARTIO WIFI JOIN', self.run_command(b, 'SMARTIO /?'))
        b.requests.clear()
        for bad in ('SMARTIO FORMAT', 'SMARTIO LIST ALL', 'SMARTIO B /X', 'SMARTIO B ABC.IMG /E',
                    'SMARTIO B ABC.IMG /R NOW', 'SMARTIO WIFI UP', 'SMARTIO WIFI JOIN',
                    'SMARTIO WIFI JOIN ' + 'N'*33):
            with self.subTest(command=bad):
                self.assertIn(b'SMARTIO STATUS', self.run_command(b, bad, code=1))
        self.assertFalse([r for r in b.requests if r[0] not in (8, 11)])
        self.assertFalse(b.actions)

    def test_drive_b_commands_and_errors(self):
        b = self.boot()
        self.assertIn(b'B: ABC.IMG           Read only',
                      self.run_command(b, 'SMARTIO B abc.img /r'))
        self.assertEqual(b.saved[1], (1, b'ABC.IMG'))
        self.assertIn(b'Read / write', self.run_command(b, 'SMARTIO B: /W'))
        self.assertEqual(b.saved[1], (2, b'ABC.IMG'))
        self.assertIn(b'No such image', self.run_command(b, 'SMARTIO B NONE.IMG', code=1))
        out = self.run_command(b, 'SMARTIO B OLD.IMG', code=1)
        self.assertIn(b'Image is in use\r\nOther drive has it', out)
        self.assertEqual(b.saved[1], (2, b'ABC.IMG'))
        self.assertIn(b'B: -', self.run_command(b, 'SMARTIO B /E'))
        self.assertEqual(b.saved, [(1, b'OLD.IMG'), (0, b'')])
        b.error = 1
        self.assertIn(b'SD card not ready', self.run_command(b, 'SMARTIO LIST', code=1))

    def test_drive_a_changes_under_dos(self):
        b = self.boot()
        old = bytes(b.image)
        self.assertIn(b'A: ABC.IMG           Read / write', self.run_command(b, 'SMARTIO A ABC.IMG'))
        self.assertEqual(b.saved, [(2, b'ABC.IMG'), (2, b'TEST.IMG')])
        out = b.command('DIR A:', PROMPT)    # COMMAND.COM is still in memory
        self.assertIn(b'ABC      TXT', out)
        self.assertNotIn(b'COMMAND', out)
        self.assertIn(b'1 File(s) copied', b.command('COPY B:TEST.TXT A:', PROMPT))
        self.assertEqual(file_bytes(b.image, b'TEST    TXT'), b'TEST.IMG\r\n')
        self.assertEqual(b.disks[b'OLD.IMG'], old)
        self.assertFalse(b.absent_accesses)

    def test_drive_a_access_and_errors(self):
        b = self.boot()
        self.assertIn(b'A: OLD.IMG           Read / write', self.run_command(b, 'SMARTIO A /W'))
        self.assertIn(b'1 File(s) copied', b.command('COPY B:TEST.TXT A:', PROMPT))
        self.assertIn(b'Read only', self.run_command(b, 'SMARTIO A: /R'))
        b.command('DEL A:TEST.TXT', b'Abort, Retry, Fail?')
        b.command('A', PROMPT)
        self.assertEqual(file_bytes(b.image, b'TEST    TXT'), b'TEST.IMG\r\n')
        self.assertIn(b'Image is in use', self.run_command(b, 'SMARTIO A TEST.IMG', code=1))
        self.assertEqual(b.saved, [(1, b'OLD.IMG'), (2, b'TEST.IMG')])

    def test_drive_c_is_query_only(self):
        b = self.boot(hard=bytes(5 << 20), hard_mode=1)
        b.hard_disks[b'WORK.IMG'] = bytearray(5 << 20)
        out = self.run_command(b, 'SMARTIO LIST')
        self.assertIn(b'ABC.IMG           \r\n', out)
        self.assertIn(b'\r\nC.IMG             drive C\r\nWORK.IMG          hard disk\r\n', out)
        self.assertIn(b'C: C.IMG             Read only\r\n', self.run_command(b, 'SMARTIO STATUS'))
        self.assertIn(b'No such image', self.run_command(b, 'SMARTIO B WORK.IMG', code=1))
        b.requests.clear()
        for args in ('C', 'C: WORK.IMG', 'C /R', 'C /W', 'C: /E'):
            self.assertIn(b'Set drive C in BIOS Setup', self.run_command(b, 'SMARTIO ' + args, code=1))
        self.assertFalse(any(op == 5 for op, _ in b.requests))
        self.assertEqual((b.hard_name, b.hard_mode), (b'C.IMG', 1))
        b.names.clear()                      # only hard disks on the card
        self.assertIn(b'WORK.IMG', self.run_command(b, 'SMARTIO LIST'))

    def test_dos_follows_the_disk_in_b(self):
        b = self.boot()
        self.assertIn(b'TEST     TXT', b.command('DIR B:', PROMPT))
        old = bytes(b.image_b)
        self.run_command(b, 'SMARTIO B ABC.IMG')
        # The first access is a write. Buffers of the old disk must not reach B.
        self.assertIn(b'1 File(s) copied', b.command('COPY HELLO.COM B:', PROMPT))
        self.assertEqual(b.disks[b'TEST.IMG'], old)
        self.assertEqual(file_bytes(b.image_b, b'ABC     TXT'), b'ABC.IMG\r\n')
        self.assertEqual(file_bytes(b.image_b, b'HELLO   COM'),
                         file_bytes(b.image, b'HELLO   COM'))
        out = b.command('DIR B:', PROMPT)
        self.assertIn(b'HELLO    COM', out)
        self.assertNotIn(b'TEST     TXT', out)
        self.run_command(b, 'SMARTIO B TEST.IMG')
        self.assertIn(b'TEST.IMG\r\n', b.command('TYPE B:TEST.TXT', PROMPT))
        self.assertNotIn(b'HELLO    COM', b.command('DIR B:', PROMPT))
        self.assertEqual(b.image_b, old)

    def test_change_geometry_in_dos(self):
        b = self.boot()
        self.assertIn(b'TEST     TXT', b.command('DIR B:', PROMPT))
        old = bytes(b.image_b)
        b.disks[b'ABC.IMG'] = double_density(360)
        self.run_command(b, 'SMARTIO B ABC.IMG')
        self.assertIn(b'1 File(s) copied', b.command('COPY HELLO.TXT B:', PROMPT))
        self.assertEqual(len(b.image_b), 368640)
        self.assertEqual(b.image_b[5*512:5*512+11], b'HELLO   TXT')
        # DOS still formats 1.44 MB here. That must fail before the first write.
        changed = bytes(b.image_b)
        b.command('FORMAT B:', b'when ready')
        self.assertIn(b'Track 0 bad', b.command('', b'(Y/N)?'))
        b.command('N', PROMPT)
        self.assertEqual(b.image_b, changed)
        self.run_command(b, 'SMARTIO B TEST.IMG')
        self.assertIn(b'TEST.IMG\r\n', b.command('TYPE B:TEST.TXT', PROMPT))
        self.assertEqual(b.image_b, old)

    def test_insert_into_a_drive_that_was_empty_at_boot(self):
        b = self.boot(b=(0, b''))
        self.assertIn(b'B: -', self.run_command(b, 'SMARTIO B'))
        self.run_command(b, 'SMARTIO B ABC.IMG')
        self.assertIn(b'ABC.IMG\r\n', b.command('TYPE B:ABC.TXT', PROMPT))
        self.assertIn(b'1 File(s) copied', b.command('COPY HELLO.TXT B:', PROMPT))

    def test_menu_changes_drive_b(self):
        b = self.boot()
        page = self.menu(b)
        self.assertEqual(page[0], ' SMART IO')
        self.assertEqual([page[r][:19].rstrip() for r in range(2, 12, 2)],
                         [' ► Drive A', '   Drive B', '   New image', '   Wi-Fi',
                          '   OTA update'])
        self.assertEqual(self.right(page, (2, 3, 5, 6)),
                         ['Image', 'OLD.IMG', 'Access', 'Read only'])
        self.assertEqual(page[24], ' Enter Open' + ' '*20 + 'Esc Exit')
        page = self.press(b, DOWN)
        self.assertEqual(self.right(page, (2, 3, 5, 6)),
                         ['Image', 'TEST.IMG', 'Access', 'Read / write'])
        self.press(b, ENTER)
        page = self.press(b, ENTER)
        self.assertEqual(page[0], ' DRIVE B: SELECT IMAGE')
        self.assertEqual(page[2], '   OLD.IMG' + ' '*22 + 'drive A')
        self.assertEqual(page[3], ' ► TEST.IMG' + ' '*21 + 'drive B')
        self.assertEqual(b.colors[3*40:4*40], b'\x1f'*40)
        page = self.press(b, UP, ENTER)      # the image in A stays there
        self.assertEqual(page[0], ' DRIVE B' + ' '*26 + 'ERROR')
        self.assertEqual(self.right(page, (2, 4, 5)),
                         ['Image is in use', 'What to do:', 'Other drive has it'])
        self.assertEqual(b.colors[2*40+21], 0x74)
        self.press(b, ENTER)
        page = self.press(b, DOWN, ENTER)
        self.assertEqual(self.right(page, (3, 6)), ['ABC.IMG', 'Read / write'])
        page = self.press(b, DOWN, ENTER)
        self.assertEqual(self.right(page, (6,)), ['Read only'])
        page = self.press(b, DOWN, ENTER)
        self.assertEqual(self.right(page, (3, 6)), ['-', '-'])
        self.assertIn('No disk inserted', self.press(b, ENTER)[2])
        page = self.press(b, UP)
        self.assertNotIn('ERROR', page[0])
        b.tx.clear()
        b.type_keys([ESC, ESC])
        b.run_until(b'A>')
        self.assertEqual(b.cpu.mem_read(0x449, 2), b'\x03\x50')  # 80x25 again
        self.assertIn(VERSION, b.command('VER', PROMPT))

    def test_menu_creates_a_floppy(self):
        b = self.boot()
        self.menu(b)
        page = self.press(b, DOWN, DOWN)
        self.assertTrue(page[6].startswith(' ► New image'))
        self.assertEqual(self.right(page, (2,)), ['Empty disk images'])
        page = self.press(b, ENTER)
        self.assertEqual(page[0], ' NEW IMAGE')
        self.assertEqual([page[r][3:19].rstrip() for r in range(2, 20, 2)],
                         ['Floppy 360 KB', 'Floppy 720 KB', 'Floppy 1.44 MB', 'Hard disk 10 MB',
                          'Hard disk 20 MB', 'Hard disk 32 MB', 'Hard disk 64 MB',
                          'Hard disk 128 MB', 'Hard disk 256 MB'])
        self.assertEqual(self.right(page, (2, 3)), ['Formatted floppy', 'For drive A or B.'])
        page = self.press(b, DOWN, ENTER)
        self.assertEqual(page[0], ' NEW IMAGE: NAME')
        self.assertEqual(page[3], ' Floppy 720 KB')
        self.press(b, ENTER)                 # it needs a name
        self.assertFalse(b.levels)
        page = self.press(b, *b'new disk 1234567', 8, 8, 8, 8)
        self.assertEqual(page[6], '  NEW DISK_')
        self.assertEqual(page[24], ' Enter Create' + ' '*16 + 'Esc Cancel')
        b.new_statuses = {7: [15, 15]}       # the module needs more time
        page = self.press(b, ENTER, wait=9000000)
        self.assertEqual(b.levels, [*range(1, 8), 7, *range(7, 34)])
        self.assertEqual(b.new, (720, b'NEW DISK.IMG'))
        self.assertEqual(page[0], ' DRIVE B: SELECT IMAGE')
        self.assertEqual(page[3], ' ► NEW DISK.IMG')
        page = self.press(b, ENTER)
        self.assertEqual(self.right(page, (3, 6)), ['NEW DISK.IMG', 'Read / write'])
        self.press(b, ESC)
        b.type_keys([ESC])
        b.run_until(b'A>')
        self.assertIn(b'1 File(s) copied', b.command('COPY HELLO.TXT B:', PROMPT))
        self.assertEqual(len(b.image_b), 737280)

    def test_menu_creates_a_hard_disk(self):
        b = self.boot()
        queries = b.hard_queries
        self.menu(b)
        self.press(b, DOWN, DOWN, ENTER)
        page = self.press(b, UP)
        self.assertEqual(self.right(page, (2, 3)), ['Formatted disk', 'For drive C.'])
        page = self.press(b, ENTER, *b'games')
        self.assertEqual((page[0], page[3]), (' NEW IMAGE: NAME', ' Hard disk 256 MB'))
        page = self.press(b, ENTER, wait=9000000)
        self.assertEqual((b.levels, b.new), ([*range(1, 34)], (262144, b'GAMES.IMG')))
        self.assertEqual(page[0], ' HARD DISK CREATED')
        self.assertEqual(page[6], ' GAMES.IMG')
        self.assertEqual(page[9], ' Select it in BIOS Setup under Drive C.')
        self.assertEqual(page[24], ' Enter Back' + ' '*20 + 'Esc Back')
        self.assertEqual((b.hard_mode, b.hard_queries), (0, queries))
        self.assertFalse(any(op == 5 and arg >= 0x200 for op, arg in b.requests))
        self.assertEqual(self.press(b, ENTER)[0], ' SMART IO')
        self.press(b, ENTER, ENTER, *b'games')
        page = self.press(b, ENTER, wait=2000000)
        self.assertEqual(page[0], ' NEW IMAGE' + ' '*24 + 'ERROR')
        self.assertEqual(self.right(page, (2, 5)), ['Name is taken', 'Use another name'])
        self.assertEqual(b.levels[33:], [1, 0])

    def test_new_disk_can_be_selected_in_setup_after_reboot(self):
        b = self.boot()
        self.run_command(b, 'SMARTIO NEW WORK.IMG 32')
        self.assertEqual((b.hard_mode, b.hard_name), (0, b''))
        b.tx.clear()
        b.words.clear()
        b.type_keys(b'REBOOT\r')
        b.run_until(b'8088 ROM monitor ready')
        b.advance(900000)
        self.assertIn('F2 or DEL', b.tft()[23])
        b.navigate([0x13])
        b.navigate([DOWN, DOWN, ENTER])
        b.navigate([ENTER])
        self.assertIn('► WORK.IMG', b.tft()[2])
        b.navigate([ENTER])
        self.assertEqual((b.hard_mode, b.hard_name), (2, b'WORK.IMG'))
        b.navigate([ESC])
        b.restart()
        b.type_keys(b' ')
        b.run_until(PROMPT, 220)
        self.assertEqual(b.cpu.mem_read(0x475, 1), b'\1')
        self.assertIn(b'C: WORK.IMG          Read / write\r\n', self.run_command(b, 'SMARTIO STATUS'))

    def test_menu_cancels_a_new_image(self):
        b = self.boot()
        self.menu(b)
        self.press(b, DOWN, DOWN, ENTER, DOWN, DOWN, ENTER, *b'work', wait=2000000)
        b.type_keys([ENTER])
        for _ in range(100):
            b.advance(50000)
            if b.levels[-1:] == [9]:
                break
        page = b.tft()
        self.assertEqual(page[0], ' NEW IMAGE' + ' '*25 + 'BUSY')
        self.assertEqual(page[3], ' Floppy 1.44 MB')
        self.assertEqual(page[6], ' WORK.IMG')
        self.assertRegex(page[9], '^ █{7,9}░{23,25} +2[1-8]%$')
        self.assertEqual(page[24], ' '*29 + 'Esc Cancel')
        page = self.press(b, *b'x', ESC, wait=9000000)
        top = max(b.levels)
        self.assertLess(top, 20)
        self.assertEqual(b.levels, [*range(1, top + 1), *range(top - 1, -1, -1)])
        self.assertEqual(page[0], ' NEW IMAGE')
        self.assertNotIn(b'WORK.IMG', b.names)
        b.levels.clear()                     # the next attempt runs into a full card
        b.new_statuses = {3: [11]}
        page = self.press(b, ENTER, *b'work', ENTER, wait=3000000)
        self.assertEqual(b.levels, [1, 2, 3, 2, 1, 0])
        self.assertEqual(self.right(page, (2, 5)), ['Card is full', 'Delete some files'])
        b.names = [b'%d.IMG' % n for n in range(16)]
        page = self.press(b, ENTER, *b'work', ENTER, wait=3000000)
        self.assertEqual(self.right(page, (2, 5)), ['Too many images', 'The list holds 16'])
        self.assertEqual(len(b.levels), 6)
        b.names = [b'MSDOS331.IMG']
        page = self.press(b, ENTER, *b'a:b', ENTER, wait=3000000)
        self.assertEqual(self.right(page, (2, 5)), ['Invalid name', 'Use A-Z and 0-9'])
        # Nothing of the name may reach the next network command.
        b.network = status(1)
        self.press(b, ESC, DOWN, ENTER, ENTER, wait=2000000)
        self.assertEqual(b.actions, [action(1)])

    def test_new_image_commands(self):
        b = self.boot()
        out = self.run_command(b, 'SMARTIO NEW work 360')
        self.assertIn(b'\rCreating WORK.IMG:   0%\rCreating WORK.IMG:   3%', out)
        self.assertIn(b' 96%\rCreating WORK.IMG: 100%\r\nReady. To use it enter SMARTIO B WORK.IMG\r\n', out)
        self.assertEqual(b.new, (360, b'WORK.IMG'))
        self.assertIn(b'WORK.IMG', self.run_command(b, 'SMARTIO B WORK.IMG'))
        self.assertIn(b'File not found', b.command('DIR B:', PROMPT))
        out = self.run_command(b, 'SMARTIO NEW Work.img 1440', code=1)
        self.assertIn(b'Name is taken\r\nUse another name\r\n', out)
        self.assertIn(b'Hard disk created. Select it in BIOS Setup under Drive C.\r\n',
                      self.run_command(b, 'SMARTIO NEW tools 40'))
        self.assertEqual(b.new, (40960, b'TOOLS.IMG'))
        b.levels.clear()
        for bad in ('', ' WORK.IMG', ' 360', ' W.IMG 1.44', ' W.IMG 65536', ' W.IMG 720 /R',
                    ' ABCDEFGHIJKLM 360', ' ABCDEFGHIJKLM.IMG 360', ' W.IMG 1441', ' W.IMG 5120'):
            with self.subTest(command=bad):
                self.assertIn(b'SMARTIO STATUS', self.run_command(b, 'SMARTIO NEW' + bad, code=1))
        self.assertFalse(b.levels)
        for bad in ('W.IMG 257', 'W.IMG 4', 'W.IMG 0', 'W.IMG 361', 'C: 32'):
            with self.subTest(command=bad):
                self.assertIn(b'SMARTIO STATUS', self.run_command(b, 'SMARTIO NEW ' + bad, code=1))
        self.assertEqual(b.levels, [1, 0] * 5)
        b.levels.clear()
        b.tx.clear()
        b.type_keys(b'SMARTIO NEW ABCDEFGHIJKL 720\r')
        b.run_until(b' 12%')
        b.type_keys(key_record(0x2e03))      # Ctrl+C
        b.run_until(PROMPT, 220)
        self.assertIn(b'\r\nCancelled\r\n', b.tx)
        self.assertEqual((b.levels[-1], b.new), (0, (720, b'ABCDEFGHIJKL.IMG')))
        self.assertLess(max(b.levels), 33)
        self.assertIn(VERSION, b.command('VER', PROMPT))

    def test_menu_scans_and_joins(self):
        b = self.boot()
        self.menu(b)
        b.network = HOME
        page = self.press(b, *[DOWN]*3, wait=1500000)
        self.assertEqual(self.right(page, (3, 6, 10, 13)),
                         ['Connected', 'Home Wi-Fi', '192.168.4.20', '-50 dBm'])
        b.networks = [(b'Guest', 0), (b'Z'*32, 1), (b'Bad\x07\xc3', 1)]
        b.network = status(1)
        page = self.press(b, ENTER, ENTER, wait=1500000)
        self.assertEqual(page[0], ' WI-FI' + ' '*29 + 'BUSY')
        self.assertEqual(self.right(page, (3,)), ['Scanning...'])
        self.assertEqual(page[24], ' '*31 + 'Esc Back')
        self.press(b, ENTER)                 # no second scan meanwhile
        self.assertEqual(b.actions, [action(1)])
        b.network = status(4)
        page = self.press(b, wait=1500000)
        self.assertEqual(page[0], ' WI-FI: SELECT NETWORK')
        self.assertEqual(page[2], ' ► Guest')
        self.assertEqual(page[3], '   ' + 'Z'*32 + ' key')
        self.assertEqual(page[4], '   Bad??' + ' '*28 + 'key')
        page = self.press(b, DOWN, ENTER)
        self.assertEqual(page[0], ' WI-FI: PASSWORD')
        self.assertEqual(page[3], ' ' + 'Z'*32)
        page = self.press(b, *b'secret!', ENTER)
        self.assertEqual(page[6], '  *******_')  # too short, nothing sent
        self.assertEqual(len(b.actions), 1)
        b.network = status(2, b'Z'*32)
        page = self.press(b, 8, *b'!1', ENTER, wait=1500000)
        self.assertEqual(b.actions[1:], [action(5, b'Z'*32, b'secret!1')])
        self.assertEqual(self.right(page, (3, 6, 7)), ['Connecting...', 'Z'*18, 'Z'*14])
        self.assertTrue(page[24].endswith('Esc Cancel'))
        memory = bytes(b.cpu.mem_read(0, 0xa0000))
        self.assertNotIn(b'secret!1', memory)
        b.coming.append(status(7, b'Home Wi-Fi'))
        b.network = status(0, b'Home Wi-Fi')
        page = self.press(b, wait=1500000)   # reported once, shown until a key
        self.assertIn('ERROR', page[0])
        self.assertEqual(self.right(page, (2,)), ['Connection failed'])
        page = self.press(b, DOWN)
        self.assertEqual(self.right(page, (3, 6)), ['Disconnected', 'Home Wi-Fi'])

    def test_menu_other_network_forget_and_cancel(self):
        b = self.boot()
        self.menu(b)
        self.press(b, UP, UP, ENTER)
        page = self.press(b, UP, ENTER)
        self.assertEqual(page[0], ' WI-FI: NETWORK NAME')
        self.press(b, *b'My Netz', 8)
        self.press(b, ENTER)
        b.network = status(2, b'My Net')
        self.press(b, ENTER, wait=1500000)   # without a password
        self.assertEqual(b.actions, [action(5, b'My Net')])
        b.network = status(0, b'Home')
        self.press(b, ESC, wait=1500000)     # stops the attempt, stays here
        self.assertEqual(b.actions[1:], [action(3)])
        page = self.press(b, UP, ENTER)
        self.assertEqual(page[0], ' FORGET NETWORK?')
        self.assertEqual(b.colors[:40], b'\x4f'*40)
        self.assertTrue(page[2].startswith(' ► Cancel'))
        self.press(b, ENTER)
        self.assertEqual(len(b.actions), 2)
        self.press(b, ENTER)
        page = self.press(b, DOWN, ENTER)
        self.assertEqual(b.actions[2:], [action(4)])
        self.assertEqual(page[0], ' WI-FI')

    def test_wifi_commands(self):
        b = self.boot()
        b.coming.extend([status(), status(1), status(1), status(4)])
        out = self.run_command(b, 'SMARTIO WIFI SCAN')
        self.assertIn(b'Scanning...\r\nGuest', out)
        self.assertRegex(out, rb'Home Wi-Fi +key\r\n')
        b.coming.extend([status(), status(2), HOME])
        out = self.run_command(b, 'SMARTIO WIFI ON')
        self.assertIn(b'Connected to Home Wi-Fi, 192.168.4.20', out)
        b.coming.extend([status(), status(6)])
        self.assertIn(b'No saved network', self.run_command(b, 'SMARTIO WIFI ON', code=1))
        b.network = status(0, b'Home')
        self.assertIn(b'Disconnected, network Home',
                      self.run_command(b, 'SMARTIO WIFI OFF'))
        self.run_command(b, 'SMARTIO WIFI FORGET')
        self.assertEqual(b.actions, [action(1), action(2), action(2), action(3), action(4)])

        b.actions.clear()
        b.tx.clear()
        b.type_keys(b'SMARTIO WIFI JOIN My Home net \r')
        b.run_until(b'Password (Enter if none): ')
        b.type_keys(b'topsecreT\x08t')
        b.advance(600000)
        b.coming.extend([status(), status(2), status(3, b'My Home net', b'10.0.0.5', b'-61 dBm')])
        b.type_keys(b'\r')
        b.run_until(b'Connected to My Home net, 10.0.0.5, -61 dBm')
        self.assertNotIn(b'topsecre', b.tx)
        self.assertEqual(b.actions, [action(5, b'My Home net', b'topsecret')])
        b.run_until(PROMPT)
        self.assertNotIn(b'topsecret', bytes(b.cpu.mem_read(0, 0xa0000)))

    def update(self, b):
        """Restart into the updater, upload and restart into the normal firmware."""
        for _ in range(40):
            if b.actions:
                break
            b.advance(100000)
        self.assertEqual(b.actions, [action(6)])
        b.online = False
        b.advance(2000000)
        b.tx.clear()
        b.online, b.updater, b.mode, b.next_cmd = True, True, None, 0x60
        for state, ip, text in ((10, b'', b'Starting OTA...'),
                                (11, b'192.168.4.20', b'Ready for upload 192.168.4.20'),
                                (13, b'', b'Writing firmware...'),
                                (15, b'', b'Update complete')):
            b.network = status(state, ip=ip)
            b.run_until(text, 40)
        self.assertNotIn(0xf5, b.strays)     # the module owns the display
        b.network = status()
        b.updater, b.mode = False, None
        b.commands.clear()
        b.run_until(b'8088 ROM monitor ready')
        b.advance(300000)
        self.assertIn('Press any other key to boot', b.tft()[24])
        b.type_keys(b' ')
        b.run_until(b'A>', 220)
        self.assertIn(VERSION, b.tx)
        self.assertIn(0xf5, b.commands)
        self.assertIn(b'B: TEST.IMG', self.run_command(b, 'SMARTIO B'))

    def test_update_from_the_command_line(self):
        b = self.boot()
        b.type_keys(b'SMARTIO OTA\r')
        b.run_until(b'Continue (Y/N)? ')
        b.tx.clear()
        b.type_keys(b'n')
        b.run_until(PROMPT)
        self.assertFalse(b.actions)
        b.type_keys(b'SMARTIO OTA\r')
        b.run_until(b'Continue (Y/N)? ')
        b.type_keys(b'y')
        self.update(b)

    def test_update_from_the_menu(self):
        b = self.boot()
        self.menu(b)
        page = self.press(b, UP, ENTER)
        self.assertEqual(page[0], ' OTA UPDATE?')
        self.assertTrue(page[2].startswith(' ► Cancel'))
        self.assertEqual(b.colors[:40], b'\x4f'*40)
        self.assertEqual(self.right(page, (2, 9)), ['Save your work', 'Keep power on.'])
        page = self.press(b, ENTER)
        self.assertEqual(page[0], ' SMART IO')
        self.assertFalse(b.actions)
        b.type_keys([ENTER, DOWN, ENTER])
        self.update(b)


if __name__ == '__main__':
    unittest.main()
