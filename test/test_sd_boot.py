"""SD SPI is modeled at the U4/U8 boundary. The 8088 runs the actual ROM and images."""
import binascii
import struct
import unittest
import test_pc as pc
from dos_session import IMAGE, VERSION
from test_smart_keyboard import KeyboardIRQ, VideoBoard, fw

# 2024-02-29 12:34:00 UTC, including BIOS ticks since midnight.
UTC_CLOCK = bytes.fromhex('12 34 00 00 20 24 02 29 6d 91 0c 00')


class CardBoard(VideoBoard):
    def __init__(self, image=None, packed=True, protected=False, saved=None,
                 clock=None, clock_pending=0, image_b=None, hard=None, hard_mode=2,
                 geometry=(16, 63), **options):
        self.hard = bytearray(hard or b'')
        options.setdefault('wait_for_menu', False)
        self.hard_mode, self.hard_name = (hard_mode, b'C.IMG') if hard is not None and hard_mode else (0, b'')
        self.hard_disks = {b'C.IMG': self.hard} if hard is not None else {}
        self.geometry = geometry
        self.hard_requests = []      # sectors of C, the parameters are counted apart
        self.hard_queries = 0
        self.hard_error = 0
        self.clock = clock
        self.clock_reads = 0
        self.clock_pending = clock_pending
        self.packed = packed
        self.protected = protected
        self.saved = saved if saved is not None else [(0, b''), (0, b'')]
        self.image_b = bytearray(image_b if image_b is not None else 1474560)
        self.write_error = 0
        self.packed_requests = 0
        self.packed_words = 0
        self.image = bytearray(image or fw.BIOS.with_name('home8088.img').read_bytes())
        self.requests = []
        self.stream = b''
        self.error = self.corrupt = 0
        self.names = [b'OLD.IMG', b'TEST.IMG', b'ABC.IMG', b'HOME8088.IMG']
        self.listed = []             # the last list, a selection is its index
        super().__init__(pic=True, pit='running', irq_delivery='working', **options)

    def configure(self):
        drive, action = divmod(self.arg, 256)
        if drive == 2:
            return self.configure_hard(action)
        mode, name = self.saved[drive]
        if action & 0xf0 == 0x10:
            candidate = self.listed[action & 15]
            if candidate == self.saved[drive^1][1]:
                return 10, None
            if name != candidate:
                mode = 1 if self.protected else 2
            name = candidate
        elif action == 0x40:
            mode, name = 0, b''
        elif action in (0x20, 0x30):
            if self.protected and action == 0x30:
                return 7, None
            mode = (action >> 4) - 1
        else:
            assert self.arg == 0
        self.saved[drive] = mode, name
        return 0, b''.join(bytes([m if n in self.names or not n else 3]) +
                           n.ljust(17, b'\0') for m,n in self.saved)

    def configure_hard(self, action):
        mode, name = self.hard_mode, self.hard_name
        if action & 0xf0 == 0x10:
            choice = self.listed[action & 15]
            mode, name = mode if name == choice else 2, choice
        elif action in (0x20, 0x30):
            mode = (action >> 4) - 1
        elif action == 0x40:
            mode, name = 0, b''
        else:
            assert not action
        self.hard_mode, self.hard_name = mode, name
        return 0, (bytes([mode]) + name.ljust(17, b'\0')) * 2

    def hard_parameters(self):
        self.hard = self.hard_disks.get(self.hard_name, self.hard)
        return self.hard_table() + self.hard_name.ljust(17, b'\0')

    def hard_table(self):
        heads, sectors = self.geometry
        cylinders = min(len(self.hard) // 512 // (heads * sectors), 1024)
        if self.hard_mode not in (1, 2):
            return bytes(15) + bytes([self.hard_mode]) + bytes(4)
        return struct.pack('<HBHHBB3xHBBI', cylinders, heads, 0, 0xffff, 0, 8 if heads > 8 else 0,
                           cylinders - 1, sectors, self.hard_mode, cylinders * heads * sectors)

    def target(self):
        if self.digits == 7:
            return self.hard
        return self.image_b if self.op in (7, 8) else self.image

    def output(self, cpu, port, size, value, user):
        if port == 0xc0 and value == 0x60 and self.mode == 'video':
            # The first poll must never mistake a stale CRC for a key.
            assert self.reply & 0x80, (self.reply, self.requests[-1:])
        if port != 0xc0 or (value != 0xf6 and not 0x10 <= value <= 0x51):
            return super().output(cpu,port,size,value,user)
        if value == 0xf6:
            self.stage = 1
            reply = 0x7f
        elif self.stage == 5 and self.op in (4, 7):
            if self.index < 1028:
                assert value >> 4 == 2 + self.index % 2
                if self.index % 2:
                    self.stream[-1] |= value & 15
                else:
                    self.stream.append((value & 15) << 4)
                self.index += 1
                reply = value + 0x90
            else:
                assert value == 0x51
                data = self.stream[:512]
                address = self.arg | (0x1000 if self.op == 7 else 0x2000000 if self.digits == 7 else 0)
                crc = binascii.crc_hqx(address.to_bytes(4 if self.digits == 7 else 2, 'little') + data, 0xffff)
                assert self.stream[512:] == crc.to_bytes(2, 'little')
                if not self.write_error:
                    offset = self.arg * 512
                    self.target()[offset:offset+512] = data
                self.stage = 0
                self.next_cmd = 0x60
                reply = 0xd0 | self.write_error
        elif value in (0x50,0x51):
            assert self.stage == 5 and value == 0x50 + self.index % 2
            if self.op in (8, 11):
                reply = self.stream[self.index] | (1 - self.index % 2)
                self.packed_words += 1
            else:
                c = self.stream[self.index // 2]
                reply = (0xb0 | c >> 4) if value == 0x50 else (0xc0 | (c & 15))
            self.index += 1
            self.next_cmd = 0x60
        else:
            # Digits alternate between 2x and 3x, 4x is the last one.
            tag = value >> 4
            assert tag == self.stage or (self.stage, tag) == (4, 2) and self.digits < 6
            if tag == 1:
                self.op, self.arg, self.digits = value & 15, 0, 0
            else:
                self.arg = (self.arg << 4) | (value & 15)
                self.digits += 1
            reply = 0xa0 | tag
            self.stage = tag + 1
            if self.stage == 5:
                op = self.op
                assert self.digits in (3, 7)
                if self.digits == 7:
                    assert op in (0, 4, 11) and self.arg >> 24 == 2, (op, hex(self.arg))
                    self.arg &= 0xffffff
                    assert self.hard_mode in (1, 2) and self.arg < len(self.hard) // 512, self.arg
                    self.hard_requests.append((op, self.arg))
                elif op not in (9, 15):
                    self.requests.append((op, self.arg))
                if op == 0:
                    assert self.digits == 7
                    self.stage, self.next_cmd = 0, 0x60
                    self.previous, self.reply, self.stale = self.reply, 0xd0 | self.error, 1
                    return
                if op in (8, 11):
                    self.packed_requests += 1
                    if not self.packed:
                        self.previous, self.reply, self.stale = self.reply, 0x56, 1
                        return
                if op in (4, 7):
                    writable = self.hard_mode if self.digits == 7 else self.saved[int(op == 7)][0]
                    assert writable == 2 and self.arg < len(self.target()) // 512
                    self.stream, self.index = bytearray(), 0
                    self.previous, self.reply, self.stale = self.reply, 0x50, 1
                    return
                if op == 15:
                    assert self.arg == 0xf57
                    self.clock_reads += 1
                    pending = self.clock_reads <= self.clock_pending
                    if pending or self.clock is None:
                        self.stage, self.next_cmd = 0, 0x60
                        self.previous, self.reply, self.stale = self.reply, 0x5d if pending else 0x5e, 1
                        return
                    data = self.clock
                    assert len(data) == 12
                elif op == 5:
                    status, data = self.configure()
                    if status:
                        self.previous, self.reply, self.stale = self.reply, 0x50 | status, 1
                        return
                    # Measure the image after a selection has replaced it.
                    data = bytearray(data)
                    for offset, image in () if self.arg >> 8 == 2 else ((0, self.image), (18, self.image_b)):
                        if data[offset] in (1, 2):
                            data[offset] |= {368640: 0x10, 737280: 0x20, 1474560: 0}[len(image)]
                elif op == 9:
                    assert self.arg == 0
                    self.hard_queries += 1
                    if self.hard_error:
                        self.previous, self.reply, self.stale = self.reply, 0x50 | self.hard_error, 1
                        return
                    data = self.hard_parameters()
                elif self.op == 1:
                    page, kind = divmod(self.arg, 16)
                    assert kind < 2
                    names = list(self.hard_disks) if kind else self.names
                    names = self.listed = names[16*page:16*page+16]
                    if not names:
                        self.previous, self.reply, self.stale = self.reply, 0x53, 1
                        return
                    data = bytes([len(names)]) + b''.join(n.ljust(17,b'\0') for n in names)
                    data = data.ljust(273, b'\0')
                else:
                    offset = self.arg*512
                    target = self.target()
                    assert op in (11,8) and self.arg < len(target) // 512
                    data = target[offset:offset+512]
                crc = binascii.crc_hqx(data,0xffff) ^ (self.corrupt == op)
                self.index = 0
                self.stream = data + crc.to_bytes(2,'little')
                if self.op in (8, 11):
                    words = []
                    for i in range(0, len(self.stream), 7):
                        group = self.stream[i:i+7]
                        words.append(sum((v >> 7) << (j+1) for j,v in enumerate(group)))
                        words.extend((v & 127) << 1 for v in group)
                    assert len(words) == 588
                    self.stream = bytes(words)
                reply = 0x50 | (self.error if op == 1 else 0)
        self.previous, self.reply, self.stale = self.reply, reply, 1

    def navigate(self, keys, cycles=320000):
        if isinstance(self, KeyboardIRQ):
            self.type_keys(keys)
        else:
            self.keys.extend(keys)
        self.advance(cycles)

    def open_catalog(self):
        self.navigate([0x13])          # BIOS Setup
        self.navigate([13])            # Drive A
        self.navigate([13])            # Select image

    def choose(self, index=0):
        self.open_catalog()
        self.navigate([6]*index + [13])
        self.navigate([27])
        self.restart()

    def restart(self):
        self.navigate([27])            # Exit & restart
        self.navigate([6])             # wait until Restart is visible
        self.navigate([13], cycles=1200000)
        assert 'F2 or DEL' in self.tft()[23], self.tft()
        self.tx.clear()

    def run_until(self, text, limit=80):
        for _ in range(limit):
            self.advance(200000)
            if text in self.tx:
                return
        raise AssertionError((text, self.tx[-180:], self.requests[-8:], self.commands[-12:]))

    @classmethod
    def boot_game(cls, game, writable=False, system=IMAGE):
        """Boot a protected DOS A: and make the game disk the current drive."""
        board = cls(image=system.read_bytes(), saved=[(1, b'OLD.IMG'),
                                                    (2 if writable else 1, b'TEST.IMG')])
        board.image_b[:] = game
        board.keys.append(13)
        board.run_until(b'\r\nA>', 220)
        board.command('B:')
        return board

    def command(self, text, marker=b'\r\nB>'):
        self.tx.clear()
        self.keys.extend(text.encode() + b'\r')
        self.run_until(marker, 220)
        return bytes(self.tx)


class SDTest(unittest.TestCase):
    def test_keyboard_irq_across_sd_boot_and_disk_reads(self):
        class IRQCard(KeyboardIRQ, CardBoard):
            pass

        for irq, mask in [(1, 0xec), (5, 0xce)]:
            with self.subTest(irq=irq):
                b = IRQCard(irq_mask=1 << irq)
                b.choose()
                b.type_keys(b'\r')
                b.run_until(b'A> ')
                b.advance(80000)
                self.assertEqual(b.pic_mask, mask)
                self.assertIn(0xf9, b.commands)
                count = b.interrupts.count(8 + irq)
                b.type_keys(b'dir\r')
                b.run_until(b'CITY.COM')
                self.assertGreater(b.interrupts.count(8 + irq), count)
                self.assertEqual(b.pic_mask, mask)
                self.assertTrue(b.packed_requests)
                self.assertFalse(b.absent_accesses)

    def test_boot_rejects_unpacked_only_module(self):
        b = CardBoard(packed=False, protected=True)
        b.choose()
        b.navigate([13], cycles=650000)
        self.assertEqual(b.packed_requests, 1)
        self.assertEqual(b.packed_words, 0)
        self.assertEqual(b.requests, [(5,0),(5,0),(1,0),(5,0x10),(5,0),(11,0)])
        self.assertIn('Update Smart IO', b.screen()[1])
        self.assertEqual(b.transact(fw.PING), b'\0')

    def test_empty_slot_can_return_to_uart(self):
        session = pc.Session(mask=1)
        b = session.board
        b.key(2)
        b.key(3)
        b.advance(160000)
        self.assertIn('Smart IO not ready', b.screen()[1])
        b.key(4)
        session.boot()
        session.until()
        self.assertIn(b'HOME8088 OS', session.output)

    def test_write_protection_and_read_crc(self):
        program = pc.com("""
            push ds
            pop es
            mov bx, buffer
            mov ax, 0301h
            mov cx, 1
            xor dx, dx
            int 13h
            jnc failed
            cmp ah, 3
            jne failed
            mov si, protected
            call print
            xor ah, ah
            int 16h
            mov bx, buffer
            mov ax, 0201h
            mov cx, 1
            xor dx, dx
            int 13h
            jnc failed
            cmp ah, 80h
            jne failed
            cmp byte [buffer], 5ah
            jne failed
            mov si, checked
            jmp print
        failed:
            mov si, error
        print:
            lodsb
            test al, al
            jz done
            mov ah, 0eh
            xor bx, bx
            int 10h
            jmp print
        done:
            ret
        protected: db 'RO PASS',13,10,0
        checked: db 'CRC PASS',13,10,0
        error: db 'DISK FAIL',13,10,0
        buffer: times 512 db 5ah
        """)
        image = pc.image_builder.build(fw.BIOS.with_name('os-boot.bin').read_bytes(),
            fw.BIOS.with_name('os-kernel.bin').read_bytes(), [('CHECK.COM', program)])
        b = CardBoard(image=image, protected=True)
        b.choose()
        b.keys.append(13)
        b.run_until(b'A> ')
        b.keys.extend(b'run check\r')
        b.run_until(b'RO PASS')
        b.corrupt = 11
        b.keys.append(13)
        b.run_until(b'CRC PASS')
        self.assertFalse(any(op == 4 for op, _ in b.requests))
        self.assertEqual(b.packed_requests, sum(op == 11 for op, _ in b.requests))

    def test_write_through_and_cache(self):
        program = pc.com("""
            push ds
            pop es
            mov cx, 4f11h
            mov dx, 0100h
            mov bx, buffer
            mov ax, 0202h
            int 13h
            jc failed
            mov bx, source
            mov ax, 0303h
            int 13h
            jnc failed
            cmp ah, 4
            jne failed
            mov ax, 0302h
            int 13h
            jc failed
            cmp ax, 2
            jne failed
            mov bx, buffer
            mov ax, 0202h
            int 13h
            jc failed
            mov si, source
            mov di, buffer
            mov cx, 512
            repe cmpsw
            jne failed
            mov ax, 0e23h
            xor bx, bx
            int 10h
        failed:
            ret
        source:
            %assign i 0
            %rep 1024
                db (i + (i >> 9)) & 255
                %assign i i+1
            %endrep
        buffer: times 1024 db 0
        """)
        image = pc.image_builder.build(fw.BIOS.with_name('os-boot.bin').read_bytes(),
            fw.BIOS.with_name('os-kernel.bin').read_bytes(), [('SAVE.COM', program)])
        b = CardBoard(image=image)
        b.choose()
        b.keys.append(13)
        b.run_until(b'A> ')
        b.keys.extend(b'run save\r')
        b.run_until(b'#')
        expected = bytes((i + (i >> 9)) & 255 for i in range(1024))
        self.assertEqual(b.image, image[:-1024] + expected)
        self.assertEqual([(op,n) for op,n in b.requests if n >= 2878 or op == 4],
                         [(11,2878),(11,2879),(4,2878),(4,2879)])

    def test_failed_write_discards_cache(self):
        program = pc.com("""
            push ds
            pop es
            mov cx, 4f12h
            mov dx, 0100h
            mov bx, buffer
            mov ax, 0201h
            int 13h
            jc failed
            inc byte [buffer]
            mov ax, 0301h
            int 13h
            jnc failed
            cmp ah, 20h
            jne failed
            mov ax, 0201h
            int 13h
            jc failed
            cmp byte [buffer], 0
            jne failed
            mov ax, 0e23h
            xor bx, bx
            int 10h
        failed:
            ret
        buffer: times 512 db 0
        """)
        image = pc.image_builder.build(fw.BIOS.with_name('os-boot.bin').read_bytes(),
            fw.BIOS.with_name('os-kernel.bin').read_bytes(), [('FAIL.COM', program)])
        b = CardBoard(image=image)
        b.write_error = 8
        b.choose()
        b.keys.append(13)
        b.run_until(b'A> ')
        b.keys.extend(b'run fail\r')
        b.run_until(b'#')
        self.assertEqual(b.image, image)
        self.assertEqual([op for op,n in b.requests if n == 2879], [11,4,11])

    def test_cached_reads_and_eviction(self):
        program = pc.com("""
            push ds
            pop es
            mov si, sequence
        next:
            lodsw
            test ax, ax
            jz passed
            push ax
            xor dx, dx
            mov cx, 18
            div cx
            mov cl, dl
            inc cl
            mov dh, al
            and dh, 1
            shr al, 1
            mov ch, al
            xor dl, dl
            mov bx, buffer
            mov ax, 0201h
            int 13h
            pop ax
            jc failed
            cmp ax, [buffer]
            jne failed
            mov word [buffer], 0
            jmp next
        failed:
            ret
        passed:
            mov ax, 0e23h
            xor bx, bx
            int 10h
            ret
        sequence:
            dw 2500, 2501, 2500, 2501
            %assign n 2502
            %rep 60
                dw n
                %assign n n+1
            %endrep
            dw 2500, 2500, 0
        buffer: times 512 db 0
        """)
        image = bytearray(pc.image_builder.build(fw.BIOS.with_name('os-boot.bin').read_bytes(),
            fw.BIOS.with_name('os-kernel.bin').read_bytes(), [('CACHE.COM', program)]))
        for n in range(2500, 2562):
            image[n*512:n*512+2] = n.to_bytes(2, 'little')
        b = CardBoard(image=image)
        b.choose()
        b.keys.append(13)
        b.run_until(b'A> ')
        b.keys.extend(b'run cache\r')
        b.run_until(b'#')
        self.assertEqual([n for op,n in b.requests if op == 11 and n >= 2500],
                         list(range(2500, 2562)) + [2500])

    def test_f2_leaves_catalog_on_video_and_status_on_lcd(self):
        b = CardBoard()
        b.open_catalog()
        b.keys.append(0x13)
        b.advance(120000)
        panel = b.screen()
        self.assertIn('SMART IO CONNECTED', panel[2])
        self.assertIn('► OLD.IMG', b.tft()[2])
        b.keys.extend([6, 6, 6])
        b.advance(50000)
        self.assertEqual(b.screen(), panel)
        self.assertNotIn('F2', b.tft()[24])
        b.keys.append(0x13)
        b.advance(180000)
        self.assertIn('► HOME8088.IMG', b.tft()[5])
        self.assertEqual(b.requests, [(5, 0), (5, 0), (1, 0)])

    def test_single_image_needs_no_navigation(self):
        b = CardBoard()
        b.names = [b'HOME8088.IMG']
        b.open_catalog()
        b.advance(200000)
        page = b.tft()
        self.assertIn('► HOME8088.IMG', page[2])
        self.assertFalse(any(page[3:24]))
        self.assertEqual(page[24], ' Enter Mount' + ' '*19 + 'Esc Back')

    def test_image_list_marks_the_mounted_file_and_esc_keeps_it(self):
        b = CardBoard(saved=[(2, b'OLD.IMG'), (1, b'DISK03.IMG')])
        b.names = [b'OLD.IMG.IMG', b'OLD.IMG'] + [f'DISK{i:02}.IMG'.encode() for i in range(6)] + [b'123456789012.IMG']
        b.navigate([0x13])
        b.navigate([13])
        drive = b.tft()
        colors = b.colors
        self.assertIn('Read / write', drive[6])
        self.assertIn('1.44 MB', drive[9])
        b.navigate([13])
        page = b.tft()
        self.assertEqual(page[0], ' DRIVE A: SELECT IMAGE')
        # Only this drive's exact file is tagged, whatever the other one holds.
        self.assertEqual([r for r in range(25) if 'mounted' in page[r]], [3])
        self.assertEqual(page[3], '   OLD.IMG' + ' '*22 + 'mounted')
        self.assertEqual((b.colors[3*40+3], b.colors[3*40+38]), (0x70, 0x71))
        self.assertEqual(b.colors[2*40:3*40], b'\x1f'*40)
        start = len(b.words)
        b.navigate([6])
        self.assertIn('► OLD.IMG', b.tft()[3])
        self.assertEqual(b.colors[3*40:4*40], b'\x1f'*40)
        self.assertEqual(b.colors[2*40:3*40], b'\x70'*40)
        b.navigate([6]*7)
        self.assertNotIn((14, 0x46), b.words[start:])
        page = b.tft()
        self.assertIn('► 123456789012.IMG', page[10])
        self.assertEqual(sum('►' in row for row in page), 1)
        b.online = False
        b.advance(300000)
        b.online = True
        b.advance(500000)
        self.assertEqual(b.tft(), page)
        b.navigate([27])
        self.assertEqual(b.tft(), drive)
        self.assertEqual(b.colors, colors)
        self.assertEqual(b.requests, [(5, 0), (5, 0), (1, 0)])

    def test_full_catalog_without_lcd(self):
        b = CardBoard(lcd_present=False)
        b.names = [f'DISK{i:02}.IMG'.encode() for i in range(16)]
        b.open_catalog()
        b.advance(300000)
        def check(selected):
            rows = b.tft()[2:18]
            self.assertEqual([row[3:] for row in rows], [n.decode() for n in b.names])
            self.assertEqual([row[1] for row in rows].index('►'), selected)
        check(0)
        b.keys.extend([6]*15)
        b.advance(350000)
        check(15)
        b.navigate([6])              # the list does not wrap
        check(15)
        b.navigate([5]*8)
        check(7)
        b.navigate([6]*8)
        b.navigate([13])
        self.assertIn('DISK15.IMG', b.tft()[3])
        b.navigate([27])
        b.restart()
        b.navigate([13])
        b.run_until(b'A> ')
        self.assertEqual(b.requests[3], (5,0x1f))
        self.assertIn(b'HOME8088 OS', b.text())

    def test_sd_finishes_pending_session_before_taking_mailbox(self):
        # Drop a video strobe so the next peek starts a new F0h session.
        # Like the QNX loader, read a sector before the next video call.
        class LostLink(CardBoard):
            dropped = None

            def output(self, cpu, port, size, value, user):
                if port == 0xc0 and value == 0x87 and self.mode == 'video':
                    self.dropped = len(self.commands)
                    self.mode, self.reply, self.stale = None, 0xff, 0
                    return
                super().output(cpu, port, size, value, user)

        sector = pc.com('''
            mov ax, 0e7eh
            int 10h
            mov ah, 1
            int 16h
            xor dx, dx
            mov es, dx
            mov bx, 1000h
            mov cx, 2
            mov ax, 0201h
            int 13h
            jc fail
            mov ax, 0e56h
            int 10h
        fail:
            jmp $
            times 510 - ($ - $$) db 0
            dw 0aa55h
        ''')
        b = LostLink(image=sector.ljust(1474560, b'\0'))
        b.choose()
        b.keys.append(13)
        b.run_until(b'V', limit=10)
        self.assertIsNotNone(b.dropped)
        self.assertEqual(b.commands[b.dropped:b.dropped+2], [0xf0, 0xf5])
        self.assertIn((11, 1), b.requests)
        self.assertEqual(b.text(), b'V')

    def test_keyboard_and_storage_without_video_session(self):
        class NoVideoCard(CardBoard):
            def output(self, cpu, port, size, value, user):
                if port == 0xc0 and value == 0xf5 and self.mode == 'hello':
                    return  # supports F1 and F6 only
                return super().output(cpu, port, size, value, user)

        b = NoVideoCard(ram_mask=0b101, saved=[(2, b'HOME8088.IMG'), (0, b'')])
        b.navigate([13], cycles=500000)
        self.assertEqual(b.requests, [])
        self.assertEqual(b.transact(fw.PING), b'\0')

        b = NoVideoCard(ram_mask=1, saved=[(2, b'HOME8088.IMG'), (0, b'')])
        b.names = [b'HOME8088.IMG']
        b.advance(500000)
        self.assertEqual(b.requests, [])
        self.assertEqual(b.screen()[2].strip(), 'SMART IO CONNECTED')
        b.keys.append(13)
        b.run_until(b'A> ')
        self.assertIn(b'UART CONSOLE 80X25', bytes(b.lcd))
        self.assertIn(b'HOME8088.IMG', bytes(b.lcd))
        b.keys.extend(b'dir\r')
        b.run_until(b'CITY.COM')
        self.assertEqual(b.words, [])

    def test_autonomous_boot(self):
        b = CardBoard()
        b.open_catalog()
        self.assertIn('► OLD.IMG', b.tft()[2])
        self.assertIn('SMART IO CONNECTED', b.screen()[2])
        start = len(b.words)
        b.keys.extend(b'\x06'*3)
        b.advance(50000)
        self.assertIn('► HOME8088.IMG', b.tft()[5])
        # Only rows the pointer passed need new cells, not the page.
        self.assertLessEqual(sum(op == 12 for op, _ in b.words[start:]), 6*40)
        b.navigate([13])
        self.assertIn('HOME8088.IMG', b.tft()[3])
        self.assertNotIn(b'HOME8088 OS', b.tx)
        b.navigate([27])
        b.restart()
        b.navigate([13])
        b.run_until(b'A> ')
        self.assertIn(b'HOME8088 OS', b.text())
        self.assertGreater(b.packed_requests, 0)
        self.assertEqual(b.packed_words, 588 * b.packed_requests)
        self.assertEqual(b.requests[:7], [(5,0),(5,0),(1,0),(5,0x13),(5,0),(11,0),(11,1)])
        self.assertIn(b'MICROSD A: READ/WR', bytes(b.lcd))
        self.assertIn(b'HOME8088.IMG', bytes(b.lcd))
        b.keys.extend(b'dir\r')
        b.run_until(b'CITY.COM')
        self.assertIn((11, 19), b.requests)
        self.assertFalse(b.absent_accesses)

    def test_missing_and_corrupt(self):
        for error, corrupt, title in [(1,0,'SD card not ready'),(2,0,'Cannot mount FAT'),
                                     (3,0,'No images'),(0,1,'Smart IO not ready')]:
            b = CardBoard()
            b.error, b.corrupt = error, corrupt
            b.open_catalog()
            self.assertEqual(b.screen()[1].strip(), title)
            self.assertEqual(b.tft()[2][21:], title)
            self.assertEqual(b.tft()[5][21:], 'Put .IMG in root' if error == 3 else '')
            b.keys.append(27)
            b.advance(50000)
            b.advance(200000)
            self.assertIn('► Drive A', b.tft()[2])
            self.assertEqual(b.transact(fw.PING), b'\0')

    def test_invalid_signature_stays_in_menu(self):
        b = CardBoard(image=bytes(1474560))
        b.choose()
        b.keys.append(13)
        b.advance(380000)
        self.assertIn('Invalid boot image', b.screen()[1])
        self.assertEqual(b.transact(fw.PING), b'\0')

    @unittest.skipUnless(IMAGE.exists(), 'requires local MS-DOS image')
    def test_msdos_file_survives_reboot(self):
        image = IMAGE.read_bytes()
        for command in (b'copy hello.txt saved.txt\r', b'type saved.txt\r'):
            b = CardBoard(image=image)
            b.choose()
            b.keys.append(13)
            b.run_until(b'\r\nA>', 220)
            b.tx.clear()
            b.keys.extend(command)
            b.run_until(b'\r\nA>', 220)
            if command.startswith(b'copy'):
                self.assertTrue(any(op == 4 for op, _ in b.requests))
                image = bytes(b.image)
            else:
                self.assertIn(b'Reading a file through Microsoft MS-DOS', b.tx)

    @unittest.skipUnless(IMAGE.exists(), 'requires local MS-DOS image')
    def test_msdos_empty_lines_irq6(self):
        class IRQCard(KeyboardIRQ, CardBoard):
            pass

        b = IRQCard(image=IMAGE.read_bytes(), irq_mask=0x40, initial_ram=b'X' * 655360)
        b.choose()
        b.type_keys(b'\r')
        prompt = b'\r\nA>'
        b.run_until(prompt, 220)
        # CP437 superscript n and black square seen after A> on the display.
        b.rx.extend(b'\xfc\xfe')
        b.advance(100000)
        self.assertEqual(b.text().split(prompt, 1)[1], b'')
        self.assertEqual(b.pic_mask, 0xae)
        for _ in range(6):
            start = len(b.text())
            b.tx.clear()
            b.rx.extend(b'\x00\x80\xfe\xff')
            b.type_keys(b'\r')
            b.run_until(b'A>')
            b.advance(100000)
            self.assertEqual(b.tx, b'\r\r\nA>')
            self.assertEqual(b.text()[start:], b.tx)
        b.rx.extend(b'ver\r')
        b.run_until(VERSION)

    @unittest.skipUnless(IMAGE.exists(), 'requires local MS-DOS image')
    def test_msdos_no_host(self):
        b = CardBoard(image=IMAGE.read_bytes())
        b.choose()
        b.keys.append(13)
        b.run_until(b'\r\nA>', 220)
        b.tx.clear()
        b.keys.extend(b'ver\r')
        b.run_until(VERSION)
        self.assertIn(VERSION,b.text())
