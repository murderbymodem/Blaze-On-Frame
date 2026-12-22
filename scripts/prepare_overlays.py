#!/usr/bin/env python3
"""Hands Gungriffon Blaze's five code overlays to the recompiler.

The game keeps most of its code in raw .BIN files that it loads over each
other at 0x003FD700. The executable describes them as segments of size zero,
so ps2-native-recomp does not find them by itself.

usage: prepare_overlays.py <folder with the .BIN files> <overlays folder> <entries.txt>
"""
import binascii
import os
import struct
import sys

BASE = 0x003FD700
OVERLAYS = ('GRIFFON.BIN', 'TITLE.BIN', 'DATABASE.BIN', 'MCCHECK.BIN', 'OPEN.BIN')


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    source, target, entries = sys.argv[1:]
    os.makedirs(target, exist_ok=True)
    known = set()
    if os.path.exists(entries):
        with open(entries) as f:
            known = set(f.read().split())
    new = []
    for name in OVERLAYS:
        with open(os.path.join(source, name), 'rb') as f:
            data = f.read()
        if len(data) & 3:
            sys.exit('%s: unexpected size %d' % (name, len(data)))
        stem = '%08X_%08X' % (BASE, binascii.crc32(data))
        with open(os.path.join(target, stem + '.bin'), 'wb') as f:
            f.write(data)
        first, = struct.unpack_from('<I', data)
        # every overlay is entered at its first instruction
        if stem + ':0' not in known:
            new.append(stem + ':0')
        print('%-13s %7d bytes  %s  first word %08x' % (name, len(data), stem, first))
    with open(entries, 'a') as f:
        f.writelines(e + '\n' for e in new)


if __name__ == '__main__':
    main()
