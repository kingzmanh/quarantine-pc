"""Address map between two builds of one DOS program (Quarantine: English and
French SKIPIT.EXE).  Same code, shifted: insertions in the code and in the
data move everything behind them.

  addrmap.py <A.EXE> <B.EXE> <out.txt>

1. code: both code images with every fixup location masked (relocated values
   differ), aligned with unique 32-byte anchors -> code shift per range.
2. data: every aligned fixup pairs a target in A with its target in B ->
   data shift per range (and code pointers too).
Output: "<kind> <A lo> <A hi> <delta>" lines (hi exclusive), A -> B = +delta.
tools/addrmap_<tag>.txt is used by gen_maps.py (native / vram / subst lists)
and compiled into src/game/addrmap.inc for the natives' guest addresses."""
import sys, os, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import le

K = 32


def masked(L):
    m = bytearray(L.mem)
    for (s, k, t, ob) in L.fixups:
        n = {7: 4, 8: 4, 6: 6, 5: 2, 2: 2, 3: 4}.get(k, 4)
        i = s - L.lo
        if 0 <= i <= len(m) - n:
            m[i:i + n] = b'\xee' * n
    return bytes(m)


def code_ranges(L):
    return [(o.base, o.base + o.vsize) for o in L.objs if o.exec]


def segments(pairs, kind):
    """pairs: sorted (a, b) -> runs of equal delta"""
    out = []
    for a, b in pairs:
        d = b - a
        if out and out[-1][3] == d:
            out[-1][2] = a + 1
        else:
            out.append([kind, a, a + 1, d])
    return out


def build(A, B):
    """-> (cmap: A code byte -> B, tpairs: sorted [(A target, B target)], ma, mb)"""
    ma, mb = masked(A), masked(B)
    # anchors: K-byte windows unique in both images, inside code
    def windows(L, m):
        idx = collections.defaultdict(list)
        for lo, hi in code_ranges(L):
            for a in range(lo, hi - K, 4):
                w = m[a - L.lo:a - L.lo + K]
                if w.count(0xee) > K // 2 or w.count(0) > K // 2 or w.count(0x90) > K // 2:
                    continue
                idx[w].append(a)
        return idx
    ia, ib = windows(A, ma), windows(B, mb)
    pairs = []
    for w, al in ia.items():
        bl = ib.get(w)
        if len(al) == 1 and bl and len(bl) == 1:
            pairs.append((al[0], bl[0]))
    pairs.sort()
    # keep only monotone, locally consistent anchors
    good = []
    for i, (a, b) in enumerate(pairs):
        d = b - a
        nb = [p[1] - p[0] for p in pairs[max(0, i - 3):i + 4]]
        if nb.count(d) >= 3:
            good.append((a, b))
    # code map: every byte between consistent anchors with the same delta
    cmap = {}
    for (a0, b0), (a1, b1) in zip(good, good[1:]):
        d0, d1 = b0 - a0, b1 - a1
        if d0 == d1:
            for x in range(a0, a1):
                cmap[x] = x + d0
        else:   # an insertion between them: extend each side while bytes match
            x = a0
            while x < a1 and 0 <= x + d0 - B.lo < len(mb) and ma[x - A.lo] == mb[x + d0 - B.lo]:
                cmap[x] = x + d0; x += 1
            x = a1 - 1
            while x >= a0 and x not in cmap and 0 <= x + d1 - B.lo < len(mb) and ma[x - A.lo] == mb[x + d1 - B.lo]:
                cmap[x] = x + d1; x -= 1
    # data: fixups at mapped sources pair their targets
    fb = {s: t for (s, k, t, ob) in B.fixups}
    dpairs = collections.defaultdict(collections.Counter)
    for (s, k, t, ob) in A.fixups:
        s2 = cmap.get(s)
        if s2 is None or s2 not in fb:
            continue
        dpairs[t][fb[s2]] += 1
    tpairs = sorted((t, c.most_common(1)[0][0]) for t, c in dpairs.items())
    return cmap, tpairs, ma, mb


def main():
    A, B = le.LE(sys.argv[1]), le.LE(sys.argv[2])
    cmap, tpairs, ma, mb = build(A, B)
    pairs, good = [], []
    segs = segments(sorted(cmap.items()), 'code') + segments(tpairs, 'data')
    # data segments: a run is valid from its first paired address up to the next run
    data = [s for s in segs if s[0] == 'data']
    for i in range(len(data) - 1):
        data[i][2] = data[i + 1][1]
    with open(sys.argv[3], 'w') as f:
        f.write('# %s -> %s: kind lo hi delta (hi exclusive)\n' % (os.path.basename(sys.argv[1]), sys.argv[2]))
        for k, lo, hi, d in segs:
            if k == 'data' or hi - lo >= 1:
                f.write('%s %x %x %d\n' % (k, lo, hi, d))
    print('code bytes mapped %d, data targets paired %d, segments code %d data %d' % (
        len(cmap), len(tpairs), sum(1 for s in segs if s[0] == 'code'), len(data)))


if __name__ == '__main__':
    main()
