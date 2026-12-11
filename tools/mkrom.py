"""mkrom.py - the board ROM from the linked rom/diag.S.

    python3 mkrom.py out/rom.hunk out/gvpscsi.device out/gvpscsi.rom

Takes the single CODE hunk out of the hunk file (it must carry no
relocations: the diag code is PC-relative), puts the driver behind it,
checks it all fits the 16 KB EPROM, pads with $FF and also writes
<name>-27C256.bin: the 16 KB twice, as a 27C256 wants it on a Series II
board (A14 is not decoded).

The driver is not stored as a hunk file. Its hunks are laid out here as one
segment - CODE and DATA one after the other, the BSS hunks behind them -
and its relocations become a table of bytes behind that image:

    2..255   the next relocation is 2 * this many bytes on (the first one
             counted from 4 bytes before the image)
    0        508 bytes on, no relocation there
    1        the end

Every relocated long gets the image's address added; what it pointed at
inside another hunk is already its place in the image. The ROM holds three
longs (the segment's size without its 8-byte head, the image's length, the
length of image and table) and then image and table packed (pack.py). The
table unpacks into the room of the BSS and is cleared as it is read, so the
segment is at least as long as image and table. A hunk file's relocation
tables cost 4 bytes an entry, and packed badly: about 700 bytes of ROM.
"""
import os, struct, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pack import pack


def hunks(d):
    """a hunk file: [(kind, data or size in bytes)], [(in hunk, to hunk, offset)]"""
    pos = 0

    def L():
        nonlocal pos
        v = struct.unpack('>I', d[pos:pos + 4])[0]
        pos += 4
        return v

    assert L() == 0x3F3 and L() == 0, 'not a hunk file'
    n = L(); L(); L()
    sizes = [L() for _ in range(n)]
    out, rel, h = [None] * n, [], 0
    while pos < len(d) and h < n:
        t = L() & 0x3FFFFFFF
        if t in (0x3E9, 0x3EA):
            k = L(); out[h] = ('code' if t == 0x3E9 else 'data', d[pos:pos + k * 4]); pos += k * 4
        elif t == 0x3EB:
            out[h] = ('bss', L() * 4)
        elif t == 0x3EC:
            while True:
                c = L()
                if not c:
                    break
                to = L()
                rel += [(h, to, L()) for _ in range(c)]
        elif t == 0x3F0:                  # HUNK_SYMBOL: name length in longs + value, 0 ends
            while True:
                k = L()
                if not k:
                    break
                pos += k * 4 + 4
        elif t == 0x3F1:                  # HUNK_DEBUG
            pos += L() * 4
        elif t == 0x3F2:
            h += 1
        else:
            sys.exit('mkrom: unexpected hunk %x' % t)
    assert all(out), 'a hunk without a block'
    for (kind, body), s in zip(out, sizes):
        if s & 0xC0000000:
            sys.exit('mkrom: a hunk asks for chip or fast memory')
        assert (body if kind == 'bss' else len(body)) <= (s & 0x3FFFFFFF) * 4
    return out, rel


def image(drv):
    """the driver as one segment: (image, table, bss bytes)"""
    hs, rel = hunks(drv)
    at, img, bss = [], bytearray(), 0
    for kind, body in hs:
        if kind == 'bss':
            at.append(len(img) + bss)
            bss += body
        else:
            if bss:
                sys.exit('mkrom: a CODE or DATA hunk behind a BSS hunk')
            at.append(len(img))
            img += body
    places = []
    for h, to, off in rel:
        p = at[h] + off
        if hs[h][0] == 'bss' or p & 1 or p + 4 > len(img):
            sys.exit('mkrom: a relocation the loader cannot do (hunk %d, offset %d)' % (h, off))
        v = struct.unpack('>I', img[p:p + 4])[0] + at[to]
        img[p:p + 4] = struct.pack('>I', v & 0xFFFFFFFF)
        places.append(p)
    places.sort()
    tab, last = bytearray(), -4
    for p in places:
        dlt = (p - last) // 2
        assert dlt >= 2, 'two relocations on one long'
        while dlt > 255:
            tab.append(0)
            dlt -= 254
        tab.append(dlt)
        last = p
    tab.append(1)
    return bytes(img), bytes(tab), bss, hs, rel, at


def load(img, tab, base):
    """a model of rom/diag.S's loader: the image as it stands in memory at base"""
    m = bytearray(img)
    p, i = -4, 0
    while True:
        b = tab[i]; i += 1
        if b == 1:
            break
        if b == 0:
            p += 508
            continue
        p += 2 * b
        m[p:p + 4] = struct.pack('>I', (struct.unpack('>I', m[p:p + 4])[0] + base) & 0xFFFFFFFF)
    assert i == len(tab)
    return bytes(m)


def loadseg(hs, rel, at, base):
    """the same by the book: every hunk relocated to where it is in the segment"""
    m = bytearray(b''.join(body for kind, body in hs if kind != 'bss'))
    for h, to, off in rel:
        p = at[h] + off
        m[p:p + 4] = struct.pack('>I', (struct.unpack('>I', m[p:p + 4])[0] + base + at[to]) & 0xFFFFFFFF)
    return bytes(m)


if __name__ == '__main__':
    src, dev, dst = sys.argv[1], sys.argv[2], sys.argv[3]
    hs, rel = hunks(open(src, 'rb').read())
    if len(hs) != 1 or hs[0][0] != 'code':
        sys.exit('mkrom: the diag code must be one CODE hunk')
    if rel:
        sys.exit('mkrom: the diag code has %d absolute relocations - it must be PC-relative' % len(rel))
    code = hs[0][1]
    size = struct.unpack('>H', code[2:4])[0]
    assert size == len(code), 'da_Size %d != code %d' % (size, len(code))
    assert code[0] == 0x50, 'da_Config'

    drv = open(dev, 'rb').read()
    img, tab, bss, dhs, drel, at = image(drv)
    for base in (0x00200000, 0x07F12348):
        if load(img, tab, base) != loadseg(dhs, drel, at, base):
            sys.exit('mkrom: the relocation table does not give what the hunk file asks for')
    seg = (len(img) + max(bss, len(tab)) + 3) & ~3
    # image and table behind the DiagArea (rom/diag.S unpacks them from the
    # board; pack() has checked the stream against the model of that code)
    packed = pack(img + tab)
    head = struct.pack('>III', seg, len(img), len(img) + len(tab))
    used = len(code) + len(head) + len(packed)
    if used > 16384:
        sys.exit('mkrom: %d bytes - %d over the 16 KB EPROM' % (used, used - 16384))
    rom = code + head + packed
    rom += b'\xff' * (16384 - len(rom))
    open(dst, 'wb').write(rom)
    open(dst.rsplit('.', 1)[0] + '-27C256.bin', 'wb').write(rom + rom)
    print('mkrom: %s: %d bytes used of 16384 (%d free): DiagArea %d, driver %d + %d relocations (%d bytes) packed to %d'
          % (dst, used, 16384 - used, len(code), len(img), len(drel), len(tab), len(packed)))
