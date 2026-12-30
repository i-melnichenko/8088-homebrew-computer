"""Capture complete F5 frames from the ROM in the test emulator for make renders."""
import struct
import sys
from unittest.mock import patch

from test_debugger import DebugTest
from test_flasher import read, write
from test_sd_boot import CardBoard
from test_smart_keyboard import VideoBoard, fw

ENTER, ESC, UP, DOWN = 13, 27, 5, 6


def screen(board, expected, *, frame=-1):
    # A running diagnostic may already be sending its next incremental update.
    ends = [i+1 for i, word in enumerate(board.words) if word == (14, 0x58)]
    end = ends[frame]
    words = board.words[:end]
    with patch.object(board, 'words', words):
        assert expected in '\n'.join(board.tft()), expected
    return encode(words)


def encode(words):
    return bytes(b for op, v in words for b in (op << 4 | v >> 4, 0x90 | v & 15))


def sheet(*frames):
    # One byte for the frame count and a little-endian byte count per frame.
    sys.stdout.buffer.write(bytes([len(frames)]))
    for payload in frames:
        sys.stdout.buffer.write(struct.pack('<H', len(payload)) + payload)


def post():
    full = CardBoard(wait_for_menu=False)
    single = CardBoard(ram_mask=1)
    gap = CardBoard(ram_mask=0b101)
    stopped = VideoBoard(ram_mask=3, pic=True, pit='stopped', irq_delivery='working',
                         wait_for_menu=False)
    sheet(screen(full, 'Press F2 or DEL to enter BIOS Setup', frame=0),
          screen(single, 'Press any other key to boot', frame=0),
          screen(gap, 'RAM gap', frame=0), screen(stopped, 'Disk boot requires IRQ0', frame=0))


def menus():
    b = CardBoard(saved=[(1, b'MSDOS331.IMG'), (2, b'DATA.IMG')], image_b=bytes(737280),
                  hard=bytes(40 * 1008 * 512), geometry=(16, 63), wait_for_menu=False)
    b.names = [b'HOME8088.IMG', b'MSDOS331.IMG', b'QNX221.IMG', b'DATA.IMG', b'GAMES.IMG']
    b.navigate([0x13])  # F2. The menu reads the drives as it opens
    main = screen(b, 'BIOS SETUP')
    b.navigate([UP, UP])
    info = screen(b, 'Protocol')
    b.navigate([DOWN, DOWN, DOWN])
    selected = screen(b, '► Drive B')
    b.navigate([ENTER])
    b.navigate([DOWN])
    drive = screen(b, 'Enter Toggle')
    b.navigate([UP, ENTER])
    images = screen(b, 'DRIVE B: SELECT IMAGE')
    b.navigate([ESC, ESC, DOWN])
    hard = screen(b, '► Drive C')
    b.navigate([ESC])
    restart = screen(b, 'RESTART COMPUTER?')
    empty = CardBoard()
    empty.navigate([ENTER])
    sheet(main, info, selected, drive, images, screen(empty, 'No disk inserted'), hard, restart)


def memory(phase, fail=False):
    # As in test_memory_result_and_first_mismatch, skip to a known block
    # and let the ROM perform the verification and format the counters.
    b = VideoBoard()
    b.transact(fw.RAM_TEST, b'\1\xa5')
    offset = 0xfff0 if phase == 9 else 0x9000
    bank = 9 if phase == 9 else 4
    address = bank * 65536 + offset
    b.cpu.mem_write(0x8680, struct.pack('<HB', offset, phase))
    b.cpu.mem_write(0x8762, bytes([bank]))
    b.cpu.mem_write(0x8698, struct.pack('<I', phase//2 * 655360 + (address if phase % 2 else 0)))
    b.cpu.mem_write(0x8768, struct.pack('<I', (phase * 655360 + address)//16))
    if phase == 5:
        b.cpu.mem_write(address, b'\x55' * 0x7000)
        if fail:
            b.cpu.mem_write(address, b'\xaa')
    if phase == 9:
        tail = bytearray((i & 255) ^ 0xff ^ 9 for i in range(offset, 0x10000))
        if fail:
            tail[4:6] = b'\xab\xcd'
        b.cpu.mem_write(address, bytes(tail))
    b.advance(650000)
    return screen(b, 'RUNNING' if phase != 9 else 'FAIL' if fail else 'PASS')


def diagnostics():
    b = VideoBoard()
    b.keys.extend([DOWN]*3)
    b.advance(300000)
    root = screen(b, '► Diagnostics')
    b.keys.append(ENTER)
    b.advance(300000)
    menu = screen(b, '► Memory test')
    b.keys.append(DOWN)
    b.advance(300000)
    timer = screen(b, '► IRQ test')
    b.keys.extend([UP, ENTER])
    b.advance(300000)
    confirm = screen(b, 'ERASE RAM?')
    b.keys.append(DOWN)
    b.advance(300000)
    selected = screen(b, '► Test RAM')

    def irq(**options):
        b = VideoBoard(**options)
        b.words.clear()
        b.keys.extend([DOWN]*3 + [ENTER, DOWN, ENTER])
        b.advance(2700000)
        return b

    ok = irq(pic=True, pit='running', irq_delivery='working')
    timeout = irq(pic=True, pit='running', irq_delivery='broken')
    sheet(root, menu, confirm, timer, selected, screen(ok, 'RUNNING', frame=0),
          memory(4), memory(5),
          memory(5, fail=True), screen(ok, 'PASS'),
          memory(9), screen(irq(), 'NOT RUN'), memory(9, fail=True), screen(timeout, 'TIMEOUT'))


def debugger():
    test = DebugTest()
    test.boot()
    test.board.debug_keys.extend([ESC, ESC, 0x18, 0x19, 0x1d, ord('g'), 0x16])
    test.run_api("""
        mov ax, 1234h
        mov bx, 00ffh
        mov cx, 9abch
        mov dx, 03f8h
        mov si, 0
        int 2
        inc ax
    """)
    # Replay the local subview key along with each complete FB..FA packet.
    cpu, confirm, _, step, mem, stack, address = test.board.snapshots
    sheet(b'\xfb\0' + cpu, b'\xfb\x1b' + confirm, b'\xfb\x18' + step,
          b'\xfb\x19' + mem, b'\xfb\x1d' + stack, b'\xfbg' + address)


def update():
    # Capture the actual updater while programming and reading all 32 KiB.
    b = VideoBoard(lcd_present=False)
    b.eeprom_mode()
    image = fw.BIOS.read_bytes()

    def frame(expected):
        b.advance(180000)
        return screen(b, expected)

    ready = frame('Waiting for host')
    for offset in range(0, len(image), 64):
        assert write(b, offset, image[offset:offset+64]) == b'\0'
        if offset+64 == 12800:
            writing = frame('Writing BIOS')
            # Fail a single byte, then let the host retry the same block.
            at = fw.BIOS_ADDRESS + offset + 64
            def protected(cpu, access, addr, size, value, user):
                cpu.mem_write(addr, bytes([image[addr-fw.BIOS_ADDRESS] ^ 255]))

            hook = b.cpu.hook_add(fw.UC_HOOK_MEM_READ, protected, begin=at, end=at)
            assert write(b, offset+64, image[offset+64:offset+128]) == b'\x13'
            b.cpu.hook_del(hook)
            failed = frame('Write failed')
    written = frame('Write complete')
    for offset in range(0, len(image), 127):
        block = image[offset:offset+127]
        assert read(b, offset, len(block)) == b'\0'+block
        if offset == 127*166:
            reading = frame('Reading EEPROM')
    sheet(ready, writing, written, reading, frame('Read complete'), failed)


def smartio():
    # Requires a local MS-DOS disk mounted at private/build/msdos331.img. INT 10h
    # updates individual cells directly, without monitor frame boundaries.
    from test_smartio import SmartIOUtilityTest, HOME
    dos = SmartIOUtilityTest()
    b = dos.boot()
    b.saved = [(1, b'MSDOS331.IMG'), (2, b'DATA.IMG')]
    b.names = [b'HOME8088.IMG', b'MSDOS331.IMG', b'QB45.IMG', b'DATA.IMG', b'GAMES.IMG',
               *(b'DISK%02d.IMG' % n for n in range(1, 21))]
    b.hard_disks = {b'DOS.IMG': bytearray(5 << 20)}
    b.hard_name, b.hard_mode = b'DOS.IMG', 2
    b.network = HOME
    dos.menu(b)

    F2, DEL = 0x13, 0x11

    def capture(expected, *keys, wait=1500000):
        page = dos.press(b, *keys, wait=wait)
        assert expected in '\n'.join(page), page
        return encode(b.words)

    main = capture('► Images')
    images = capture('► QB45.IMG', ENTER, DOWN, DOWN)
    mount = capture('Now in drive B', ENTER)
    new = capture('► Hard disk 32 MB', ESC, F2, *[DOWN]*5, wait=3000000)
    capture('WORK_', ENTER, *b'work')
    b.type_keys([ENTER])
    for _ in range(300):
        b.advance(10000)
        if b.level >= 22:
            break
    progress = capture('BUSY', wait=1)
    capture('► WORK.IMG', wait=3000000)
    delete = capture('DELETE IMAGE?', DEL)
    wifi = capture('► Scan networks', ESC, ESC, DOWN, ENTER)
    ota = capture('OTA UPDATE?', ESC, DOWN, ENTER)
    sheet(main, images, mount, new, progress, delete, wifi, ota)


if __name__ == '__main__':
    if sys.argv[1:] == ['smartio']:
        smartio()
        sys.exit()
    post()
    menus()
    diagnostics()
    debugger()
    update()
