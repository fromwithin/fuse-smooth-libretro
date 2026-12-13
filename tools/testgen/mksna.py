#!/usr/bin/env python3
"""Build a 48K .sna running a small 'game' whose main loop needs more than
a frame's work on alternate passes:

  loop: HALT; IN A,(FE); counter++ at 0x9000; work (small or big); JR loop

IM 2 with a vector table at 0x8100 pointing at EI/RETI at 0x8282, so the
ROM is not involved. BIG and SMALL are delay counts (26 T each)."""
import sys, struct
big = int(sys.argv[2]) if len(sys.argv) > 2 else 4038
small = int(sys.argv[3]) if len(sys.argv) > 3 else 192
beep = len(sys.argv) > 4 and sys.argv[4] == 'beep'
ram = bytearray(48 * 1024)
def poke(addr, data):
    for i, b in enumerate(data): ram[addr - 0x4000 + i] = b
code = [0xF3, 0x31, 0x00, 0xFF, 0x3E, 0x81, 0xED, 0x47, 0xED, 0x5E, 0xFB]   # di; ld sp,ff00; ld a,81; ld i,a; im 2; ei
loop = 0x8000 + len(code)
body = [0x76, 0x3E, 0xFE, 0xDB, 0xFE,                                    # halt; ld a,fe; in a,(fe)
        0x2A, 0x00, 0x90, 0x23, 0x22, 0x00, 0x90,                        # counter++
        0x7D, 0xE6, 0x01]                                                # ld a,l; and 1
code += body
# jr z,small ; ld bc,big ; call delay ; jr loop ; small: ld bc,small ; call delay ; jr loop
delay = 0x8040
p = 0x8000 + len(code)
code += [0x28, 0x08]
code += [0x01, big & 0xff, big >> 8, 0xCD, delay & 0xff, delay >> 8]
code += [0x18, (loop - (p + 2 + 6 + 2)) & 0xff]
code += [0x01, small & 0xff, small >> 8, 0xCD, delay & 0xff, delay >> 8]
code += [0x18, (loop - (p + 2 + 8 + 8)) & 0xff]
poke(0x8000, code)
# delay: also write the screen so the 'game' visibly draws
#   dec bc; ld a,b; or c; ret z; ld (0x4000+c... ) keep simple: ld (hl),a with hl in screen
dl = [0x21, 0x00, 0x40,          # ld hl,4000
      0x0B, 0x78, 0xB1, 0xC8,    # d: dec bc; ld a,b; or c; ret z
      0x77,                      # ld (hl),a
      0x23, 0x7C, 0xE6, 0x57, 0x67,  # inc hl; ld a,h; and 57h; ld h,a (stay in screen)
      0x18, 0xF4]               # jr d
if beep:
    dl = [0x21, 0x00, 0x40, 0x0B, 0x78, 0xB1, 0xC8, 0x77, 0xE6, 0x10, 0xD3, 0xFE,
          0x23, 0x7C, 0xE6, 0x57, 0x67, 0x18, 0xF0]
poke(delay, dl)
for a in range(0x8100, 0x8202): ram[a - 0x4000] = 0x82
poke(0x8282, [0xFB, 0xED, 0x4D])
sp = 0xFEFE
poke(sp, [0x00, 0x80])
hdr = struct.pack('<BHHHHHHHHHBBHHBB', 0x3F, 0, 0, 0, 0, 0, 0, 0, 0x5C3A, 0, 0, 0, 0, sp, 1, 7)
open(sys.argv[1], 'wb').write(hdr + ram)
