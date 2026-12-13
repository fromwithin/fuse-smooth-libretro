#!/usr/bin/env python3
"""A .tap holding a BASIC program: 10 PRINT "FUSE"; 20 GO TO 10 (autostart 10)"""
import sys, struct
def num(n):  # inline number: digits, then 0x0E + 5-byte small int form
    return str(n).encode() + bytes([0x0E, 0, 0, n & 0xff, n >> 8, 0])
def line(no, body):
    body = body + b'\x0d'
    return struct.pack('>H', no) + struct.pack('<H', len(body)) + body
prog = line(10, b'\xf5"FUSE";') + line(20, b'\xec' + num(10))
def block(flag, data):
    b = bytes([flag]) + data
    x = 0
    for c in b: x ^= c
    b += bytes([x])
    return struct.pack('<H', len(b)) + b
hdr = bytes([0]) + b'fusetest  ' + struct.pack('<HHH', len(prog), 10, len(prog))
open(sys.argv[1], 'wb').write(block(0x00, hdr) + block(0xff, prog))
