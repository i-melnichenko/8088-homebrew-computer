"""Hard disk C: INT 13h, boot order and DOS on an image behind the Smart IO link."""
import struct
import unittest

from dos_session import IMAGE
from test_drives import floppy
from test_sd_boot import CardBoard, fw, pc
from test_smart_keyboard import key_record

A, B, EMPTY = (2, b'OLD.IMG'), (2, b'TEST.IMG'), (0, b'')


def program(code):
    """Boot sector code. pc.com assembles for 0100h, it runs at 7C00h."""
    return pc.com('LOADED equ 7c00h - 100h\n' + code)


def pattern(sectors):
    """Every sector starts with its own number."""
    return b''.join(struct.pack('<I', n) * 128 for n in range(sectors))


def chs(lba):
    """CX and DX for a sector of C with 16 heads and 63 sectors."""
    cylinder, rest = divmod(lba, 1008)
    head, sector = divmod(rest, 63)
    return (cylinder & 255) << 8 | cylinder >> 2 & 0xc0 | sector + 1, head << 8 | 0x80


def fill_sector_5(board):
    board.image[5*512:5*512+4] = b'\xa5' * 4
    board.image_b[5*512:5*512+4] = b'\xb5' * 4


def boot_sector(text):
    """DL=80h on entry, print the text and wait for keys."""
    return program(f'''
        cmp dx, 80h
        mov si, message + LOADED
        je next
        mov si, wrong + LOADED
    next:
        lodsb
        test al, al
        jz ready
        mov ah, 0eh
        xor bx, bx
        int 10h
        jmp next
    ready:
        xor ax, ax
        int 16h
        cmp al, 'r'
        jne ready
        int 19h
    message: db '{text}', 0
    wrong: db '!', 0
        times 510 - ($ - $$) db 0
        dw 0aa55h
    ''')


class HardDiskTest(unittest.TestCase):
    def run_program(self, code, hard, setup=None, **options):
        options.setdefault('saved', [A, B])
        b = CardBoard(image=floppy('LOADED equ 7c00h - 100h\n' + code), hard=hard, **options)
        if setup:
            setup(b)
        b.keys.append(13)
        b.run_until(b'~', limit=40)
        self.assertNotIn(b'!', b.tx)
        self.assertFalse(b.absent_accesses)
        return b

    def test_parameters_and_status(self):
        # 600 cylinders need the upper cylinder bits in CL.
        b = self.run_program('''
            cmp byte [475h], 1
            jne fail
            les si, [41h*4]
            cmp word [es:si], 600
            jne fail
            cmp byte [es:si+2], 2
            jne fail
            cmp byte [es:si+14], 17
            jne fail
            mov dl, 80h
            mov ah, 8
            int 13h
            jc fail
            cmp cx, 5691h                ; cylinder 598, the last one is reserved
            jne fail
            cmp dx, 0101h
            jne fail
            mov dl, 80h
            mov ah, 15h
            int 13h
            jc fail
            cmp ah, 3
            jne fail
            test cx, cx
            jnz fail
            cmp dx, 20400
            jne fail
            mov si, idle + LOADED
        next:
            mov dx, 80h
            lodsb
            mov ah, al
            int 13h
            jc fail
            test ah, ah
            jnz fail
            cmp si, idle + LOADED + 7
            jb next
            mov ax, 0501h                ; there is no low-level format
            int 13h
            jnc fail
            cmp ah, 1
            jne fail
            cmp [474h], ah
            jne fail
            mov dl, 0                    ; each drive keeps its own status
            mov ah, 1
            int 13h
            jc fail
            mov dl, 80h
            mov ah, 1
            int 13h
            jnc fail
            cmp ah, 1
            jne fail
            mov ah, 0
            int 13h
            mov ah, 1
            int 13h
            jc fail
            mov dl, 81h
            mov ah, 8
            int 13h
            jnc fail
            cmp ah, 80h
            jne fail
            jmp done
        idle: db 0, 9, 0ch, 0dh, 10h, 11h, 14h
        done:
        ''', bytes(20400 * 512), geometry=(2, 17))
        self.assertEqual(b.hard_requests, [])
        self.assertEqual(b.hard_queries, 1)    # direct boot reads each drive once

    def test_transfer_bounds(self):
        # 5 cylinders, 4 heads, 17 sectors: 340 sectors.
        hard = pattern(340)
        b = self.run_program('''
            mov ax, 2000h
            mov es, ax
            xor bx, bx
            mov dx, 0180h                ; head 1
            mov cx, 0111h                ; cylinder 1, sector 17: LBA 101
            mov ax, 0280h
            int 13h                      ; a full segment across two cylinders
            jc fail
            cmp ax, 0080h
            jne fail
            mov cx, 0001h
            mov dx, 0080h
            mov ax, 0380h
            int 13h
            jc fail
            mov dx, 0380h
            mov cx, 0410h                ; the last two sectors
            mov ax, 0202h
            int 13h
            jc fail
            mov si, bad + LOADED
        next:
            lodsw
            mov cx, ax
            lodsw
            mov dh, ah
            mov bl, al
            mov bh, 0
            lodsw
            mov di, ax                   ; expected status
            lodsw
            push si
            int 13h
            pop si
            jnc fail
            mov cx, di
            cmp ah, cl
            jne fail
            cmp al, 0
            jne fail
            cmp si, end + LOADED
            jb next
            mov ax, 9000h                ; past the end of conventional memory
            mov es, ax
            mov bx, 8000h
            mov cx, 1
            mov dx, 80h
            mov ax, 0201h
            int 13h
            jnc fail
            cmp ah, 9
            jne fail
            xor ax, ax                   ; vectors
            mov es, ax
            mov bx, 300h
            mov ax, 0201h
            int 13h
            jnc fail
            cmp ah, 9
            jne fail
            jmp done
            ; CX, BX | DH << 8, status, AX
        bad: dw 0410h, 0300h, 4, 0203h   ; one sector too many
            dw 0410h, 0300h, 4, 0303h
            dw 0001h, 0000h, 4, 0200h    ; no sectors
            dw 0001h, 0000h, 4, 0281h    ; more than 128
            dw 0000h, 0000h, 4, 0201h    ; sector 0
            dw 0012h, 0000h, 4, 0201h    ; sector 18
            dw 0001h, 0400h, 4, 0201h    ; head 4
            dw 0501h, 0000h, 4, 0201h    ; cylinder 5
            dw 0041h, 0000h, 4, 0201h    ; cylinder 256
            dw 0001h, 0001h, 9, 0280h    ; wraps the segment
        end:
        done:
        ''', hard, geometry=(4, 17))
        expected = [(11, n) for n in range(101, 229)] + [(4, n) for n in range(128)] + [(11, 338), (11, 339)]
        self.assertEqual(b.hard_requests, expected)
        self.assertEqual(b.hard, hard[101*512:229*512] + hard[128*512:])
        self.assertEqual(b.cpu.mem_read(0x20000, 1024), hard[338*512:])

    def test_verify_sends_no_data(self):
        b = self.run_program('''
            push ds
            pop es
            mov cx, 1
            mov dx, 80h
            mov bx, 0ffffh               ; the buffer is not used
            mov ax, 0411h
            int 13h
            jc fail
            cmp ax, 0011h
            jne fail
            mov ah, 1                    ; no key may come out of the replies
            int 16h
            jnz fail
        ''', pattern(68), geometry=(4, 17))
        self.assertEqual(b.hard_requests, [(0, n) for n in range(17)])

        class BadSector(CardBoard):
            def output(self, cpu, port, size, value, user):
                self.error = 5 if len(self.hard_requests) == 2 else 0
                super().output(cpu, port, size, value, user)
        b = BadSector(image=floppy('''
            mov cx, 1
            mov dx, 80h
            mov ax, 0411h
            int 13h
            jnc fail
            test ah, ah
            jz fail
            cmp [474h], ah
            jne fail
            mov ah, 1
            int 16h
            jnz fail
        '''), hard=pattern(68), geometry=(4, 17), saved=[A, B])
        b.keys.append(13)
        b.run_until(b'~', limit=40)
        self.assertNotIn(b'!', b.tx)
        self.assertEqual(b.hard_requests, [(0, 0), (0, 1), (0, 2)])

    def test_read_only(self):
        hard = pattern(204)
        b = self.run_program('''
            push ds
            pop es
            mov bx, 1000h
            mov cx, 2
            mov dx, 80h
            mov ax, 0301h
            int 13h
            jnc fail
            cmp ah, 3
            jne fail
            mov ax, 0201h
            int 13h
            jc fail
            cmp word [bx], 1
            jne fail
        ''', hard, hard_mode=1, geometry=(4, 17))
        self.assertEqual(b.hard_requests, [(11, 1)])
        self.assertEqual(b.hard, hard)

    def test_cache_keeps_drives_and_high_addresses_apart(self):
        # The low words of these addresses are equal, except for the tag of B.
        hard = bytearray(66 * 1008 * 512)
        for lba in (5, 0x1005, 65541):
            hard[lba*512:lba*512+4] = struct.pack('<I', 0xc0000000 | lba)
        b = self.run_program(f'''
            push ds
            pop es
            mov bp, 2                    ; the second round finds what the first one left
        round:
            mov si, list + LOADED
        next:
            lodsw
            mov cx, ax
            lodsw
            mov dx, ax
            mov bx, 1000h
            mov ax, 0201h
            int 13h
            jc fail
            lodsw
            cmp [bx], ax
            jne fail
            lodsw
            cmp [bx+2], ax
            jne fail
            cmp si, end + LOADED
            jb next
            dec bp
            jnz round
            mov word [bx], 5aa5h         ; a write replaces only its own sector
            mov cx, {chs(65541)[0]}
            mov dx, {chs(65541)[1]}
            mov ax, 0301h
            int 13h
            jc fail
            mov cx, 0006h
            mov dx, 0080h
            mov ax, 0201h
            int 13h
            jc fail
            cmp word [bx], 5
            jne fail
            jmp done
        list:                            ; CX, DX, first bytes of the sector
            dw 0006h, 0080h, 0005h, 0c000h
            dw {chs(65541)[0]}, {chs(65541)[1]}, 0005h, 0c001h
            dw 0006h, 0000h, 0a5a5h, 0a5a5h
            dw 0006h, 0001h, 0b5b5h, 0b5b5h
            dw {chs(0x1005)[0]}, {chs(0x1005)[1]}, 1005h, 0c000h
        end:
        done:
        ''', hard, fill_sector_5)
        # Sector 5 of C belongs to its file system and stays cached.
        self.assertEqual(b.hard_requests.count((11, 5)), 1)
        self.assertEqual(b.hard_requests.count((4, 65541)), 1)
        self.assertEqual({lba for _, lba in b.hard_requests}, {5, 0x1005, 65541})
        self.assertEqual(b.hard[65541*512:65541*512+2], b'\xa5\x5a')
        self.assertEqual(b.hard[5*512:5*512+4], b'\5\0\0\xc0')
        self.assertEqual(b.image[5*512:5*512+4], b'\xa5' * 4)

    def test_last_sector_of_a_large_disk(self):
        # 24 address bits on the wire, crossing a 64K sector boundary in one call.
        class Sparse(bytearray):
            """Answers with sector numbers instead of 504 MB of memory."""
            def __len__(self):
                return 1024 * 1008 * 512

            def __getitem__(self, key):
                return struct.pack('<I', key.start // 512) * 128
        code = 'push ds\npop es\nmov bx, 1000h\n'
        for lba, count in ((0x9ffff, 2), (1024 * 1008 - 1, 1)):
            cx, dx = chs(lba)
            code += f'''
                mov cx, {cx}
                mov dx, {dx}
                mov ax, 0200h + {count}
                int 13h
                jc fail
                cmp word [bx], {lba & 0xffff}
                jne fail
                cmp word [bx+2], {lba >> 16}
                jne fail
            '''
        b = self.run_program(code, bytes(4 * 1008 * 512), lambda b: b.hard_disks.update({b'C.IMG': Sparse()}))
        self.assertEqual(b.hard_requests, [(11, 0x9ffff), (11, 0xa0000), (11, 1032191)])

    def test_boot_order(self):
        hard = boot_sector('HARD').ljust(340 * 512, b'\0')
        b = CardBoard(hard=hard, geometry=(4, 17), saved=[EMPTY, B])
        self.assertFalse(b.requests)
        b.keys.append(13)
        b.run_until(b'HARD')
        self.assertEqual(b.requests, [(5, 0)])
        self.assertEqual(set(b.hard_requests), {(11, 0)})
        self.assertEqual(bytes(b.lcd[0x14:0x28]).rstrip(), b'MICROSD C: READ/WR')
        self.assertEqual(bytes(b.lcd[0x54:0x68]).rstrip(), b'C.IMG')
        for restart in (b'r', key_record(0x53ff)):       # INT 19h and Ctrl+Alt+Del
            b.tx.clear()
            b.keys.extend(restart)
            b.run_until(b'HARD')
            self.assertNotIn(b'!', b.tx)
            self.assertEqual(b.cpu.mem_read(0x475, 1), b'\1')
        self.assertFalse(b.absent_accesses)

        # A disk in A always goes first, even if it cannot be read.
        b = self.run_program('cmp byte [475h], 1\njne fail', hard, geometry=(4, 17))
        self.assertEqual(b.hard_requests, [])
        b = CardBoard(hard=hard, geometry=(4, 17), saved=[(2, b'GONE.IMG'), B])
        b.navigate([13])
        self.assertEqual(b.tft()[2][21:], 'Image unavailable')
        self.assertEqual(b.hard_requests, [])

    def test_restart_after_ejecting_a(self):
        image = floppy('''
            mov di, 1000h
            mov ax, 0b05h
            mov bx, 40h              ; SMARTIO A /E
            int 60h
            jc fail
            mov ax, 3                ; refresh the LCD after the disk change
            int 10h
            mov ax, 0e3fh
            int 10h
            xor ax, ax
            int 16h                  ; Ctrl+Alt+Del or Enter for INT 19h
            std
            int 19h
            jmp fail
        ''')
        hard = boot_sector('HARD').ljust(340 * 512, b'\0')
        for mode, restart, status in [(0, key_record(0x53ff), b'No disk inserted'),
                                      (3, b'\r', b'Image unavailable'),
                                      (1, key_record(0x53ff), b'MICROSD C: READ ONLY')]:
            with self.subTest(hard_mode=mode):
                b = CardBoard(image=image, saved=[A, B], hard=hard, hard_mode=mode, geometry=(4, 17))
                b.keys.append(13)
                b.run_until(b'?', 10)
                self.assertEqual(b.saved, [EMPTY, B])
                self.assertEqual(bytes(b.lcd[0x14:0x28]).rstrip(), status)
                self.assertEqual(bytes(b.lcd[0x54:0x68]).rstrip(), b'C.IMG' if mode == 1 else b'')
                b.navigate(restart, cycles=1600000)
                self.assertEqual(b.requests, [(5, 0), (11, 0), (5, 0x40)])
                self.assertNotIn(b'BOOT FAILED', b.tx)
                if mode == 1:
                    self.assertIn(b'HARD', b.tx)
                    self.assertNotIn(b'RAM POST', b.tx)
                    self.assertEqual(b.hard_requests, [(11, 0)])
                else:
                    self.assertEqual(b.hard_requests, [])
                    self.assertIn('F2 or DEL', b.tft()[23])
                    b.navigate([0x13])
                    self.assertEqual(b.tft()[0], ' BIOS SETUP')
                    self.assertEqual(b.tft()[3][21:], 'Empty')

    def test_menu_selects_the_disk(self):
        # 20 and 100 MB, cut to whole cylinders like the images of the module.
        disk = lambda text, cylinders: boot_sector(text).ljust(cylinders * 1008 * 512, b'\0')
        b = CardBoard(hard=disk('HARD', 40), geometry=(16, 63), saved=[EMPTY, B])
        b.hard_disks[b'WORK.IMG'] = bytearray(disk('WORK', 203))
        b.navigate([0x13])
        b.navigate([6, 6])
        pane = lambda: [r[21:].rstrip() for r in b.tft()[2:10]]
        self.assertIn('► Drive C', b.tft()[6])
        self.assertEqual(pane(), ['Image', 'C.IMG', '', 'Access', 'Read / write', '',
                                  'Capacity', '20 MB'])
        b.navigate([13])
        self.assertEqual(b.tft()[0], ' DRIVE C')
        b.navigate([13])
        page = b.tft()
        self.assertEqual(page[0], ' DRIVE C: SELECT IMAGE')
        self.assertEqual(page[2:5], [' ► C.IMG' + ' '*24 + 'mounted', '   WORK.IMG', ''])
        self.assertEqual(b.requests[-1], (1, 1))
        # Nothing runs from C yet, so the BIOS takes the choice at once.
        b.navigate([6, 13])
        self.assertEqual(b.tft()[0], ' DRIVE C')
        self.assertEqual(pane(), ['Image', 'WORK.IMG', '', 'Access', 'Read / write', '',
                                  'Capacity', '100 MB'])
        self.assertEqual((b.hard_mode, b.hard_name), (2, b'WORK.IMG'))
        b.navigate([6, 13])
        self.assertEqual((pane()[4], b.hard_mode), ('Read only', 1))
        b.navigate([13])
        self.assertEqual((pane()[4], b.hard_mode), ('Read / write', 2))
        b.navigate([6, 13])
        self.assertEqual(pane(), ['Image', 'Empty', '', 'Access', '-', '', '', ''])
        b.navigate([27])
        self.assertEqual(pane()[:2], ['Image', 'Empty'])
        b.navigate([13])
        b.navigate([13])
        b.navigate([6, 13])
        b.navigate([27])
        self.assertEqual(pane()[:2], ['Image', 'WORK.IMG'])
        b.restart()
        self.assertEqual(b.saved, [EMPTY, B])
        b.keys.append(13)
        b.run_until(b'WORK')
        self.assertEqual(bytes(b.lcd[0x14:0x28]).rstrip(), b'MICROSD C: READ/WR')
        self.assertEqual(bytes(b.lcd[0x54:0x68]).rstrip(), b'WORK.IMG')
        self.assertFalse(b.absent_accesses)

    def test_boot_reports_failed_hard_disk_query(self):
        for corrupt, status, message in [(9, 0, 'Smart IO not ready'),
                                         (0, 5, 'SD transfer failed'),
                                         (0, 0, 'No disk inserted')]:
            with self.subTest(message=message):
                b = CardBoard(saved=[EMPTY, B])
                b.corrupt, b.hard_error = corrupt, status
                b.navigate([13])
                page = b.tft()
                self.assertTrue(page[0].endswith(' ERROR'))
                self.assertEqual(page[2][21:], message)
                self.assertEqual(b.screen()[1].strip(), message)
                self.assertEqual(page[5][21:], '' if corrupt or status else 'Select boot image')
                self.assertEqual(b.hard_queries, 1)
                self.assertEqual(b.requests, [(5, 0)])
                self.assertEqual(b.hard_requests, [])

    def test_setup_retries_failed_hard_disk_query(self):
        b = CardBoard(hard=pattern(340), geometry=(4, 17), saved=[EMPTY, B])
        b.corrupt = 9                  # A and B reply correctly, C has a bad CRC
        b.navigate([0x13, 6, 6], cycles=900000)
        self.assertIn('► Drive C', b.tft()[6])
        self.assertEqual(b.tft()[2][21:], 'Smart IO not ready')
        self.assertEqual(b.hard_queries, 2)
        b.corrupt = 0
        b.navigate([13])
        self.assertEqual(b.tft()[0], ' DRIVE C')
        self.assertEqual(b.tft()[3][21:], 'C.IMG')
        self.assertEqual(b.hard_queries, 3)

    def test_menu_without_hard_disk_images(self):
        b = CardBoard(saved=[A, B])
        b.navigate([0x13])
        b.navigate([6, 6, 13])
        self.assertEqual(b.tft()[3][21:].rstrip(), 'Empty')
        b.navigate([13])
        self.assertTrue(b.tft()[0].endswith(' ERROR'))
        self.assertEqual(b.tft()[2][21:], 'No images')
        self.assertEqual(b.saved, [A, B])

    def test_program_can_only_query_c(self):
        b = CardBoard(image=floppy('''
            mov di, 1000h
            mov ax, 0b01h
            mov bx, 1                ; hard disks
            int 60h
            jc fail
            cmp word [di], 4302h     ; two names, C
            jne fail
            call read
            %assign arg 0211h
            %rep 4
            mov ax, 0b05h
            mov bx, arg
            int 60h
            jnc fail
            cmp ah, 86h
            jne fail
            %assign arg (arg & 0fff0h) + 10h
            %endrep
            call read
            mov ax, 0b05h
            mov bx, 0200h
            int 60h
            jc fail
            cmp word [di], 4302h
            jne fail
            cmp word [di+18], 4302h
            jne fail
            mov ax, 0b05h            ; the drives A and B stay what they were
            xor bx, bx
            int 60h
            jc fail
            cmp word [di], 4f02h
            jne fail
            cmp word [di+18], 5402h
            jne fail
            mov dl, 1                ; and neither of them has changed
            mov ah, 16h
            int 13h
            jc fail
            jmp done
        read:
            mov ax, 0201h
            mov bx, 2000h
            mov cx, 2
            mov dx, 80h
            int 13h
            jc fail
            cmp word [2000h], 1      ; the second sector of the first disk
            jne fail
            ret
        done:
        '''), hard=pattern(340), geometry=(4, 17), saved=[A, B])
        b.hard_disks[b'WORK.IMG'] = bytearray(pattern(680)[::-1])
        b.keys.append(13)
        b.run_until(b'~', limit=40)
        self.assertNotIn(b'!', b.tx)
        self.assertEqual((b.hard_mode, b.hard_name), (2, b'C.IMG'))
        self.assertEqual([arg for op, arg in b.requests if op == 5 and arg >= 0x200], [0x200])

    def test_blank_and_unavailable_disk(self):
        b = CardBoard(hard=bytes(340 * 512), geometry=(4, 17), saved=[EMPTY, B])
        b.navigate([13])
        self.assertEqual(b.hard_requests, [(11, 0)])
        self.assertTrue(b.tft()[0].endswith(' ERROR'))
        b = CardBoard(hard=b'', hard_mode=3, saved=[EMPTY, B])
        b.navigate([13])
        self.assertIn('► Drive C', b.tft()[6])
        self.assertEqual(b.tft()[2][21:], 'Image unavailable')
        b.navigate([13])
        self.assertEqual(b.tft()[0], ' DRIVE C')

    ABSENT = '''
        cmp byte [475h], 0
        jne fail
        mov dl, 80h
        mov ah, 8
        int 13h
        jnc fail
        cmp ah, 80h
        jne fail
    '''

    def test_card_without_a_hard_disk(self):
        b = self.run_program(self.ABSENT, b'', hard_mode=0)
        self.assertEqual((b.hard_queries, b.requests[0], b.requests.count((5, 0))), (1, (5, 0), 1))

    def test_uart_has_no_hard_disk(self):
        # The menu has already found C. The OS on the UART disk must not see it.
        s = pc.Session(floppy(self.ABSENT + '''
            mov ax, 0e7eh
            int 10h
            xor ax, ax                   ; keep polling the UART
            int 16h
        '''))
        s.board = b = CardBoard(wait_for_menu=True, hard=pattern(340), geometry=(4, 17), saved=[EMPTY, B])
        self.assertGreater(b.hard_queries, 0)
        s.boot()
        s.until(b'~', limit=30)
        self.assertNotIn(b'!', s.output)
        self.assertEqual(b.hard_requests, [])

    def test_write_to_an_empty_a_is_not_ready(self):
        hard = program('''
            xor ax, ax
            mov es, ax
            mov bx, 1000h
            mov cx, 1
            xor dx, dx
            mov ax, 0301h
            int 13h
            jnc fail
            cmp ah, 80h
            jne fail
            mov ax, 0e7eh
            int 10h
            jmp $
        fail:
            mov ax, 0e21h
            int 10h
            jmp $
            times 510 - ($ - $$) db 0
            dw 0aa55h
        ''').ljust(340 * 512, b'\0')
        b = CardBoard(hard=hard, geometry=(4, 17), saved=[EMPTY, B])
        b.keys.append(13)
        b.run_until(b'~')
        self.assertNotIn(b'!', b.tx)
        self.assertEqual(b.requests, [(5, 0)])


@unittest.skipUnless(IMAGE.exists(), 'build DOS with make msdos3')
class HardDiskDOSTest(unittest.TestCase):
    def command(self, board, text, prompt, limit=150):
        board.tx.clear()
        board.keys.extend(text.encode() + b'\r')
        board.run_until(prompt, limit)
        return bytes(board.tx)

    def test_install_and_boot(self):
        geometry = 4, 17
        b = CardBoard(image=IMAGE.read_bytes(), hard=bytes(60 * 68 * 512), geometry=geometry,
                      saved=[A, EMPTY])
        b.keys.append(13)
        b.run_until(b'\r\nA>', 220)
        b.keys.extend(b'FDISK\r')
        for _ in range(3):               # create a primary partition of the whole disk
            b.advance(5000000)
            b.keys.append(13)
        for _ in range(100):
            b.advance(200000)
            if b.hard[510]:              # written last
                break
        b.advance(1000000)
        b.tx.clear()
        b.keys.append(13)
        b.run_until(b'\r\nA>', 300)      # FDISK restarts the computer
        entry = b.hard[446:462]
        self.assertEqual((entry[0], entry[4], b.hard[510:512]), (0x80, 1, b'\x55\xaa'))
        start, size = struct.unpack_from('<II', entry, 8)
        self.assertEqual((start, size), (17, 59 * 68 - 17))

        self.command(b, 'FORMAT C: /S', b'(Y/N)?')
        self.command(b, 'Y', b'begin formatting')
        output = self.command(b, '', b'\r\nA>', 1500)
        self.assertIn(b'Format complete', output)
        self.assertIn(b'System transferred', output)
        self.assertIn((0, start + size - 1), b.hard_requests)
        self.assertLess(max(lba for _, lba in b.hard_requests), start + size)
        self.assertIn(b'1 File(s) copied', self.command(b, 'COPY HELLO.TXT C:', b'\r\nA>'))
        self.assertIn(b'2 File(s)', self.command(b, 'DIR C:', b'\r\nA>'))

        b = CardBoard(hard=b.hard, geometry=geometry, saved=[EMPTY, EMPTY])
        b.keys.append(13)
        b.run_until(b'date', 220)
        self.command(b, '', b'time')
        self.command(b, '', b'\r\nC>')
        text = self.command(b, 'TYPE HELLO.TXT', b'\r\nC>')
        self.assertGreater(len(text), 30)
        self.assertIn(b'1 File(s) copied', self.command(b, 'COPY HELLO.TXT NEW.TXT', b'\r\nC>'))
        self.assertEqual(self.command(b, 'TYPE NEW.TXT', b'\r\nC>').split(b'\n', 1)[1],
                         text.split(b'\n', 1)[1])
        self.assertIn(b'Not ready', self.command(b, 'DIR A:', b'Fail?'))
        self.assertFalse(b.absent_accesses)


if __name__ == '__main__':
    unittest.main()
