#!/usr/bin/env python3
"""Build a Cheese catalog artwork pack from NRO icons."""

import argparse
from io import BytesIO
from pathlib import Path
import re
from struct import pack, unpack_from
from tempfile import NamedTemporaryFile

from PIL import Image, ImageOps


def icon(nro: Path) -> bytes:
    with nro.open('rb') as program:
        header = program.read(32)
        if len(header) != 32 or header[16:20] != b'NRO0':
            raise ValueError(f'{nro} is not an NRO')
        base = unpack_from('<I', header, 24)[0]
        if base < len(header):
            raise ValueError(f'{nro} has an invalid asset section')
        program.seek(base)
        assets = program.read(24)
        if len(assets) != 24 or assets[:8] != b'ASET\x00\x00\x00\x00':
            raise ValueError(f'{nro} has no readable asset section')
        offset, size = unpack_from('<QQ', assets, 8)
        if offset < 56 or not 0 < size <= 256 * 1024 or base + offset + size > nro.stat().st_size:
            raise ValueError(f'{nro} has no valid embedded icon')
        program.seek(base + offset)
        data = program.read(size)

    with Image.open(BytesIO(data), formats=['JPEG']) as image:
        if max(image.size) > 1024:
            raise ValueError(f'{nro} has an oversized icon')
        return ImageOps.pad(image.convert('RGBA'), (96, 96), color=(0, 0, 0, 0)).tobytes()


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path, help='path to artwork.bin')
    parser.add_argument('entries', nargs='+', metavar='ID=FILE.nro')
    parser.add_argument('--legacy', action='store_true', help='write up to 255 entries in IZART1')
    args = parser.parse_args()
    count = len(args.entries)
    header = b'IZART1\n' + pack('<B', count) if args.legacy and count <= 255 else b'IZART2\n' + pack('<I', count)
    if args.legacy and count > 255:
        parser.error('IZART1 supports at most 255 entries')
    if len(header) + count * (48 + 96 * 96 * 4) > 512 * 1024 * 1024:
        parser.error('the artwork pack exceeds 512 MiB')
    seen = set()
    stage = None
    try:
        with NamedTemporaryFile(dir=args.output.parent, delete=False) as output:
            stage = Path(output.name)
            output.write(header)
            for entry in args.entries:
                app_id, separator, filename = entry.partition('=')
                if not separator or not filename or not re.fullmatch(r'[a-z0-9][a-z0-9-]{0,46}', app_id):
                    raise ValueError(f'expected a catalog app ID and NRO path in {entry!r}')
                if app_id in seen:
                    raise ValueError(f'duplicate app ID {app_id!r}')
                seen.add(app_id)
                output.write(app_id.encode().ljust(48, b'\x00'))
                output.write(icon(Path(filename)))
        stage.replace(args.output)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    finally:
        if stage is not None:
            stage.unlink(missing_ok=True)


if __name__ == '__main__':
    main()
