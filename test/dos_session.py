"""Shared MS-DOS 3.31 test image and UART session."""
import test_bios as fw
from test_pc import Session

IMAGE = fw.BIOS.with_name('msdos331.img')
VERSION = b'MS-DOS Version 3.31'


class DOSSession(Session):
    def __init__(self, image, writable=False):
        super().__init__(image, mask=0x1f, writable=writable)

    def wait_output(self, marker, start=0, limit=1500):
        for _ in range(limit):
            if marker in self.output[start:]:
                return bytes(self.output[start:])
            self.step()
        raise AssertionError(f'No {marker!r}: {bytes(self.output[start:])!r}')

    def command(self, text, marker=b'A>'):
        start = len(self.output)
        # Give DOS its normal execution time between serial keys. The base
        # emulator stops at each ACK, unlike the real CPU between UART bytes.
        for c in text.encode()+b'\r':
            for _ in range(32):
                reply = self.board.transact(fw.KEYBOARD_EVENT, bytes((c,0)))
                if reply[0] == 0:
                    break
                if reply[0] != 13:
                    raise AssertionError(reply)
                self.step()
            else:
                raise AssertionError('DOS did not consume keyboard input')
            self.board.advance(5000)
            self.step()
        return self.wait_output(marker, start)
