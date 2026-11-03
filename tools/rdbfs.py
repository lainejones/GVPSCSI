#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Laine Jones
"""rdbfs.py - put a file system into an HDF's RigidDiskBlock (FSHD + LSEG
blocks), as HDToolBox does, and optionally retype a partition to use it.
Host-side test aid for the ROM build: the emulated drive then carries its
own file system, the way a PFS3 drive under GVP's ROM does.

  rdbfs.py IMAGE.hdf HANDLER DOSTYPE [--version MAJ.MIN] [--partition NAME]
           [--stack N] [--priority N] [--patchflags HEX]

DOSTYPE is 4 chars ("PFS\\1") or hex (0x50465301). A partition named with
--partition gets that DosType. An existing FSHD for the same DosType is
replaced (its blocks are reused or left unlinked). 512-byte blocks only.
"""
import argparse, struct, sys

def L(b, o): return struct.unpack('>I', b[o:o + 4])[0]
def P(b, o, v): b[o:o + 4] = struct.pack('>I', v & 0xffffffff)

def checksum(b):
    n = L(b, 4)
    P(b, 8, 0)
    s = sum(struct.unpack('>%dI' % n, b[:n * 4])) & 0xffffffff
    P(b, 8, (-s) & 0xffffffff)

def dostype(s):
    if s.lower().startswith('0x'): return int(s, 16)
    s = s.encode('latin-1').decode('unicode_escape').encode('latin-1')
    if len(s) != 4: sys.exit('DOSTYPE: 4 characters or hex')
    return struct.unpack('>I', s)[0]

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('image'); ap.add_argument('handler'); ap.add_argument('dostype')
    ap.add_argument('--version', default=None, help='MAJ.MIN (default: from $VER)')
    ap.add_argument('--partition'); ap.add_argument('--stack', type=int, default=0)
    ap.add_argument('--priority', type=int, default=None)
    ap.add_argument('--patchflags', default=None, help='hex; default: SegList+GlobalVec (+Stack/Priority if given)')
    a = ap.parse_args()
    dt = dostype(a.dostype)
    code = open(a.handler, 'rb').read()
    if code[:4] != b'\x00\x00\x03\xf3': sys.exit('handler: not a hunk file')
    ver = a.version
    if ver is None:
        i = code.find(b'$VER:')
        if i >= 0:
            t = code[i + 5:i + 80].split()
            for w in t[1:]:
                if w[:1].isdigit(): ver = w.decode(); break
    maj, mn = (ver or '0.0').split('.')[:2]
    version = (int(maj) << 16) | int(''.join(c for c in mn if c.isdigit()) or 0)

    with open(a.image, 'r+b') as f:
        def rd(n): f.seek(n * 512); return bytearray(f.read(512))
        def wr(n, b): f.seek(n * 512); f.write(bytes(b))
        rdsk = None
        for i in range(16):
            b = rd(i)
            if b[:4] == b'RDSK': rdsk, rblk = b, i; break
        if rdsk is None: sys.exit('no RDSK in blocks 0-15')
        if L(rdsk, 16) != 512: sys.exit('block size %d: only 512 handled' % L(rdsk, 16))
        lo, hi = L(rdsk, 128), L(rdsk, 132)
        used = {rblk}
        p = L(rdsk, 28)
        parts = []
        while p != 0xffffffff:
            b = rd(p); used.add(p); parts.append((p, b)); p = L(b, 16)
        # existing FSHDs (and their LSEGs); one for our DosType is dropped
        fshds, prev, p, old = [], None, L(rdsk, 32), None
        while p != 0xffffffff:
            b = rd(p); nxt = L(b, 16)
            if L(b, 32) == dt and old is None:
                old = p
                if prev is None: P(rdsk, 32, nxt)
                else: P(prev[1], 16, nxt); wr(prev[0], prev[1])
                print('replacing the RDB\'s existing %s (version %d.%d)' % (a.dostype, L(b, 36) >> 16, L(b, 36) & 0xffff))
            else:
                used.add(p); fshds.append((p, b)); prev = (p, b)
                q = L(b, 72)
                while q != 0xffffffff:
                    used.add(q); q = L(rd(q), 16)
            p = nxt
        for _, b in fshds: checksum(b)
        free = [n for n in range(lo, hi + 1) if n not in used]
        need = 1 + (len(code) + 491) // 492
        if len(free) < need: sys.exit('RDB area has %d free blocks, need %d' % (len(free), need))
        blocks = free[:need]
        # LSEG chain
        for k in range(need - 1):
            chunk = code[k * 492:(k + 1) * 492]
            b = bytearray(512)
            b[:4] = b'LSEG'; P(b, 4, 5 + (len(chunk) + 3) // 4); P(b, 12, 7)
            P(b, 16, blocks[k + 2] if k + 2 < need else 0xffffffff)
            b[20:20 + len(chunk)] = chunk
            checksum(b); wr(blocks[k + 1], b)
        # FSHD
        pf = int(a.patchflags, 16) if a.patchflags else 0x180 | (0x10 if a.stack else 0) | (0x20 if a.priority is not None else 0)
        b = bytearray(512)
        b[:4] = b'FSHD'; P(b, 4, 64); P(b, 12, 7); P(b, 16, L(rdsk, 32)); P(b, 32, dt); P(b, 36, version)
        P(b, 40, pf); P(b, 60, a.stack); P(b, 64, a.priority or 0); P(b, 68, 0); P(b, 72, blocks[1]); P(b, 76, 0xffffffff)
        checksum(b); wr(blocks[0], b)
        P(rdsk, 32, blocks[0])
        if max(blocks) > L(rdsk, 152): P(rdsk, 152, max(blocks))
        checksum(rdsk); wr(rblk, rdsk)
        print('%s %d.%d: %d bytes in %d LSEG blocks, FSHD at block %d, patchflags $%x' %
              (a.dostype, version >> 16, version & 0xffff, len(code), need - 1, blocks[0], pf))
        if a.partition:
            for p, b in parts:
                if b[37:37 + b[36]].decode('latin-1') == a.partition:
                    P(b, 128 + 16 * 4, dt); checksum(b); wr(p, b)
                    print('partition %s: DosType set' % a.partition); break
            else: sys.exit('no partition named ' + a.partition)

if __name__ == '__main__':
    main()
