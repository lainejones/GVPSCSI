"""pack.py - the packer for the driver inside the board ROM, and a model of
the ROM's unpacker (rom/diag.S, Unpack). GPL-3.0-only, see LICENSE.

    python3 pack.py <file>          prints the packed size

An LZ format of our own, close to ZX0's: a stream of bytes, some of which
are queues of 8 bits (most significant first), taken as the unpacker runs
out of bits.

    gamma()   v = 1; while bit() == 0: v = v * 2 + bit()

    literals: n = gamma(); n bytes follow.           then bit: 0 again, 1 new
    again:    n = gamma(); n bytes from the last offset.   bit: 0 literals, 1 new
    new:      h = gamma(); 256 ends the stream. A byte l follows;
              offset = (h - 1) * 256 + l + 1; n = gamma() + 1 bytes from it.
                                                     then bit: 0 literals, 1 new

The stream starts with literals; the last offset starts as 1.
"""
import sys


def gbits(v):
    return 2 * v.bit_length() - 1


def unpack(src, size):
    """the model of the 68000 unpacker; raises on a stream it would not survive"""
    out = bytearray()
    pos = 0
    q = 0x80                    # the bit queue: a sentinel bit below the bits left

    def take():
        nonlocal pos
        b = src[pos]
        pos += 1
        return b

    def bit():
        nonlocal q
        q <<= 1
        if q & 0xff == 0:       # only the sentinel went out: 8 new bits
            q = (take() << 1) | 1
        c = q >> 8
        q &= 0xff
        return c

    def gamma():
        v = 1
        while not bit():
            v = v * 2 + bit()
        return v

    off = 1
    state = 0                   # 0 literals, 1 again, 2 new
    while True:
        if state == 0:
            for _ in range(gamma()):
                out.append(take())
            state = 2 if bit() else 1
            continue
        if state == 1:
            n = gamma()
        else:
            h = gamma()
            if h == 256:
                break
            off = (h - 1) * 256 + take() + 1
            n = gamma() + 1
        if off > len(out):
            raise ValueError('offset before the start')
        for _ in range(n):
            out.append(out[-off])
        state = 2 if bit() else 0
    if len(out) != size or pos != len(src):
        raise ValueError('unpacked %d of %d bytes, read %d of %d' % (len(out), size, pos, len(src)))
    return bytes(out)


class Writer:
    def __init__(self):
        self.out = bytearray()
        self.at = -1            # the queue byte being filled
        self.n = 8

    def bit(self, b):
        if self.n == 8:
            self.at = len(self.out)
            self.out.append(0)
            self.n = 0
        if b:
            self.out[self.at] |= 0x80 >> self.n
        self.n += 1

    def gamma(self, v):
        for k in range(v.bit_length() - 2, -1, -1):
            self.bit(0)
            self.bit((v >> k) & 1)
        self.bit(1)

    def byte(self, b):
        self.out.append(b)


def pack(d):
    """the cheapest parse a pass forward finds (the last offset a position
    is reached with is the one of its cheapest arrival)"""
    n = len(d)
    INF = 1 << 60
    # L[i]: the first i bytes, ending in literals; M[i]: ending in a copy
    L = [INF] * (n + 1); Lrun = [0] * (n + 1); Loff = [1] * (n + 1)
    M = [INF] * (n + 1); Moff = [1] * (n + 1); Mfrom = [None] * (n + 1)
    heads = {}
    MAXCHAIN = 4096

    def offbits(off):
        return gbits(((off - 1) >> 8) + 1) + 8

    for i in range(n + 1):
        # literals ending here: one more on the run before, or a new run after a copy
        if i == 1:
            L[1] = gbits(1) + 8; Lrun[1] = 1
        elif i > 1:
            a = L[i - 1] + 8 + gbits(Lrun[i - 1] + 1) - gbits(Lrun[i - 1]) if L[i - 1] < INF else INF
            b = M[i - 1] + 1 + gbits(1) + 8 if M[i - 1] < INF else INF
            if a <= b:
                L[i] = a; Lrun[i] = Lrun[i - 1] + 1; Loff[i] = Loff[i - 1]
            else:
                L[i] = b; Lrun[i] = 1; Loff[i] = Moff[i - 1]
        if i == n:
            break
        if i >= 1:
            # the last offset again, after literals
            if L[i] < INF:
                o = Loff[i]
                if o <= i:
                    k = 0
                    while i + k < n and d[i + k] == d[i + k - o]:
                        k += 1
                        c = L[i] + 1 + gbits(k)
                        if c < M[i + k]:
                            M[i + k] = c; Moff[i + k] = o; Mfrom[i + k] = (i, 'L', True)
            # a new offset: the nearest place for each length
            base = min(L[i], M[i])
            src = 'L' if L[i] <= M[i] else 'M'
            best = 1
            chain = heads.get(d[i:i + 2], ())
            for j in reversed(chain[-MAXCHAIN:]):
                k = 2
                while i + k < n and d[i + k] == d[j + k]:
                    k += 1
                if k > best:
                    ob = offbits(i - j)
                    for m in range(max(best + 1, 2), k + 1):
                        c = base + 1 + ob + gbits(m - 1)
                        if c < M[i + m]:
                            M[i + m] = c; Moff[i + m] = i - j; Mfrom[i + m] = (i, src, False)
                    best = k
                    if i + k == n:
                        break
        if i + 2 <= n:
            heads.setdefault(d[i:i + 2], []).append(i)

    # back from the end
    toks = []
    i, st = n, ('L' if L[n] <= M[n] else 'M')
    while i > 0:
        if st == 'L':
            r = Lrun[i]
            toks.append(('lit', i - r, r))
            i -= r
            st = 'M'
        else:
            j, frm, again = Mfrom[i]
            toks.append(('again' if again else 'new', Moff[i], i - j))
            i, st = j, frm
    toks.reverse()

    w = Writer()
    prev = None
    for t in toks:
        if t[0] == 'lit':
            if prev is not None:
                w.bit(0)
            w.gamma(t[2])
            for b in d[t[1]:t[1] + t[2]]:
                w.byte(b)
        elif t[0] == 'again':
            assert prev == 'lit'
            w.bit(0)
            w.gamma(t[2])
        else:
            w.bit(1)
            w.gamma(((t[1] - 1) >> 8) + 1)
            w.byte((t[1] - 1) & 0xff)
            w.gamma(t[2] - 1)
        prev = t[0]
    w.bit(1)
    w.gamma(256)
    packed = bytes(w.out)
    if unpack(packed, n) != d:
        sys.exit('pack: the packed data does not unpack to the original')
    return packed


if __name__ == '__main__':
    data = open(sys.argv[1], 'rb').read()
    p = pack(data)
    print('%d -> %d bytes' % (len(data), len(p)))
