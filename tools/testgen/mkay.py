#!/usr/bin/env python3
"""48K .sna: chip A tone on channel A; then NedoPC-select chip B (OUT
#FFFD,#FF) and put a tone on its channel C; then HALT forever."""
import sys, struct
ram = bytearray(48 * 1024)
def poke(addr, data):
    for i, b in enumerate(data): ram[addr - 0x4000 + i] = b
def ay(reg, val):
    return [0x01, 0xFD, 0xFF, 0x3E, reg, 0xED, 0x79,      # ld bc,fffd; ld a,reg; out (c),a
            0x06, 0xBF, 0x3E, val, 0xED, 0x79]            # ld b,bf; ld a,val; out (c),a
code = [0xF3, 0x31, 0x00, 0xFF, 0x3E, 0x81, 0xED, 0x47, 0xED, 0x5E, 0xFB]
code += ay(7, 0x3E) + ay(8, 15) + ay(0, 0x80) + ay(1, 0)                  # chip A: tone A
code += [0x01, 0xFD, 0xFF, 0x3E, 0xFF, 0xED, 0x79]                         # select chip B
code += ay(7, 0x3B) + ay(10, 15) + ay(4, 0x50) + ay(5, 0)                 # chip B: tone C
code += [0x01, 0xFD, 0xFF, 0x3E, 0xFE, 0xED, 0x79]                         # back to chip A
code += [0x76, 0x18, 0xFD]                                                 # halt; jr halt
poke(0x8000, code)
for a in range(0x8100, 0x8202): ram[a - 0x4000] = 0x82
poke(0x8282, [0xFB, 0xED, 0x4D])
sp = 0xFEFE
poke(sp, [0x00, 0x80])
hdr = struct.pack('<BHHHHHHHHHBBHHBB', 0x3F, 0, 0, 0, 0, 0, 0, 0, 0x5C3A, 0, 0, 0, 0, sp, 1, 7)
open(sys.argv[1], 'wb').write(hdr + ram)
