"""Exercise both drives through the real DOS shell and ROM."""
import struct
import unittest

from dos_session import IMAGE, VERSION
from test_sd_boot import CardBoard, UTC_CLOCK, pc


def double_density(kb):
    """Blank DOS FAT12 data disk with two sectors per cluster and 112 root entries."""
    media, fat_size = {360: (0xfd, 2), 720: (0xf9, 3)}[kb]
    disk = bytearray(kb * 1024)
    disk[:11] = b'\xeb\x3c\x90MSDOS3.3'
    struct.pack_into('<HBHBHHBHHH', disk, 11, 512, 2, 1, 2, 112, kb*2, media, fat_size, 9, 2)
    for first in (1, 1 + fat_size):
        disk[first*512:first*512+3] = bytes([media, 255, 255])
    return disk


def file_bytes(image, name):
    """Read the on-disk FAT chain without DOS or the BIOS sector cache."""
    entry = pc.root_entry(image, name)
    cluster, size = struct.unpack_from('<HI', image, entry + 26)
    fat = image[512:10*512]
    data = bytearray()
    while len(data) < size:
        if not 2 <= cluster <= 2848:
            raise AssertionError(f'bad cluster {cluster} for {name!r}')
        start = (33 + cluster - 2) * 512
        data.extend(image[start:start+512])
        pair = struct.unpack_from('<H', fat, cluster + cluster//2)[0]
        cluster = pair >> 4 if cluster & 1 else pair & 0xfff
    if cluster < 0xff8:
        raise AssertionError(f'unterminated chain for {name!r}')
    return bytes(data[:size])


@unittest.skipUnless(IMAGE.exists(), 'build DOS with make msdos3')
class DOSDrivesTest(unittest.TestCase):
    def setUp(self):
        self.system = IMAGE.read_bytes()
        self.data = pc.image_builder.build_fat12(self.system[:512], [])

    def boot(self, a, b, access_a=2, access_b=2, clock=None):
        board = CardBoard(image=a, clock=clock, saved=[(access_a, b'OLD.IMG'),
                                          (access_b, b'TEST.IMG' if access_b else b'')])
        board.image_b[:] = b
        board.keys.append(13)
        board.run_until(b'\r\nA>', 220)
        self.assertFalse(board.absent_accesses)
        return board

    def command(self, board, text, prompt=b'\r\nA>', limit=150):
        board.tx.clear()
        board.keys.extend(text.encode() + b'\r')
        board.run_until(prompt, limit)
        return bytes(board.tx)

    def test_double_density_data_disks(self):
        for kb, first_root in [(360, 5), (720, 7)]:
            with self.subTest(kb=kb):
                disk = double_density(kb)
                b = self.boot(self.system, disk)
                self.assertIn(b'1 File(s) copied', self.command(b, 'COPY HELLO.TXT B:'))
                self.assertEqual(len(b.image_b), len(disk))
                self.assertEqual(b.image_b[:512], disk[:512])
                root = first_root * 512
                self.assertEqual(b.image_b[root:root+11], b'HELLO   TXT')
                data = root + 7 * 512
                text = file_bytes(self.system, b'HELLO   TXT')
                self.assertEqual(b.image_b[data:data+len(text)], text)
                self.assertIn(text.strip(), self.command(b, 'TYPE B:HELLO.TXT'))

    def test_format_b(self):
        b = self.boot(self.system, b'\x99' * 368640)
        self.command(b, 'FORMAT B:', b'when ready')
        output = self.command(b, '', b'(Y/N)?', limit=1500)
        self.assertIn(b'Format complete', output)
        self.assertIn(b'362496 bytes available on disk', output)
        self.command(b, 'N')
        self.assertEqual(len(b.image_b), 368640)
        self.assertEqual(b.image_b[-512:], b'\xf6' * 512)
        self.assertIn(b'1 File(s) copied', self.command(b, 'COPY HELLO.TXT B:'))
        text = file_bytes(self.system, b'HELLO   TXT')
        self.assertEqual(b.image_b[12*512:12*512+len(text)], text)

    def test_dos_utc_clock_and_fat_timestamp(self):
        b = self.boot(self.system, self.data, clock=UTC_CLOCK)
        self.assertIn(b'Thu  2-29-2024', self.command(b, 'DATE\r'))
        self.assertIn(b'Current time is 12:34:', self.command(b, 'TIME\r'))
        self.command(b, 'ECHO TEST>B:STAMP.TXT')
        entry = pc.root_entry(b.image_b, b'STAMP   TXT')
        time, date = struct.unpack_from('<HH', b.image_b, entry + 22)
        self.assertEqual((date >> 9, date >> 5 & 15, date & 31), (44, 2, 29))
        self.assertEqual((time >> 11, time >> 5 & 63), (12, 34))

    def test_system_file_table_has_room_for_five_files(self):
        program = pc.com("""
            mov cx, 5
        .open:
            mov dx, filename
            mov ax, 3d00h
            int 21h
            jc .done
            loop .open
            mov dx, message
            mov ah, 9
            int 21h
        .done:
            mov ax, 4c00h
            int 21h
        filename: db 'A:HELLO.TXT',0
        message: db 'FIVE OPEN',13,10,'$'
        """)
        disk = pc.image_builder.build_fat12(self.system[:512], [('FILES.COM', program)])
        board = CardBoard.boot_game(disk)
        for _ in range(2):  # DOS should release every handle at process exit.
            self.assertIn(b'FIVE OPEN', board.command('FILES'))

    def test_reload_command_from_a_after_large_program_on_b(self):
        # Use the top 16 KiB of the COM allocation, where DOS keeps the
        # transient shell. A game disk has no copy of COMMAND.COM.
        program = pc.com("""
            mov ax, [2]
            sub ax, 400h
            mov es, ax
            xor ax, ax
            xor di, di
            mov cx, 2000h
            cld
            rep stosw
            mov dx, message
            mov ah, 9
            int 21h
            mov ax, 4c00h
            int 21h
        message: db 'PROGRAM DONE',13,10,'$'
        """)
        disk = pc.image_builder.build_fat12(self.system[:512], [('LARGE.COM', program)])
        board = CardBoard.boot_game(disk)
        self.assertIn(b'PROGRAM DONE', board.command('LARGE'))
        self.assertIn(VERSION, board.command('VER'))
        self.assertFalse(board.absent_accesses)

    def test_copy_both_ways_and_reboot(self):
        b = self.boot(self.system, self.data)
        self.assertIn(b'Directory of  B:', self.command(b, 'DIR B:'))
        self.assertIn(b'1 File(s) copied', self.command(b, 'COPY A:HELLO.TXT B:'))
        self.assertIn(b'1 File(s) copied', self.command(b, 'COPY A:DEBUG.COM B:'))
        self.assertEqual(b.image, self.system)
        self.assertIn((7, 33), b.requests)
        expected = file_bytes(self.system, b'DEBUG   COM')
        self.assertGreater(len(expected), 512)
        self.assertEqual(file_bytes(b.image_b, b'DEBUG   COM'), expected)
        saved_b = bytes(b.image_b)

        self.command(b, 'B:', b'\r\nB>')
        directory = self.command(b, 'DIR', b'\r\nB>')
        self.assertIn(b'HELLO', directory)
        self.assertIn(b'DEBUG', directory)
        self.assertNotIn(b'COMMAND', directory)
        self.assertIn(b'1 File(s) copied', self.command(b, 'COPY B:DEBUG.COM A:BACK.COM', b'\r\nB>'))
        self.assertEqual(b.image_b, saved_b)
        self.assertEqual(file_bytes(b.image, b'BACK    COM'), expected)
        for disk in (b.image, b.image_b):
            self.assertEqual(disk[512:10*512], disk[10*512:19*512])

        reboot = self.boot(b.image, saved_b)
        self.assertIn(file_bytes(self.system, b'HELLO   TXT').strip(), self.command(reboot, 'TYPE B:HELLO.TXT'))
        self.assertIn(b'BACK', self.command(reboot, 'DIR A:BACK.COM'))
        self.assertIn(b'1 File(s) copied', self.command(reboot, 'COPY B:HELLO.TXT A:BACK.TXT'))
        self.assertEqual(file_bytes(reboot.image, b'BACK    TXT'), file_bytes(self.system, b'HELLO   TXT'))
        self.assertEqual(reboot.image_b, saved_b)

    def test_fragmented_file_on_read_only_a(self):
        image = bytearray(self.system)
        pc.move_first_cluster(image, b'DEBUG   COM', 2848)
        b = self.boot(image, self.data, access_a=1)
        self.assertIn(b'1 File(s) copied', self.command(b, 'COPY A:DEBUG.COM B:'))
        self.assertIn((11, 2879), b.requests)  # packed read from A
        self.assertEqual(file_bytes(b.image_b, b'DEBUG   COM'),
                         file_bytes(self.system, b'DEBUG   COM'))
        self.assertEqual(b.image, image)

    def test_reject_empty_and_protected_b(self):
        for mode, message in [(0, b'Not ready'), (1, b'Write protect')]:
            with self.subTest(mode=mode, message=message):
                b = self.boot(self.system, self.data, access_b=mode)
                error = self.command(b, 'COPY A:HELLO.TXT B:', b'Abort, Retry, Fail?')
                self.assertIn(message, error)
                self.assertIn(b'drive B', error)
                b.keys.append(ord('A'))
                b.run_until(b'\r\nA>')
                self.assertIn(VERSION, self.command(b, 'VER'))
                self.assertFalse(any(op in (4, 7) for op, _ in b.requests))
                self.assertEqual(b.image, self.system)
                self.assertEqual(b.image_b, self.data)
