#!/usr/bin/env python3
"""Resolve section-internal R_PPC_REL32 relocations in a WarpOS ET_REL.

GCC's PowerPC jump tables are .rodata words holding `case label - table`,
emitted as R_PPC_REL32. Elf2Exe2 rejects that relocation type, which is why
the WarpOS toolchain builds with -fno-jump-tables. When the linker script
places .rodata in the .text output section, label and table end up in one
section, so the difference is final no matter where the section is loaded:
this script writes S + A - P into the section and drops the relocation.
Any R_PPC_REL32 against another section is left alone, for the ET_REL check
to reject.

usage: wos_fixrel32.py file.warpelf
"""

import struct
import sys

SHT_SYMTAB = 2
SHT_RELA = 4
R_PPC_REL32 = 26


def main(path):
    with open(path, "rb") as f:
        data = bytearray(f.read())
    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 2:
        sys.exit("%s: not a 32-bit big-endian ELF" % path)
    e_shoff, = struct.unpack_from(">I", data, 0x20)
    e_shentsize, e_shnum = struct.unpack_from(">HH", data, 0x2E)
    shdrs = [struct.unpack_from(">IIIIIIIIII", data, e_shoff + i * e_shentsize)
             for i in range(e_shnum)]
    fixed = 0
    for i, sh in enumerate(shdrs):
        if sh[1] != SHT_RELA:
            continue
        target = sh[7]          # sh_info: the section the relocations patch
        symtab = shdrs[sh[6]]   # sh_link
        sym_off, sym_ent = symtab[4], symtab[9]
        tgt_off = shdrs[target][4]
        off, size, ent = sh[4], sh[5], sh[9]
        kept = []
        for r in range(size // ent):
            r_offset, r_info, r_addend = struct.unpack_from(">IIi", data, off + r * ent)
            if (r_info & 0xFF) == R_PPC_REL32:
                _, st_value, _, _, _, st_shndx = struct.unpack_from(
                    ">IIIBBH", data, sym_off + (r_info >> 8) * sym_ent)
                if st_shndx == target:
                    value = (st_value + r_addend - r_offset) & 0xFFFFFFFF
                    struct.pack_into(">I", data, tgt_off + r_offset, value)
                    fixed += 1
                    continue
            kept.append((r_offset, r_info, r_addend))
        if len(kept) * ent != size:
            for r, rel in enumerate(kept):
                struct.pack_into(">IIi", data, off + r * ent, *rel)
            # Shrink the section; the bytes after it are unused.
            struct.pack_into(">I", data, e_shoff + i * e_shentsize + 0x14, len(kept) * ent)
    with open(path, "wb") as f:
        f.write(data)
    print("%s: resolved %d section-internal R_PPC_REL32" % (path, fixed))


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
