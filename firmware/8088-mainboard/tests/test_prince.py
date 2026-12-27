"""Boot the user's DOS edition through the actual ROM and Smart IO latches."""
import random
import struct
import unittest
from unicorn import (Uc, UC_ARCH_X86, UC_MODE_16, UC_HOOK_CODE, UC_HOOK_INTR,
                     UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE)
from unicorn.x86_const import (
    UC_X86_REG_AX, UC_X86_REG_BP, UC_X86_REG_BX, UC_X86_REG_CS, UC_X86_REG_CX, UC_X86_REG_DI,
    UC_X86_REG_DS, UC_X86_REG_DX, UC_X86_REG_EFLAGS, UC_X86_REG_ES, UC_X86_REG_IP, UC_X86_REG_SI,
    UC_X86_REG_SP, UC_X86_REG_SS,
)

from test_digger import GameCard, without_interlace
from test_smart_keyboard import modifiers
from test_msdos3 import IMAGE, VERSION
from test_pc import ROOT, first_sector, root_entry

POP = IMAGE.with_name('pop.img')


@unittest.skipUnless(IMAGE.exists() and POP.exists(), 'build with make msdos3 pop')
class PrinceTest(unittest.TestCase):
    def vectors(self):
        return [self.board.cpu.mem_read(n*4, 4)
                for n in (0, 8, 9, 0x10, 0x16, 0x1c, 0x23, 0x24, 0x64)]

    def wait_for(self, condition, limit=180, step=200000):
        for _ in range(limit):
            self.board.advance(step)
            if condition():
                return
        self.fail((self.board.frames, len(self.board.words), self.board.tx[-120:]))

    def title(self, command=b'prince', bright=9500000, unused=None):
        """Start the game and wait for its title. Return the vectors from before."""
        self.board = board = GameCard.boot_game(POP.read_bytes(), system=IMAGE)
        before = self.vectors()
        board.tx.clear()
        board.keys.extend(command + b'\r')
        self.wait_for(lambda: board.page and board.frames >= 5
                      and sum(board.page[:64000]) > bright)
        # The cache or the CGA code has replaced the sound drivers.
        module = struct.unpack('<HH', self.vectors()[-1])[1]*16 - 0xcc80

        def sound(cpu, address, size, user):
            self.fail(f'sound driver called at {address - module:x}')

        cache = (DirectPrinceTest.UNPACKER, DirectPrinceTest.GAP_HEADER + 16)
        for begin, end in unused or [cache]:
            board.cpu.hook_add(UC_HOOK_CODE, sound, begin=module + begin, end=module + end - 1)
        board.cpu.ctl_flush_tb()
        return before

    def test_exit_when_the_display_stays_away(self):
        before = self.title(b'prince adlib')                # a switch without effect
        self.wait_for(lambda: self.board.rect, 4000, 37)    # in the middle of a packet
        self.board.online = False
        self.board.tx.clear()
        self.board.run_until(b'\r\nB>', 200)
        self.assertEqual(self.vectors(), before)
        self.assertEqual(self.board.cpu.mem_read(0x449, 1), b'\x03')
        self.board.online = True
        self.board.advance(500000)
        self.assertIn(VERSION, self.board.command('ver'))

    def test_level_one_from_sd_and_exit(self):
        image = POP.read_bytes()
        self.assertIn(b'CONFIG  DAT', image[ROOT])
        self.assertIn(b'PRINCE OF PERSIA  V1.3', image)
        before = self.title()
        board, cpu, wait_for = self.board, self.board.cpu, self.wait_for

        def absent(cpu, access, address, size, value, user):
            self.fail(f'read from unpopulated video memory at {address:x}')

        # Board.memory_write already rejects all writes above conventional RAM.
        cpu.hook_add(UC_HOOK_MEM_READ, absent, begin=0xa0000, end=0xbffff)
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
        # He is there for three frames only.
        wait_for(lambda: white(59) > 65 and white(28) < 35, 400, 20000)
        self.assertGreater(board.rects, 100)
        self.assertEqual(board.bursts, 0)
        board.held = 0

        # A lost link ends mode 13h and the module drops its page. The game
        # keeps running and sends all of its RAM copy once the module is back.
        copies = []

        def same():
            ram = bytes(cpu.mem_read(0, 0xa0000))
            copies[:] = [ram.find(bytes(board.page))]
            return copies[0] >= 0

        wait_for(same, step=20000)
        board.online = False
        wait_for(lambda: cpu.mem_read(0x449, 1) == b'\x03', 40)
        board.advance(1000000)
        self.assertEqual(cpu.mem_read(0x449, 1), b'\x03')
        board.online = True
        wait_for(lambda: board.page and any(board.page), 40)
        self.assertEqual(cpu.mem_read(0x449, 1), b'\x13')
        screen = copies[0]
        wait_for(lambda: cpu.mem_read(screen, 0xfd00) == board.page, step=20000)
        self.assertNotIn(b'B>', board.tx)
        # He has fallen behind a pillar by now. The keys still move him.
        board.held = 1
        board.keys.append(10)
        wait_for(lambda: board.page[:64000].count(127) > 100, 40)
        board.held = 0

        board.keys.append(0x1e)  # F10
        board.run_until(b'\r\nB>', 100)
        self.assertIsNone(board.page)
        self.assertEqual(cpu.mem_read(0x449, 1), b'\x03')
        self.assertEqual(self.vectors(), before)
        self.assertFalse(any(op in (4, 7) for op, _ in board.requests))
        board.tx.clear()
        board.keys.extend(b'ver\r')
        board.run_until(VERSION)

    def test_level_one_in_cga(self):
        before = self.title(b'prince cga', 1000000, CgaPrinceTest.UNUSED)
        board, cpu, wait_for = self.board, self.board.cpu, self.wait_for
        module = struct.unpack('<HH', self.vectors()[-1])[1]*16 - 0xcc80
        offset, segment = struct.unpack('<HH', cpu.mem_read(module + 0xf1a5, 4))
        screen = segment*16 + offset

        def picture():
            return without_interlace(board.page)

        def same():
            return board.page and cpu.mem_read(screen, 16000) == picture()

        def absent(cpu, access, address, size, value, user):
            self.fail(f'read from unpopulated video memory at {address:x}')

        cpu.hook_add(UC_HOOK_MEM_READ, absent, begin=0xa0000, end=0xbffff)
        self.assertEqual(cpu.mem_read(0x449, 1), b'\4')
        self.assertEqual(cpu.mem_read(0x466, 1), b'\x30')
        board.keys.append(13)
        wait_for(lambda: pixels(picture()).count(0) > 45000)

        # His outfit is the only white between the pillars.
        def white(left):
            page = pixels(picture())
            return sum(page[y*320+left:y*320+left+20].count(3) for y in range(90, 116))

        wait_for(lambda: board.frames > 36 and white(28) > 80)
        wait_for(same, step=20000)
        still = white(59)
        board.held = 1
        board.keys.append(10)
        wait_for(lambda: white(59) > still + 50 and white(28) < 35, 400, 20000)
        board.held = 0

        # The module reports Shift as a modifier here, not among the held keys.
        action = module + 0x1ba30 + 0x299e + 0x2a       # in the game's table of keys
        for flags in (2, 0, 1, 0):
            board.keys.extend(modifiers(flags))
            wait_for(lambda: cpu.mem_read(action, 1)[0] == bool(flags), 40, 20000)

        board.online = False
        wait_for(lambda: cpu.mem_read(0x449, 1) == b'\x03', 40)
        board.advance(1000000)
        board.online = True
        wait_for(lambda: board.page and any(board.page), 40)
        self.assertEqual(cpu.mem_read(0x449, 1), b'\4')
        wait_for(same, step=20000)
        self.assertNotIn(b'B>', board.tx)

        board.keys.append(0x1e)  # F10
        board.run_until(b'\r\nB>', 100)
        self.assertIsNone(board.page)
        self.assertEqual(cpu.mem_read(0x449, 1), b'\x03')
        self.assertEqual(self.vectors(), before)
        board.tx.clear()
        board.keys.extend(b'ver\r')
        board.run_until(VERSION)


def pixels(data):
    """Four pixels of two bits in each byte, the leftmost one in the high bits."""
    return bytes(byte >> shift & 3 for byte in data for shift in (6, 4, 2, 0))


def packed(row):
    """The reverse, for a multiple of four pixels."""
    return bytes(a << 6 | b << 4 | c << 2 | d for a, b, c, d in zip(*(row[n::4] for n in range(4))))


class Picture:
    """A 4-bit image packed as literals, and what the loader makes of it."""
    def __init__(self, rnd, height, width, columns=False, runs=False, density=.5):
        self.height, self.width = height, width
        if density is None:                             # every other pixel
            rows = [[x % 2 * 9 for x in range(width)] for _ in range(height)]
        else:
            rows = [[rnd.randrange(1, 16) if rnd.random() < density else 0 for _ in range(width)]
                    for _ in range(height)]
        # The unused half of the last byte of an odd row can be anything.
        data = [bytes(a << 4 | b for a, b in zip(row[::2], row[1::2] + [rnd.randrange(16)])) for row in rows]
        data = bytes(byte for line in (zip(*data) if columns or runs else data) for byte in line)
        if runs:                                        # run lengths, always by columns
            body = b''.join(bytes([len(data[i:i+100]) - 1]) + data[i:i+100] for i in range(0, len(data), 100))
        else:
            body = b''.join(b'\xff' + data[i:i+8] for i in range(0, len(data), 8))
        self.packed = struct.pack('<HHH', height, width, 0xb200 if runs else 0xb400 if columns else 0xb300) + body
        self.rows = [bytes(0x30 | pixel if pixel else 0 for pixel in row) for row in rows]
        self.plain = b''.join(self.rows)
        self.turned = [row[::-1] for row in self.rows]
        self.mirrored = b''.join(self.turned)


class DirectPrinceTest(unittest.TestCase):
    """Call single routines of the game after the adapter has reserved its memory."""
    LIB, DATA, BUFFER, BLOCK, SOURCES = 0x14c8, 0x3000, 0x5000, 0x6000, 0x7000
    UNPACKER, GAP_HEADER = 0x17cd0, 0x1ad80             # in the load module
    UNPACKED, SCRATCH_SIZE = 0x7be, 3584
    GAME_MEMORY, SPARE = 286752, 39616                  # what DOS 3.31 has free, in two parts
    POLL = 0xcc91                                       # its keyboard poll, in the load module
    GUARD = b'\xe7' * 256
    VIDEO_MODE = 0x17f0                                 # call for the number of the video driver
    SWITCHES = {'mcga': 0x3ee, 'vga': 0x3f3, 'tga': 0x3f7, 'ega': 0x3fb, 'cga': 0x3ff,
                'hga': 0x403, 'herc': 0x407}            # what follows PRINCE, in DATA
    switch, config = None, 5                            # that, and the driver in CONFIG.DAT

    def start(self, spare=SPARE):
        """Leave that many bytes for the part of the cache that comes from DOS."""
        image = POP.read_bytes()
        entry = root_entry(image, b'PRINCE  EXE')
        start = first_sector(image, entry) * 512
        exe = image[start:start + struct.unpack_from('<I', image, entry + 28)[0]][0x940:]
        self.spare, self.rnd, self.reserved, self.files = spare, random.Random(1), [], []
        self.cpu = cpu = Uc(UC_ARCH_X86, UC_MODE_16)
        cpu.mem_map(0, 0x100000)
        cpu.mem_write(self.LIB*16 - 0xcc80, exe)
        # Fixed results in place of the C heap: farmalloc, its free, realloc,
        # and the near heap that holds the history of the game's unpacker.
        for offset, code in ((0x1591b, b'\xb8\0\1\xba' + struct.pack('<H', self.BUFFER) + b'\xcb'),
                             (0x158da, b'\xcb'), (0x17afe, b'\xb8\1\0\xcb'),
                             (0x15ad0, b'\xb8\0\xe0\xcb'), (0x15aac, b'\xcb')):
            cpu.mem_write(self.LIB*16 - 0xcc80 + offset, code)
        cpu.mem_write(self.DATA*16 + 0x3135, b'\5')      # VGA
        cpu.mem_write(self.DATA*16 + 0x100, struct.pack('<H', 1 << 3))
        for address in (self.BLOCK*16 - 256, self.BLOCK*16 + max(spare, 0)):
            cpu.mem_write(address, self.GUARD)
        cpu.hook_add(UC_HOOK_INTR, self.interrupt)
        allocate, = struct.unpack_from('<H', exe, 0xc)  # the code after the cache table
        self.module = self.LIB*16 - 0xcc80
        # The code of the adapter starts there and ends with the tables of the cache.
        self.code = (self.LIB*16 + allocate, self.module + exe.index(bytes(1536), allocate + 0xcc80))
        self.end = self.module + len(exe)
        # AX is not 0 if (switch) follows PRINCE: mov bx, sp / mov ax, [ss:bx+4] / sub ax, switch /
        # cmp ax, 1 / sbb ax, ax / retf 2
        cpu.mem_write(self.LIB*16 + 0xe52, b'\x8b\xdc\x36\x8b\x47\x04\x2d' + struct.pack(
            '<H', self.SWITCHES.get(self.switch, 1)) + b'\x3d\1\0\x19\xc0\xca\2\0')
        self.call(allocate + 0xcc80, [0], stop=0xfff0)
        self.intact = self.fixed_memory()
        self.seen = set()
        unpacker = self.module + self.UNPACKER
        first, gap, block = unpacker + self.SCRATCH_SIZE, self.module + self.GAP_HEADER, self.BLOCK*16
        for kind, begin, end in (('unpacked', unpacker + self.UNPACKED, first),
                                 ('low', first, gap), ('high', block, block + spare)):
            if begin < end:
                cpu.hook_add(UC_HOOK_MEM_WRITE, lambda *_, kind=kind: self.seen.add(kind), begin=begin, end=end - 1)

    def interrupt(self, cpu, number, user):
        ax, flags = cpu.reg_read(UC_X86_REG_AX), cpu.reg_read(UC_X86_REG_EFLAGS) & ~0x41
        if number == 0x21 and ax >> 8 in (0x3d, 0x3e, 0x3f):
            self.files.append(ax >> 8)
            data = cpu.reg_read(UC_X86_REG_DS)*16 + cpu.reg_read(UC_X86_REG_DX)
            if ax >> 8 == 0x3d:
                self.assertEqual((ax, data), (0x3d00, self.DATA*16 + 0x7b))
                ax, flags = (2, flags | 1) if self.config is None else (5, flags)
            else:
                self.assertEqual(cpu.reg_read(UC_X86_REG_BX), 5)
                if ax >> 8 == 0x3f:
                    self.assertEqual(cpu.reg_read(UC_X86_REG_CX), 2)
                    cpu.mem_write(data, struct.pack('<H', self.config))
        elif number == 0x21:
            self.assertEqual(ax >> 8, 0x48)
            size = cpu.reg_read(UC_X86_REG_BX) * 16
            if size == 0xffff0:                         # how much is there?
                cpu.reg_write(UC_X86_REG_BX, (self.GAME_MEMORY + self.spare) // 16)
                ax, flags = 8, flags | 1
            else:
                self.reserved.append(size)
                ax = self.BLOCK if len(self.reserved) == 2 else 0x9000
        else:                                           # no key, nothing held
            self.assertEqual(number, 0x16)
            ax, flags = 0, flags | (0x40 if ax >> 8 == 1 else 0)
        cpu.reg_write(UC_X86_REG_AX, ax)
        cpu.reg_write(UC_X86_REG_EFLAGS, flags)

    def call(self, offset, words, stop=None, back=(LIB, 0xfff0)):
        """Far call that returns to back, or ends at an address of the adapter."""
        cpu, sp = self.cpu, 0xf000 - 2*len(words) - 4
        cpu.mem_write(self.DATA*16 + sp, struct.pack(f'<{len(words) + 2}H', back[1], back[0], *reversed(words)))
        segment, end = (self.LIB, stop) if stop else back
        saved = {UC_X86_REG_SI: 0x1111, UC_X86_REG_DI: 0x2222, UC_X86_REG_BP: 0x3333, UC_X86_REG_DS: self.DATA}
        for register, value in (*saved.items(), (UC_X86_REG_CS, self.LIB), (UC_X86_REG_SS, self.DATA),
                                (UC_X86_REG_ES, 0x2000), (UC_X86_REG_SP, sp), (UC_X86_REG_EFLAGS, 2)):
            cpu.reg_write(register, value)
        cpu.emu_start(self.LIB*16 + offset - 0xcc80, segment*16 + end, count=20000000)
        self.assertEqual(cpu.reg_read(UC_X86_REG_IP), end)
        if not stop:
            self.assertEqual({r: cpu.reg_read(r) for r in saved}, saved)

    def fixed_memory(self):
        """The code, the unpacker's table and what surrounds the two parts of the cache."""
        block, end = self.BLOCK * 16, self.BLOCK * 16 + max(self.spare, 0)
        return [bytes(self.cpu.mem_read(first, last - first)) for first, last in (
            self.code, (self.module + 0x129de, self.module + self.UNPACKER + self.UNPACKED),
            (self.module + self.GAP_HEADER, self.end), (block - 256, block), (end, end + 256))]

    def check_memory(self):
        self.assertTrue(self.fixed_memory() == self.intact)


@unittest.skipUnless(POP.exists(), 'build with make pop')
class CachePrinceTest(DirectPrinceTest):
    """Load, mirror, draw and free images made here as the game does, and compare its screen."""
    LOAD, MIRROR, FREE = 0x14e36, 0xefbe, 0x158da       # in the load module
    DRAW, DRAW_MODE = 0xeef0, 0x13004                   # leave out color 0, or as the mode says
    LOAD_FIGURE, FREE_FIGURE = 0xb5ae, 0xb724           # calls in the function that draws the figures
    PREPARE, TABLE, FIGURE = 0x4dd4, 0x4538, 219        # its call, the prince's images
    SCREEN, PORT, ROWS = 0x4000, 0x8000, 0x8100         # the last two in DATA
    TRANSPARENT, OR, XOR = 0x10, 2, 3

    def start(self, spare=DirectPrinceTest.SPARE):
        super().start(spare)
        module = self.module
        self.load_figure, self.free_figure = (struct.unpack('<BHH', self.cpu.mem_read(module + call, 5))[1] + 0xcc80
                                              for call in (self.LOAD_FIGURE, self.FREE_FIGURE))
        self.prepare = struct.unpack('<H', self.cpu.mem_read(module + self.PREPARE, 2))[0] + 0xcc80
        self.screen = bytearray(self.rnd.randbytes(64000))
        self.cpu.mem_write(self.SCREEN*16 - 256, self.GUARD + self.screen + self.GUARD)
        self.cpu.mem_write(self.DATA*16 + self.ROWS, struct.pack('<200H', *range(0, 64000, 320)))
        self.cpu.mem_write(self.DATA*16 + 0x3124, struct.pack('<H', self.PORT))
        load = module + self.LOAD
        self.cpu.hook_add(UC_HOOK_CODE, lambda *_: self.seen.add('loaded'), begin=load, end=load)
        self.clip()
        self.room()

    def clip(self, visible=(0, 0, 200, 320)):
        """The part of the screen to draw on: top, left, bottom, right."""
        self.visible = visible
        words = [0, self.SCREEN, 0, 0, 200, 320, 320, 0, self.ROWS, 0, 0, 0, 0, *visible]
        self.cpu.mem_write(self.DATA*16 + self.PORT, struct.pack('<17H', *words))

    def room(self, offset=0x100):
        """Where the next buffer of the C heap is, or 0 if there is no memory."""
        self.buffer, segment = offset, self.BUFFER if offset else 0
        self.cpu.mem_write(self.LIB*16 - 0xcc80 + 0x1591b,
                           b'\xb8' + struct.pack('<HBH', offset, 0xba, segment) + b'\xcb')
        self.cpu.ctl_flush_tb()

    def place(self, slot, picture):
        """Every source has the same offset, so that only the segments differ."""
        self.cpu.mem_write((self.SOURCES + slot*0x80)*16 + 0x10, picture.packed)

    def pictures(self, count, height=30, width=30):
        pictures = [Picture(self.rnd, height, width, n & 1, n % 5 == 2) for n in range(count)]
        for slot, picture in enumerate(pictures):
            self.place(slot, picture)
        return pictures

    def draw(self, image, rows, x, y, mode=TRANSPARENT):
        """Draw an image at a far pointer. The rows are what it has to look like."""
        if mode == self.TRANSPARENT:
            self.call(self.DRAW, [*image, x & 0xffff, y & 0xffff])
        else:
            self.call(self.DRAW_MODE, [*image, x & 0xffff, y & 0xffff, mode])
        top, left, bottom, right = self.visible
        for v in range(max(y, top), min(y + len(rows), bottom)):
            for u in range(max(x, left), min(x + len(rows[0]), right)):
                pixel, at = rows[v - y][u - x], v*320 + u
                if mode == self.XOR:
                    self.screen[at] ^= pixel
                elif mode == self.OR:
                    self.screen[at] |= pixel
                elif pixel:
                    self.screen[at] = pixel
        same = self.cpu.mem_read(self.SCREEN*16 - 256, 64512) == self.GUARD + self.screen + self.GUARD
        self.assertTrue(same, (len(rows), len(rows[0]), x, y, mode, self.visible))

    def header(self, image):
        return struct.unpack('<HHH', self.cpu.mem_read(image[0]*16 + image[1], 6))

    def mirror(self, image, picture):
        self.call(self.MIRROR, [image[0], image[1] + 6, picture.height, picture.width, 0, 0])

    def figure(self, slot, picture, turned, x=100, y=60, mode=TRANSPARENT):
        """One figure as the game draws it, with its orientation and mode in the frame of the caller.
        Return if it had to be unpacked, and if the game got a buffer of its own."""
        cpu, frame = self.cpu, self.DATA*16 + 0x3333    # BP in call
        cpu.mem_write(frame - 0x12, struct.pack('<H', turned << 15))
        cpu.mem_write(frame - 0x0a, struct.pack('<H', mode))
        cpu.mem_write(self.BUFFER*16 + self.buffer + 6 + len(picture.plain), b'\xcc'*16)
        self.seen.clear()
        self.call(self.load_figure, [self.SOURCES + slot*0x80, 0x10, 0x100])
        image = cpu.reg_read(UC_X86_REG_DX), cpu.reg_read(UC_X86_REG_AX)
        height, width, stride = self.header(image)
        self.assertEqual((height, width, stride & 0x7fff), (picture.height, picture.width, picture.width))
        own = image == (self.BUFFER, self.buffer)
        # Run lengths go through the game's own loader. So does an image for another mode.
        unpacked = 'unpacked' in self.seen or mode == self.TRANSPARENT and 'loaded' in self.seen
        cpu.mem_write(image[0]*16 + image[1] + 5, bytes([stride >> 8 & 0x7f]))
        self.assertLessEqual(stride >> 15, turned)
        if turned and not stride >> 15:                 # the game mirrors it itself
            self.mirror(image, picture)
        if own:
            pixels = picture.mirrored if turned else picture.plain
            self.assertEqual(cpu.mem_read(image[0]*16 + image[1] + 6, len(pixels) + 16), pixels + b'\xcc'*16)
        self.draw(image, picture.turned if turned else picture.rows, x, y, mode)
        self.call(self.free_figure, [*image])
        return unpacked, own

    def load(self, slot, picture):
        """An image that the game keeps in its heap."""
        self.call(self.LOAD, [self.SOURCES + slot*0x80, 0x10, 0x100])
        image = self.BUFFER, self.buffer
        self.assertEqual(self.header(image), (picture.height, picture.width, picture.width))
        self.assertEqual(self.cpu.mem_read(self.BUFFER*16 + self.buffer + 6, len(picture.plain)), picture.plain)
        return image

    def test_figures_of_every_size(self):
        code = self.LIB*16 - 0xcc80                     # what the adapter relies on
        self.start()
        self.assertEqual(self.cpu.mem_read(code + 0xb5b1, 2), struct.pack('<H', 0xcc8))
        self.assertEqual(self.cpu.mem_read(code + 0xb631, 4), b'\x83\x7e\xee\0')
        sizes = [(width, 2 + width % 7) for width in range(1, 70)] + [
            (1, 1), (57, 1), (7, 199), (8, 200), (33, 40), (64, 45), (159, 9), (160, 9), (161, 9), (300, 7)]
        for width, height in sizes:
            for kind in range(3):                       # rows, columns, run lengths by columns
                with self.subTest(width=width, height=height, kind=kind):
                    self.start()
                    for density in (.5, .97, 0):        # runs of a few pixels, whole rows, nothing at all
                        picture = Picture(self.rnd, height, width, kind == 1, kind == 2, density)
                        self.place(0, picture)
                        for again in range(2):
                            for turned in (0, 1):
                                unpacked, own = self.figure(0, picture, turned, y=0)
                                self.assertEqual(own, width > 160)
                                self.assertEqual(unpacked, own or not again and not turned)
                    self.check_memory()

    def test_clipped_figures_and_images(self):
        self.start()
        rnd = self.rnd
        for turn in range(400):
            height, width = rnd.randint(1, 40), rnd.randint(1, 50)
            picture = Picture(rnd, height, width, turn & 1, density=rnd.choice((.3, .8, 1)))
            self.place(0, picture)
            image = self.load(0, picture)
            for _ in range(4):
                top, left = rnd.randint(0, 150), rnd.randint(0, 250)
                self.clip((top, left, rnd.randint(top + 1, 200), rnd.randint(left + 1, 320)))
                x, y = rnd.randint(left - 45, left + 80), rnd.randint(top - 35, top + 60)
                self.figure(0, picture, rnd.randrange(2), max(x, 0), max(y, 0))
                self.draw(image, picture.rows, max(x, 0), max(y, 0), rnd.choice((self.TRANSPARENT, self.OR)))
            self.clip()
        self.check_memory()

    def test_replaced_and_repeated_figures(self):
        self.start()
        for size in ((30, 30), (8, 8)):
            pictures = self.pictures(20, *size)
            for slot, picture in enumerate(pictures):
                self.assertEqual(self.figure(slot, picture, 0), (True, False))
            for slot, picture in enumerate(pictures):
                for turned in (1, 0, 1):
                    self.assertEqual(self.figure(slot, picture, turned), (False, False))
            for slot in (0, 1, 2, 19):
                old = pictures[slot]
                for current in (Picture(self.rnd, *size, slot & 1), old):
                    self.place(slot, current)
                    self.assertEqual(self.figure(slot, current, 1), (True, False))
                    self.assertEqual(self.figure(slot, current, 0), (False, False))
        self.check_memory()

    def test_images_in_the_heap(self):
        """They are mirrored in place now and then, and replaced by others at the same address."""
        self.start()
        rnd = self.rnd
        for turn in range(60):
            height, width = rnd.randint(1, 63), rnd.randint(1, 60)
            picture = Picture(rnd, height, width, turn & 1, turn % 7 == 3, rnd.choice((.5, .9)))
            self.place(0, picture)
            image, rows = self.load(0, picture), (picture.rows, picture.turned)
            for turned in (0, 0, 1, 1, 0, 1):
                if rows[0] is not (picture.rows, picture.turned)[turned]:
                    self.mirror(image, picture)
                    rows = rows[::-1]
                    pixels = self.cpu.mem_read(image[0]*16 + image[1] + 6, len(picture.plain))
                    self.assertEqual(pixels, b''.join(rows[0]))
                x, y = rnd.randint(0, 320 - width), rnd.randint(0, 200 - height)
                for mode in (self.TRANSPARENT, self.OR, 0x40 + 6, self.TRANSPARENT):
                    if mode != 0x46:
                        self.draw(image, rows[0], x, y, mode)
        self.check_memory()

    def test_shadow_of_the_prince(self):
        """Other modes need the pixels, in a buffer that has another image each time."""
        self.start()
        pictures = self.pictures(12, 40, 21)
        for turn in range(100):
            slot, turned = self.rnd.randrange(12), self.rnd.randrange(2)
            for mode in (self.OR, self.XOR):
                self.assertTrue(self.figure(slot, pictures[slot], turned, 50 + turn, 20 + turn//2, mode)[1])
            self.assertFalse(self.figure(slot, pictures[slot], turned, 50 + turn, 100)[1])
        self.check_memory()

    def test_images_that_do_not_fit(self):
        self.start()
        dense = Picture(self.rnd, 63, 96, density=None)     # every other pixel, 5 bytes for each
        pictures = self.pictures(100)
        self.place(110, dense)                          # larger than a slot
        for slot, picture in enumerate(pictures):       # now there is only as much room as needed
            self.figure(slot, picture, 0)
        for turned in (0, 1, 0):
            self.assertEqual(self.figure(110, dense, turned), (True, True))
            self.figure(99, pictures[99], turned)
        self.assertEqual(self.figure(99, pictures[99], 0), (False, False))
        self.check_memory()

    def test_frequent_images_stay_in_a_full_cache(self):
        self.start()
        pictures = self.pictures(200, 30, 30)
        for slot in range(200):
            self.figure(slot, pictures[slot], slot & 1)
            if slot >= 10:
                for often in range(10):
                    self.assertEqual(self.figure(often, pictures[often], slot & 1), (False, False), (slot, often))
        self.check_memory()
        self.start()                                    # out of entries before memory
        pictures = self.pictures(200, 4, 4)
        for turn in range(2):
            for slot, picture in enumerate(pictures):
                self.figure(slot, picture, turn)
                self.assertEqual(self.figure(slot, picture, turn), (False, False))
        self.check_memory()

    def test_random_play_with_all_sizes_of_the_cache(self):
        # All that the game leaves, one paragraph, nothing, and less than the game needs.
        for spare, least in ((self.SPARE, 200), (4096, 90), (16, 60), (0, 60), (-16, 60)):
            with self.subTest(spare=spare):
                self.start(spare)
                self.assertEqual(self.reserved, [0xfd00, spare] if spare > 0 else [0xfd00])
                parts = set()
                rnd = self.rnd
                fresh = lambda: Picture(rnd, rnd.randrange(1, 46), rnd.randrange(1, 60), rnd.randrange(2),
                                        not rnd.randrange(9), rnd.choice((.3, .6, .9, 1)))
                pictures, heap, hits = [fresh() for _ in range(130)], {}, 0
                for slot, picture in enumerate(pictures):
                    self.place(slot, picture)
                for step in range(1200):
                    slot = (step//50*7 + rnd.randrange(40)) % len(pictures)
                    if not rnd.randrange(50):
                        pictures[slot] = fresh()
                        self.place(slot, pictures[slot])
                    picture, x, y = pictures[slot], rnd.randrange(260), rnd.randrange(150)
                    self.clip((0, 0, 200, 320) if rnd.randrange(4) else (20, 30, 120, 200))
                    if rnd.randrange(3):
                        self.room()
                        mode = rnd.choice((self.TRANSPARENT,)*6 + (self.OR, self.XOR))
                        unpacked, _ = self.figure(slot, picture, rnd.randrange(2), x, y, mode)
                        hits += mode == self.TRANSPARENT and not unpacked
                        parts |= self.seen & {'low', 'high'}
                        continue
                    place = 0x1000 * rnd.randint(1, 12)     # one of the images in the heap
                    if place not in heap or not rnd.randrange(8):
                        self.room(place)
                        heap[place] = [self.load(slot, picture), picture, 0]
                    image, picture, turned = heap[place]
                    if not rnd.randrange(3):
                        self.mirror(image, picture)
                        heap[place][2] = turned = not turned
                    self.draw(image, picture.turned if turned else picture.rows, x, y,
                              rnd.choice((self.TRANSPARENT, self.OR)))
                self.assertGreater(hits, least)
                self.assertEqual(parts, {'low', 'high'} if spare > 0 else {'low'})
                self.check_memory()

    def test_mirroring_in_place(self):
        self.start()
        cpu, first = self.cpu, self.BUFFER*16 + 0x107
        for width in (*range(1, 76), 100, 131, 320):
            for height in (1, 2, 21):
                with self.subTest(width=width, height=height):
                    rows = [self.rnd.randbytes(width) for _ in range(height)]
                    plain, mirrored = b''.join(rows), b''.join(row[::-1] for row in rows)
                    cpu.mem_write(first - 16, b'\xcc'*16 + plain + b'\xdd'*16)
                    for pixels in (mirrored, plain, mirrored):
                        self.call(self.MIRROR, [self.BUFFER, 0x107, height, width, 0, 0])
                        self.assertEqual(cpu.mem_read(first - 16, len(plain) + 32),
                                         b'\xcc'*16 + pixels + b'\xdd'*16)

    def prince(self, pictures):
        """Make them the prince's images, in the table that the game keeps near its variables."""
        table = struct.pack('<HHH', len(pictures), 0, 0)
        table += b''.join(struct.pack('<HH', 0x10, self.SOURCES + slot*0x80) for slot in range(len(pictures)))
        self.cpu.mem_write(self.DATA*16 + self.TABLE, struct.pack('<H', 0x9000))
        self.cpu.mem_write(self.DATA*16 + 0x9000, table)
        self.cpu.mem_write(self.DATA*16 + 0x4e5e, struct.pack('<H', 0x100))

    def test_images_are_prepared_for_every_level(self):
        self.start()
        for _ in range(2):                              # the next level brings other images
            pictures = self.pictures(self.FIGURE, 20, 20)
            self.prince(pictures)
            for again in range(2):
                self.seen.clear()
                self.call(self.prepare, [0, 0])
                self.assertEqual(bool({'unpacked', 'loaded'} & self.seen), not again)
            ready = {*range(15), *range(44, 52)}        # stand, run, turn
            for slot in ready:
                self.assertEqual(self.figure(slot, pictures[slot], slot & 1), (False, False))
            for slot, picture in enumerate(pictures):   # far more than there is room for
                self.figure(slot, picture, slot & 1)
            self.check_memory()

    def test_preparing_without_images_or_memory(self):
        for case in ('few images', 'no memory'):
            with self.subTest(case=case):
                self.start()
                pictures = self.pictures(60)
                self.prince(pictures[:20] if case == 'few images' else pictures)
                if case == 'no memory':                 # stops at the first image that needs a buffer
                    self.room(0)
                self.cpu.mem_write(self.BUFFER*16, bytes(4096))
                self.call(self.prepare, [0, 0])
                self.room()
                self.intact = self.fixed_memory()
                # Images 14, 0 and 1 come first. The next one needs the unpacker of the game.
                ready = {'few images': {*range(15)}, 'no memory': {14, 0, 1}}[case]
                self.assertEqual(any(self.cpu.mem_read(self.BUFFER*16, 4096)), case == 'few images')
                self.assertEqual({slot for slot, picture in enumerate(pictures)
                                  if not self.figure(slot, picture, 0)[0]}, ready)
                self.assertEqual(self.figure(59, pictures[59], 1), (False, False))
                self.check_memory()


@unittest.skipUnless(POP.exists(), 'build with make pop')
class CopyPrinceTest(DirectPrinceTest):
    """Call the game's routine that copies an area from one bitmap to another."""
    COPY = 0x12a80                                      # in the load module
    SCREEN, OTHER, PORTS = 0x9000, 0x4000, 0x8000       # PORTS and row tables in DATA

    def start(self):
        super().start()
        self.page, self.sent, self.refuse = bytearray(0xfd00), [], False
        self.fill(self.OTHER, 0x10000)
        self.fill(self.SCREEN, 64000)
        self.page[:64000] = self.read(self.SCREEN, 64000)

    def read(self, segment, size):
        return bytes(self.cpu.mem_read(segment * 16, size))

    def fill(self, segment, size):
        self.cpu.mem_write(segment * 16, self.rnd.randbytes(size))

    def interrupt(self, cpu, number, user):
        ax = cpu.reg_read(UC_X86_REG_AX)
        if number != 0x10:
            return super().interrupt(cpu, number, user)
        if ax >> 8 == 0x0f:                             # still in mode 13h
            return cpu.reg_write(UC_X86_REG_AX, 0x2813)
        self.assertEqual(ax >> 8, 0x81)
        width, rows, stride, source, target, segment = (cpu.reg_read(r) for r in (
            UC_X86_REG_CX, UC_X86_REG_BX, UC_X86_REG_DI, UC_X86_REG_SI, UC_X86_REG_DX, UC_X86_REG_DS))
        self.assertEqual((segment, stride, source), (self.SCREEN, 320, target))
        self.assertTrue(1 <= width <= 320 and 1 <= rows <= 200)
        self.sent.append((target, width, rows))
        flags = cpu.reg_read(UC_X86_REG_EFLAGS) & ~1
        if not self.refuse:
            for at in range(target, target + rows*320, 320):
                self.page[at:at+width] = cpu.mem_read(segment*16 + at, width)
        cpu.reg_write(UC_X86_REG_EFLAGS, flags | self.refuse)

    def port(self, number, segment, stride, rows, bounds=None, visible=None):
        """A bitmap as the game describes it. Rows are found through a table."""
        at, table = self.PORTS + number*0x40, self.PORTS + 0x100 + number*0x200
        whole = (0, 0, rows, stride)
        words = [0, segment, *(bounds or whole), stride, 0, table, 0, 0, 0, 0, *(visible or whole)]
        self.cpu.mem_write(self.DATA*16 + at, struct.pack('<17H', *words))
        self.cpu.mem_write(self.DATA*16 + table, struct.pack(f'<{rows}H', *(y*stride for y in range(rows))))
        return at

    def copy(self, source, target, area, place):
        """Areas are top, left, bottom, right."""
        at = self.PORTS + 0xc0
        self.cpu.mem_write(self.DATA*16 + at, struct.pack('<8h', *area, *place))
        self.cpu.mem_write(self.DATA*16 + 0x3124, struct.pack('<H', target))
        self.sent.clear()
        self.call(self.COPY, [target, source, self.DATA, at + 8, self.DATA, at, 0])

    def change(self, address, stride, height, width, kind):
        """Give the source a chosen difference from the display."""
        rnd, spots = self.rnd, []
        if kind == 'spot':
            spots = [(rnd.randrange(height), rnd.randrange(width))]
        elif kind == 'corner':
            spots = [(rnd.choice((0, height-1)), rnd.choice((0, width-1)))]
        elif kind == 'block':
            top, left = rnd.randrange(height), rnd.randrange(width)
            bottom, right = rnd.randint(top, height-1), rnd.randint(left, width-1)
            spots = [(y, x) for y in range(top, bottom+1) for x in range(left, right+1)]
        elif kind == 'spots':
            spots = [(rnd.randrange(height), rnd.randrange(width)) for _ in range(rnd.randint(2, 9))]
        for y, x in spots:
            at = address + y*stride + x
            self.cpu.mem_write(at, bytes([self.cpu.mem_read(at, 1)[0] ^ rnd.randint(1, 255)]))

    def expected(self, old, new, top, left):
        """The only transfer allowed between two pictures of an area given as rows."""
        rows = [y for y, (a, b) in enumerate(zip(old, new)) if a != b]
        if not rows:
            return []
        first, count, width = rows[0], rows[-1] - rows[0] + 1, len(new[0])
        before = after = 0
        if width >= 16 and count >= 6:                  # four pixels at a time
            changed = [[x for x in range(width) if old[y][x] != new[y][x]] for y in rows]
            before = min(line[0] for line in changed) // 4 * 4
            after = (width - 1 - max(line[-1] for line in changed)) // 4 * 4
        return [((top + first)*320 + left + before, width - before - after, count)]

    def test_changes_reach_the_display_in_the_smallest_area(self):
        self.start()
        rnd, kinds = self.rnd, ('none', 'spot', 'corner', 'block', 'block', 'spots', 'all')
        screen = self.port(0, self.SCREEN, 320, 200)
        narrowed = 0
        for turn in range(2100):
            kind = kinds[turn % len(kinds)]
            stride = rnd.choice((320, 320, 320, 321, 97, 64))
            width = min(stride, rnd.choice((1, 2, 3, 5, 15, 16, 17, 24, 37, 64, 97, rnd.randint(1, 320))))
            height = min(64000 // stride, 200, rnd.choice((1, 2, 5, 6, 7, 8, 9, 16, 23, 40, rnd.randint(1, 120))))
            source = self.port(1, self.OTHER, stride, min(200, 64000 // stride))
            y, x = rnd.randint(0, min(200, 64000 // stride) - height), rnd.randint(0, stride - width)
            top, left = rnd.randint(0, 200 - height), rnd.randint(0, 320 - width)
            first = self.OTHER*16 + y*stride + x
            if kind != 'all':
                for row in range(height):
                    self.cpu.mem_write(first + row*stride, bytes(self.page[(top+row)*320+left:][:width]))
                self.change(first, stride, height, width, kind)
            area = [bytes(self.cpu.mem_read(first + row*stride, width)) for row in range(height)]
            old = [bytes(self.page[(top+row)*320+left:][:width]) for row in range(height)]
            wanted = bytearray(self.page)
            for row in range(height):
                wanted[(top+row)*320+left:(top+row)*320+left+width] = area[row]
            before = self.read(self.OTHER, 0x10000)
            self.copy(source, screen, (y, x, y+height, x+width), (top, left, top+height, left+width))
            with self.subTest(turn=turn, kind=kind, height=height, width=width, stride=stride):
                self.assertTrue(self.read(self.SCREEN, 64000) == wanted[:64000], 'RAM copy')
                self.assertTrue(self.page == wanted, 'display')
                self.assertTrue(self.read(self.OTHER, 0x10000) == before, 'source')
                self.assertEqual(self.sent, self.expected(old, area, top, left))
            narrowed += bool(self.sent) and self.sent[0][1] < width
        self.assertGreater(narrowed, 100)
        self.check_memory()

    def test_clipped_copies(self):
        self.start()
        rnd = self.rnd
        source = self.port(1, self.OTHER, 320, 200)
        for turn in range(200):
            bounds = (rnd.randint(0, 60), rnd.randint(0, 90), rnd.randint(70, 200), rnd.randint(100, 320))
            # The part the game lets through counts from the corner of the bounds.
            visible = (rnd.randint(0, 20), rnd.randint(0, 30), rnd.randint(40, 200), rnd.randint(50, 320))
            screen = self.port(0, self.SCREEN, 320, 200, bounds, visible)
            height, width = rnd.randint(1, 90), rnd.randint(1, 130)
            top, left = rnd.randint(-40, 190), rnd.randint(-60, 310)
            y, x = rnd.randint(0, 200 - height), rnd.randint(0, 320 - width)
            picture, wanted = self.read(self.OTHER, 64000), bytearray(self.page)
            for r in range(height):
                for c in range(width):
                    v, u = top + r - bounds[0], left + c - bounds[1]
                    if (max(0, visible[0]) <= v < min(bounds[2] - bounds[0], visible[2])
                            and max(0, visible[1]) <= u < min(bounds[3] - bounds[1], visible[3])):
                        wanted[v*320 + u] = picture[(y+r)*320 + x+c]
            self.copy(source, screen, (y, x, y+height, x+width), (top, left, top+height, left+width))
            with self.subTest(turn=turn, bounds=bounds, top=top, left=left, height=height, width=width):
                self.assertTrue(self.read(self.SCREEN, 64000) == wanted[:64000], 'RAM copy')
                self.assertTrue(self.page == wanted, 'display')
        self.check_memory()

    def test_overlapping_and_hidden_copies(self):
        self.start()
        rnd = self.rnd
        for turn in range(240):
            segment = (self.SCREEN, self.OTHER)[turn & 1]
            port = self.port(0, segment, 320, 200)
            height, width = rnd.randint(1, 60), rnd.randint(1, 90)
            y, x = rnd.randint(8, 130), rnd.randint(8, 220)
            top, left = y + rnd.randint(-8, 8), x + rnd.randint(-8, 8)
            if turn % 3 == 0:                           # mostly alike
                self.cpu.mem_write(segment*16, bytes(64000))
                self.cpu.mem_write(segment*16 + (y+height//2)*320 + x + width//2, b'\x55')
                if segment == self.SCREEN:
                    self.page[:64000] = bytes(64000)
                    self.page[(y+height//2)*320 + x + width//2] = 0x55
            before = self.read(segment, 64000)
            wanted = bytearray(before)
            for r in range(height):
                wanted[(top+r)*320+left:(top+r)*320+left+width] = before[(y+r)*320+x:(y+r)*320+x+width]
            page = bytes(self.page)
            self.copy(port, port, (y, x, y+height, x+width), (top, left, top+height, left+width))
            with self.subTest(turn=turn, y=y, x=x, top=top, left=left, height=height, width=width):
                self.assertTrue(self.read(segment, 64000) == wanted)
                if segment == self.SCREEN:
                    self.assertTrue(self.page[:64000] == wanted)
                else:
                    self.assertEqual((self.sent, self.page), ([], page))
        self.check_memory()

    def test_copies_after_a_refused_transfer(self):
        self.start()
        source, screen = self.port(1, self.OTHER, 320, 200), self.port(0, self.SCREEN, 320, 200)
        self.refuse = True
        self.copy(source, screen, (0, 0, 30, 64), (10, 20, 40, 84))
        self.assertEqual(len(self.sent), 1)
        for n in range(20):                             # only the RAM copy follows
            self.change(self.OTHER*16, 320, 100, 200, 'block')
            self.copy(source, screen, (0, 0, 100, 200), (n, n, n+100, n+200))
            self.assertEqual(self.sent, [])
        self.assertFalse(self.page[:64000] == self.read(self.SCREEN, 64000))
        self.refuse = False
        self.call(self.POLL, [])
        self.assertIn((0, 320, 200), self.sent)
        self.assertTrue(self.page == self.read(self.SCREEN, 0xfd00))
        self.cpu.mem_write(self.OTHER*16, self.read(self.SCREEN, 64000))
        self.change(self.OTHER*16 + 50*320 + 40, 320, 1, 1, 'spot')
        self.copy(source, screen, (0, 0, 200, 320), (0, 0, 200, 320))
        self.assertEqual(self.sent, [(50*320, 320, 1)])
        self.assertTrue(self.page == self.read(self.SCREEN, 0xfd00))
        self.check_memory()


@unittest.skipUnless(POP.exists(), 'build with make pop')
class VideoModePrinceTest(DirectPrinceTest):
    """The adapter reserves memory for the mode that the game will start in."""
    def test_switch_and_config(self):
        cga, vga = [CgaPrinceTest.MEMORY], [64768, self.SPARE]
        cases = [(None, 5, 5), (None, 1, 1), (None, 2, 5), (None, None, 5)]
        cases += [(name, config, 1 if name == 'cga' else 5) for name in self.SWITCHES for config in (1, 5, None)]
        for self.switch, self.config, driver in cases:
            with self.subTest(switch=self.switch, config=self.config):
                self.start()
                self.assertEqual(self.reserved, cga if driver == 1 else vga)
                if self.switch:
                    self.assertEqual(self.files, [])    # as a switch comes first
                else:
                    self.assertEqual(self.files, [0x3d] if self.config is None else [0x3d, 0x3f, 0x3e])
                offset, = struct.unpack('<H', self.cpu.mem_read(self.module + self.VIDEO_MODE, 2))
                self.call(offset + 0xcc80, [0])
                self.assertEqual(self.cpu.reg_read(UC_X86_REG_AX), driver)


@unittest.skipUnless(POP.exists(), 'build with make pop')
class CgaPrinceTest(CopyPrinceTest):
    """Call the routines of the CGA driver, which draw two bits per pixel in a linear RAM copy."""
    COPY, DRAW, DRAW_MODE, MIRROR = 0xf1c5, 0xce9e, 0xfcd3, 0xf048  # in the load module
    DRIVER = 0xf1a5
    CODE = 0x188ee, 0x19592                             # in place of the sound drivers
    UNUSED = [(DirectPrinceTest.UNPACKER, CODE[0]), (CODE[1], DirectPrinceTest.GAP_HEADER + 16)]
    MEMORY = 16000 + 2560                               # screen, buffer
    IMAGE, REVERSED = 0x5000, 0x2cea                    # segment, table in DATA
    COPY_MODE, OR, MASK = 0, 2, 9
    switch = 'cga'

    def start(self):
        DirectPrinceTest.start(self)
        self.page, self.sent, self.refuse = bytearray(0xfd00), [], False
        offset, segment = struct.unpack('<HH', self.cpu.mem_read(self.module + self.DRIVER, 4))
        self.assertEqual((offset, segment), (0, self.SCREEN))
        self.first = segment*16
        self.cpu.mem_write(self.DATA*16 + self.REVERSED, bytes(packed(pixels([n])[::-1])[0] for n in range(256)))
        self.cpu.mem_write(self.first + 16000 + 2560, self.GUARD)
        self.cpu.mem_write(self.first, self.rnd.randbytes(16000))
        self.page[:64000] = self.screen()
        self.call(self.POLL, [])
        self.assertEqual(self.sent, [])
        self.clip()

    def fixed_memory(self):
        return [bytes(self.cpu.mem_read(start, end - start)) for start, end in (
            self.code, (self.module + 0x129de, self.module + self.CODE[0]),
            (self.module + self.CODE[1], self.end))]

    def check_memory(self):
        super().check_memory()
        self.assertEqual(self.cpu.mem_read(self.first + 16000 + 2560, 256), self.GUARD)

    def screen(self):
        return pixels(self.cpu.mem_read(self.first, 16000))

    def interrupt(self, cpu, number, user):
        ax = cpu.reg_read(UC_X86_REG_AX)
        if number == 0x10 and ax >> 8 == 0x0f:          # still in mode 4
            return cpu.reg_write(UC_X86_REG_AX, 0x2804)
        if number != 0x10 or ax >> 8 != 0x81:
            return super().interrupt(cpu, number, user)
        width, rows, stride, source, target, segment = (cpu.reg_read(r) for r in (
            UC_X86_REG_CX, UC_X86_REG_BX, UC_X86_REG_DI, UC_X86_REG_SI, UC_X86_REG_DX, UC_X86_REG_DS))
        self.assertEqual((segment, stride, source), (self.SCREEN, 80, target))
        self.assertTrue(1 <= width <= 80 - target % 80 and 1 <= rows <= 200 - target // 80)
        self.sent.append((target, width, rows))
        if not self.refuse:
            for at in range(target, target + rows*80, 80):
                self.page[at*4:(at + width)*4] = pixels(cpu.mem_read(segment*16 + at, width))
        cpu.reg_write(UC_X86_REG_EFLAGS, cpu.reg_read(UC_X86_REG_EFLAGS) & ~1 | self.refuse)

    def cga_port(self, number, at, rows=200, stride=80, visible=None):
        """A bitmap at a linear address, or the screen. Bounds and visible part are in pixels."""
        whole = (0, 0, rows, stride*4)
        port = self.port(number, 0, 1, 1)
        table = self.PORTS + 0x100 + number*0x200
        self.cpu.mem_write(self.DATA*16 + port, struct.pack(
            '<17H', at & 15, at >> 4, *whole, stride, 0, table, 0, 0, 0, 0, *(visible or whole)))
        self.cpu.mem_write(self.DATA*16 + table, struct.pack(f'<{rows}H', *(y*stride for y in range(rows))))
        return port

    def clip(self, visible=(0, 0, 200, 320)):
        self.visible = visible
        port = self.cga_port(0, self.SCREEN*16, visible=visible)
        self.cpu.mem_write(self.DATA*16 + 0x3124, struct.pack('<H', port))
        return port

    def image(self, height, width, density=.6):
        """Rows of pixels, stored where the game would have loaded them."""
        rnd = self.rnd
        rows = [bytes(rnd.randint(1, 3) if rnd.random() < density else 0 for _ in range(width))
                for _ in range(height)]
        data = b''.join(packed(row + bytes(-width % 4)) for row in rows)
        self.cpu.mem_write(self.IMAGE*16 + 0x10, struct.pack('<3H', height, width, (width + 3)//4) + data)
        return rows

    def compare(self, wanted, *place):
        self.assertTrue(self.screen() == bytes(wanted), ('RAM copy', *place))
        self.assertTrue(self.page[:64000] == wanted, ('display', *place))

    def expected_image(self, rows, x, y, combine):
        wanted = bytearray(self.page[:64000])
        top, left, bottom, right = self.visible
        for v in range(max(y, top), min(y + len(rows), bottom)):
            for u in range(max(x, left), min(x + len(rows[0]), right)):
                wanted[v*320 + u] = combine(wanted[v*320 + u], rows[v - y][u - x])
        return wanted

    def test_figures(self):
        self.start()
        rnd = self.rnd
        for turn in range(900):
            if turn % 3 == 2:
                self.clip((rnd.randint(0, 60), rnd.randint(0, 130), rnd.randint(100, 200), rnd.randint(170, 320)))
            else:
                self.clip()
            height, width = rnd.randint(1, 50), rnd.choice((1, 2, 3, 4, 5, 8, 9, rnd.randint(1, 60), rnd.randint(1, 130)))
            y, x = rnd.randint(-20, 190), rnd.randint(-30, 310)
            rows = self.image(height, width, rnd.choice((.05, .5, .95)))
            wanted = self.expected_image(rows, x, y, lambda old, new: new or old)
            self.call(self.DRAW, [self.IMAGE, 0x10, x & 0xffff, y & 0xffff])
            self.compare(wanted, turn, height, width, x, y, self.visible)
        self.check_memory()

    def test_images_in_all_modes(self):
        self.start()
        rnd = self.rnd
        modes = {self.COPY_MODE: lambda old, new: new, self.OR: lambda old, new: old | new,
                 self.MASK: lambda old, new: 0 if new else old}
        for turn in range(900):
            self.clip((rnd.randint(0, 60), rnd.randint(0, 130), rnd.randint(100, 200), rnd.randint(170, 320))
                      if turn % 5 == 4 else (0, 0, 200, 320))
            mode = rnd.choice(list(modes))
            height, width = rnd.randint(1, 63), rnd.choice((8, 32, 32, rnd.randint(1, 80)))
            y, x = rnd.randint(-20, 190), rnd.randint(-30, 310)
            if turn & 1:
                x &= ~3                                 # as nearly all tiles
            rows = self.image(height, width)
            wanted = self.expected_image(rows, x, y, modes[mode])
            self.call(self.DRAW_MODE, [self.IMAGE, 0x10, x & 0xffff, y & 0xffff, mode])
            self.compare(wanted, turn, mode, height, width, x, y, self.visible)
        self.check_memory()

    def test_mirroring_in_place(self):
        self.start()
        for width in (*range(1, 41), 79, 80, 97):
            rows = self.image(9, width)
            stride = (width + 3)//4
            self.call(self.MIRROR, [self.IMAGE, 0x16, 9, stride, -width % 4 * 2, 0])
            data = pixels(self.cpu.mem_read(self.IMAGE*16 + 0x16, 9*stride))
            self.assertEqual([data[n*stride*4:][:width] for n in range(9)], [row[::-1] for row in rows], width)
        self.check_memory()

    def test_changed_rows_reach_the_display(self):
        self.start()
        rnd, other = self.rnd, self.OTHER*16
        trimmed = 0
        for turn in range(1200):
            stride = rnd.choice((80, 80, 81, 33))
            source = self.cga_port(1, other, stride=stride)
            aligned = turn % 4 != 3
            height = rnd.choice((1, 2, 7, 8, 9, 17, rnd.randint(1, 120)))
            width = min(stride*4 - 8, rnd.choice((1, 2, 3, 4, 5, 8, 12, 32, 33, rnd.randint(1, 312))))
            y, x = rnd.randint(0, 200 - height), rnd.randint(0, stride*4 - width)
            top, left = rnd.randint(0, 200 - height), rnd.randint(0, 320 - width)
            if aligned:                                 # both start at the same pixel of a byte
                left = min(left & ~3 | x & 3, (320 - width) & ~3 | x & 3)
                left -= 4 * (left + width > 320)
                if left < 0:
                    x, left = x & ~3, 0
            picture = bytearray(pixels(rnd.randbytes(stride*200)))
            if turn % 5:                                # mostly alike
                for row in range(height):
                    picture[(y+row)*stride*4 + x:(y+row)*stride*4 + x + width] = self.page[(top+row)*320 + left:][:width]
                for _ in range(rnd.randrange(4)):
                    at = (y + rnd.randrange(height))*stride*4 + x + rnd.randrange(width)
                    picture[at] ^= rnd.randint(1, 3)
            self.cpu.mem_write(other, packed(picture))
            wanted = bytearray(self.page[:64000])
            for row in range(height):
                wanted[(top+row)*320 + left:(top+row)*320 + left + width] = picture[(y+row)*stride*4 + x:][:width]
            changed = [n for n in range(64000) if wanted[n] != self.page[n]] if aligned else None
            self.copy(source, self.PORTS, (y, x, y+height, x+width), (top, left, top+height, left+width))
            place = turn, height, width, stride, x, y, left, top
            self.compare(wanted, *place)
            self.assertTrue(self.cpu.mem_read(other, stride*200) == packed(picture), place)
            first, last = left // 4, (left + width - 1) // 4
            whole = left % 4 == 0 and (left + width) % 4 == 0
            if aligned and (whole or (last - first + 1)*height <= 2560):
                if not changed:
                    self.assertEqual(self.sent, [], place)
                    continue
                top, bottom = changed[0] // 320, changed[-1] // 320
                self.assertEqual(self.sent, [(top*80 + first, last - first + 1, bottom - top + 1)], place)
                trimmed += bottom - top + 1 < height
        self.assertGreater(trimmed, 100)
        self.check_memory()

    def test_overlapping_and_hidden_copies(self):
        self.start()
        rnd, other = self.rnd, self.OTHER*16
        self.cpu.mem_write(other, rnd.randbytes(16000))
        hidden = self.cga_port(1, other)
        for turn in range(300):
            port, at = ((self.PORTS, self.first), (hidden, other))[turn & 1]
            height, width = rnd.randint(1, 60), rnd.randint(5, 90)
            y, x = rnd.randint(8, 130), rnd.randint(8, 220)
            # The original mixes up pixels with other distances, or if a row is in one byte.
            top, left = y + rnd.randint(-8, 8), x + rnd.choice((0, 4, -4, 8, -8))
            before = pixels(self.cpu.mem_read(at, 16000))
            wanted, page = bytearray(before), bytes(self.page)
            for r in range(height):
                wanted[(top+r)*320 + left:(top+r)*320 + left + width] = before[(y+r)*320 + x:(y+r)*320 + x + width]
            self.copy(port, port, (y, x, y+height, x+width), (top, left, top+height, left+width))
            with self.subTest(turn=turn, y=y, x=x, top=top, left=left, height=height, width=width):
                if port == hidden:
                    self.assertTrue(pixels(self.cpu.mem_read(at, 16000)) == wanted)
                    self.assertEqual((self.sent, self.page), ([], page))
                else:
                    self.compare(wanted)
        self.check_memory()

    def test_copies_after_a_refused_transfer(self):
        self.start()
        source = self.cga_port(1, self.OTHER*16)
        self.cpu.mem_write(self.OTHER*16, self.rnd.randbytes(16000))
        self.refuse = True
        for n in range(6):                              # only the RAM copy follows
            self.copy(source, self.PORTS, (0, 0, 60, 200), (n*9, n*4, n*9 + 60, n*4 + 200))
            self.assertEqual(len(self.sent), n == 0)
        self.assertFalse(self.page[:64000] == self.screen())
        self.refuse = False
        self.call(self.POLL, [])
        self.assertEqual(self.sent[-1], (0, 80, 200))
        self.compare(self.screen())
        self.sent.clear()
        self.call(self.POLL, [])
        self.assertEqual(self.sent, [])
        self.check_memory()

    # These need the pixels of the VGA driver.
    test_clipped_copies = test_changes_reach_the_display_in_the_smallest_area = None
