"""40x25 monitor, reset and INT 13h with two independent Smart IO slots."""
import unittest

from test_sd_boot import CardBoard, fw, pc


def floppy(code):
    # All references are relative branches or absolute RAM buffers.
    sector = pc.com('''
        test dl, dl
        jnz fail
    ''' + code + '''
        mov ax, 0e7eh
        int 10h
        jmp $
    fail:
        mov ax, 0e21h
        int 10h
        jmp $
        times 510 - ($ - $$) db 0
        dw 0aa55h
    ''')
    return sector.ljust(1474560, b'\0')


class DrivesTest(unittest.TestCase):
    def test_double_density_geometry_and_bounds(self):
        # A raw boot sector without a BPB must work on both transports.
        for size, tracks, kind in [(360, 40, 1), (720, 80, 3)]:
            with self.subTest(kb=size):
                image = floppy(f'''
                    mov ah, 8
                    int 13h
                    jc fail
                    cmp bl, {kind}
                    jne fail
                    cmp cx, ({tracks}-1)*256 + 9
                    jne fail
                    cmp dh, 1
                    jne fail
                    cmp di, [78h]
                    jne fail
                    cmp word [es:di+3], 0902h
                    jne fail
                    push ds
                    pop es
                    xor dx, dx
                    mov cx, 9
                    mov bx, 1000h
                    mov ax, 0202h        ; cross from head 0 to head 1
                    int 13h
                    jc fail
                    cmp byte [bx+512], 5ah
                    jne fail
                    mov cx, 10
                    mov ax, 0201h
                    int 13h
                    jnc fail
                    cmp ah, 4
                    jne fail
                    mov cx, {tracks}*256 + 1
                    mov ax, 0401h
                    int 13h
                    jnc fail
                    mov dh, 1
                    mov cx, ({tracks}-1)*256 + 9
                    mov byte [bx], 0a5h
                    mov ax, 0302h        ; reject before touching the last sector
                    int 13h
                    jnc fail
                    cmp ah, 4
                    jne fail
                    mov ax, 0201h
                    int 13h
                    jc fail
                    cmp byte [bx], 55h
                    jne fail
                    mov byte [bx], 77h
                    mov ax, 0301h
                    int 13h
                    jc fail
                    mov ax, 0e7eh
                    int 10h
                    xor ah, ah
                    int 16h             ; keep serving UART polls after success
                ''')
                image = bytearray(image[:size * 1024])
                image[9*512], image[-512] = 0x5a, 0x55
                b = CardBoard(image=image, saved=[(2, b'OLD.IMG'), (0, b'')])
                b.navigate([6])
                self.assertIn(f'{size} KB', b.tft()[9])
                b.navigate([5, 13])
                b.run_until(b'~', limit=20)
                self.assertEqual(b.image[-512], 0x77)
                self.assertEqual(len(b.image), size*1024)
                self.assertEqual([lba for op, lba in b.requests if op == 4], [size*2-1])
                s = pc.Session(image, writable=True)
                s.boot()
                s.until(b'~')
                self.assertEqual(s.image, b.image)

    def test_format_track(self):
        image = bytearray(floppy('''
            push ds
            pop es
            mov di, 1000h
            mov bl, 1
            mov cx, 9
        entry:                       ; cylinder 3, head 1, interleave 2
            mov ax, 0103h
            stosw
            mov al, bl
            mov ah, 2
            stosw
            add bl, 2
            cmp bl, 9
            jbe next
            sub bl, 9
        next:
            loop entry
            call format
            jc fail
            mov bx, 2000h
            mov cx, 0309h
            mov ax, 0201h
            int 13h
            jc fail
            cmp word [bx+510], 0f6f6h
            jne fail
            push ds                  ; private parameters, as DOS has
            mov di, 600h
            lds si, [78h]
            mov cx, 11
            rep movsb
            pop ds
            mov word [78h], 600h
            mov [7ah], ds
            mov byte [608h], 0e5h
            call format
            jc fail
            mov byte [604h], 18      ; sectors of another disk size
            call refused
            mov byte [604h], 9
            inc byte [1020h]         ; cylinder of the last sector
            call refused
            dec byte [1020h]
            inc byte [1023h]         ; 1024 bytes
            call refused
            mov ax, 0e7eh
            int 10h
            xor ax, ax
            int 16h
        refused:
            call format
            jnc fail
            cmp ah, 4
            jne fail
            ret
        format:
            mov bx, 1000h
            mov cx, 0300h
            mov dx, 0100h
            mov ax, 0500h            ; the count is in the parameters, not in AL
            int 13h
            ret
        ''')[:368640])
        for lba in range(1, 720):
            image[lba*512:lba*512+512] = bytes([lba % 251]) * 512
        expected = bytearray(image)
        expected[63*512:72*512] = b'\xe5' * (9*512)
        b = CardBoard(image=image, saved=[(2, b'OLD.IMG'), (0, b'')])
        b.keys.append(13)
        b.run_until(b'~', limit=20)
        self.assertEqual(b.image, expected)
        self.assertEqual([lba for op, lba in b.requests if op == 4], list(range(63, 72)) * 2)
        s = pc.Session(image, writable=True)
        s.boot()
        s.until(b'~')
        self.assertEqual(s.image, expected)

    def test_format_respects_write_protection(self):
        image = floppy('''
            mov dl, 1
        drive:
            mov bx, 1000h
            xor cx, cx
            mov ax, 0512h
            int 13h
            jnc fail
            cmp ah, 3
            jne fail
            dec dl
            jns drive
        ''')
        b = CardBoard(image=image, saved=[(1, b'OLD.IMG'), (1, b'TEST.IMG')])
        b.keys.append(13)
        b.run_until(b'~', limit=20)
        self.assertFalse([op for op, _ in b.requests if op in (4, 7)])

    def test_mixed_media_and_uart_mount_validation(self):
        b = CardBoard(image=floppy('''
            mov ah, 8
            int 13h
            jc fail
            cmp bl, 1
            jne fail
            cmp cx, 2709h
            jne fail
            mov dl, 1
            mov ah, 8
            int 13h
            jc fail
            cmp bl, 3
            jne fail
            cmp cx, 4f09h
            jne fail
            cmp dx, 0102h
            jne fail
            push ds
            pop es
            mov di, 1000h
            xor bx, bx
            mov ax, 0b05h
            int 60h
            jc fail
            cmp byte [di], 1       ; INT 60h still returns plain access modes
            jne fail
            cmp byte [di+18], 2
            jne fail
            mov bx, di
            mov dl, 1               ; AH=08h returned the count in DL
            mov ax, 0401h
            int 13h
            jc fail
            mov ax, 0301h
            int 13h
            jc fail
        ''')[:368640], image_b=bytes(737280), saved=[(1, b'OLD.IMG'), (2, b'TEST.IMG')])
        for invalid in [b'\2', b'\2\1', b'\1\3', b'\0\1\0']:
            self.assertEqual(b.transact(fw.DISK_MOUNT, invalid), b'\x0c')
        b.navigate([6, 6])
        self.assertIn('720 KB', b.tft()[9])
        b.navigate([5, 5, 13])
        b.run_until(b'~', limit=20)
        self.assertEqual(b.requests[-2:], [(8, 1439), (7, 1439)])

    def test_select_toggle_restore_and_eject(self):
        board = CardBoard(lcd_present=False)
        self.assertEqual(len(board.tft()), 25)
        self.assertEqual([r[21:] for r in board.tft()[2:10]],
                         ['Drive A', 'Empty', '', 'Access', '-', '', '', ''])
        board.navigate([6])
        self.assertIn('► Drive A', board.tft()[4])
        self.assertEqual(board.tft()[2][21:], 'Image')
        self.assertIn('Empty', board.tft()[3])
        board.navigate([13])
        self.assertEqual(board.tft()[0], ' DRIVE A')
        board.navigate([13])
        self.assertEqual(board.tft()[0], ' DRIVE A: SELECT IMAGE')
        board.navigate([6, 13])
        self.assertIn('TEST.IMG', board.tft()[3])
        self.assertIn('Read / write', board.tft()[6])
        self.assertTrue(board.tft()[24].endswith('Esc Back'))
        board.navigate([6, 13])
        self.assertIn('Read only', board.tft()[6])
        self.assertIn('Enter Toggle', board.tft()[24])
        self.assertTrue(board.tft()[24].endswith('Esc Back'))
        board.navigate([27, 6, 13])
        self.assertEqual(board.tft()[0], ' DRIVE B')
        board.navigate([13])
        self.assertEqual(board.tft()[0], ' DRIVE B: SELECT IMAGE')
        board.navigate([6, 6, 13])
        self.assertIn('ABC.IMG', board.tft()[3])
        self.assertEqual(board.saved, [(1, b'TEST.IMG'), (2, b'ABC.IMG')])
        self.assertFalse(any(op in (11, 8) for op, _ in board.requests))

        board = CardBoard(saved=board.saved)
        board.names.reverse()
        page = board.tft()           # Boot already names the image in A
        self.assertIn('► Boot', page[2])
        self.assertEqual([page[r][21:] for r in (2, 3, 5, 6)],
                         ['Drive A', 'TEST.IMG', 'Access', 'Read only'])
        self.assertFalse(any(row[21:] for row in page[7:24]))
        self.assertEqual(board.requests, [(5, 0)])
        board.navigate([6])
        self.assertIn('TEST.IMG', board.tft()[3])
        self.assertIn('Read only', board.tft()[6])
        self.assertIn('1.44 MB', board.tft()[9])
        board.navigate([6])
        self.assertIn('ABC.IMG', board.tft()[3])
        self.assertIn('Read / write', board.tft()[6])
        self.assertEqual(board.requests, [(5, 0)])
        board.navigate([13])
        board.navigate([6, 13])
        self.assertIn('Read only', board.tft()[6])
        board.navigate([13])
        self.assertIn('Read / write', board.tft()[6])
        board.navigate([6, 13])
        self.assertIn('Empty', board.tft()[3])
        self.assertEqual(board.saved, [(1, b'TEST.IMG'), (0, b'')])

    def test_empty_or_missing_a_never_boots_b_or_uart(self):
        for name, message in [(b'', 'No disk inserted'), (b'GONE.IMG', 'Image unavailable')]:
            b = CardBoard(saved=[(2 if name else 0, name), (2, b'OLD.IMG')])
            b.image_b[:512] = b.image[:512]
            b.transact(fw.KEYBOARD_MODE, b'\2')
            b.transact(fw.DISK_MOUNT, b'\1')
            start = len(b.words)
            b.navigate([13])
            self.assertEqual(b.words[start:].count((14, 0x46)), 1)
            self.assertEqual(b.words[start:].count((14, 0x58)), 1)
            page = b.tft()
            self.assertTrue(page[0].startswith(' MAIN MENU') and page[0].endswith(' ERROR'))
            self.assertEqual(b.colors[32:40], b'\x1f' + b'\x4f'*7)
            self.assertIn('► Boot', page[2])
            self.assertEqual(page[2][21:], message)
            self.assertEqual(b.colors[2*40+21], 0x74)
            self.assertEqual(page[4][21:], 'What to do:')
            self.assertEqual(page[5][21:], 'Select image for A')
            self.assertEqual(page[24], ' Enter Boot')
            self.assertEqual(b.requests, [(5, 0)]*2)
            self.assertEqual(b.transact(fw.DISK_POLL)[1], 0)
            b.navigate([13])         # the hint says Boot, so Enter tries again
            self.assertEqual(b.tft(), page)
            self.assertEqual(b.requests, [(5, 0)]*3)
            b.navigate([27])         # Esc shows the drive again
            self.assertEqual(b.tft()[0], ' MAIN MENU')
            self.assertEqual([b.tft()[r][21:] for r in (2, 3, 6)],
                             ['Drive A', name.decode() or 'Empty', 'Unavailable' if name else '-'])
            b.navigate([13])
            b.navigate([6])          # an arrow moves on from the error
            self.assertEqual(b.tft()[0], ' MAIN MENU')
            self.assertIn('► Drive A', b.tft()[4])

    def test_conflict_locked_file_and_failed_query(self):
        saved = [(1, b'OLD.IMG'), (2, b'TEST.IMG')]
        b = CardBoard(saved=saved.copy(), protected=True)
        b.navigate([6, 13])
        b.navigate([6, 13])
        self.assertEqual(b.tft()[2][21:], 'Image is read only')
        self.assertIn('► Drive A', b.tft()[4])
        self.assertEqual(b.saved, saved)
        b.navigate([27, 6, 13])
        b.navigate([13])
        b.navigate([13])
        self.assertEqual(b.tft()[2][21:], 'Image is in use')
        self.assertEqual(b.tft()[5][21:], 'Eject other drive')
        self.assertEqual(b.saved, saved)
        b.corrupt = 5
        b.navigate([27, 5, 5, 13])
        self.assertIn('► Boot', b.tft()[2])
        self.assertEqual(b.tft()[2][21:], 'Smart IO not ready')
        self.assertNotIn((11, 0), b.requests)

    def test_drive_pane_replaces_the_longer_info(self):
        b = CardBoard(saved=[(1, b'OLD.IMG'), (2, b'TEST.IMG')])
        pane = {'Drive A': ['Image', 'OLD.IMG', '', 'Access', 'Read only', '', 'Capacity', '1.44 MB'],
                'Drive B': ['Image', 'TEST.IMG', '', 'Access', 'Read / write', '', 'Capacity', '1.44 MB'],
                'Boot': ['Drive A', 'OLD.IMG', '', 'Access', 'Read only', '', '', '']}
        for keys, item in [([5, 5, 5], 'Drive B'), ([6, 6, 5, 5, 5], 'Drive A'), ([5, 5, 6], 'Boot')]:
            b.navigate(keys[:-1] if item == 'Boot' else keys, 500000)
            if item == 'Boot':
                self.assertIn('► Info', b.tft()[10])
                b.navigate(keys[-1:], 500000)
            page = b.tft()
            self.assertEqual([r[3:19].strip() for r in page if '►' in r], [item])
            self.assertEqual([r[21:] for r in page[2:24]], pane[item] + ['']*14)
        self.assertEqual(b.requests, [(5, 0)])

    def test_short_requests_publish_only_the_destination(self):
        b = CardBoard()
        for keys, heading in [([6], 'MAIN MENU'), ([13], 'DRIVE A'),
                              ([13], 'DRIVE A: SELECT IMAGE'), ([13], 'DRIVE A'),
                              ([27], 'MAIN MENU')]:
            start = len(b.words)
            b.navigate(keys)
            words = b.words[start:]
            self.assertEqual(words[0], (14, 0x57))
            self.assertEqual(words[-1], (14, 0x58))
            self.assertEqual(words.count((14, 0x58)), 1)
            self.assertEqual(words.count((14, 0x46)), int(keys[-1] in (13, 27)))
            self.assertEqual(b.tft()[0], ' ' + heading)
        self.assertEqual(b.saved[0][1], b'OLD.IMG')

    def test_menu_opens_without_drives_and_enter_retries(self):
        b = CardBoard(saved=[(2, b'OLD.IMG'), (0, b'')], wait_for_menu=False)
        b.corrupt = 5
        b.navigate([0x13, 6], 900000)  # F2, then Down while the query runs
        page = b.tft()
        self.assertEqual(page[0], ' MAIN MENU')
        self.assertIn('► Drive A', page[4])
        self.assertEqual(page[2][21:], 'Smart IO not ready')
        self.assertFalse(any(row[21:] for row in page[3:24]))
        self.assertEqual(b.colors[2*40+21], 0x74)
        # Every failure restarts the session. That must not start a new query.
        self.assertEqual(b.requests, [(5, 0)]*2)
        b.advance(1500000)
        self.assertEqual(b.requests, [(5, 0)]*2)
        self.assertEqual(b.tft(), page)
        b.navigate([6, 6, 13])         # nothing else depends on the drives
        self.assertEqual(b.tft()[0], ' DIAGNOSTICS')
        b.navigate([27, 5, 5])
        b.corrupt = 0
        b.navigate([13])
        self.assertEqual(b.tft()[0], ' DRIVE A')
        b.navigate([27, 5])
        self.assertIn('► Boot', b.tft()[2])
        self.assertEqual(b.tft()[3][21:], 'OLD.IMG')

    def test_restarted_module_refreshes_the_menu_once(self):
        b = CardBoard(saved=[(2, b'OLD.IMG'), (1, b'TEST.IMG')])
        page = b.tft()
        b.online = False
        b.advance(300000)
        self.assertEqual(b.requests, [(5, 0)])
        b.names = [b'TEST.IMG']        # another card
        b.online = True
        b.advance(600000)
        self.assertEqual(b.requests, [(5, 0)]*2)
        self.assertEqual(b.tft()[:6], page[:6])
        self.assertEqual(b.tft()[6][21:], 'Unavailable')
        # The drive page keeps its view while the module is away.
        b.navigate([6, 6, 13])
        page = b.tft()
        b.online = False
        b.advance(300000)
        b.online = True
        b.advance(600000)
        self.assertEqual(b.tft(), page)
        self.assertEqual(b.requests, [(5, 0)]*3)

    def test_link_lost_during_the_menu_query(self):
        class Unplugged(CardBoard):
            armed = True

            def output(self, cpu, port, size, value, user):
                super().output(cpu, port, size, value, user)
                if port == 0xc0 and value == 0xf6 and self.armed:
                    self.armed = self.online = False

        b = Unplugged(saved=[(2, b'OLD.IMG'), (0, b'')], wait_for_menu=False)
        b.navigate([0x13], 900000)
        self.assertFalse(b.online)
        self.assertEqual(b.transact(fw.PING), b'\0')
        self.assertEqual(b.screen()[2].strip(), 'WAITING FOR SMART IO')
        b.online = True
        b.advance(900000)
        self.assertEqual(b.tft()[0], ' MAIN MENU')
        self.assertEqual(b.tft()[3][21:], 'OLD.IMG')

    def test_bios_count_status_cache_and_write_isolation(self):
        image = floppy('''
            int 11h
            cmp ax, 0261h           ; two drives, 80x25 color, COM1
            jne fail
            mov dl, 1
            mov ah, 8
            int 13h
            jc fail
            cmp dx, 0102h
            jne fail
            cmp cx, 4f12h
            jne fail
            push ds                 ; ES:DI is an output
            pop es
            mov bx, 1000h
            mov cx, 4f11h
            mov dx, 0100h
            mov ax, 0202h
            int 13h
            jc fail
            cmp byte [bx], 0
            jne fail
            mov ax, 0301h
            int 13h
            jnc fail
            cmp ah, 3
            jne fail
            inc dl
            mov ax, 0202h
            int 13h
            jc fail
            cmp byte [bx], 55h
            jne fail
            mov byte [bx], 0aah
            mov ax, 0302h
            int 13h
            jc fail
            dec dl
            mov ah, 1
            int 13h
            jnc fail
            cmp ah, 3
            jne fail
            mov ax, 0201h
            int 13h
            jc fail
            cmp byte [bx], 0
            jne fail
            inc dl
            mov ax, 0201h
            int 13h
            jc fail
            cmp byte [bx], 0aah
            jne fail
            inc dl
            mov ax, 0201h
            int 13h
            jnc fail
            cmp ah, 80h
            jne fail
        ''')
        b = CardBoard(image=image, saved=[(1, b'OLD.IMG'), (2, b'TEST.IMG')])
        b.image_b[-1024:] = b'\x55' * 1024  # no boot signature on B
        b.keys.append(13)
        b.run_until(b'~', limit=12)
        self.assertEqual(b.image, image)
        self.assertEqual(b.image_b[-1024:], b'\xaa' + b'\x55'*1023)
        self.assertEqual(b.requests, [(5, 0), (5, 0), (11, 0), (11, 2878), (11, 2879),
                                      (8, 2878), (8, 2879), (7, 2878), (7, 2879)])
        self.assertFalse(b.absent_accesses)

    def test_rejected_packed_read_returns_error_without_retry(self):
        image = floppy('''
            mov ax, 0e3fh
            int 10h
            xor ah, ah
            int 16h
            mov bx, 1000h
            mov byte [bx], 5ah
            mov cx, 1
            mov dx, 1
            mov ax, 0201h
            int 13h
            jnc fail
            cmp ah, 80h
            jne fail
            cmp byte [bx], 5ah
            jne fail
        ''')
        b = CardBoard(image=image, saved=[(1, b'OLD.IMG'), (1, b'TEST.IMG')])
        b.keys.append(13)
        b.run_until(b'?', limit=12)
        b.packed = False
        b.keys.append(13)
        b.run_until(b'~', limit=12)
        self.assertEqual(b.requests, [(5, 0), (5, 0), (11, 0), (8, 0)])

    def test_verify_reads_the_card_without_a_buffer(self):
        image = floppy('''
            xor bx, bx              ; ES:BX is no valid buffer
            mov cx, 4f11h
            mov dx, 0101h
            mov ax, 0402h
            int 13h
            jc fail
            cmp ax, 2
            jne fail
            mov ax, 0403h           ; past the last sector
            int 13h
            jnc fail
            cmp ax, 0400h
            jne fail
            mov ax, 0e3fh
            int 10h
            xor ah, ah
            int 16h
            xor bx, bx
            mov cx, 1
            mov dx, 1
            mov ax, 0401h
            int 13h
            jnc fail
            cmp ax, 8000h
            jne fail
        ''')
        b = CardBoard(image=image, saved=[(1, b'OLD.IMG'), (1, b'TEST.IMG')])
        b.keys.append(13)
        b.run_until(b'?', limit=12)
        vectors = b.cpu.mem_read(0, 0x40)
        b.packed = False                # the module refuses the next read
        b.keys.append(13)
        b.run_until(b'~', limit=12)
        self.assertEqual(b.requests, [(5, 0), (5, 0), (11, 0), (8, 2878), (8, 2879), (8, 0)])
        self.assertEqual(b.cpu.mem_read(0, 0x40), vectors)

    def test_disk_table_is_restored_by_int19(self):
        image = floppy('''
            mov ah, 8
            int 13h
            jc fail
            cmp di, [78h]
            jne fail
            mov ax, es
            cmp ax, [7ah]
            jne fail
            cmp word [es:di+3], 1202h ; 512 bytes, 18 sectors
            jne fail
            cmp byte [0500h], 0a5h
            je rebooted
            mov byte [0500h], 0a5h
            mov word [78h], 0522h   ; DOS uses its own copy
            mov word [7ah], 0
            int 19h
            jmp fail
        rebooted:
        ''')
        b = CardBoard(image=image, saved=[(1, b'OLD.IMG'), (0, b'')])
        b.keys.append(13)
        b.run_until(b'~', limit=15)

    def test_int19_reloads_a_after_reading_b(self):
        image = floppy('''
            cmp byte [0500h], 0a5h
            je rebooted
            mov byte [0500h], 0a5h
            mov bx, 1000h
            mov dx, 1
            mov cx, 1
            mov ax, 0201h
            int 13h
            jc fail
            int 19h
            jmp fail
        rebooted:
        ''')
        b = CardBoard(image=image, saved=[(2, b'OLD.IMG'), (1, b'TEST.IMG')])
        b.keys.append(13)
        b.run_until(b'~', limit=15)
        self.assertEqual(b.requests, [(5, 0), (5, 0), (11, 0), (8, 0), (11, 0)])

    def test_bios_b_empty_missing_or_protected(self):
        for mode, name, status in [(0, b'', 0x80), (2, b'GONE.IMG', 0x80), (1, b'TEST.IMG', 3)]:
            image = floppy(f'''
                mov bx, 1000h
                mov cx, 1
                mov dx, 1
                mov ax, 0301h
                int 13h
                jnc fail
                cmp ah, {status}
                jne fail
            ''')
            b = CardBoard(image=image, saved=[(2, b'OLD.IMG'), (mode, name)])
            b.keys.append(13)
            b.run_until(b'~', limit=10)
            self.assertEqual(b.requests, [(5, 0), (5, 0), (11, 0)])
