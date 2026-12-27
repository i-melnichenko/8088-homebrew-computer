"""Boot MS-DOS 3.31 through the board ROM with all five SRAM banks."""
import unittest

from test_bios import BIOS
from test_dos_drives import file_bytes
from dos_session import DOSSession, IMAGE, VERSION
from test_sd_boot import CardBoard, KeyboardIRQ, pc
from test_smart_keyboard import key_record, modifiers, module_page

BOOT = BIOS.with_name('msdos3-boot.bin')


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

    def test_loader_passes_two_clusters_and_the_disk_layout(self):
        # The loader in IO.SYS 3.31 continues past its first sector.
        stub = pc.com("""
            jmp second
            times 512 - ($ - $$) db 0
        second:
            cmp bx, 33               ; first data sector
            jne .stop
            cmp ch, 0f0h             ; media
            jne .stop
            test dl, dl
            jnz .stop
            mov ax, 0e2bh            ; +
            int 10h
        .stop:
            mov ah, 1                ; keep the BIOS answering the host
            int 16h
            jmp .stop
            times 1024 - ($ - $$) db 0
        """)
        files = [('IO.SYS', stub), ('MSDOS.SYS', bytes(1024))]
        image = pc.image_builder.build_fat12(BOOT.read_bytes(), files, system_count=2)
        session = DOSSession(image)
        session.boot()
        session.wait_output(b'Loading MS-DOS 3.31...\r\n+', limit=50)


@unittest.skipUnless(IMAGE.exists(), 'build MS-DOS 3.31 with make msdos3')
class MSDOS3Test(unittest.TestCase):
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
        system = IMAGE.read_bytes()
        if b'NC      COM' not in system[pc.ROOT]:
            self.skipTest('supply Norton Commander 2.00 before make msdos3')
        board = CardBoard(image=system, saved=[(1, b'OLD.IMG'), (2, b'TEST.IMG')])
        board.image_b[:] = pc.image_builder.build_fat12(system[:512], [])
        board.keys.append(13)
        board.run_until(b'A>', 220)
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
        entries = [system[i:i+32] for i in range(19*512, 33*512, 32) if system[i]]
        names = sorted(e[:11] for e in entries if not e[11] & 6)  # without hidden files
        keys(b'\x06' * names.index(b'HELLO   TXT'))
        self.assertIn(b'hello.txt', keys(b'\x16'))  # F5
        keys(b'\r')
        self.assertEqual(file_bytes(board.image_b, b'HELLO   TXT'),
                         file_bytes(system, b'HELLO   TXT'))
        self.assertIn(b'Norton Commander', keys(b'\x1e'))  # F10
        board.command('', b'\r\nA>')
        self.assertEqual([board.cpu.mem_read(n*4, 4) for n in (0x10, 0x14, 0x16, 0x33)], vectors)
        self.assertIn(VERSION, board.command('VER', b'\r\nA>'))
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
