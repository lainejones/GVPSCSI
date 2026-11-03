"""mkrom.py - the board ROM from the linked rom/diag.S.

    python3 mkrom.py out/rom.hunk out/gvpscsi.rom

Takes the single CODE hunk out of the hunk file (it must carry no
relocations: the diag code is PC-relative, the driver inside it is a hunk
file of its own), checks it fits the 16 KB EPROM, pads with $FF and also
writes <name>-27C256.bin: the 16 KB twice, as a 27C256 wants it on a
Series II board (A14 is not decoded).
"""
import struct, sys

src, dst = sys.argv[1], sys.argv[2]
d = open(src, 'rb').read()
pos = 0


def L():
    global pos
    v = struct.unpack('>I', d[pos:pos + 4])[0]
    pos += 4
    return v


assert L() == 0x3F3 and L() == 0, 'not a hunk file'
n = L(); L(); L(); sizes = [L() for _ in range(n)]
assert n == 1, 'one hunk expected, got %d' % n
code = None
while pos < len(d):
    t = L() & 0x3FFFFFFF
    if t == 0x3E9:
        k = L(); code = d[pos:pos + k * 4]; pos += k * 4
    elif t == 0x3EC:
        c = L()
        if c:
            sys.exit('mkrom: the diag code has %d absolute relocations - it must be PC-relative' % c)
    elif t == 0x3F2:
        break
    elif t == 0x3F0:                      # HUNK_SYMBOL: name length in longs + value, 0 ends
        while True:
            k = L()
            if not k:
                break
            pos += k * 4 + 4
    else:
        sys.exit('mkrom: unexpected hunk %x' % t)
assert code, 'no code hunk'
size = struct.unpack('>H', code[2:4])[0]
assert size == len(code), 'da_Size %d != code %d' % (size, len(code))
assert code[0] == 0x50, 'da_Config'
if len(code) > 16384:
    sys.exit('mkrom: %d bytes - %d over the 16 KB EPROM' % (len(code), len(code) - 16384))
rom = code + b'\xff' * (16384 - len(code))
open(dst, 'wb').write(rom)
open(dst.rsplit('.', 1)[0] + '-27C256.bin', 'wb').write(rom + rom)
print('mkrom: %s: %d bytes used of 16384 (%d free)' % (dst, len(code), 16384 - len(code)))
