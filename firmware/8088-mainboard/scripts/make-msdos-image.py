#!/usr/bin/env python3
"""Build an MS-DOS 3.31 system floppy or a FAT12 data disk for B:."""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import struct
import subprocess

ROOT = Path(__file__).resolve().parents[1]
PROGRAMS = ROOT.parents[1] / 'software/msdos3/programs'


def load_module(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


fat12 = load_module('fat12_image', ROOT/'scripts/make-os-image.py')


def zork_files(build_dir, _source):
    return load_module('msdos_zork', PROGRAMS/'zork/build.py').build_files(build_dir)


def quickbasic_files(build_dir, source):
    module = load_module('msdos_quickbasic', PROGRAMS/'quickbasic/build.py')
    return module.build_files(build_dir, source)


def commander_files(build_dir, binary):
    source = PROGRAMS/'nc'
    if not binary.exists():
        return []
    original = binary.read_bytes()
    if hashlib.sha256(original).hexdigest() != 'bb1ee65815eb5c4cd425267c657e94963834c5f87558e6c48b3ae8412edb954e':
        raise ValueError(f'{binary}: expected Norton Commander 2.00 (English)')
    target = build_dir/'nc.com'
    subprocess.run(['nasm', '-f', 'bin', '-I', str(source.parent) + '/',
                    '-o', target, source/'smart.asm'], check=True)
    return [('NC.COM', target.read_bytes()), ('NC.EXE', original),
            ('NC.INI', (source/'NC.INI').read_bytes())]


def assemble_game(binary, target):
    # INCBIN searches the working directory before -I. Pin it to the file we checked.
    adapter = PROGRAMS/binary.parent.name
    subprocess.run(['nasm', '-f', 'bin', '-D', f'ORIGINAL="{binary.resolve()}"',
                    '-o', target.resolve(), 'smart.asm'], cwd=adapter, check=True)


def digger_files(build_dir, source):
    binary = source/'DIGGER.COM'
    # smart.asm replaces hardware entry points at fixed offsets. Never
    # run a different edition's raw-sector routines on the DOS floppy.
    digest = hashlib.sha256(binary.read_bytes()).hexdigest()
    if digest != 'f3b0dd041b737b4f19ad789b7c680a9881b94d3a273c7eeac4aafb0dc812de84':
        raise ValueError('unsupported DIGGER.COM revision for Smart IO')
    target = build_dir/'digger.com'
    assemble_game(binary, target)
    return [('DIGGER.COM', target.read_bytes()), ('DIGGER.TXT', (source/'DIGGER.TXT').read_bytes())]


def prince_files(build_dir, source):
    binary = source/'PRINCE.EXE'
    original = binary.read_bytes()
    digest = hashlib.sha256(original).hexdigest()
    if digest != '1315bbf282c85a5d014ff4ef24b3a015f639a503044b43abe17fe0a33e55341d':
        raise ValueError('unsupported PRINCE.EXE revision for Smart IO (expected DOS 1.3)')
    target = build_dir/'prince.exe'
    assemble_game(binary, target)
    patched = target.read_bytes()
    # DOS adds the load segment to each of these words at EXEC time.
    count, paragraphs = struct.unpack_from('<HH', original, 6)
    table = struct.unpack_from('<H', original, 24)[0]
    header = paragraphs * 16
    if len(patched) != len(original) or patched[:header] != original[:header]:
        raise ValueError('PRINCE.EXE size or MZ header changed')
    for offset, segment in struct.iter_unpack('<HH', original[table:table+4*count]):
        pos = header + segment * 16 + offset
        if original[pos:pos+2] != patched[pos:pos+2]:
            raise ValueError('Smart IO code overlaps a PRINCE.EXE relocation')
    # DOS 1.3 reads a 27-byte CONFIG.DAT. Video driver 5 is VGA, sound is off.
    resources = ('CDUNGEON CPALACE FAT GUARD GUARD1 GUARD2 IBM_SND1 IBM_SND2 KID LEVELS '
                 'PRINCE PV SHADOW SKEL TITLE VDUNGEON VIZIER VPALACE').split()
    files = [('PRINCE.EXE', patched), ('CONFIG.DAT', struct.pack('<H25x', 5))]
    for stem in resources:
        name = stem + '.DAT'
        files.append((name, (source/name).read_bytes()))
    return files


# Microsoft MS-DOS 3.31 of June 1989 on one 1.44 MB disk, as a raw image.
MSDOS331_SHA256 = 'fa60c0d328c2df8636fd54b7c051f2016cec7159fbb9211a604ae1e33cf04398'
# Tools for the ports, CMOS and ROM of the 286 that this disk was made for.
FOREIGN_FILES = {'MCONFIG.COM', 'PROTO.SYS', 'READPORT.COM', 'SETCMOS.COM',
                 'SETPORT.COM', 'SETSPD.COM', 'SETUP.COM'}


def pcjs_image(source):
    """Sectors from a PCjs disk in JSON. The last dword of a sector repeats."""
    image = bytearray()
    for cylinder in json.loads(source)['diskData']:
        for head in cylinder:
            for sector in head:
                data = [value & 0xffffffff for value in sector['d']]
                data += data[-1:] * (sector['l']//4 - len(data))
                image += struct.pack(f'<{len(data)}I', *data)
    return bytes(image)


def fat12_files(image):
    """Name and contents of each file in the root of a 1.44 MB disk."""
    fat = image[512:10*512]
    for entry in range(19*512, 33*512, 32):
        if not image[entry]:
            return
        name = image[entry:entry+11].decode('ascii')
        cluster, size = struct.unpack_from('<HI', image, entry+26)
        data = bytearray()
        while len(data) < size:
            data += image[(31+cluster)*512:(32+cluster)*512]
            pair = struct.unpack_from('<H', fat, cluster + cluster//2)[0]
            cluster = pair >> 4 if cluster & 1 else pair & 0xfff
        yield f'{name[:8].rstrip()}.{name[8:].rstrip()}', bytes(data[:size])


def build_msdos3(boot, disk, hello, smartio, utilities=()):
    image = disk.read_bytes()
    if disk.suffix.lower() == '.json':
        image = pcjs_image(image)
    if hashlib.sha256(image).hexdigest() != MSDOS331_SHA256:
        raise ValueError(f'{disk}: expected the MS-DOS 3.31 disk from PCjs')
    # IO.SYS and MSDOS.SYS come first and stay unfragmented, as the loader needs.
    files = [
        *((name, data) for name, data in fat12_files(image) if name not in FOREIGN_FILES),
        ('CONFIG.SYS', b'STACKS=0,0\r\n'),
        ('AUTOEXEC.BAT', b'@ECHO OFF\r\nVER\r\n'),
        ('HELLO.COM', hello),
        ('HELLO.TXT', b'Reading FAT12 through Microsoft MS-DOS 3.31.\r\n'),
        ('SMARTIO.COM', smartio),
        *utilities,
    ]
    return fat12.build_fat12(boot, files, system_count=2)


def data_image(boot, serial, label, files):
    # Reuse the system disk's BPB. Only A: contains the DOS system files.
    sector = bytearray(boot)
    struct.pack_into('<I11s', sector, 39, serial, label.ljust(11, b' '))
    return fat12.build_fat12(sector, files)


GAMES = {
    'digger': (0x80880003, b'DIGGER', digger_files),
    'pop': (0x80880004, b'PRINCE', prince_files),
    'zork': (0x80880005, b'ZORK I', zork_files),
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--msdos3', type=Path, metavar='DISK', help='MS-DOS 3.31 disk, raw or in PCjs JSON')
    mode.add_argument('--game', choices=GAMES, help='build only this game disk for B:')
    mode.add_argument('--quickbasic', action='store_true', help='build the QuickBASIC disk for B:')
    parser.add_argument('--originals-dir', type=Path, default=ROOT.parents[1]/'private/originals')
    parser.add_argument('--build-dir', type=Path, default=ROOT/'build')
    args = parser.parse_args()
    build_dir = args.build_dir
    boot = (build_dir/'msdos3-boot.bin').read_bytes()
    if args.game or args.quickbasic:
        if args.quickbasic:
            serial, label, get_files = 0x80880006, b'QUICKBASIC', quickbasic_files
        else:
            serial, label, get_files = GAMES[args.game]
        target = build_dir/((args.game or 'qb45') + '.img')
        try:
            files = get_files(build_dir, args.originals_dir/(args.game or 'quickbasic'))
        except FileNotFoundError as error:
            parser.error(f'{target}: missing {error.filename}')
        except ValueError as error:
            parser.error(str(error))
        target.write_bytes(data_image(boot, serial, label, files))
        print(f'{target}: FAT12 data disk for B:, {len(files)} files')
        return

    target = build_dir/'msdos331.img'
    nc_exe = args.originals_dir/'nc/NC.EXE'
    try:
        hello = (build_dir/'doshello3.com').read_bytes()
        utilities = commander_files(build_dir, nc_exe)
        smartio = (build_dir/'smartio.com').read_bytes()
        image = build_msdos3(boot, args.msdos3, hello, smartio, utilities)
    except FileNotFoundError as error:
        parser.error(f'missing {error.filename}')
    except ValueError as error:
        parser.error(str(error))
    target.write_bytes(image)
    # Provide a separate formatted B disk without replacing existing user data.
    data_disk = build_dir/'data.img'
    try:
        with data_disk.open('xb') as out:
            out.write(data_image(boot, 0x80880002, b'NO NAME', []))
        print(f'{data_disk}: blank FAT12 data disk')
    except FileExistsError:
        pass
    print(f'{target}: Microsoft MS-DOS 3.31, FAT12 system disk for A:')
    if utilities:
        print('Included Norton Commander 2.00 for Smart IO (run NC)')
    else:
        print(f'Skipping Norton Commander: no {nc_exe}')


if __name__ == '__main__':
    main()
