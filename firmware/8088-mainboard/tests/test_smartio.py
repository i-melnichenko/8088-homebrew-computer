"""SMARTIO.COM under MS-DOS 3.31: drive B, Wi-Fi and the module update."""
from collections import deque
import unittest

from test_dos_drives import double_density, file_bytes
from test_msdos3 import IMAGE, VERSION
from test_network import NetworkBoard, status
from test_sd_boot import KeyboardIRQ, UTC_CLOCK, pc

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
        super().__init__(**options)

    @property
    def network(self):
        return self.coming.popleft() if self.coming else self.lasting

    @network.setter
    def network(self, value):
        self.lasting = value

    def configure(self):
        before = self.saved[1][1]
        result = super().configure()
        after = self.saved[1][1]
        if after != before:
            self.disks[before] = bytes(self.image_b)
            self.image_b[:] = self.disks.get(after, bytes(1474560))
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
    def boot(self, b=(2, b'TEST.IMG')):
        system = IMAGE.read_bytes()
        board = ModuleBoard(image=system, saved=[(1, b'OLD.IMG'), b])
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
        self.assertIn(b'B: TEST.IMG          Read / write\r\n', out)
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
        self.assertIn(b'Image is in use\r\nDrive A holds it', out)
        self.assertEqual(b.saved[1], (2, b'ABC.IMG'))
        self.assertIn(b'B: -', self.run_command(b, 'SMARTIO B /E'))
        self.assertEqual(b.saved, [(1, b'OLD.IMG'), (0, b'')])
        b.error = 1
        self.assertIn(b'SD card not ready', self.run_command(b, 'SMARTIO LIST', code=1))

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
        self.assertTrue(page[2].startswith(' ► Drive B'))
        self.assertEqual(self.right(page, (2, 3, 5, 6)),
                         ['Image', 'TEST.IMG', 'Access', 'Read / write'])
        self.assertEqual(page[24], ' Enter Open' + ' '*20 + 'Esc Exit')
        self.press(b, ENTER)
        page = self.press(b, ENTER)
        self.assertEqual(page[0], ' DRIVE B: SELECT IMAGE')
        self.assertEqual(page[2], '   OLD.IMG' + ' '*22 + 'drive A')
        self.assertEqual(page[3], ' ► TEST.IMG' + ' '*21 + 'drive B')
        self.assertEqual(b.colors[3*40:4*40], b'\x1f'*40)
        page = self.press(b, UP, ENTER)      # the image in A stays there
        self.assertEqual(page[0], ' DRIVE B' + ' '*26 + 'ERROR')
        self.assertEqual(self.right(page, (2, 4, 5)),
                         ['Image is in use', 'What to do:', 'Drive A holds it'])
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

    def test_menu_scans_and_joins(self):
        b = self.boot()
        self.menu(b)
        b.network = HOME
        page = self.press(b, DOWN, wait=1500000)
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
        self.press(b, DOWN, ENTER)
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
        self.assertIn('Press any other key to boot drive A', b.tft()[24])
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
