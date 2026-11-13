"""mkrom.py - the board ROM from the linked rom/diag.S.

    python3 mkrom.py out/rom.hunk out/gvpscsi.device out/gvpscsi.rom

Takes the single CODE hunk out of the hunk file (it must carry no
relocations: the diag code is PC-relative), puts the driver behind it,
packed (pack.py), checks it all fits the 16 KB EPROM, pads with $FF and also
writes <name>-27C256.bin: the 16 KB twice, as a 27C256 wants it on a
Series II board (A14 is not decoded).
"""
import os, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pack import pack

src, dev, dst = sys.argv[1], sys.argv[2], sys.argv[3]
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
# the driver behind the DiagArea: its length, then packed (rom/diag.S unpacks
# it from the board; pack() has checked it against the model of that code)
drv = open(dev, 'rb').read()
assert drv[:4] == b'\x00\x00\x03\xf3' and len(drv) % 4 == 0, 'the driver is not a hunk file'
packed = pack(drv)
used = len(code) + 4 + len(packed)
if used > 16384:
    sys.exit('mkrom: %d bytes - %d over the 16 KB EPROM' % (used, used - 16384))
rom = code + struct.pack('>I', len(drv)) + packed
rom += b'\xff' * (16384 - len(rom))
open(dst, 'wb').write(rom)
open(dst.rsplit('.', 1)[0] + '-27C256.bin', 'wb').write(rom + rom)
print('mkrom: %s: %d bytes used of 16384 (%d free): DiagArea %d, driver %d packed to %d'
      % (dst, used, 16384 - used, len(code), len(drv), len(packed)))
