#!/usr/bin/env python3
"""Pads each section of a DOL to a multiple of 32 bytes, in place.

    wii/tools/dol_align.py build/wii/boot.dol

elf2dol copies the ELF's segments as they are, and devkitPPC's rvl.ld ends .text and the data where their last
input section ends: a build whose code or data happens not to end on 32 bytes gets a DOL that Dolphin warns about
("Text section 0 size is not aligned to 32 bytes") and does not start (nothing runs; v0.1.0's sizes happened to be
multiples of 32). The loaders copy sections in 32-byte pieces. Each section is padded with zeros up to the next 32
bytes: the code's padding falls in the gap before .rodata (which starts on 32 bytes), the data's on the start of
.sbss and .bss, which are zeroed anyway. A DOL already aligned is left as it is.
"""

import struct
import sys


def align(path):
    d = open(path, "rb").read()
    off = list(struct.unpack(">18I", d[0:72]))
    addr = struct.unpack(">18I", d[72:144])
    size = list(struct.unpack(">18I", d[144:216]))
    if all(s % 32 == 0 for s in size):
        return False
    order = sorted((i for i in range(18) if size[i]), key=lambda i: off[i])
    body = bytearray()
    pos = 0x100
    new_off = [0] * 18
    for i in order:
        data = d[off[i]:off[i] + size[i]] + b"\0" * (-size[i] % 32)
        new_off[i] = pos
        size[i] = len(data)
        body += data
        pos += len(data)
    for i in order:
        end = addr[i] + size[i]
        for j in order:
            if j != i and addr[i] < addr[j] < end:
                raise SystemExit(f"{path}: padding section {i} would run into section {j}")
    head = bytearray(d[:0x100])
    head[0:72] = struct.pack(">18I", *new_off)
    head[144:216] = struct.pack(">18I", *size)
    open(path, "wb").write(bytes(head) + bytes(body))
    return True


if __name__ == "__main__":
    for p in sys.argv[1:]:
        if align(p):
            print(f"{p}: sections padded to 32 bytes")
