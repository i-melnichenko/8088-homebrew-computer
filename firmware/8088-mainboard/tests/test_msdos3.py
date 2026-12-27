"""Boot MS-DOS 3.31 through the board ROM with all five SRAM banks."""
import struct
import tempfile
import unittest
from pathlib import Path

from test_bios import BIOS
from test_dos_drives import file_bytes
from dos_session import DOSSession, IMAGE, VERSION
from test_network import NetworkBoard
from test_sd_boot import CardBoard, KeyboardIRQ, pc
from test_smart_keyboard import key_record, modifiers, module_page

BOOT = BIOS.with_name('msdos3-boot.bin')
HARD = IMAGE.with_name('hdd-331-all.img')


class LoaderTest(unittest.TestCase):
    def test_loader_rejects_moved_first_cluster(self):
        # Exercise the boot sector even without a local DOS distribution.
        files = [('IO.SYS', bytes(1024)), ('MSDOS.SYS', bytes(1024))]
        image = bytearray(pc.image_builder.build_fat12(BOOT.read_bytes(), files, system_count=2))
        pc.move_first_cluster(image, b'IO      SYS', 2848)
        session = DOSSession(bytes(image))
        session.boot()
        session.wait_output(b'DOS boot failed. Reset to retry.', limit=50)
        self.assertNotIn(33, session.sectors)

    def loader_stub(self, size, data_lba, media, drive):
        # Jump to the last sector the boot sector must load before handing off.
        return pc.com(f"""
            jmp last
            times {size - 512} - ($ - $$) db 0
        last:
            cmp bx, {data_lba}
            jne .stop
            cmp ch, {media}
            jne .stop
            cmp dl, {drive}
            jne .stop
            mov ax, 0e2bh            ; +
            int 10h
        .stop:
            mov ah, 1                ; keep the BIOS answering the host
            int 16h
            jmp .stop
            times {size} - ($ - $$) db 0
        """)

    def test_loader_passes_two_clusters_and_the_disk_layout(self):
        stub = self.loader_stub(1024, 33, 0xf0, 0)
        files = [('IO.SYS', stub), ('MSDOS.SYS', bytes(1024))]
        image = pc.image_builder.build_fat12(BOOT.read_bytes(), files, system_count=2)
        session = DOSSession(image)
        session.boot()
        session.wait_output(b'Loading MS-DOS 3.31...\r\n+', limit=50)

    def test_boot_active_partition_and_pass_first_cluster(self):
        stub = self.loader_stub(2048, 63 + 1 + 2*63 + 32, 0xf8, 0x80)
        files = [('IO.SYS', stub), ('MSDOS.SYS', bytes(1024))]
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)/HARD.name
            pc.image_builder.write_hard_disk(path, BOOT.read_bytes(), files, 32, system_count=2)
            board = CardBoard(hard=path.read_bytes())
        board.keys.append(13)
        board.run_until(b'Loading MS-DOS 3.31...\r\n+', limit=50)

    def test_mbr_waits_for_a_key_if_the_partition_cannot_boot(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)/HARD.name
            pc.image_builder.write_hard_disk(path, BOOT.read_bytes(), [], 5)
            disk = path.read_bytes()
        message = b'Cannot boot partition. Press a key to retry.'
        for offset in (446, 63*512 + 510):  # inactive or missing boot signature
            with self.subTest(offset=offset):
                board = CardBoard(hard=disk)
                board.hard[offset] = 0
                board.keys.append(13)
                board.run_until(message, limit=50)
                self.assertNotIn(b'Loading MS-DOS', board.tx)
                self.assertEqual([lba for _, lba in board.hard_requests], [0] if offset == 446 else [0, 63])
                board.tx.clear()
                board.advance(200000)
                self.assertNotIn(message, board.tx)
                board.keys.append(13)
                board.run_until(message, limit=50)

    def test_program_directory_has_its_own_files_and_cluster_chain(self):
        # A full first cluster exercises a second directory cluster on FAT16.
        files = [('LINK.EXE', b'dos')]
        programs = [('LINK.EXE', b'basic')] + [(f'F{i}.TXT', b'x') for i in range(62)]
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)/HARD.name
            pc.image_builder.write_hard_disk(path, BOOT.read_bytes(), files, 32,
                                             directories=[('QB45', programs)])
            with path.open('rb') as disk:
                disk.seek(64*512)
                fat = disk.read(63*512)
                disk.seek((64 + 2*63)*512)
                root = disk.read(32*512)
                self.assertEqual(root[:12], b'LINK    EXE\x20')
                self.assertEqual(root[32:44], b'QB45       \x10')
                self.assertEqual(disk.read(2048), b'dos'.ljust(2048, b'\0'))
                directory = disk.read(4096)
                self.assertEqual(disk.read(5), b'basic')
            self.assertEqual(struct.unpack_from('<HH', fat, 6), (4, 0xffff))
            self.assertEqual(directory[:12], b'.          \x10')
            self.assertEqual(directory[32:44], b'..         \x10')
            self.assertEqual(struct.unpack_from('<H', directory, 26)[0], 3)
            self.assertEqual(struct.unpack_from('<H', directory, 58)[0], 0)
            self.assertEqual(directory[64:75], b'LINK    EXE')
            self.assertEqual(directory[2048:2059], b'F61     TXT')

    def test_dos_partition_sizes(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp)/HARD.name
            # MB, partition type, sectors per cluster, sectors per FAT
            for mb, kind, spc, fat in [(5, 1, 8, 4), (16, 1, 8, 12), (17, 4, 4, 33),
                                       (32, 4, 4, 63), (33, 6, 4, 65), (65, 6, 8, 65),
                                       (128, 6, 8, 128), (256, 6, 16, 128)]:
                with self.subTest(mb=mb):
                    files = [('TEST.BIN', bytes(spc*512 + 1))]
                    pc.image_builder.write_hard_disk(path, BOOT.read_bytes(), files, mb)
                    cylinders = mb * 2048 // 1008
                    self.assertEqual(path.stat().st_size, cylinders * 1008 * 512)
                    sectors = (cylinders - 1) * 1008 - 63
                    with path.open('rb') as disk:
                        mbr = disk.read(512)
                        disk.seek(63*512)
                        boot = disk.read(512)
                        first = disk.read(fat*512)
                        self.assertEqual(disk.read(fat*512), first)
                    self.assertEqual(mbr[462:], bytes(48) + b'\x55\xaa')
                    self.assertEqual(mbr[446:452], bytes([0x80, 1, 1, 0, kind, 15]))
                    self.assertEqual((mbr[452] >> 6)*256 + mbr[453], cylinders - 2)
                    self.assertEqual(mbr[452] & 63, 63)
                    self.assertEqual(struct.unpack_from('<II', mbr, 454), (63, sectors))
                    self.assertEqual(boot[13], spc)
                    self.assertEqual(struct.unpack_from('<H', boot, 19)[0], 0 if kind == 6 else sectors)
                    self.assertEqual(struct.unpack_from('<HHHIIB', boot, 22),
                                     (fat, 63, 16, 63, sectors if kind == 6 else 0, 0x80))
                    chain = 'f8ffff03f0ff' if kind == 1 else 'f8ffffff0300ffff'
                    self.assertTrue(first.startswith(bytes.fromhex(chain)))
            for mb in (4, 257):
                with self.assertRaises(ValueError):
                    pc.image_builder.write_hard_disk(path, BOOT.read_bytes(), [], mb)


@unittest.skipUnless(HARD.exists(), 'build the full HDD with make msdos3-hdd')
class GeneratedHardDiskDOSTest(unittest.TestCase):
    def setUp(self):
        self.board = board = NetworkBoard(hard=HARD.read_bytes())
        board.hard_name = HARD.name.upper().encode()
        board.hard_disks = {board.hard_name: board.hard}
        board.keys.append(13)
        board.run_until(b'\r\nC>', 220)
        self.assertIn(VERSION, board.tx)

    def tearDown(self):
        # The ROM may query drive configuration, but must never read or write a floppy.
        self.assertFalse(any(op in (3, 4, 7, 8, 11) for op, _ in self.board.requests))
        self.assertFalse(self.board.absent_accesses)

    def test_boot_write_and_reboot_without_a_floppy(self):
        board, prompt = self.board, b'\r\nC>'
        self.assertIn(b'C: HDD-331-ALL.IMG', board.command('SMARTIO STATUS', prompt))
        environment = board.command('SET', prompt)
        self.assertIn(b'COMSPEC=C:\\COMMAND.COM', environment)
        self.assertIn(b'PATH=C:\\', environment)
        board.command('CD QB45', prompt)
        self.assertIn(b'Hello from Microsoft MS-DOS!', board.command('HELLO', prompt))
        board.command('CD \\', prompt)
        board.command('ECHO KEEP>KEEP.TXT', prompt)
        board.tx.clear()
        board.keys.extend(key_record(0x53ff))
        board.run_until(prompt, 220)
        self.assertIn(VERSION, board.tx)
        self.assertIn(b'KEEP\r\n', board.command('TYPE KEEP.TXT', prompt))

    def test_program_launchers_and_save_without_a_floppy(self):
        board, prompt = self.board, b'\r\nC>'
        for command, folder in (('QB', 'QB45'), ('DIGGER', 'DIGGER'), ('PRINCE', 'PRINCE')):
            batch = board.command('TYPE ' + command + '.BAT', prompt)
            self.assertIn(b'C:\r\nCD \\' + folder.encode() + b'\r\n', batch)
        self.assertIn(b'West of House', board.command('ZORK1', b'\r\n>'))
        board.command('save', b'SAV): ')
        self.assertIn(b'Ok.', board.command('', b'\r\n>'))
        board.command('quit', b'(Y is affirmative): >')
        board.command('y', prompt)
        self.assertIn(b'C:\\\r\n', board.command('CD', prompt))
        self.assertIn(b'ZORK1    SAV', board.command(r'DIR ZORK1\*.SAV', prompt))


@unittest.skipUnless(IMAGE.exists(), 'build MS-DOS 3.31 with make msdos3')
class MSDOS3Test(unittest.TestCase):
    @unittest.skipUnless(HARD.exists(), 'build the full HDD with make msdos3-hdd')
    def test_hard_disk_programs_from_b(self):
        board = CardBoard(hard=HARD.read_bytes(), saved=[(0, b''), (2, b'TEST.IMG')],
                          image_b=pc.image_builder.build_fat12(BOOT.read_bytes(), []))
        board.keys.append(13)
        prompt = b'\r\nC>'
        board.run_until(prompt, 220)
        board.command('B:')

        # PATH finds NC.COM on C. Its child must come from the same drive.
        board.keys.extend(b'NC\r')
        for _ in range(120):
            board.advance(200000)
            if b'10Quit' in module_page(board.words, 80)[::2]:
                break
        else:
            self.fail(board.tx[-180:])
        board.command('\x1e')  # F10, Enter

        self.assertIn(b'West of House', board.command('ZORK1', b'\r\n>'))
        board.command('quit', b'(Y is affirmative): >')
        board.command('y', prompt)
        self.assertIn(b'C:\\\r\n', board.command('CD', prompt))

        # A missing executable must not send COMMAND back to QB.BAT via PATH.
        board.command(r'REN QB45\QB.COM QB.OLD', prompt)
        board.command('B:')
        self.assertIn(b'Bad command or file name', board.command('QB', prompt))
        self.assertFalse(board.absent_accesses)

    def test_ctrl_alt_del_reloads_dos_and_keeps_drive_b(self):
        board = CardBoard(image=IMAGE.read_bytes(), saved=[(1, b'OLD.IMG'), (2, b'TEST.IMG')])
        board.image_b[:] = pc.image_builder.build_fat12(board.image[:512], [])
        board.keys.append(13)
        board.run_until(b'\r\nA>', 220)
        board.command('ECHO KEEP>B:KEEP.TXT', b'\r\nA>')
        board.command('B:')
        board.tx.clear()
        board.keys.extend(key_record(0x53ff))
        board.run_until(b'\r\nA>', 220)
        self.assertIn(VERSION, board.tx)
        self.assertNotIn(b'RAM POST', board.tx)
        self.assertIn(b'KEEP\r\n', board.command('TYPE B:KEEP.TXT', b'\r\nA>'))
        self.assertEqual(board.image, IMAGE.read_bytes())

    def test_uart_boot_and_program(self):
        session = DOSSession(IMAGE.read_bytes())
        session.boot()
        self.assertIn(VERSION, session.wait_output(b'A>'))
        board = session.board
        self.assertIn((0x2f3, 0xff), board.io_writes)
        self.assertIn((0x2f4, 0xff), board.io_writes)
        self.assertEqual((board.lcr, board.mcr, board.fcr, board.ier), (3, 0x0b, 1, 1))
        self.assertEqual(board.uart_divisor, [12, 0])
        self.assertIn(b'Hello from Microsoft MS-DOS!', session.command('HELLO'))
        self.assertIn(VERSION, session.command('VER'))
        self.assertFalse(session.board.absent_accesses)

    def test_debug_load_disassemble_step_execute_and_quit(self):
        session = DOSSession(IMAGE.read_bytes())
        session.boot()
        session.wait_output(b'\r\nA>')
        session.command('DEBUG HELLO.COM', marker=b'\r\n-')
        registers = session.command('R', marker=b'\r\n-')
        self.assertIn(b'AX=', registers)
        self.assertIn(b'IP=0100', registers)
        listing = session.command('U 100 10B', marker=b'\r\n-')
        self.assertIn(b'MOV', listing)
        self.assertIn(b'INT', listing)
        stepped = session.command('T', marker=b'\r\n-')
        self.assertIn(b'IP=0103', stepped)
        executed = session.command('G', marker=b'\r\n-')
        self.assertIn(b'Hello from Microsoft MS-DOS!', executed)
        session.command('Q')
        self.assertIn(VERSION, session.command('VER'))

    def test_files_directories_batch_and_persistence_after_reboot(self):
        session = DOSSession(IMAGE.read_bytes(), writable=True)
        session.boot()
        session.wait_output(b'\r\nA>')
        session.command('ECHO PERSIST>NOTE.TXT')
        self.assertIn(b'PERSIST', session.command('TYPE NOTE.TXT'))
        self.assertIn(b'1 File(s) copied', session.command('COPY NOTE.TXT COPY.TXT'))
        session.command('REN COPY.TXT RENAMED.TXT')
        self.assertIn(b'PERSIST', session.command('TYPE RENAMED.TXT'))
        session.command('MD TESTDIR')
        session.command('CD TESTDIR')
        self.assertIn(b'A:\\TESTDIR', session.command('CD'))
        self.assertNotIn(b'Invalid', session.command('CD .'))
        session.command('ECHO SUBDIRECTORY>INNER.TXT')
        session.command('CD \\')
        self.assertIn(b'SUBDIRECTORY', session.command('TYPE TESTDIR\\INNER.TXT'))
        session.command('ECHO ECHO BATCH_OK>CHECK.BAT')
        session.command('CHECK', marker=b'\r\nBATCH_OK\r\n')
        # COMMAND may emit two prompts while unwinding a batch invocation.
        for _ in range(10):
            session.step()
        session.command('DEL RENAMED.TXT')
        directory = session.command('DIR *.TXT')
        self.assertNotIn(b'RENAMED', directory)
        self.assertIn(b'NOTE', directory)
        self.assertFalse(session.board.absent_accesses)
        reboot = DOSSession(bytes(session.image))
        reboot.boot()
        reboot.wait_output(b'\r\nA>')
        self.assertIn(b'PERSIST', reboot.command('TYPE NOTE.TXT'))
        self.assertIn(b'SUBDIRECTORY', reboot.command('TYPE TESTDIR\\INNER.TXT'))
        self.assertIn(VERSION, reboot.command('VER'))

    def test_verified_writes_and_missing_printer(self):
        session = DOSSession(IMAGE.read_bytes(), writable=True)
        session.boot()
        session.wait_output(b'\r\nA>')
        self.assertIn(b'1 File(s) copied', session.command('COPY HELLO.TXT ONE.TXT /V'))
        session.command('VERIFY ON')
        self.assertNotIn(b'error', session.command('ECHO CHECKED>TWO.TXT'))
        self.assertIn(b'CHECKED', session.command('TYPE TWO.TXT'))
        self.assertEqual(file_bytes(session.image, b'ONE     TXT'),
                         file_bytes(session.image, b'HELLO   TXT'))
        failure = session.command('COPY HELLO.TXT PRN', marker=b'Fail?')
        self.assertIn(b'Not ready error writing device PRN', failure)
        self.assertNotIn(b'copied', session.command('A'))
        self.assertFalse(session.board.absent_accesses)

    def test_smart_io_memory_and_copy_to_b(self):
        class IRQCard(KeyboardIRQ, CardBoard):
            pass

        system = IMAGE.read_bytes()
        board = IRQCard(image=system, saved=[(1, b'OLD.IMG'), (2, b'TEST.IMG')],
                        initial_ram=b'\xa5' * 0xa0000)
        board.image_b[:] = pc.image_builder.build_fat12(system[:512], [])
        board.type_keys(b'\r')
        board.run_until(b'A>', 220)
        self.assertIn(VERSION, board.tx)
        # With the disk on microSD, COM1 also has to receive raw console input.
        board.tx.clear()
        board.rx.extend(b'VER\r')
        board.run_until(b'\r\nA>')
        self.assertIn(VERSION, board.tx)
        board.tx.clear()
        board.type_keys(b'CHKDSK\r')
        board.run_until(b'\r\nA>', 220)
        self.assertIn(b'622592 bytes total memory', board.tx)
        self.assertIn(b'570160 bytes free', board.tx)
        copy = board.command('XCOPY A:HELLO.COM B:', b'\r\nA>')
        self.assertIn(b'1 File(s) copied', copy)
        self.assertEqual(file_bytes(board.image_b, b'HELLO   COM'),
                         file_bytes(system, b'HELLO   COM'))
        self.assertEqual(board.image_b[512:10*512], board.image_b[10*512:19*512])
        board.command('B:')
        self.assertIn(b'Hello from Microsoft MS-DOS!', board.command('HELLO'))
        self.assertIn(VERSION, board.command('VER'))
        self.assertEqual(board.image, system)
        self.assertFalse(board.absent_accesses)

    def test_commander_copies_to_b_and_exits(self):
        board = CardBoard(image=IMAGE.read_bytes(), saved=[(1, b'OLD.IMG'), (2, b'TEST.IMG')])
        self.check_commander_copy(board, b'\r\nA>')

    @unittest.skipUnless(HARD.exists(), 'build MS-DOS 3.31 with make msdos3')
    def test_commander_copies_from_c_to_b(self):
        board = CardBoard(hard=HARD.read_bytes(), saved=[(0, b''), (2, b'TEST.IMG')])
        self.check_commander_copy(board, b'\r\nC>')

    def check_commander_copy(self, board, prompt):
        system = IMAGE.read_bytes()
        if b'NC      COM' not in system[pc.ROOT]:
            self.skipTest('supply Norton Commander 2.00 before make msdos3')
        board.image_b[:] = pc.image_builder.build_fat12(system[:512], [])
        board.keys.append(13)
        board.run_until(prompt, 220)
        vectors = [board.cpu.mem_read(n*4, 4) for n in (0x10, 0x14, 0x16, 0x33)]

        def keys(events):
            board.words.clear()
            board.keys.extend(events)
            for _ in range(120):
                board.advance(200000)
                if not board.keys and board.interrupts[-200:].count(0x16) > 20:
                    painted = bytes(v for op, v in board.words if op == 12)
                    if painted:
                        return painted
            self.fail((events, board.tx[-80:], board.requests[-4:]))

        self.assertIn(b'10Quit', keys(b'nc\r'))
        self.assertIn(b'Choose left drive', keys(modifiers(8, 2) + key_record(0x6800)))  # Alt+F1
        keys(modifiers(0) + b'\x1b')
        keys(b'\x1drdb')                      # F9, Right, Drive, B
        # NC starts on the first regular file, after directories and hidden files.
        root = system[pc.ROOT]
        if board.hard:
            start = struct.unpack_from('<I', board.hard, 454)[0]
            fat = struct.unpack_from('<H', board.hard, start*512 + 22)[0]
            offset = (start + 1 + 2*fat) * 512
            root = board.hard[offset:offset + 512*32]
        names = sorted(bytes(root[i:i+11]) for i in range(0, len(root), 32)
                       if root[i] and not root[i+11] & 0x16)
        keys(b'\x06' * names.index(b'HELLO   TXT'))
        self.assertIn(b'hello.txt', keys(b'\x16'))  # F5
        keys(b'\r')
        self.assertEqual(file_bytes(board.image_b, b'HELLO   TXT'),
                         file_bytes(system, b'HELLO   TXT'))
        self.assertIn(b'Norton Commander', keys(b'\x1e'))  # F10
        board.command('', prompt)
        self.assertEqual([board.cpu.mem_read(n*4, 4) for n in (0x10, 0x14, 0x16, 0x33)], vectors)
        self.assertIn(VERSION, board.command('VER', prompt))
        if board.saved[0][0]:
            self.assertEqual(board.image, system)
        self.assertFalse(board.absent_accesses)

    def test_ctrl_break_and_alt_keys(self):
        board = CardBoard(image=IMAGE.read_bytes(), saved=[(1, b'OLD.IMG'), (0, b'')])
        board.keys.append(13)
        board.run_until(b'A>', 220)
        stop = modifiers(4, 1) + key_record(0) + modifiers(0)
        for command, output in [(b'COPY CON X', b'\r\n'), (b'PAUSE', b'Strike a key'),
                                (b'DIR', b'COUNTRY')]:
            with self.subTest(command=command):
                board.tx.clear()
                board.keys.extend(command + b'\r')
                board.run_until(output)
                board.keys.extend(stop)
                board.run_until(b'^C\r\n\r\nA>')
                self.assertNotIn(b'bytes free', board.tx)

        def enter(keys, last):
            board.keys.extend(keys)
            for _ in range(60):
                board.advance(200000)
                page = module_page(board.words, 80)[::2]
                rows = [page[i:i+80].rstrip(b' \xff') for i in range(0, 2000, 80)]
                if last in rows and not board.keys:
                    return rows
            self.fail(rows)

        enter(b'GWBASIC\r', b'Ok')
        enter(modifiers(8, 2) + key_record(0x1900) + modifiers(0) + b'6*7\r', b' 42')  # Alt+P
        enter(b'CLS\r', b'Ok')
        enter(b'10 INPUT A\rRUN\r', b'?')
        rows = enter(stop, b'Ok')
        self.assertFalse(any(b'Redo' in row for row in rows))
        enter(b'PRINT 5\r', b' 5')
        self.assertFalse(board.absent_accesses)

    def test_gwbasic_colors_positions_and_40_columns(self):
        board = CardBoard(image=IMAGE.read_bytes(), saved=[(1, b'OLD.IMG'), (0, b'')])
        board.keys.append(13)
        board.run_until(b'A>', 220)

        def enter(keys, columns, last):
            board.keys.extend(keys)
            for _ in range(60):
                board.advance(200000)
                if board.keys:
                    continue
                page = module_page(board.words, columns)
                rows = [page[i:i+2*columns] for i in range(0, 50*columns, 2*columns)]
                if last([row[::2].rstrip(b' \xff') for row in rows]):
                    return rows
            self.fail(rows)

        enter(b'GWBASIC\r', 80, lambda rows: rows[24].startswith(b'1LIST'))
        rows = enter(b'COLOR 14,1:CLS\r', 80, lambda rows: rows[0] == b'Ok' and not any(rows[1:24]))
        self.assertEqual({v >> 4 for row in rows[:24] for v in row[1::2]}, {1})
        rows = enter(b'LOCATE 10,20:PRINT "Placed";:COLOR 15,4:PRINT "Red"\r', 80,
                     lambda rows: rows[10] == b'Ok')
        self.assertEqual(rows[9][::2].rstrip(b' \xff'), b' '*19 + b'PlacedRed')
        self.assertEqual(rows[9][39:57:2], b'\x1e'*6 + b'\x4f'*3)
        enter(b'PRINT SCREEN(10,20);SCREEN(10,26,1)\r', 80, lambda rows: rows[12] == b' 80  79')

        # Another width starts with an empty page.
        board.words.clear()
        enter(b'WIDTH 40\r', 40, lambda rows: b'Ok' in rows)
        rows = enter(b'FOR I=1 TO 30:PRINT I;"forty":NEXT\r', 40, lambda rows: rows[22] == b'Ok')
        self.assertEqual([row[::2].rstrip(b' \xff') for row in rows[:22]],
                         [b' %d forty' % i for i in range(9, 31)])
        board.words.clear()
        enter(b'WIDTH 80\r', 80, lambda rows: b'Ok' in rows)
        enter(b'SYSTEM\r', 80, lambda rows: b'A>' in rows)
        self.assertFalse(board.absent_accesses)

    def test_gwbasic_edits_clears_and_scrolls_the_screen(self):
        board = CardBoard(image=IMAGE.read_bytes(), saved=[(1, b'OLD.IMG'), (0, b'')])
        board.keys.append(13)
        board.run_until(b'A>', 220)

        def enter(keys, last):
            board.keys.extend(keys)
            for _ in range(60):
                board.advance(200000)
                page = module_page(board.words, 80)[::2]
                rows = [page[i:i+80].rstrip(b' \xff') for i in range(0, 2000, 80)]
                if last(rows) and not board.keys:
                    return rows
            self.fail(rows)

        rows = enter(b'CLS\r', lambda rows: rows[1:2] == [b'A>'])
        self.assertFalse(any(rows[2:]))
        rows = enter(b'GWBASIC\r10 PRINT 6*7\rLIST\rRUN\r', lambda rows: b' 42' in rows)
        self.assertEqual(rows[0], b'GW-BASIC 3.22')
        self.assertEqual(rows.count(b'10 PRINT 6*7'), 2)  # typed and listed
        keys = rows[24]
        self.assertTrue(keys.startswith(b'1LIST'))
        rows = enter(b'CLS\r', lambda rows: rows[0] == b'Ok')
        self.assertFalse(any(rows[1:24]))
        rows = enter(b'FOR I=1 TO 40:PRINT I:NEXT\r', lambda rows: rows[22] == b'Ok')
        self.assertEqual(rows[:22], [b' %d' % i for i in range(19, 41)])
        self.assertEqual(rows[24], keys)
        self.assertFalse(board.absent_accesses)
