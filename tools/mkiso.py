#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""mkiso.py - a small bootable Amiga CD image for testing the ROM's CD boot:
plain ISO 9660 with the System ID a bootable Amiga CD carries, and
S/Startup-Sequence as its only file. Host-side test aid.

  mkiso.py OUT.iso [--sysid "AMIGA BOOT"] [--volume GVPCD] [--text "..."]

--text is the Startup-Sequence (shell built-ins only: there is no C: on it).
"""
import argparse, struct

SEC = 2048


def both32(v): return struct.pack('<I', v) + struct.pack('>I', v)
def both16(v): return struct.pack('<H', v) + struct.pack('>H', v)


def record(name, extent, size, isdir):
    n = len(name)
    r = bytearray([0, 0]) + both32(extent) + both32(size) + bytes([126, 1, 1, 0, 0, 0, 0])
    r += bytes([2 if isdir else 0, 0, 0]) + both16(1) + bytes([n]) + name
    if len(r) & 1: r.append(0)
    r[0] = len(r)
    return bytes(r)


def directory(me, parent, entries):
    d = record(b'\0', me, SEC, True) + record(b'\1', parent, SEC, True)
    for e in entries: d += e
    return d.ljust(SEC, b'\0')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('out')
    ap.add_argument('--sysid', default='AMIGA BOOT')
    ap.add_argument('--volume', default='GVPCD')
    ap.add_argument('--text', default='Echo "GVPSCSI: booted from the CD"\n')
    a = ap.parse_args()
    text = a.text.encode('latin-1')
    ROOT, SDIR, FILE = 20, 21, 22
    total = FILE + max(1, (len(text) + SEC - 1) // SEC) + 150     # some drives want 300 KB at least
    ptl = bytes([1, 0]) + struct.pack('<IH', ROOT, 1) + b'\0\0' + bytes([1, 0]) + struct.pack('<IH', SDIR, 1) + b'S\0'
    ptm = bytes([1, 0]) + struct.pack('>IH', ROOT, 1) + b'\0\0' + bytes([1, 0]) + struct.pack('>IH', SDIR, 1) + b'S\0'
    pvd = bytearray(SEC)
    pvd[0:7] = b'\1CD001\1'
    pvd[8:40] = a.sysid.encode().ljust(32)
    pvd[40:72] = a.volume.encode().ljust(32)
    pvd[80:88] = both32(total)
    pvd[120:124] = both16(1); pvd[124:128] = both16(1); pvd[128:132] = both16(SEC)
    pvd[132:140] = both32(len(ptl))
    pvd[140:144] = struct.pack('<I', 18); pvd[148:152] = struct.pack('>I', 19)
    pvd[156:190] = record(b'\0', ROOT, SEC, True)
    pvd[190:813] = b' ' * 623
    for o in (813, 830, 847, 864): pvd[o:o + 17] = b'0' * 16 + b'\0'
    pvd[881] = 1
    img = bytearray(total * SEC)
    img[16 * SEC:17 * SEC] = pvd
    img[17 * SEC:17 * SEC + 7] = b'\xffCD001\1'
    img[18 * SEC:18 * SEC + len(ptl)] = ptl
    img[19 * SEC:19 * SEC + len(ptm)] = ptm
    img[ROOT * SEC:(ROOT + 1) * SEC] = directory(ROOT, ROOT, [record(b'S', SDIR, SEC, True)])
    img[SDIR * SEC:(SDIR + 1) * SEC] = directory(SDIR, ROOT, [record(b'STARTUP-SEQUENCE;1', FILE, len(text), False)])
    img[FILE * SEC:FILE * SEC + len(text)] = text
    open(a.out, 'wb').write(img)
    print('%s: %d sectors, System ID "%s", volume %s' % (a.out, total, a.sysid, a.volume))


if __name__ == '__main__':
    main()
