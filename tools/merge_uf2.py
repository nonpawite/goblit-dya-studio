#!/usr/bin/env python3
"""Join UF2 files into one, so that one copy flashes them all.

merge_uf2.py goblit_left_solo.uf2 goblit_left_alone.uf2 out.uf2
"""
import struct
import sys

*sources, target = sys.argv[1:]
blocks = []
for source in sources:
    data = open(source, "rb").read()
    blocks += [data[i : i + 512] for i in range(0, len(data), 512)]

addresses = [struct.unpack_from("<I", block, 12)[0] for block in blocks]
if len(set(addresses)) != len(addresses):
    sys.exit("The files overlap in flash")

with open(target, "wb") as out:
    for number, block in enumerate(blocks):
        out.write(block[:20] + struct.pack("<II", number, len(blocks)) + block[28:])
