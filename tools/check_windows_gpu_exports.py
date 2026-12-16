#!/usr/bin/env python3
"""Read the exact two GPU hint DWORDs from an AMD64 product PE, without loading it."""

import argparse
import mmap
import struct
from pathlib import Path


# Include the terminator so that a longer name cannot satisfy either export.
EXPORT_NAMES = (b'AmdPowerXpressRequestHighPerformance\0', b'NvOptimusEnablement\0')


def require(condition, message):
    if not condition:
        raise ValueError(message)


def check_exports(image):
    # https://learn.microsoft.com/en-us/windows/win32/debug/pe-format
    require(image[:2] == b'MZ', 'missing DOS signature')
    pe, = struct.unpack_from('<I', image, 0x3c)
    require(pe >= 64 and image[pe:pe + 4] == b'PE\0\0', 'missing PE signature')
    machine, nsections, optional_size, flags = struct.unpack_from('<HH12xHH', image, pe + 4)
    require(machine == 0x8664 and flags & 0x2002 == 0x0002, 'not an AMD64 executable')
    optional = pe + 24
    section_table = optional + optional_size
    require(optional_size >= 120 and 1 <= nsections <= 96 and
            section_table + nsections * 40 <= len(image), 'truncated PE headers')
    magic, = struct.unpack_from('<H', image, optional)
    require(magic == 0x20b, 'not a PE32+ image')
    image_size, headers_size = struct.unpack_from('<II', image, optional + 56)
    require(section_table + nsections * 40 <= headers_size <= min(image_size, len(image)),
            'invalid PE header extent')
    directories, export_rva, export_size = struct.unpack_from('<III', image, optional + 108)
    require(1 <= directories <= (optional_size - 112) // 8 and export_size >= 40,
            'missing or invalid export directory')

    sections = []
    for index in range(nsections):
        size, rva, raw_size, start, section_flags = struct.unpack_from(
            '<IIII12xI', image, section_table + index * 40 + 8)
        end = rva + max(size, raw_size)
        require(headers_size <= rva < end <= image_size and
                (not raw_size or headers_size <= start <= len(image) - raw_size),
                'invalid PE section extent')
        sections.append((rva, end, rva + min(size, raw_size), start, section_flags))
    sections.sort()
    require(all(left[1] <= right[0] for left, right in zip(sections, sections[1:])),
            'overlapping PE virtual sections')

    def backed_offset(rva, size, *, data=False):
        for first, _, backed_end, start, section_flags in sections:
            if first <= rva and rva + size <= backed_end:
                if data:
                    # Initialized, readable data, not executable code.
                    require(section_flags & 0x60000040 == 0x40000040,
                            'GPU export does not address initialized readable data')
                return start + rva - first
        raise ValueError('export RVA is not backed by PE section bytes')

    directory = backed_offset(export_rva, export_size)
    # Offsets 20..39 of IMAGE_EXPORT_DIRECTORY: EAT count, name count,
    # and RVAs of the address, name-pointer, and name-ordinal tables.
    addresses, names, eat, pointers, ordinals = struct.unpack_from('<IIIII', image, directory + 20)
    require(addresses >= len(EXPORT_NAMES) and names >= len(EXPORT_NAMES),
            'missing GPU exports: fewer than two export addresses or names')

    def table_offset(rva, count):
        require(export_rva <= rva and rva + count <= export_rva + export_size,
                'export metadata lies outside the export directory')
        return directory + rva - export_rva

    eat_offset = table_offset(eat, addresses * 4)
    name_offset = table_offset(pointers, names * 4)
    ordinal_offset = table_offset(ordinals, names * 2)
    # Static dependencies can also export symbols from the executable. Resolve
    # the two required names through their ordinal table, not the PE's count.
    expected = set(EXPORT_NAMES)
    name_sizes = {len(name) for name in expected}
    seen_ordinals = set()
    seen_values = set()
    for index in range(names):
        name_rva, = struct.unpack_from('<I', image, name_offset + index * 4)
        start = table_offset(name_rva, 1)
        end = image.find(b'\0', start, directory + export_size)
        require(end >= start, 'unterminated PE export name')
        if end + 1 - start not in name_sizes:
            continue
        name = image[start:end + 1]
        if name not in EXPORT_NAMES:
            continue
        label = name[:-1].decode('ascii')
        require(name in expected, f'duplicate GPU export {label}')
        expected.remove(name)
        ordinal, = struct.unpack_from('<H', image, ordinal_offset + index * 2)
        require(ordinal < addresses and ordinal not in seen_ordinals, f'invalid ordinal for {label}')
        seen_ordinals.add(ordinal)
        target, = struct.unpack_from('<I', image, eat_offset + ordinal * 4)
        require(target % 4 == 0 and target not in seen_values and
                (target + 4 <= export_rva or target >= export_rva + export_size),
                f'{label} is not a distinct, direct DWORD export')
        seen_values.add(target)
        value, = struct.unpack_from('<I', image, backed_offset(target, 4, data=True))
        require(value == 1, f'{label} must contain DWORD 1 (found {value})')
    if expected:
        missing = ', '.join(name[:-1].decode('ascii') for name in sorted(expected))
        raise ValueError(f'missing exact GPU export name: {missing}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('executable', nargs='+', type=Path)
    args = parser.parse_args()
    for path in args.executable:
        display_path = ascii(str(path))
        try:
            with path.open('rb') as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as image:
                check_exports(image)
        except (OSError, ValueError, struct.error) as error:
            detail = str(error).encode('ascii', 'backslashreplace').decode('ascii')
            parser.exit(1, f'{display_path}: GPU export check failed: {detail}\n')
        print(f'{display_path}: AMD64 PE has both exact GPU export DWORDs set to 1')


if __name__ == '__main__':
    main()
