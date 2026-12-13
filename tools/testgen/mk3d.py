#!/usr/bin/env python3
"""Build a 48K .sna like a slow 3D game: a flat-out main loop (no HALT)
that reads the keyboard once a pass, counts passes at 0x9000 and does WORK
frames' worth of drawing; every 16th pass it changes room instead: counts
rooms at 0x9002, optionally HALTs for HALTS frames (a fade), then draws for
ROOM frames' worth.

usage: mk3d.py OUT.sna [WORK frames] [ROOM frames] [HALTS]"""
import sys, struct

out = sys.argv[1]
work = float(sys.argv[2]) if len(sys.argv) > 2 else 8
room = float(sys.argv[3]) if len(sys.argv) > 3 else 200
halts = int(sys.argv[4]) if len(sys.argv) > 4 else 0

FRAME = 69888
DELAY_T = 26          # tstates per delay iteration (approx.)
CHUNK = 2 * FRAME     # one call of the room loop's delay

def count(frames):
    return max(1, min(0xFFFF, int(frames * FRAME / DELAY_T)))

ram = bytearray(48 * 1024)
def poke(addr, data):
    for i, b in enumerate(data):
        ram[addr - 0x4000 + i] = b

# A two-pass assembler for the few instructions needed
def assemble(org, prog):
    labels, out = {}, []
    for pass_ in (0, 1):
        pc, out = org, []
        for item in prog:
            if isinstance(item, str):
                labels[item] = pc
                continue
            op = item[0]
            if op == 'jr':           # ('jr', cond or None, label)
                cond, lab = item[1], item[2]
                opc = {None: 0x18, 'nz': 0x20, 'z': 0x28}[cond]
                tgt = labels.get(lab, pc)
                out += [opc, (tgt - (pc + 2)) & 0xff]
                pc += 2
            elif op == 'djnz':
                tgt = labels.get(item[1], pc)
                out += [0x10, (tgt - (pc + 2)) & 0xff]
                pc += 2
            else:                    # raw bytes
                out += list(item[1])
                pc += len(item[1])
    return out

DELAY = 0x8200
nrooms = max(1, int(round(room * FRAME / CHUNK)))
prog = [
    ('b', [0xF3, 0x31, 0x00, 0xFF, 0x3E, 0x81, 0xED, 0x47, 0xED, 0x5E, 0xFB]),
    'loop',
    ('b', [0x3E, 0xFE, 0xDB, 0xFE]),                      # ld a,fe; in a,(fe)
    ('b', [0x2A, 0x00, 0x90, 0x23, 0x22, 0x00, 0x90]),    # counter++
    ('b', [0x7D, 0xE6, 0x0F]),                            # ld a,l; and 15
    ('jr', 'nz', 'normal'),
    ('b', [0x2A, 0x02, 0x90, 0x23, 0x22, 0x02, 0x90]),    # rooms++
]
if halts:
    prog += [('b', [0x06, halts & 0xff]), 'fade', ('b', [0x76]), ('djnz', 'fade')]
prog += [
    ('b', [0x1E, nrooms & 0xff]),                         # ld e,n
    'draw',
    ('b', [0x01] + list(struct.pack('<H', count(CHUNK / FRAME))) +
          [0xCD, DELAY & 0xff, DELAY >> 8]),              # ld bc,..; call delay
    ('b', [0x1D]),                                        # dec e
    ('jr', 'nz', 'draw'),
    'normal',
    ('b', [0x01] + list(struct.pack('<H', count(work))) +
          [0xCD, DELAY & 0xff, DELAY >> 8]),
    ('jr', None, 'loop'),
]
poke(0x8000, assemble(0x8000, prog))

# delay: dec bc until 0, writing the screen as it goes
poke(DELAY, [0x21, 0x00, 0x40, 0x0B, 0x78, 0xB1, 0xC8, 0x77,
             0x23, 0x7C, 0xE6, 0x57, 0x67, 0x18, 0xF4])
for a in range(0x8100, 0x8102 + 0x100):
    ram[a - 0x4000] = 0x82
poke(0x8282, [0xFB, 0xED, 0x4D])                          # ei; reti
sp = 0xFEFE
poke(sp, [0x00, 0x80])
hdr = struct.pack('<BHHHHHHHHHBBHHBB', 0x3F, 0, 0, 0, 0, 0, 0, 0, 0x5C3A, 0,
                  0, 0, 0, sp, 1, 7)
open(out, 'wb').write(hdr + ram)
print("work %.1f frames/pass, room %d x %.0f frames, halts %d" %
      (work, nrooms, CHUNK / FRAME, halts))
