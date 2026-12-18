"""SD SPI is modeled at the U4/U8 boundary. The 8088 runs the actual ROM and images."""
import binascii
import unittest
import test_pc as pc
from test_smart_keyboard import VideoBoard, fw, IMAGE

ZORK = fw.BIOS.with_name('msdos20-zork.img')


class CardBoard(VideoBoard):
    def __init__(self, image=None, packed=True, **options):
        self.packed = packed
        self.packed_requests = 0
        self.packed_words = 0
        self.image = image or fw.BIOS.with_name('home8088.img').read_bytes()
        self.requests = []
        self.stream = b''
        self.error = self.corrupt = 0
        self.names = [b'OLD.IMG', b'TEST.IMG', b'ABC.IMG', b'HOME8088.IMG']
        super().__init__(ram_mask=31, pic=True, pit='running', irq_delivery='working', **options)

    def output(self, cpu, port, size, value, user):
        if port == 0xc0 and value == 0x60 and self.mode == 'video':
            # The first poll must never mistake a stale CRC for a key.
            assert self.reply & 0x80, (self.reply, self.requests[-1:])
        if port != 0xc0 or (value != 0xf6 and not 0x10 <= value <= 0x51):
            return super().output(cpu,port,size,value,user)
        if value == 0xf6:
            self.stage = 1
            reply = 0x7f
        elif value in (0x50,0x51):
            assert self.stage == 5 and value == 0x50 + self.index % 2
            if self.op == 11:
                reply = self.stream[self.index] | (1 - self.index % 2)
                self.packed_words += 1
            else:
                c = self.stream[self.index // 2]
                reply = (0xb0 | c >> 4) if value == 0x50 else (0xc0 | (c & 15))
            self.index += 1
            self.next_cmd = 0x60
        else:
            assert value >> 4 == self.stage
            if self.stage == 1:
                self.op, self.arg = value & 15, 0
            else:
                self.arg = (self.arg << 4) | (value & 15)
            reply = 0xa0 | self.stage
            self.stage += 1
            if self.stage == 5:
                if self.op == 11:
                    self.packed_requests += 1
                    if not self.packed:
                        self.previous, self.reply, self.stale = self.reply, 0x56, 1
                        return
                op = 3 if self.op == 11 else self.op
                self.requests.append((op,self.arg))
                if self.op == 1:
                    data = bytes([len(self.names)]) + b''.join(n.ljust(17,b'\0') for n in self.names)
                    data = data.ljust(273, b'\0')
                else:
                    assert op in (2,3) and self.arg < 2880
                    offset = 0 if self.op == 2 else self.arg*512
                    data = self.image[offset:offset+512]
                crc = binascii.crc_hqx(data,0xffff) ^ (self.corrupt == op)
                self.index = 0
                self.stream = data + crc.to_bytes(2,'little')
                if self.op == 11:
                    words = []
                    for i in range(0, len(self.stream), 7):
                        group = self.stream[i:i+7]
                        words.append(sum((v >> 7) << (j+1) for j,v in enumerate(group)))
                        words.extend((v & 127) << 1 for v in group)
                    assert len(words) == 588
                    self.stream = bytes(words)
                reply = 0x50 | self.error
        self.previous, self.reply, self.stale = self.reply, reply, 1

    def choose(self):
        self.keys.extend(b'\r\x06\r')
        self.advance(260000)

    def run_until(self, text, limit=80):
        for _ in range(limit):
            self.advance(200000)
            if text in self.tx:
                return
        raise AssertionError((text, self.tx[-180:], self.requests[-8:], self.commands[-12:]))


class SDTest(unittest.TestCase):
    def test_legacy_read_negotiated_once(self):
        b = CardBoard(packed=False)
        b.choose()
        b.keys.append(13)
        b.run_until(b'A> ')
        self.assertEqual(b.packed_requests, 1)
        self.assertEqual(b.packed_words, 0)
        self.assertIn(b'HOME8088 OS', b.text())

    def test_empty_slot_can_return_to_uart(self):
        session = pc.Session(mask=1)
        b = session.board
        b.key(3)
        b.key(2)
        b.key(3)
        b.advance(160000)
        self.assertIn('Smart IO unavailable', b.screen()[1])
        b.key(4)
        b.key(4)
        session.boot(menu=True)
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
        b = CardBoard(image=image)
        b.choose()
        b.keys.append(13)
        b.run_until(b'A> ')
        b.keys.extend(b'run check\r')
        b.run_until(b'RO PASS')
        b.corrupt = 3
        b.keys.append(13)
        b.run_until(b'CRC PASS')
        self.assertEqual(b.packed_requests, sum(op == 3 for op, _ in b.requests))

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
        self.assertEqual([n for op,n in b.requests if op == 3 and n >= 2500],
                         list(range(2500, 2562)) + [2500])

    @unittest.skipUnless(ZORK.exists(), 'requires local MS-DOS Zork image')
    def test_zork_sd_boot_and_look(self):
        b = CardBoard(image=ZORK.read_bytes())
        b.choose()
        b.keys.append(13)
        b.run_until(b'MS-DOS Version  2.00\r\n\r\nA>', 220)
        for command, limit in [(b'zork1\r', 80), (b'look\r', 14)]:
            b.tx.clear()
            b.requests.clear()
            b.keys.extend(command)
            b.run_until(b'\r\n>', 220)
            self.assertIn(b'West of House', b.tx)
            self.assertLessEqual(len(b.requests), limit)
            self.assertLessEqual(b.requests.count((3, 17)), 1)
        self.assertIn(b'small mailbox', b.text())
        self.assertFalse(b.absent_accesses)

    def test_autonomous_boot(self):
        b = CardBoard()
        b.choose()
        self.assertIn('> OLD.IMG', b.screen()[1])
        b.keys.extend(b'\x06'*3)
        b.advance(50000)
        self.assertIn('> HOME8088.IMG', b.screen()[3])
        b.keys.append(13)
        b.run_until(b'A> ')
        self.assertIn(b'HOME8088 OS', b.text())
        self.assertGreater(b.packed_requests, 0)
        self.assertEqual(b.packed_words, 588 * b.packed_requests)
        self.assertEqual(b.requests[:3], [(1,0),(2,3),(3,1)])
        self.assertIn(b'MICROSD A: READ ONLY', bytes(b.lcd))
        b.keys.extend(b'dir\r')
        b.run_until(b'CITY.COM')
        self.assertTrue(any(op == 3 and arg >= 35 for op,arg in b.requests))
        self.assertFalse(b.absent_accesses)

    def test_missing_and_corrupt(self):
        for error, corrupt, title in [(1,0,'SD card not ready'),(2,0,'Cannot mount FAT'),
                                     (3,0,'No 1.44 MB images'),(0,1,'Smart IO unavailable')]:
            b = CardBoard()
            b.error, b.corrupt = error, corrupt
            b.choose()
            self.assertEqual(b.screen()[1].strip(), title)
            b.keys.extend(b'\x1b\x1b')
            b.advance(50000)
            self.assertIn('8088 MAINBOARD', b.screen()[0])
            self.assertEqual(b.transact(fw.PING), b'\0')

    def test_invalid_signature_stays_in_menu(self):
        b = CardBoard(image=bytes(1474560))
        b.choose()
        b.keys.append(13)
        b.advance(380000)
        self.assertIn('Invalid boot image', b.screen()[1])
        self.assertEqual(b.transact(fw.PING), b'\0')

    @unittest.skipUnless(IMAGE.exists(), 'requires local MS-DOS image')
    def test_msdos_no_host(self):
        b = CardBoard(image=IMAGE.read_bytes())
        b.choose()
        b.keys.append(13)
        b.run_until(b'MS-DOS Version  2.00\r\n\r\nA>', 220)
        b.tx.clear()
        b.keys.extend(b'ver\r')
        b.run_until(b'MS-DOS Version  2.00')
        self.assertIn(b'MS-DOS Version  2.00',b.text())
