"""Build the QuickBASIC 4.5 disk from the English 1988 distribution."""
import hashlib
from pathlib import Path
import subprocess

HERE = Path(__file__).resolve().parent


def adapt_editor(data):
    # The IDE's save/restore paths load CX with B800h or B000h. Its
    # mode table supplies the same segment in AX when creating a window.
    for offset in (0x3d24e, 0x3d25b, 0x3d32c, 0x3d340, 0x3d3f1, 0x3d3fc):
        data[offset:offset+3] = bytes.fromhex('cd 61 90')  # INT 61h / NOP
    data[0x3d666:0x3d66a] = bytes.fromhex('91 cd 61 91')  # exchange AX/CX around INT
    data[0x0f59b] = 0       # no CGA retrace port to wait on
    data[0x3db68] = 1       # keep polling without IRQ1
    data[0x3dd62:0x3dd6b] = b'\x90' * 9  # alternate driver never installed IRQ0
    data[0x3e3d7] = 0xc3    # no PC speaker or PIT channel 2


def adapt_runtime(data, display):
    # Same runtime in the editor, shared EXE and standalone library.
    # Always use BIOS character writes for PRINT.
    data[display] = 0xeb    # JNZ -> JMP


def build_files(build_dir, source, home='B:'):
    target = build_dir/'qb.com'
    subprocess.run(['nasm', '-f', 'bin', '-I', str(HERE.parent) + '/',
                    '-D', f'QB_HOME="{home}"', '-o', target, HERE/'smart.asm'], check=True)
    files = [('QB.COM', target.read_bytes())]
    for line in (HERE/'SHA256SUMS').read_text().splitlines():
        digest, name = line.split()
        path = source/name
        data = bytearray(path.read_bytes())
        if hashlib.sha256(data).hexdigest() != digest:
            raise ValueError(f'{path}: expected English QuickBASIC 4.5 (1988)')
        if name == 'QB.EXE':
            adapt_runtime(data, 0x2472e)
            adapt_editor(data)
            name = 'QB.OVL'  # only QB.COM installs the required INT 61h
        elif name == 'BRUN45.EXE':
            adapt_runtime(data, 0xa3ae)
        elif name == 'BCOM45.LIB':
            adapt_runtime(data, 0x1bee8)
            # Recompute the final checksum byte of the changed OMF LEDATA record.
            data[0x1bfbb] = -sum(data[0x1be3c:0x1bfbb]) & 255
        files.append((name, bytes(data)))
    for name in ('BUILD.BAT', 'BUBBLE.BAS', 'CUBE.BAS', 'README.TXT'):
        text = (HERE/name).read_text(encoding='ascii')
        files.append((name, text.replace('\n', '\r\n').encode('ascii')))
    return files
