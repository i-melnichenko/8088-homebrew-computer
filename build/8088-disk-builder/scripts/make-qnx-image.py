#!/usr/bin/env python3
"""Adapt one verified QNX 2.21 boot disk without redistributing the OS."""
import argparse
import hashlib
from pathlib import Path
import struct
import tempfile

IMAGE_SIZE = 2880 * 512
SOURCE_SHA256 = '9855e70e5f3ada86ca01e1994890615da94e44bbde3612e4a7ed215811cb5591'
RECORD = struct.Struct('<IH')
# On this disk the packed stream starts in block 243, continues in
# block 370 and ends in block 462. Never patch an extent header.
LITERAL_RANGES = ((0x1e510, 0x2e200), (0x2e210, 0x39a81))
SYS_INIT = 0x6a000
# Native QNX record separators. The timer administrator services sleep.
STARTUP = b'timer &\x1etype HOME8088 - log in as qnx\x1e'


def apply_adapter(image, records):
    """Apply ordered NASM records, retaining the packed kernel's exact layout."""
    previous_end = 0
    while records:
        if len(records) < RECORD.size:
            raise ValueError('incomplete QNX adapter header')
        offset, length = RECORD.unpack_from(records)
        data = records[RECORD.size:RECORD.size + length]
        end = offset + length
        if not length or len(data) != length or offset < previous_end:
            raise ValueError(f'invalid QNX adapter record at {offset:#x}')
        if any(start <= offset and end <= stop for start, stop in LITERAL_RANGES):
            # 9Dh and its following byte are an escape or a zero run.
            if 0x9d in image[offset-1:end] or 0x9d in data:
                raise ValueError(f'QNX compression marker at {offset:#x}')
        elif not (end <= 510 or 0x1e310 <= offset and end <= 0x1e510):
            raise ValueError(f'outside QNX boot code at {offset:#x}')
        image[offset:end] = data
        previous_end = end
        records = records[RECORD.size + length:]
    if previous_end == 0:
        raise ValueError('empty QNX adapter')


def build(source, adapter):
    if len(source) != IMAGE_SIZE or hashlib.sha256(source).hexdigest() != SOURCE_SHA256:
        raise ValueError('expected the original 1993 QNX 2.21 qnx.img '
                         f'({IMAGE_SIZE} bytes, SHA-256 {SOURCE_SHA256})')
    image = bytearray(source)
    apply_adapter(image, adapter)
    # Replace the logo, RTC prompt and background CGA clock. QNX stores
    # the byte count in the last extent, after the two block pointers.
    length = struct.unpack_from('<I', image, SYS_INIT + 8)[0]
    if len(STARTUP) > length:
        raise ValueError('startup script exceeds the original sys.init extent')
    struct.pack_into('<I', image, SYS_INIT + 8, len(STARTUP))
    start = SYS_INIT + 16
    image[start:start + length] = STARTUP.ljust(length, b'\0')
    return image


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('adapter', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    if not args.source.is_file():
        parser.error(f'missing {args.source}. Set QNX_IMAGE=/path/to/qnx.img '
                     '(see software/qnx/README.md)')
    if args.source.resolve() == args.output.resolve():
        parser.error('the input disk and generated image must be different files')
    try:
        image = build(args.source.read_bytes(), args.adapter.read_bytes())
    except ValueError as exc:
        parser.error(str(exc))
    with tempfile.NamedTemporaryFile(dir=args.output.parent, delete=False) as tmp:
        tmp.write(image)
    Path(tmp.name).replace(args.output)
    print(f'{args.output}: QNX 2.21 PCAT, 1440 KiB, experimental 8088 BIOS adapter')


if __name__ == '__main__':
    main()
