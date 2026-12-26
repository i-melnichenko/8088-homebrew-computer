"""PC BIOS boot path and native OS tests, executing the real ROM and FAT12 image."""
import importlib.util
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path
import test_bios as fw
from unicorn.x86_const import UC_X86_REG_CS, UC_X86_REG_IP

spec = importlib.util.spec_from_file_location('os_image', fw.BIOS.parent.parent/'scripts/make-os-image.py')
image_builder = importlib.util.module_from_spec(spec)
spec.loader.exec_module(image_builder)

# Standard 1.44 MB FAT12 layout. Keep test expectations independent of the builder.
ROOT = slice(19*512, 33*512)


def root_entry(image, name):
    return next(i for i in range(ROOT.start, ROOT.stop, 32) if image[i:i+11] == name)


def first_sector(image, entry):
    return 33 + struct.unpack_from('<H', image, entry+26)[0] - 2


def move_first_cluster(image, name, target):
    """Relocate a multi-sector file's first cluster to a free, even cluster."""
    entry = root_entry(image, name)
    old = first_sector(image, entry)
    new = 33 + target - 2
    image[new*512:(new+1)*512] = image[old*512:(old+1)*512]
    image[old*512:(old+1)*512] = bytes(512)
    struct.pack_into('<H', image, entry+26, target)
    for base in (512, 10*512):
        source = old - 33 + 2
        pos = base + source + source//2
        pair = struct.unpack_from('<H', image, pos)[0]
        shift = 4 if source & 1 else 0
        following = (pair >> shift) & 0xfff
        struct.pack_into('<H', image, pos, pair & ~(0xfff << shift))
        pos = base + target + target//2
        word = struct.unpack_from('<H', image, pos)[0]
        assert target % 2 == 0 and not word & 0xfff
        struct.pack_into('<H', image, pos, word | following)


def com(source):
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp)
        (path/'p.asm').write_text('BITS 16\nCPU 8086\nORG 100h\n'+source)
        subprocess.run(['nasm','-f','bin','-o',str(path/'p.com'),str(path/'p.asm')],check=True)
        return (path/'p.com').read_bytes()


class Session:
    def __init__(self, image=None, mask=3, writable=False):
        self.board = fw.Board(ram_mask=mask, pic=True, pit='running', irq_delivery='working')
        self.board.absent_accesses.clear()
        self.image = image or fw.BIOS.with_name('home8088.img').read_bytes()
        self.writable = writable
        self.write_error = 0
        self.read_error_lbas = set()
        if writable:
            self.image = bytearray(self.image)
        self.output = bytearray()
        self.sectors = []

    def boot(self):
        assert self.board.transact(fw.KEYBOARD_MODE,b'\2') == b'\0\0'
        mount = b'\1' if self.writable else b''
        if len(self.image) in (368640, 737280):
            mount = bytes([self.writable, 1 if len(self.image) == 368640 else 2])
        assert self.board.transact(fw.DISK_MOUNT, mount) == b'\0'
        assert self.board.transact(fw.DISK_BOOT) == b'\0'

    def step(self, duplicate=False):
        b = self.board
        poll = b.transact(fw.DISK_POLL)
        assert len(poll) == 8 and poll[0] == 0
        if poll[1] == 2:
            assert self.writable
            ident,lba,offset = struct.unpack('<3H',poll[2:])
            assert offset == 0 and lba < len(self.image) // 512
            if duplicate:
                assert b.transact(fw.DISK_WRITE_ACK,struct.pack('<HB',ident^65535,0)) == b'\x12'
                assert b.transact(fw.DISK_WRITE_DATA,struct.pack('<HH',ident,512)) == b'\x12'
                assert b.transact(fw.DISK_DATA,struct.pack('<HHB',ident,0,0)+b'X') == b'\x12'
            data = bytearray()
            for pos in range(0,512,120):
                request = struct.pack('<HH',ident,pos)
                reply = b.transact(fw.DISK_WRITE_DATA,request)
                assert reply[:5] == b'\0'+request
                assert len(reply) == 5+min(120,512-pos)
                if duplicate:
                    assert b.transact(fw.DISK_WRITE_DATA,request) == reply
                data += reply[5:]
            if not self.write_error:
                self.image[lba*512:(lba+1)*512] = data
            ack = struct.pack('<HB',ident,self.write_error)
            assert b.transact(fw.DISK_WRITE_ACK,ack) == b'\0'
            if duplicate:
                assert b.transact(fw.DISK_WRITE_ACK,ack) == b'\0'
        elif poll[1]:
            ident,lba,offset = struct.unpack('<3H',poll[2:])
            self.sectors.append(lba)
            assert lba < len(self.image) // 512 and offset < 512
            if lba in self.read_error_lbas:
                assert b.transact(fw.DISK_DATA,struct.pack('<HHB',ident,offset,0x80)) == b'\0'
            else:
                for pos in range(offset,512,120):
                    data = struct.pack('<HHB',ident,pos,0)+self.image[lba*512+pos:lba*512+min(pos+120,512)]
                    assert b.transact(fw.DISK_DATA,data) == b'\0'
                    if duplicate:
                        assert b.transact(fw.DISK_DATA,data) == b'\0'
                b.cpu.ctl_flush_tb()
        self.output += b.transact(fw.TERMINAL_POLL)[2:]

    def until(self, marker=b'A> ', limit=220):
        start = len(self.output)
        for _ in range(limit):
            self.step()
            if marker in self.output[start:]:
                return bytes(self.output[start:])
        raise AssertionError(f'No {marker!r}: {bytes(self.output[start:])!r}')

    def type(self, text):
        for c in text:
            assert self.board.transact(fw.KEYBOARD_EVENT,bytes((c,0)))[0] == 0

    def command(self, text):
        self.type(text.encode()+b'\r')
        return self.until()


class PCBootTest(unittest.TestCase):
    def test_lcd_disk_mode_at_boot_and_after_console_clear(self):
        program = com('mov ax, 3\nint 10h\nret\n')
        image = image_builder.build(fw.BIOS.with_name('os-boot.bin').read_bytes(),
            fw.BIOS.with_name('os-kernel.bin').read_bytes(), [('CLEAR.COM', program)])
        for mask in (1, 3):
            for writable in (False, True):
                with self.subTest(mask=mask, writable=writable):
                    session = Session(image, mask=mask, writable=writable)
                    session.boot()
                    session.until()
                    expected = (b'DISK A: READ/WRITE' if writable else
                                b'DISK A: READ ONLY').ljust(20)
                    self.assertEqual(bytes(session.board.lcd[0x14:0x28]), expected)
                    session.board.lcd[0x14:0x28] = b'X' * 20
                    session.command('RUN CLEAR')
                    self.assertEqual(bytes(session.board.lcd[0x14:0x28]), expected)

    def test_boot_shell_directory_and_applications_with_private_stacks(self):
        session = Session()
        session.boot()
        self.assertIn(b'HOME8088 OS 0.1',session.until())
        self.assertEqual(session.sectors[:12], [*range(10), 19, 33])
        self.assertEqual(struct.unpack('<H',session.board.cpu.mem_read(0x413,2))[0],224)
        self.assertEqual(struct.unpack('<H',session.board.cpu.mem_read(0x4f0,2))[0],0x3000)
        self.assertIn(b'224 KiB conventional RAM',session.command('mem'))
        self.assertIn(b'RUN name',session.command('help'))
        directory = session.command('dir')
        self.assertNotIn(b'KERNEL.SYS', directory)
        for name in (b'CITY.COM', b'TIMER.COM', b'TERMINAL.COM', b'VIDEO.COM'):
            self.assertIn(name,directory)
        self.assertNotIn(b'KBD.COM', directory)
        self.assertNotIn(b'KBD5.COM', directory)
        self.assertNotIn(b'OTA.COM', directory)
        self.assertNotIn(b'OTA5.COM', directory)
        self.assertIn(b'Program not found',session.command('run missing'))
        for name, marker in (('terminal',b'UART-to-LCD terminal ready'),
                             ('city',b'CITY LIGHTS'),('timer',b'TIMER: display on LCD.'),
                             ('video', b'Video mode unavailable')):
            session.type(('run '+name+'\r').encode())
            session.until(marker)
            session.type(b'\x1b')
            session.until()
            self.assertIn(b'224 KiB',session.command('mem'))
        self.assertTrue(session.board.hardware_irqs)
        self.assertFalse(session.board.absent_accesses)

    def test_city_animation_is_lcd_only(self):
        session = Session()
        session.boot()
        session.until()
        start = len(session.output)
        session.type(b'run city\r')
        session.until(b'CITY LIGHTS: animation on LCD.')
        frames = set()
        for _ in range(60):
            session.step()
            frames.add(bytes(session.board.lcd))
        self.assertGreater(len(frames), 1)
        self.assertNotIn(b'\x1b', session.output[start:])
        self.assertNotIn(b'CITY LIGHTS: exit.', session.output[start:])
        session.type(b'\x1b')
        self.assertIn(b'CITY LIGHTS: exit.', session.until())

    def test_timer_controls_countdown_and_return_to_shell(self):
        session = Session()
        session.boot()
        session.until()
        def lcd_until(marker):
            for _ in range(220):
                session.step()
                if marker in session.board.lcd:
                    return
            self.fail(f'LCD did not show {marker!r}')

        app_start = len(session.output)
        session.type(b'run timer\r')
        session.until(b'TIMER: READY')
        session.type(b'-')
        session.until(b'00:30')
        session.type(b'\r')
        session.until(b'RUNNING')
        session.type(b'\r')
        session.until(b'PAUSED')
        session.step()
        paused_time = bytes(session.board.lcd[0x40:0x45])
        for _ in range(5):
            session.step()
        self.assertEqual(bytes(session.board.lcd[0x40:0x45]), paused_time)
        session.type(b'r')
        session.until(b'TIMER: READY')
        session.type(b'\r')
        session.until(b'RUNNING')
        lcd_until(b'00:29')
        # Advance the real BIOS clock by >30 seconds without waiting for
        # millions of emulated instructions; exercise countdown catch-up.
        cpu = session.board.cpu
        bank = struct.unpack('<H', cpu.mem_read(0x4f0, 2))[0] * 16
        ticks = struct.unpack('<I', cpu.mem_read(bank + 0x8002, 4))[0]
        cpu.mem_write(bank + 0x8002, struct.pack('<I', ticks + 600))
        session.until(b'DONE!')
        lcd_until(b'00:00')
        self.assertNotIn(b'\x1b', session.output[app_start:])
        self.assertNotIn(b'00:29', session.output[app_start:])
        self.assertEqual(bytes(session.board.lcd[0x40:0x45]), b'00:00')
        session.type(b'\x1b')
        session.until()
        self.assertIn(b'224 KiB', session.command('mem'))

    def test_one_bank_and_uart_direct_boot(self):
        session = Session(mask=1)
        session.boot()
        session.until()
        self.assertEqual(session.board.transact(fw.DISK_BOOT,sequence=0),b'\x0b')
        self.assertIn(b'96 KiB conventional RAM',session.command('mem'))
        self.assertIn(b'CITY.COM',session.command('dir'))

    def test_duplicate_chunks_and_invalid_boot_signature(self):
        image = bytearray(fw.BIOS.with_name('home8088.img').read_bytes())
        image[510:512] = b'XX'
        session = Session(bytes(image))
        session.boot()
        session.step(duplicate=True)
        session.until(b'BOOT FAILED')

    def test_disk_validation_and_retries_across_sector_handoffs(self):
        session = Session(mask=1)
        session.boot()
        board = session.board
        self.assertEqual(board.transact(fw.DISK_BOOT,sequence=2),b'\0')
        pending = board.transact(fw.DISK_POLL)
        ident,lba,offset = struct.unpack('<3H',pending[2:])
        self.assertEqual((lba,offset),(0,0))
        for payload in (struct.pack('<HHB',ident,1,0)+b'X',
                        struct.pack('<HHB',ident+1,0,0)+b'X',
                        struct.pack('<HHB',ident,0,0)):
            self.assertEqual(board.transact(fw.DISK_DATA,payload),b'\x12')
        first = struct.pack('<HHB',ident,0,0)+session.image[:120]
        self.assertEqual(board.transact(fw.DISK_DATA,first),b'\0')
        changed = first[:-1]+bytes([first[-1]^1])
        self.assertEqual(board.transact(fw.DISK_DATA,changed),b'\x12')
        for _ in range(220):
            session.step(duplicate=True)
            if b'A> ' in session.output:
                break
        self.assertIn(b'HOME8088 OS',session.output)
        self.assertIn(b'A> ',session.output)

    def test_fragmented_large_com_overwrites_old_bios_region_safely(self):
        program = com("""
            mov si, message
        next:
            lodsb
            test al, al
            jz done
            mov ah, 0eh
            xor bx, bx
            int 10h
            jmp next
        done:
            ret
        message: db 'LARGE COM PASS',13,10,0
        times 5000h-($-$$) db 0a5h
        """)
        image = bytearray(image_builder.build(fw.BIOS.with_name('os-boot.bin').read_bytes(),
            fw.BIOS.with_name('os-kernel.bin').read_bytes(), [('LARGE.COM',program)]))
        move_first_cluster(image, b'KERNEL  SYS', 2802)
        move_first_cluster(image, b'LARGE   COM', 2800)
        session=Session(bytes(image),mask=1)
        session.boot()
        session.until()
        self.assertIn(b'LARGE COM PASS',session.command('run large'))
        self.assertEqual(bytes(session.board.cpu.mem_read(0x8000,16)),b'\xa5'*16)
        self.assertIn(b'96 KiB',session.command('mem'))

    def test_boot_rejects_bad_system_chain(self):
        for value in (0xfff, 2, 2849):  # truncated, loop, beyond last cluster
            image = bytearray(fw.BIOS.with_name('home8088.img').read_bytes())
            for base in (512, 10*512):
                word = struct.unpack_from('<H', image, base+3)[0]
                struct.pack_into('<H', image, base+3, (word & 0xf000) | value)
            session = Session(image)
            session.boot()
            session.until(b'Kernel read failed')
            self.assertNotIn(b'HOME8088 OS', session.output)

    def test_boot_requires_timer_and_terminal(self):
        for mask,pic,pit in ((1,None,'running'),(1,True,None)):
            with self.subTest(mask=mask,pic=pic,pit=pit):
                board = fw.Board(ram_mask=mask,pic=pic,pit=pit,irq_delivery='working')
                self.assertNotEqual(board.transact(fw.DISK_BOOT),b'\0')
                self.assertEqual(board.transact(fw.KEYBOARD_MODE,b'\2'),b'\0\0')
                mount = board.transact(fw.DISK_MOUNT)
                self.assertEqual(mount,b'\0')
                self.assertEqual(board.transact(fw.DISK_BOOT),b'\x12')

    def test_disk_bounds_readonly_status_and_native_com_return(self):
        program = com('''
            mov ax, 1500h           ; no change line over UART
            xor dx, dx
            int 13h
            jc failed
            cmp ah, 1
            jne failed
            mov ax, 1600h
            int 13h
            jc failed
            cmp ah, 0
            jne failed
            mov ax, 1600h
            inc dx                  ; and no drive B
            int 13h
            jnc failed
            cmp ah, 1
            jne failed
            mov ax, 0301h
            xor dx, dx
            int 13h
            jnc failed
            cmp ah, 3
            jne failed
            mov ax, 0401h           ; verify without a buffer
            mov cx, 1
            xor dx, dx
            int 13h
            jc failed
            cmp ax, 1
            jne failed
            int 11h
            cmp ax, 0221h           ; one drive, 80x25 color, COM1
            jne failed
            mov ax, 0201h
            mov cx, 5001h
            xor dx, dx
            int 13h
            jnc failed
            mov ax, 0201h
            mov cx, 1
            xor dx, dx
            xor bx, bx
            xor ax, ax
            mov es, ax
            mov ax, 0201h
            int 13h
            jnc failed
            mov si, passed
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
        passed: db 'DISK CHECK PASS',13,10,0
        error: db 'DISK CHECK FAIL',13,10,0
        ''')
        image = image_builder.build(fw.BIOS.with_name('os-boot.bin').read_bytes(),
            fw.BIOS.with_name('os-kernel.bin').read_bytes(), [('CHECK.COM',program)])
        session = Session(image)
        session.boot()
        session.until()
        self.assertIn(b'DISK CHECK PASS',session.command('run check'))


class PCIdentityTest(unittest.TestCase):
    def test_system_configuration_in_rom(self):
        helper = fw.FirmwareTest()
        helper.board = fw.Board()
        result = helper.run_api('''
            mov ax, 2000h
            mov es, ax
            mov bx, 1234h
            mov ax, 0c05ah
            std
            stc
            int 15h
            pushf
            pop word [results]
            cld
            mov [results+2], ax
            mov [results+4], es
            mov [results+6], bx
            mov si, bx
            mov di, results+8
            mov cx, 5
        read_table:
            mov ax, [es:si]
            mov [di], ax
            add si, 2
            add di, 2
            loop read_table
        ''')
        flags, ax, es, bx = struct.unpack('<4H', result[:8])
        self.assertEqual(flags & 0x601, 0x600)  # CF cleared, IF and DF preserved
        self.assertEqual((ax, es, bx), (0x005a, 0xf000, 0xe6f5))
        self.assertEqual(result[8:18], bytes.fromhex('08 00 FE 00 00 00 00 00 00 00'))
        self.assertEqual(result[10], fw.BIOS.read_bytes()[0x7ffe])

    def test_unsupported_system_service_preserves_pointer(self):
        helper = fw.FirmwareTest()
        helper.board = fw.Board()
        result = helper.run_api('''
            mov ax, 2000h
            mov es, ax
            mov bx, 1234h
            mov ax, 0c15ah         ; no extended BIOS data area
            clc
            int 15h
            pushf
            pop word [results]
            mov [results+2], ax
            mov [results+4], es
            mov [results+6], bx
        ''')
        flags, ax, es, bx = struct.unpack('<4H', result[:8])
        self.assertTrue(flags & 1)
        self.assertEqual((ax, es, bx), (0x865a, 0x2000, 0x1234))

    def test_model_date_and_missing_printer(self):
        rom = fw.BIOS.read_bytes()
        self.assertEqual(rom[0x7ff0:0x7ff5], b'\xea\0\0\0\xf8')
        self.assertRegex(rom[0x7ff5:0x7ffd], rb'^[01]\d/[0-3]\d/\d\d$')
        self.assertEqual(rom[0x7ffe], 0xfe)
        helper = fw.FirmwareTest()
        helper.board = fw.Board()
        result = helper.run_api('''
            mov ax, 0041h
            xor dx, dx
            stc
            int 17h
            pushf
            pop word [results]
            mov [results+2], ax
            mov ah, 2
            int 17h
            mov [results+4], ax
        ''')
        flags, printed, status = struct.unpack('<3H', result[:6])
        self.assertTrue(flags & 1)      # as on the PC only AH changes
        self.assertEqual((printed, status), (0x141, 0x141))


class PCTimeTest(unittest.TestCase):
    def test_api_and_irqs_do_not_depend_on_application_ss(self):
        helper = fw.FirmwareTest()
        helper.board = fw.Board(pic=True,pit='running',irq_delivery='working')
        untouched = bytes(helper.board.cpu.mem_read(0x28000,16))
        result = helper.run_api('''
            mov ax, ss
            mov [old_ss], ax
            mov [old_sp], sp
            cli
            mov ax, 2000h
            mov ss, ax
            mov sp, 0fff0h
            sti
            int 12h
            mov [results], ax
            mov cx, 120
            bios_delay
            bios_ticks
            mov [results+2], ax
            bios_runtime_info
            mov [results+4], dx
            cli
            mov ax, [old_ss]
            mov ss, ax
            mov sp, [old_sp]
            sti
        ''',data='old_ss: dw 0\nold_sp: dw 0')
        size,ticks,flags = struct.unpack('<3H',result[:6])
        self.assertEqual(size,640)
        self.assertGreater(ticks,0)
        self.assertEqual(flags,3)
        self.assertEqual(bytes(helper.board.cpu.mem_read(0x28000,16)),untouched)

    def test_pc_clock_set_get_and_midnight_hook(self):
        helper = fw.FirmwareTest()
        helper.board = fw.Board()
        result = helper.run_api('''
            mov cx, 12h
            mov dx, 3456h
            mov ah, 1
            int 1ah
            pushf
            pop word [results]
            xor ah, ah
            int 1ah
            mov [results+2], cx
            mov [results+4], dx
            mov [results+6], ax
        ''')
        flags,hi,lo,ax = struct.unpack('<4H',result[:8])
        self.assertFalse(flags & 1)
        self.assertEqual((hi,lo,ax),(0x12,0x3456,0))
        board = fw.Board(pic=True,pit='running',irq_delivery='working')
        board.cpu.mem_write(0x46c,struct.pack('<I',0x1800af))
        board.advance(20000)
        self.assertGreater(board.cpu.mem_read(0x470,1)[0],0)
        self.assertLess(struct.unpack('<I',board.cpu.mem_read(0x46c,4))[0],10)
        self.assertIn(0x1c,board.interrupts)

class PCDiskWriteTest(unittest.TestCase):
    def test_write_readback_bounds_and_duplicate_transfers(self):
        program=com('''
            push ds
            pop es
            mov bx, buffer
            mov cx, 4f12h
            mov dx, 0100h
            mov ax, 0301h
            int 13h
            jc failed
            mov bx, readback
            mov ax, 0201h
            int 13h
            jc failed
            mov si, buffer
            mov di, readback
            mov cx, 256
            repe cmpsw
            jne failed
            mov ax, 0302h
            mov cx, 4f12h
            int 13h
            jnc failed
            cmp ah, 4
            jne failed
            mov ax, 0301h
            mov cx, 1
            xor dx, dx
            mov bx, 0ff00h
            int 13h
            jnc failed
            cmp ah, 9
            jne failed
            mov ax, 0301h
            xor bx, bx
            mov es, bx
            int 13h
            jnc failed
            cmp ah, 9
            jne failed
            mov si, passed
            jmp print
        failed:
            mov si, error
        print:
            lodsb
            test al, al
            jz done
            mov ah, 0eh
            int 10h
            jmp print
        done:
            ret
        passed: db 'WRITE PASS',13,10,0
        error: db 'WRITE FAIL',13,10,0
        buffer: times 512 db 5ah
        readback: times 512 db 0
        ''')
        image=image_builder.build(fw.BIOS.with_name('os-boot.bin').read_bytes(),
            fw.BIOS.with_name('os-kernel.bin').read_bytes(),[('WRITE.COM',program)])
        class DuplicateSession(Session):
            def step(self,duplicate=True):
                return super().step(duplicate=True)
        session=DuplicateSession(image,writable=True)
        session.boot();session.until()
        self.assertIn(b'WRITE PASS',session.command('RUN WRITE'))
        self.assertEqual(session.image[2879*512:],b'Z'*512)
        self.assertFalse(session.board.absent_accesses)
        self.assertEqual(session.board.transact(fw.DISK_WRITE_ACK,b'\xff\xff\0'),b'\x12')
        self.assertEqual(session.board.transact(fw.DISK_WRITE_DATA,b'\xff\xff\0\0'),b'\x12')

    def test_host_write_failure_propagates_without_publishing_sector(self):
        program=com('''
            push ds
            pop es
            mov bx, buffer
            mov cx, 4f12h
            mov dx, 0100h
            mov ax, 0301h
            int 13h
            jnc failed
            cmp ah, 20h
            jne failed
            mov ah, 1
            int 13h
            jnc failed
            cmp ah, 20h
            jne failed
            mov si, passed
            jmp print
        failed: mov si, error
        print:
            lodsb
            test al, al
            jz done
            mov ah, 0eh
            int 10h
            jmp print
        done: ret
        passed: db 'ERROR PASS',13,10,0
        error: db 'ERROR FAIL',13,10,0
        buffer: times 512 db 0a5h
        ''')
        image=image_builder.build(fw.BIOS.with_name('os-boot.bin').read_bytes(),
            fw.BIOS.with_name('os-kernel.bin').read_bytes(),[('ERROR.COM',program)])
        session=Session(image,writable=True)
        session.write_error=0x20
        session.boot();session.until()
        self.assertIn(b'ERROR PASS',session.command('RUN ERROR'))
        self.assertEqual(bytes(session.image),image)
        self.assertFalse(session.board.absent_accesses)
