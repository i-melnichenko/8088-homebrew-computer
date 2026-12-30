"""Build Infocom's generic DOS 2.0 interpreter for the UART console in the given directory."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import urllib.request


def fetch_assets(cache):
    manifest = json.loads(Path(__file__).with_name('upstream.json').read_text())
    cache.mkdir(parents=True, exist_ok=True)
    result = {}
    for key, item in manifest.items():
        path = cache/item['file']
        if path.exists():
            data = path.read_bytes()
        else:
            print(f'Downloading Zork {key}', flush=True)
            with urllib.request.urlopen(item['url'], timeout=60) as response:
                data = response.read()
        if hashlib.sha256(data).hexdigest() != item['sha256']:
            raise ValueError(f'{path.name}: upstream SHA-256 mismatch; refusing to build')
        if not path.exists():
            path.write_bytes(data)
        result[key] = path
    return result


def adapt_interpreter(source):
    # Keep the interpreter's VM and DOS routines; change its fixed FCB names.
    for old, new in (('WITNESS DAT', 'ZORK1   DAT'), ('WITNESS SAV', 'ZORK1   SAV')):
        if source.count(old) != 1:
            raise ValueError('unexpected Infocom filename declaration')
        source = source.replace(old, new)
    # Put uninitialized game RAM last: DOS allocates it from the MZ header,
    # saving 56 KiB of zero bytes on the UART disk without changing addresses
    # within any segment. Segment relocations are resolved by DOS's EXE loader.
    game = 'GAME_SG\tSEGMENT PARA\n\tDB\t0E000H DUP(?)\nGAME_SG\tENDS\n'
    end = '\tEND\tSTART'
    if source.count(game) != 1 or source.count(end) != 1:
        raise ValueError('unexpected Infocom segment layout')
    return source.replace(game, '').replace(end, game+'\n'+end)


def main():
    cache = Path(sys.argv[1])
    assets = fetch_assets(cache)
    source = cache/'zork1.asm'
    source.write_text(adapt_interpreter(assets['interpreter'].read_text()))
    subprocess.run(['jwasm', '-q', '-0', '-Zm', '-mz', f"-Fo{cache/'ZORK1.EXE'}", str(source)], check=True)


if __name__ == '__main__':
    main()
