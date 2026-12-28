"""List the connected pieces of each part of a .miaumesh with their bounds (mm-like units x100).

Usage: python tools/inspect_case_mesh.py resources/jewelcase-miau.miaumesh [part] [max pieces]
"""
import struct, sys
from collections import defaultdict

path = sys.argv[1]
only = int(sys.argv[2]) if len(sys.argv) > 2 else None
limit = int(sys.argv[3]) if len(sys.argv) > 3 else 25
d = open(path, 'rb').read()
nv, ni, nd = struct.unpack_from('<III', d, 8)
V = struct.unpack_from('<%df' % (nv * 12), d, 24)
o = 24 + nv * 48
I = struct.unpack_from('<%dI' % ni, d, o); o += ni * 4
pos = [(round(V[i * 12], 5), round(V[i * 12 + 1], 5), round(V[i * 12 + 2], 5)) for i in range(nv)]
for k in range(nd):
    st, cnt, slot, alpha, mat, *_ , part, cx, cy, cz = struct.unpack_from('<IIIff4fI3f', d, o); o += 52
    if only is not None and part != only:
        continue
    # union-find over welded positions (vertices are duplicated per face)
    parent = {}
    def find(a):
        while parent.setdefault(a, a) != a:
            parent[a] = parent[parent[a]]; a = parent[a]
        return a
    for t in range(st, st + cnt, 3):
        a, b, c = (pos[I[t]], pos[I[t + 1]], pos[I[t + 2]])
        ra, rb, rc = find(a), find(b), find(c)
        parent[rb] = ra; parent[find(rc)] = ra
    groups = defaultdict(list)
    for t in range(st, st + cnt, 3):
        groups[find(pos[I[t]])].append(t)
    pieces = []
    for tris in groups.values():
        pts = [pos[I[t + j]] for t in tris for j in range(3)]
        lo = [min(p[c] for p in pts) for c in range(3)]; hi = [max(p[c] for p in pts) for c in range(3)]
        pieces.append((len(tris), lo, hi))
    pieces.sort(key=lambda p: -p[0])
    print(f'part {part} slot {slot} mat {mat:.2f}: {len(pieces)} pieces, {cnt // 3} tris')
    for n, lo, hi in pieces[:limit]:
        size = [round((hi[c] - lo[c]) * 100, 2) for c in range(3)]
        print(f'   {n:6d} tris  x[{lo[0]*100:7.2f},{hi[0]*100:7.2f}] y[{lo[1]*100:7.2f},{hi[1]*100:7.2f}] z[{lo[2]*100:6.2f},{hi[2]*100:6.2f}]  size(mm) {size}')
