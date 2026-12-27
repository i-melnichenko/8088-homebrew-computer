#!/usr/bin/env python3
"""Build deterministic DOS volumes with one reserved sector and two FATs."""
import struct
import sys
from pathlib import Path


FAT_LBA = 1
FAT_SECTORS = 9
SECTORS = 2880
FAT16_MIN_CLUSTERS = 4085
HDD_HEADS = 16
HDD_TRACK = 63
HDD_CYLINDER = HDD_HEADS * HDD_TRACK
BPB = struct.pack('<HBHBHHBHHH', 512, 1, FAT_LBA, 2, 224, SECTORS, 0xf0, FAT_SECTORS, 18, 2)


def build(boot, kernel, files):
    if not 0 < len(kernel) <= 8192:
        raise ValueError('KERNEL.SYS must fit in 8192 bytes')
    return build_fat12(boot, [('KERNEL.SYS', kernel), *files], system_count=1, max_file_size=0x7b00)


def build_fat12(boot, files, *, system_count=0, max_file_size=SECTORS*512):
    if len(boot) != 512 or boot[510:] != b'\x55\xaa':
        raise ValueError('boot sector must be 512 bytes with signature 55 AA')
    if boot[11:11+len(BPB)] != BPB:
        raise ValueError('boot sector must describe a standard 1.44 MB FAT12 disk')
    volume = volume_data(boot, files, system_count, max_file_size)
    return volume.ljust(SECTORS * 512, b'\0')


def hard_disk_fat(sectors, root, bits):
    # IO.SYS has room for 64 KiB of FAT and loads at most 8 KiB per cluster.
    spc = 4 if bits == 16 else 8
    while spc <= 16:
        for fat in range(1, 129):
            entries = (sectors - 1 - 2*fat - root//16) // spc + 2
            if entries * bits <= fat * 512 * 8:
                return spc, fat
        spc *= 2
    raise ValueError('FAT is too large for the MS-DOS 3.31 loader')


def master_boot_record(sectors, kind):
    """Boot the active partition on the 8088. The first track holds the MBR."""
    # The BIOS loads sector 0 at 0000:7C00. Move it to 0000:0600 so the
    # partition boot sector can take its place. Addresses below are relocated.
    loader = bytes.fromhex(
        'fa 31c0 8ed0 bc007c '      # cli / xor ax,ax / mov ss,ax / mov sp,7C00h
        '8ed8 8ec0 fb fc '          # mov ds,ax / mov es,ax / sti / cld
        '89e6 bf0006 b90001 f3a5 '  # mov si,sp / mov di,600h / mov cx,256 / rep movsw
        'ea1d060000 '               # jmp 0000:061D
        'bebe07 b90400 '            # 061D: mov si,07BEh / mov cx,4
        '803c80 7407 '              # 0623: cmp byte [si],80h / je 062F
        '83c610 e2f6 eb18 '         # add si,16 / loop 0623 / jmp 0647
        '8b14 8b4c02 '              # 062F: mov dx,[si] / mov cx,[si+2] (drive and CHS)
        '89e3 b80102 cd13 720a '    # mov bx,sp / mov ax,0201h / int 13h / jc 0647
        '81bffe0155aa 7502 ffe3 '   # cmp word [bx+510],0AA55h / jne 0647 / jmp bx
        'be5d06 31db '              # 0647: mov si,065Dh / xor bx,bx
        'ac 84c0 7406 '             # 064C: lodsb / test al,al / jz 0657
        'b40e cd10 ebf5 '           # mov ah,0Eh / int 10h / jmp 064C
        '31c0 cd16 cd19'            # 0657: xor ax,ax / int 16h / int 19h
    ) + b'Cannot boot partition. Press a key to retry.\r\n\0'

    # One active partition, from head 1 of cylinder 0 to a cylinder boundary.
    last = (HDD_TRACK + sectors - 1) // HDD_CYLINDER
    entry = struct.pack('<8BII', 0x80, 1, 1, 0, kind, HDD_HEADS - 1,
                        HDD_TRACK | (last >> 8) << 6, last & 255, HDD_TRACK, sectors)
    return loader.ljust(446, b'\0') + entry + bytes(3 * 16) + b'\x55\xaa'


def write_hard_disk(path, boot, files, mb, *, system_count=0, directories=()):
    """Match the partition and FAT layout of Smart IO's NewImage (new_image.h)."""
    if not 5 <= mb <= 256:
        raise ValueError('MS-DOS 3.31 boot disk must be 5..256 MB')
    if len(boot) != 512 or boot[510:] != b'\x55\xaa':
        raise ValueError('boot sector must be 512 bytes with signature 55 AA')

    cylinders = mb * 2048 // HDD_CYLINDER
    start = HDD_TRACK
    sectors = (cylinders - 1) * HDD_CYLINDER - start  # DOS reserves the last cylinder
    wide = sectors >= 8 * FAT16_MIN_CLUSTERS
    large = sectors >= 65536
    root = 512
    spc, fat = hard_disk_fat(sectors, root, 16 if wide else 12)

    kind = (6 if large else 4) if wide else 1
    mbr = master_boot_record(sectors, kind)
    boot = bytearray(boot)
    struct.pack_into('<HBHBHHBHHHIIB', boot, 11, 512, spc, 1, 2, root,
                     0 if large else sectors, 0xf8, fat, HDD_TRACK, HDD_HEADS, start,
                     sectors if large else 0, 0x80)
    boot[54:62] = b'FAT16   ' if wide else b'FAT12   '
    volume = volume_data(boot, files, system_count, sectors * 512, directories)
    with path.open('wb') as disk:
        disk.write(mbr)
        disk.seek(start * 512)
        disk.write(volume)
        disk.truncate(cylinders * HDD_CYLINDER * 512)


def volume_data(boot, files, system_count, max_file_size, directories=()):
    """Return the volume through its last used cluster. The caller pads the rest."""
    _, spc, _, _, root, sectors, media, fat_sectors = struct.unpack_from('<HBHBHHBH', boot, 11)
    sectors = sectors or struct.unpack_from('<I', boot, 32)[0]
    root_lba = FAT_LBA + 2 * fat_sectors
    data_lba = root_lba + root//16
    capacity = (sectors - data_lba) // spc
    cluster_bytes = spc * 512
    wide = capacity >= FAT16_MIN_CLUSTERS
    if len(files) + len(directories) > root:
        raise ValueError('root directory is full')
    image = bytearray(data_lba * 512)
    image[:512] = boot
    fat = bytearray(fat_sectors * 512)
    fat[:3] = bytes([media, 0xff, 0xff])
    if wide:
        fat[3] = 0xff

    def allocate(data):
        # Files and subdirectories both occupy whole clusters in the data area.
        cluster = 2 + (len(image) - data_lba * 512) // cluster_bytes
        count = (len(data) + cluster_bytes - 1) // cluster_bytes
        if cluster+count > capacity + 2:
            raise ValueError('disk is full')
        image.extend(data.ljust(count * cluster_bytes, b'\0'))
        for c in range(cluster, cluster+count):
            value = c+1 if c+1 < cluster+count else 0xffff
            if wide:
                struct.pack_into('<H', fat, c*2, value)
                continue
            value &= 0xfff
            pos = c+c//2
            word = struct.unpack_from('<H', fat, pos)[0]
            word = (word & 0x000f) | (value << 4) if c & 1 else (word & 0xf000) | value
            struct.pack_into('<H', fat, pos, word)
        return cluster

    def entry(offset, name, attr, cluster, size=0):
        image[offset:offset+11] = name
        image[offset+11] = attr
        struct.pack_into('<HHI', image, offset+24, 0x21, cluster, size)  # 1980-01-01

    def pack_name(name, names, directory=False):
        stem, dot, ext = name.upper().partition('.')
        valid_ext = not dot if directory else 1 <= len(ext) <= 3
        if (not 1 <= len(stem) <= 8 or not valid_ext
                or any(c not in 'ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_' for c in stem + ext)):
            raise ValueError(f'invalid 8.3 filename: {name}')
        packed = (stem.ljust(8) + ext.ljust(3)).encode('ascii')
        if packed in names:
            raise ValueError(f'duplicate filename: {name}')
        names.add(packed)
        return packed

    def add_files(offset, items, systems=0):
        names = set()
        for index, (name, data) in enumerate(items):
            packed = pack_name(name, names)
            if not 0 < len(data) <= max_file_size:
                raise ValueError(f'{name}: file size must be 1..{max_file_size} bytes')
            attr = 0x07 if index < systems else 0x20
            entry(offset + index*32, packed, attr, allocate(data), len(data))
        return names

    root_offset = root_lba * 512
    names = add_files(root_offset, files, system_count)
    for index, (name, items) in enumerate(directories, start=len(files)):
        packed = pack_name(name, names, directory=True)
        offset = len(image)
        cluster = allocate(bytes((len(items) + 2) * 32))
        entry(root_offset + index*32, packed, 0x10, cluster)
        entry(offset, b'.          ', 0x10, cluster)
        entry(offset + 32, b'..         ', 0x10, 0)  # parent is the FAT12/16 root
        add_files(offset + 64, items)

    for start in (FAT_LBA, FAT_LBA + fat_sectors):
        image[start*512:(start+fat_sectors)*512] = fat
    return bytes(image)


if __name__ == '__main__':
    out, boot, kernel, *programs = map(Path, sys.argv[1:])
    out.write_bytes(build(boot.read_bytes(), kernel.read_bytes(), [(p.name, p.read_bytes()) for p in programs]))
    print(f'{out}: FAT12, 1440 KiB, {len(programs)} programs')
