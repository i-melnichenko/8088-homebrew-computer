#!/usr/bin/env python3
"""Build a bootable HOME8088 floppy: OUTPUT BOOT KERNEL [PROGRAM...]."""
from pathlib import Path
import sys

from fat import build_fat12


def build(boot, kernel, files):
    if not 0 < len(kernel) <= 8192:
        raise ValueError('KERNEL.SYS must fit in 8192 bytes')
    return build_fat12(boot, [('KERNEL.SYS', kernel), *files], system_count=1, max_file_size=0x7b00)


if __name__ == '__main__':
    out, boot, kernel, *programs = map(Path, sys.argv[1:])
    out.write_bytes(build(boot.read_bytes(), kernel.read_bytes(), [(p.name, p.read_bytes()) for p in programs]))
    print(f'{out}: FAT12, 1440 KiB, {len(programs)} programs')
