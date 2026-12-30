"""Run the QuickBASIC disk against the real ROM, DOS and Smart IO wire model."""
import ctypes
import unittest

from unicorn import UC_HOOK_MEM_READ

from test_digger import GraphicsCard
from test_dos_drives import file_bytes
from test_msdos3 import IMAGE, VERSION
from test_smart_keyboard import key_record, modifiers

QB = IMAGE.with_name('qb45.img')


class TextPage:
    """Track the panel independently of the BIOS cursor and UART mirror."""
    def __init__(self):
        self.clear()

    def clear(self):
        self.cells = bytearray(b' ' * 2000)
        self.colors = bytearray([7] * 2000)
        self.x = self.y = 0
        self.attr = 7
        self.corner = 0, 0
        self.cursor = True
        self.holding = False
        self.ignore_clear = False

    def row(self, y):
        return self.cells[80*y:80*y+80]

    def accept(self, op, value):
        if op == 14:
            if value < 40:
                self.x = value
            elif value < 65:
                self.y = value - 40
            elif 128 <= value < 168:
                self.x = value - 88
            elif value == 0x54:
                if self.ignore_clear:
                    self.ignore_clear = False
                else:
                    self.clear()
            elif value == 0x5a:
                self.corner = self.x, self.y
            elif value >= 0xc0:
                self.scroll(value & 31, value >= 0xe0)
            elif value in (0x47, 0x48):
                self.cursor = value == 0x48
            elif value in (0x56, 0x57, 0x58):  # resume, hold, present
                self.holding = value == 0x57
        elif op == 10:
            self.attr = value
        elif op in (8, 12):
            if op == 8 and value in (7, 8, 13):
                if value == 13:
                    self.x = 0
                elif value == 8:
                    self.x = max(0, self.x-1)
                return
            if op == 12 or value != 10:
                at = self.y*80 + self.x
                self.cells[at] = value
                if op == 12:
                    self.colors[at] = self.attr  # teletype keeps the color
                if self.x < 79:
                    self.x += 1
                    return
                if op == 12 and self.y == 24:
                    return  # literal writes never scroll
                self.x = 0
            if self.y < 24:
                self.y += 1
            else:
                fill = self.colors[self.y*80 + self.x]
                self.cells[:] = self.cells[80:] + b' ' * 80
                self.colors[:] = self.colors[80:] + bytes([fill]) * 80

    def scroll(self, lines, down):
        left, top = self.corner
        width, rows = self.x + 1 - left, range(top, self.y + 1)
        for data, blank in ((self.cells, 32), (self.colors, self.attr)):
            old = bytes(data)
            for y in rows:
                source = y - lines if down else y + lines
                data[y*80+left:y*80+left+width] = (
                    old[source*80+left:source*80+left+width] if lines and source in rows
                    else bytes([blank]) * width)


class BasicBoard(GraphicsCard):
    drop_strobe = None
    reject_graphics = 0
    graphics_starts = 0

    def output(self, cpu, port, size, value, user):
        if port == 0xc0 and self.mode == 'video' and self.pending == 0xe4 and value == 0x9e:
            # Mode 13h clears both pixels and DAC. Count only complete
            # frames from this session, even after a lost scanline.
            self.graphics_starts += 1
            self.bursts = 0
            self.frames_seen.clear()
            if self.reject_graphics:
                self.reject_graphics -= 1
                self.pending = None
                self.mode, self.reply, self.stale = None, 0xff, 0
                return
        # Lose one high strobe. The ROM has to time out, then open a
        # fresh F0/F5 session through its ordinary keyboard polls.
        if (self.drop_strobe is not None and port == 0xc0 and self.mode == 'video'
                and value == self.drop_strobe and self.pending is None):
            self.drop_strobe = None
            self.mode, self.reply, self.stale = None, 0xff, 0
            return
        text_word = port == 0xc0 and value >> 4 == 9 and self.pending is not None
        super().output(cpu, port, size, value, user)
        if text_word and self.panel and self.page is None:
            self.panel.accept(*self.words[-1])

    def __init__(self, **options):
        self.panel = None
        super().__init__(**options)
        # LINK's EXEPACK stub relies on 20-bit physical address wraparound.
        self.cpu.mem_map_ptr(0x100000, 65536, 7,
                             ctypes.addressof(ctypes.c_char.from_buffer(self.sram)))
        self.frames_seen = []

    def memory_write(self, cpu, access, address, size, value, user):
        super().memory_write(cpu, access, address & 0xfffff, size, value, user)

    def burst(self, value):
        count = self.bursts
        reply = super().burst(value)
        # The cube sends one DAC update and 112 scanlines per frame.
        if self.bursts != count and self.bursts > 1 and (self.bursts-1) % 112 == 0:
            self.frames_seen.append(bytes(self.page[:64000]))
        return reply


@unittest.skipUnless(IMAGE.exists() and QB.exists(), 'build DOS and QuickBASIC images')
class QuickBasicTest(unittest.TestCase):
    def setUp(self):
        self.board = BasicBoard.boot_game(QB.read_bytes(), writable=True, system=IMAGE)

        self.panel = self.board.panel = TextPage()
        self.saved_vectors = self.vectors()

        def absent(cpu, access, address, size, value, user):
            self.fail(f'read from absent video RAM at {address:x}')

        self.board.cpu.hook_add(UC_HOOK_MEM_READ, absent, begin=0xa0000, end=0xbffff)

    def tearDown(self):
        self.assertEqual(self.board.image, IMAGE.read_bytes())
        self.assertFalse(self.board.absent_accesses)

    def build(self, name):
        output = self.board.command('BUILD ' + name, b'Ready: ' + name.encode() + b'.EXE')
        self.assertIn(b'Compiler Version 4.50', output)
        self.assertIn(b'0 Severe  Error(s)', output)
        self.assertIn(b'Overlay Linker', output)
        self.board.run_until(b'.EXE\r\nB>')
        binary = file_bytes(self.board.image_b, name.ljust(8).encode() + b'EXE')
        self.assertEqual(binary[:2], b'MZ')

    def test_build_and_run_both_examples(self):
        b = self.board
        self.build('BUBBLE')
        b.words.clear()
        b.command('BUBBLE')
        text = bytes(v for op, v in b.words if op == 12)
        self.assertIn(b'Before: 42  7 -3  19  7  0  25  1  13 -8', text)
        self.assertIn(b'After: -8 -3  0  1  7  7  13  19  25  42', text)

        self.build('CUBE')
        b.tx.clear()
        b.keys.extend(b'CUBE\r')
        self.check_cube()
        b.keys.append(32)
        b.run_until(b'\r\nB>')
        self.assertIsNone(b.page)

    def check_cube(self):
        b = self.board
        for _ in range(100):
            b.advance(200000)
            if len(b.frames_seen) >= 2:
                break
        self.assertGreaterEqual(len(b.frames_seen), 2, b.tx[-120:])
        self.assertNotEqual(b.frames_seen[0], b.frames_seen[1])
        for frame in b.frames_seen[:2]:
            self.assertEqual(set(frame), {0, 1, 2, 3})
            for ink in (1, 2, 3):
                self.assertGreater(frame.count(ink), 50)
        self.assertEqual(b.page[64000:64012], bytes([1, 3, 9, 10, 34, 63, 63, 39, 9, 16, 63, 53]))

    def vectors(self):
        return [self.board.cpu.mem_read(n*4, 4)
                for n in (8, 9, 0x10, 0x14, 0x16, 0x1b, 0x33, 0x61)]

    def keys(self, keys, marker, row=24):
        b = self.board
        b.keys.extend(keys)
        for _ in range(150):
            b.advance(200000)
            if not b.keys and not self.panel.holding and marker in self.panel.row(row):
                return
        self.fail((keys, marker, self.panel.row(row), b.tx[-100:]))

    def exit_menu(self):
        self.keys(b'\x1e', b'Display Menu')  # F10
        self.keys(b'f', b'Exit', 8)

    def back_to_dos(self, key=b'x'):
        b = self.board
        b.tx.clear()
        b.keys.extend(key)
        b.run_until(b'\r\nB>')
        self.assertEqual(self.vectors(), self.saved_vectors)
        self.assertIsNone(b.page)
        self.assertFalse(self.panel.holding)
        self.assertTrue(self.panel.cursor)
        self.assertEqual((self.panel.x, self.panel.y), (2, 1))
        self.assertEqual(b.cpu.mem_read(0x449, 3), b'\x03\x50\x00')
        self.assertEqual(b.cpu.mem_read(0x450, 2), b'\x02\x01')
        self.assertEqual(self.panel.cells, b' ' * 80 + b'B>' + b' ' * 1918)
        self.assertEqual(self.panel.colors, bytes([7])*2000)
        self.assertIn(VERSION, b.command('VER'))
        b.command('ECHO TEST')
        rows = [self.panel.row(i).rstrip() for i in range(25)]
        self.assertEqual([r for r in rows if r],
                         [b'B>VER', VERSION, b'B>ECHO TEST', b'TEST', b'B>'])
        self.assertEqual(self.panel.colors, bytes([7])*2000)

    def test_modifiers_select_text_and_open_menus(self):
        b, p = self.board, self.panel

        def selected():
            return [y for y in range(2, 20) if p.colors[y*80+1:y*80+70].count(0x71) == 69]

        def until(keys, ready):
            b.keys.extend(keys)
            for _ in range(80):
                b.advance(200000)
                if not b.keys and not p.holding and ready():
                    return
            self.fail((keys, [p.row(y) for y in range(25)]))

        self.keys(b'QB BUBBLE.BAS\r', b'F5=Run')
        until(modifiers(2) + b'\x06\x06' + modifiers(0), lambda: selected() == [2, 3])
        first = p.row(2)[:70]
        until(modifiers(4, 1) + key_record(0x92e0) + modifiers(0), lambda: True)       # Ctrl+Ins
        until(b'\x05', lambda: not selected())
        until(modifiers(1) + key_record(0x52e0) + modifiers(0),                       # Shift+Ins
              lambda: [p.row(y)[:70] for y in range(2, 6)].count(first) == 2)
        until(modifiers(2) + b'\x06\x11' + modifiers(0),                              # Shift+Del
              lambda: [p.row(y)[:70] for y in range(2, 6)].count(first) == 1)
        until(modifiers(8, 2), lambda: True)                                          # Alt alone
        until(modifiers(0), lambda: 0x0f in p.colors[:80])
        until(b'\x1b', lambda: 0x0f not in p.colors[:80])
        until(modifiers(8, 2) + key_record(0x1f00) + modifiers(0),                    # Alt+S
              lambda: b'Find...' in p.row(2))
        until(b'\x1b\x1b', lambda: b'Find...' not in p.row(2))

    def test_f5_replays_output_and_exit_overwrites_stale_page(self):
        b = self.board
        self.keys(b'QB BUBBLE.BAS\r', b'F5=Run')
        for fault in (0xe5, None):  # lose the first CLS, then run again normally
            self.assertIn(b'Bubble sort.', self.panel.row(2))
            b.drop_strobe = fault
            self.keys(b'\x16', b'Press any key to continue')
            self.assertIsNone(b.drop_strobe)
            self.assertIn(b'Bubble sort', self.panel.row(1))
            self.assertIn(b'Before: 42  7 -3  19  7  0  25  1  13 -8', self.panel.row(2))
            self.assertIn(b'After: -8 -3  0  1  7  7  13  19  25  42', self.panel.row(3))
            self.assertNotIn(b'Immediate', self.panel.cells)
            self.assertEqual(self.panel.colors[3*80], 7)
            self.keys(b' ', b'F5=Run')
            self.assertEqual(self.panel.colors[2*80+25], 0x17)
        self.exit_menu()
        self.panel.ignore_clear = True  # even a positive ACK can leave a stale panel
        self.back_to_dos()
        self.assertFalse(self.panel.ignore_clear)
        # A long listing must scroll the DOS page, including its colors.
        b.command('DIR')
        self.assertIn(b'bytes free', self.panel.row(22))
        self.assertEqual(self.panel.row(23), b' ' * 80)
        self.assertEqual(self.panel.row(24), b'B>' + b' ' * 78)
        self.assertEqual((self.panel.x, self.panel.y), (2, 24))
        self.assertEqual(self.panel.colors, bytes([7]) * 2000)

    def test_startup_refresh_and_exit_after_lost_mode_change(self):
        b = self.board
        b.drop_strobe = 0xc2  # first space of the menu bar
        self.keys(b'QB\r', b'Arrow=Next Item')
        self.assertIsNone(b.drop_strobe)
        self.assertIn(b'File  Edit  View', self.panel.row(0))
        self.assertIn(b'QuickBASIC Version 4.50', self.panel.row(9))
        self.assertIn(b'Immediate', self.panel.row(21))
        self.assertEqual(self.panel.colors[2*80+25], 0x17)
        self.keys(b'\x1b', b'F5=Run')
        b.words.clear()
        self.keys(b'\x1e', b'Display Menu')
        self.assertLess(len(b.words), 200)
        self.assertEqual(b.words.count((14, 0x58)), 1)
        self.panel.clear()  # a second F10 repairs a silent panel reset
        self.keys(b'\x1e', b'Display Menu')
        self.assertIn(b'Untitled', self.panel.row(1))
        self.assertIn(b'Immediate', self.panel.row(21))
        self.assertEqual(self.panel.colors[9*80+25], 0x17)
        self.keys(b'f', b'Exit', 8)
        b.drop_strobe = 0xe5
        self.back_to_dos()
        self.assertIsNone(b.drop_strobe)
        # Re-enter from the same shell after recovery.
        self.keys(b'QB BUBBLE.BAS\r', b'F5=Run')
        self.exit_menu()
        self.back_to_dos()

    def test_menu_navigation_and_scroll_present_only_completed_changes(self):
        b = self.board
        self.keys(b'QB CUBE.BAS\r', b'F5=Run')

        def update(key, marker, limit):
            b.words.clear()
            self.keys(key, marker)
            self.assertLess(len(b.words), limit)
            self.assertEqual(b.words.count((14, 0x57)), 1)
            self.assertEqual(b.words.count((14, 0x58)), 1)
            first = b.words.index((14, 0x57))
            last = b.words.index((14, 0x58))
            self.assertTrue(all(first < i < last for i, (op, _) in enumerate(b.words)
                                if op == 12))

        update(b'\x1e', b'Display Menu', 200)
        update(b'\x06', b'Removes cur', 500)  # Down opens File
        update(b'\x06', b'Loads new', 200)
        self.assertIn(b'Open Program', self.panel.row(3))
        self.assertIn(b'Exit', self.panel.row(8))
        self.assertEqual(self.panel.colors[3*80+4], 7)
        self.keys(b'\x1b', b'F5=Run')
        self.keys(b'\x06' * 19, b'00020:001')
        before = self.panel.row(3)
        update(b'\x06', b'00021:001', 1100)
        self.assertEqual(self.panel.row(2)[1:76], before[1:76])
        self.exit_menu()
        self.back_to_dos()

    TEXT = """COLOR 14, 1
CLS
PRINT "Top line"
FOR I = 1 TO 30
PRINT "Row"; I
NEXT
VIEW PRINT 5 TO 10
COLOR 15, 4
CLS 2
FOR I = 1 TO 9
PRINT "View"; I
NEXT
VIEW PRINT
LOCATE 3, 40
PRINT "Placed"; SCREEN(3, 40); SCREEN(3, 40, 1);
LOCATE 24, 1
INPUT "Name"; N$
PRINT "Hello "; N$
SHELL "VER"
PRINT "Done"
"""

    def check_text_program(self, start, end):
        """Original CLS, colors, scrolling, VIEW PRINT and output of DOS."""
        rows = [b'Row %d' % i for i in range(8, 31)] + [b'Name?', b'']
        rows[4:10] = [b'View %d' % i for i in range(5, 10)] + [b'']
        colors = [bytes([0x1e]) * 80 for _ in range(25)]
        colors[4:10] = [bytes([0x4f]) * 80] * 6
        rows[2] = b'Row 10'.ljust(39) + b'Placed 80  79'
        colors[2] = bytes([0x1e]) * 39 + bytes([0x4f]) * 14 + bytes([0x1e]) * 27
        self.keys(start, b'Name?', 23)
        self.assertEqual([self.panel.row(y).rstrip() for y in range(23)], rows[:23])
        for y in range(23):
            self.assertEqual(self.panel.colors[80*y:80*y+80], colors[y], y)
        self.keys(b'Bob\r', *end)
        shown = [self.panel.row(y).rstrip() for y in range(25)]
        name = shown.index(b'Name? Bob')
        self.assertEqual(shown[name-14:name], rows[9:23])
        self.assertEqual(shown[name+1], b'Hello Bob')
        self.assertLess(name + 1, shown.index(VERSION))
        self.assertLess(shown.index(VERSION), shown.index(b'Done'))
        return bytes(self.panel.cells), bytes(self.panel.colors)

    def test_text_program_in_editor_and_as_exe(self):
        b = self.board
        b.keys.extend(b'COPY CON TEXT.BAS\r' + self.TEXT.replace('\n', '\r').encode() + key_record(0x2c1a) + b'\r')
        b.run_until(b'1 File(s) copied', 300)
        self.keys(b'QB TEXT.BAS\r', b'F5=Run')
        end = b'Press any key to continue', 24
        results = []
        for fault in (None, 0xec):  # then lose the first window call of the run
            b.drop_strobe = fault
            results.append(self.check_text_program(b'\x16', end))
            self.assertIsNone(b.drop_strobe)
            self.keys(b' ', b'F5=Run')
        self.assertEqual(results[0], results[1])
        self.exit_menu()
        self.back_to_dos()
        self.build('TEXT')
        b.tx.clear()
        cells, colors = self.check_text_program(b'TEXT\r', (b'B>', 24))
        # The DOS prompt starts with an empty line, so the page is one row higher.
        self.assertEqual(cells[:22*80], results[0][0][80:23*80])
        self.assertEqual(colors[:22*80], results[0][1][80:23*80])

    def test_text_program_with_shared_runtime(self):
        b = self.board
        b.keys.extend(b'COPY CON TEXT.BAS\r' + self.TEXT.replace('\n', '\r').encode() + key_record(0x2c1a) + b'\r')
        b.run_until(b'1 File(s) copied', 300)
        self.assertIn(b'0 Severe  Error(s)', b.command('BC TEXT.BAS;'))
        b.command('LINK TEXT,,,QB;')
        binary = file_bytes(b.image_b, b'TEXT    EXE')
        self.assertIn(b'BRUN45', binary)
        b.tx.clear()
        self.check_text_program(b'TEXT\r', (b'B>', 24))

    def run_cube_in_editor(self):
        b = self.board
        self.assertIn(b'Smart IO rotating cube', self.panel.row(2))
        b.keys.append(0x16)
        self.check_cube()
        self.keys(b' ', b'Press any key to continue')
        self.assertIsNone(b.page)
        self.keys(b' ', b'F5=Run')
        self.assertIn(b'Smart IO rotating cube', self.panel.row(2))
        self.exit_menu()

    def test_cube_f5_after_lost_scanline_and_exit_after_lost_blank_fill(self):
        b = self.board
        self.keys(b'QB CUBE.BAS\r', b'F5=Run')
        b.drop_strobe = 0xb4  # lose a row starting in the 4000h..4FFFh range
        self.run_cube_in_editor()
        self.assertIsNone(b.drop_strobe)
        self.assertEqual(b.graphics_starts, 2)
        b.drop_strobe = 0xc2
        self.back_to_dos()
        self.assertIsNone(b.drop_strobe)

    def test_cube_f5_from_file_open(self):
        # The library must be loaded before the IDE knows the file name.
        self.keys(b'QB\r', b'Arrow=Next Item')
        self.keys(b'\x1b', b'F5=Run')
        self.keys(b'\x1e', b'Display Menu')
        self.keys(b'f', b'Open', 3)
        self.keys(b'o', b'Open Program', 2)
        # The footer reappears while the source is still being loaded.
        self.keys(b'CUBE.BAS\r', b'Smart IO rotating cube', 2)
        self.run_cube_in_editor()
        self.back_to_dos()

    def test_cube_f5_with_explicit_library(self):
        self.keys(b'QB /L QB.QLB CUBE.BAS\r', b'F5=Run')
        self.run_cube_in_editor()
        self.back_to_dos()

    def test_cube_recovers_graphics_and_ignores_a_second_f5(self):
        b = self.board
        self.keys(b'QB CUBE.BAS\r', b'F5=Run')
        b.reject_graphics = 1
        b.drop_strobe = 0xbf  # first burst to FA00h (palette)
        b.keys.append(0x16)
        self.check_cube()
        self.assertEqual(b.graphics_starts, 3)
        self.assertIsNone(b.drop_strobe)
        b.keys.append(0x16)
        for _ in range(100):
            b.advance(200000)
            if len(b.frames_seen) >= 5:
                break
        self.assertGreaterEqual(len(b.frames_seen), 5)
        self.assertIsNotNone(b.page)
        self.keys(b' ', b'Press any key to continue')
        self.keys(b' ', b'F5=Run')
        self.exit_menu()
        self.back_to_dos()

    def test_cube_falls_back_to_text_when_graphics_stays_unavailable(self):
        b = self.board
        self.keys(b'QB CUBE.BAS\r', b'F5=Run')
        b.reject_graphics = 4
        self.keys(b'\x16', b'Cube in text mode', 0)
        for _ in range(100):
            b.advance(200000)
            if all(self.panel.cells.count(ch) >= 8 for ch in b'#*+'):
                break
        self.assertIn(b'failed at mode 13h', self.panel.row(0))
        self.assertEqual(b.graphics_starts, 4)
        self.assertIsNone(b.page)
        for ch in b'#*+':
            self.assertGreaterEqual(self.panel.cells.count(ch), 8)
        self.keys(b' ', b'Press any key to continue')
        self.keys(b' ', b'F5=Run')
        self.exit_menu()
        self.back_to_dos()

    def test_cancel_exit_and_discard_unsaved_program(self):
        self.keys(b'QB\r', b'Arrow=Next Item')
        self.keys(b'\x1b', b'F5=Run')
        self.keys(b'PRINT 1\r', b'00002:001')
        self.exit_menu()
        self.keys(b'x', b'Save them now?', 11)
        self.keys(b'\x1b', b'F5=Run')
        self.assertIn(b'PRINT 1', self.panel.row(2))
        self.exit_menu()
        self.keys(b'x', b'Save them now?', 11)
        self.back_to_dos(b'n')
