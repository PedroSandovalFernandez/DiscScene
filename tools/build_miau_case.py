"""Procedurally model a CD jewel case as resources/jewelcase-miau.miaumesh.

Same MIAUMSH2 format and conventions as the Blender-derived jewelcase.miaumesh, so the
renderer, shaders and artwork code work unchanged:
  units 0.01 = 1 mm, a real 142 x 125 x 10.4 mm case centred at the origin, front (lid) toward -Z,
  lid hinge axis at x=-0.67868, z=-0.00395 (kLidPivotX/Z in the renderer).
Parts: 1 base shell, 2 back inlay (+ spines), 3 front/booklet art, 4 CD, 5 tray (+ tray
inlay), 6 lid. Slots: 1 front, 5 booklet, 2 back, 6/7 back spines, 4 tray, 8/9 tray flaps,
3 CD label, 0 plain. Every plastic edge is chamfered so it catches light like moulding.
Usage: python tools/build_miau_case.py
"""
import math, struct
from pathlib import Path

OUT = Path(__file__).resolve().parents[1] / 'resources' / 'jewelcase-miau.miaumesh'


def norm(v):
    l = math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) or 1.0
    return (v[0] / l, v[1] / l, v[2] / l)

def sub(a, b): return (a[0] - b[0], a[1] - b[1], a[2] - b[2])
def cross(a, b): return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])
def dot(a, b): return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


class Mesh:
    def __init__(self):
        self.vertices, self.indices, self.draws = [], [], []
        self._open = None

    def begin(self, part, slot, material, alpha, tint=(1, 1, 1, 1)):
        self._open = (len(self.indices), part, slot, material, alpha, tint)

    def end(self):
        start, part, slot, material, alpha, tint = self._open
        ids = set(self.indices[start:])
        centre = [sum(self.vertices[i][c] for i in ids) / len(ids) for c in range(3)]
        self.draws.append((start, len(self.indices) - start, slot, alpha, material, tint, part, centre))
        self._open = None

    def poly(self, pts, normal=None, uvs=None, outward_from=None):
        """Convex polygon, flat shaded. outward_from orients the normal away from a point."""
        n = normal or norm(cross(sub(pts[1], pts[0]), sub(pts[2], pts[0])))
        if outward_from is not None:
            c = tuple(sum(p[k] for p in pts) / len(pts) for k in range(3))
            if dot(n, sub(c, outward_from)) < 0:
                n = (-n[0], -n[1], -n[2])
        base = len(self.vertices)
        for k, p in enumerate(pts):
            u, v = uvs[k] if uvs else (0.5, 0.5)
            self.vertices.append((*p, *n, u, v, 1.0, 1.0, 1.0, 1.0))
        for k in range(1, len(pts) - 1):
            self.indices += [base, base + k, base + k + 1]

    def chamfer_box(self, lo, hi, c):
        """Box with every edge chamfered by c (6 faces, 12 bevels, 8 corner facets)."""
        ctr = tuple((lo[k] + hi[k]) / 2 for k in range(3))
        h = tuple((hi[k] - lo[k]) / 2 for k in range(3))
        c = min(c, *(x * 0.45 for x in h))
        def P(sx, sy, sz, ix, iy, iz):   # corner point pulled in by c on the flagged axes
            return (ctr[0] + sx * (h[0] - c * ix), ctr[1] + sy * (h[1] - c * iy), ctr[2] + sz * (h[2] - c * iz))
        S = (-1, 1)
        for s in S:   # main faces
            self.poly([P(s, a, b, 0, 1, 1) for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1))], outward_from=ctr)
            self.poly([P(a, s, b, 1, 0, 1) for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1))], outward_from=ctr)
            self.poly([P(a, b, s, 1, 1, 0) for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1))], outward_from=ctr)
        for sa in S:  # edge bevels
            for sb in S:
                self.poly([P(sa, sb, -1, 0, 1, 1), P(sa, sb, 1, 0, 1, 1), P(sa, sb, 1, 1, 0, 1), P(sa, sb, -1, 1, 0, 1)], outward_from=ctr)
                self.poly([P(sa, -1, sb, 0, 1, 1), P(sa, 1, sb, 0, 1, 1), P(sa, 1, sb, 1, 1, 0), P(sa, -1, sb, 1, 1, 0)], outward_from=ctr)
                self.poly([P(-1, sa, sb, 1, 0, 1), P(1, sa, sb, 1, 0, 1), P(1, sa, sb, 1, 1, 0), P(-1, sa, sb, 1, 1, 0)], outward_from=ctr)
        for sx in S:  # corner facets
            for sy in S:
                for sz in S:
                    self.poly([P(sx, sy, sz, 0, 1, 1), P(sx, sy, sz, 1, 0, 1), P(sx, sy, sz, 1, 1, 0)], outward_from=ctr)

    def cylinder_y(self, cx, cz, r, y0, y1, seg=24):
        """Hinge knuckle: smooth side, flat caps."""
        ring = [(cx + r * math.cos(2 * math.pi * k / seg), cz + r * math.sin(2 * math.pi * k / seg)) for k in range(seg)]
        for k in range(seg):
            a, b = ring[k], ring[(k + 1) % seg]
            na = norm((a[0] - cx, 0, a[1] - cz)); nb = norm((b[0] - cx, 0, b[1] - cz))
            base = len(self.vertices)
            for (x, z), n, y in ((a, na, y0), (b, nb, y0), (b, nb, y1), (a, na, y1)):
                self.vertices.append((x, y, z, *n, 0.5, 0.5, 1, 1, 1, 1))
            self.indices += [base, base + 1, base + 2, base, base + 2, base + 3]
        for y, s in ((y0, -1), (y1, 1)):
            self.poly([(x, y, z) for x, z in ring], normal=(0, s, 0))

    def annulus(self, cx, cy, r0, r1, z, facing, seg, uv_box=None):
        """Flat ring in XY at depth z. facing -1: front (-Z), +1: back. uv_box=(x0,y0,size).
        r1 may be a function of the angle."""
        R1 = r1 if callable(r1) else (lambda a: r1)
        def uv(x, y):
            if not uv_box: return (0.5, 0.5)
            x0, y0, size = uv_box
            return ((x - x0) / size, 1.0 - (y - y0) / size)
        for k in range(seg):
            a0, a1 = 2 * math.pi * k / seg, 2 * math.pi * (k + 1) / seg
            pts = [(cx + r0 * math.cos(a0), cy + r0 * math.sin(a0), z), (cx + R1(a0) * math.cos(a0), cy + R1(a0) * math.sin(a0), z),
                   (cx + R1(a1) * math.cos(a1), cy + R1(a1) * math.sin(a1), z), (cx + r0 * math.cos(a1), cy + r0 * math.sin(a1), z)]
            if r0 <= 1e-9:
                pts = pts[1:]
            self.poly(pts, normal=(0, 0, facing), uvs=[uv(p[0], p[1]) for p in pts])

    def tube(self, cx, cy, r, z0, z1, outward, seg):
        """Cylindrical wall along Z (rims, well walls). r may be a function of the angle."""
        R = r if callable(r) else (lambda a: r)
        for k in range(seg):
            a0, a1 = 2 * math.pi * k / seg, 2 * math.pi * (k + 1) / seg
            n0 = (outward * math.cos(a0), outward * math.sin(a0), 0); n1 = (outward * math.cos(a1), outward * math.sin(a1), 0)
            base = len(self.vertices)
            for a, n, z in ((a0, n0, z0), (a1, n1, z0), (a1, n1, z1), (a0, n0, z1)):
                self.vertices.append((cx + R(a) * math.cos(a), cy + R(a) * math.sin(a), z, *n, 0.5, 0.5, 1, 1, 1, 1))
            self.indices += [base, base + 1, base + 2, base, base + 2, base + 3]

    def plate_with_hole(self, x0, x1, y0, y1, z, facing, cx, cy, hole_r, seg=96):
        """Rectangle minus a circle, triangulated as a ray strip from the circle outward.
        hole_r may be a function of the angle (finger notches)."""
        H = hole_r if callable(hole_r) else (lambda a: hole_r)
        def to_rect(a):
            dx, dy = math.cos(a), math.sin(a)
            ts = []
            if dx > 1e-9: ts.append((x1 - cx) / dx)
            if dx < -1e-9: ts.append((x0 - cx) / dx)
            if dy > 1e-9: ts.append((y1 - cy) / dy)
            if dy < -1e-9: ts.append((y0 - cy) / dy)
            t = min(ts)
            return (cx + dx * t, cy + dy * t)
        angles = sorted({2 * math.pi * k / seg for k in range(seg)} |
                        {math.atan2(y - cy, x - cx) % (2 * math.pi) for x in (x0, x1) for y in (y0, y1)})
        for k in range(len(angles)):
            a0, a1 = angles[k], angles[(k + 1) % len(angles)] + (2 * math.pi if k + 1 == len(angles) else 0)
            o0, o1 = to_rect(a0), to_rect(a1)
            pts = [(cx + H(a0) * math.cos(a0), cy + H(a0) * math.sin(a0), z), (o0[0], o0[1], z),
                   (o1[0], o1[1], z), (cx + H(a1) * math.cos(a1), cy + H(a1) * math.sin(a1), z)]
            self.poly(pts, normal=(0, 0, facing))

    def quad_art(self, pts, uvs, part, slot):
        self.begin(part, slot, 0.0, 1.0)
        n = norm(cross(sub(pts[1], pts[0]), sub(pts[2], pts[0])))
        self.poly(pts, normal=n, uvs=uvs)
        self.end()

    def write(self, path):
        radius = max(math.sqrt(v[0] ** 2 + v[1] ** 2 + v[2] ** 2) for v in self.vertices)
        out = bytearray(b'MIAUMSH2') + struct.pack('<IIIf', len(self.vertices), len(self.indices), len(self.draws), radius)
        for v in self.vertices:
            out += struct.pack('<12f', *v)
        out += struct.pack('<%dI' % len(self.indices), *self.indices)
        for start, count, slot, alpha, material, tint, part, centre in self.draws:
            out += struct.pack('<IIIff4fI3f', start, count, slot, alpha, material, *tint, part, *centre)
        path.write_bytes(out)
        return radius


m = Mesh()

# ---------------------------------------------------------------------------------
# Real jewel case, modelled in millimetres (scaled x0.01 on write). Layout follows the
# Blender reference case (sections in tools/section_case_mesh.py) at true thickness:
# 142 x 125 x 10.4 mm. Lid front at z=-5.2, base back at z=+5.2, hinge pins at the
# renderer's fixed pivot. Plastic is kept >=0.3 mm away from every paper plane so
# nothing z-fights. Moulding is ~1 mm thick, the tray a 0.5 mm folded sheet.
# ---------------------------------------------------------------------------------
PX, PZ = -67.868, -0.395            # hinge pin axis (kLidPivotX/Z x100)
W, H = 71.0, 62.5                   # half width / half height
ZF, ZB = -5.2, 5.2                  # lid front face, base back face
BEV = 0.25                          # moulded edge radius
CLEAR_BASE = (0.90, 0.96, 1.0, 1.0)
CLEAR_LID = (0.92, 0.97, 1.0, 1.0)

def box(lo, hi, c=BEV): m.chamfer_box(lo, hi, c)

def prism(quad, d):
    """Convex slab: a planar quad (x,y,z points) extruded by vector d."""
    top = [(p[0] + d[0], p[1] + d[1], p[2] + d[2]) for p in quad]
    c = tuple(sum(p[k] for p in quad + top) / 8 for k in range(3))
    m.poly(quad, outward_from=c); m.poly(list(reversed(top)), outward_from=c)
    for i in range(4):
        j = (i + 1) % 4
        m.poly([quad[i], quad[j], top[j], top[i]], outward_from=c)

def wall_xz(points, thickness, y0, y1, cap_start=True):
    """Molded sheet with a small tangent blend at each bend and no internal faces."""
    def unit(x, z):
        length = math.hypot(x, z)
        return x / length, z / length

    directions = [unit(b[0] - a[0], b[1] - a[1]) for a, b in zip(points, points[1:])]
    path = [(points[0], directions[0])]
    for i, corner in enumerate(points[1:-1], 1):
        incoming, outgoing = directions[i - 1], directions[i]
        trim = min(0.85, math.dist(points[i - 1], corner) * 0.45, math.dist(corner, points[i + 1]) * 0.45)
        before = tuple(c - trim * v for c, v in zip(corner, incoming))
        after = tuple(c + trim * v for c, v in zip(corner, outgoing))
        for step in range(7):
            t = step / 6
            point = tuple((1-t)**2 * a + 2*t*(1-t) * b + t*t * c for a, b, c in zip(before, corner, after))
            tangent = unit(*((1-t) * a + t * b for a, b in zip(incoming, outgoing)))
            path.append((point, tangent))
    path.append((points[-1], directions[-1]))
    sections = []
    for (x, z), (dx, dz) in path:
        inner_x, inner_z = x - dz * thickness, z + dx * thickness
        sections.append([(x, y0, z), (x, y1, z), (inner_x, y1, inner_z), (inner_x, y0, inner_z)])
    for a, b in zip(sections, sections[1:]):
        assert dot(sub(b[0], a[0]), sub(b[3], a[3])) > 0
        centre = tuple(sum(p[k] for p in a + b) / 8 for k in range(3))
        for i in range(4):
            j = (i + 1) % 4
            m.poly([a[i], a[j], b[j], b[i]], outward_from=centre)
    if cap_start:
        m.poly(sections[0], outward_from=sections[1][0])
    m.poly(sections[-1], outward_from=sections[-2][0])

# 1. BASE: back plate, edge rims behind the lid flanges, clear spine, right wall.
m.begin(1, 0, 1.0, 0.24, CLEAR_BASE)
box((-W, -H, 4.0), (W, H, ZB))                                  # 1.2 mm back plate
for s in (-1, 1):
    box((-70.2, s * 61.2 if s > 0 else -H, 3.75), (W, H if s > 0 else -61.2, 4.0))   # rim seen behind the flange
box((-W, -H, -4.6), (-70.2, H, 4.0))                            # spine wall (front edge meets the tray bar)
box((70.3, -61.2, -3.3), (W, 61.2, 4.0))                        # right wall, closes against the lid lip
m.end()

# 6. LID: front plate ending ~10 mm from the spine with a rounded edge; top/bottom
# flanges that wrap the case almost to the back; ears with the hinge pins; right lip;
# snap bumps; four tabs holding the booklet.
LX0 = -59.8
m.begin(6, 0, 1.0, 0.20, CLEAR_LID)
box((LX0, -H, ZF), (W, H, -4.2))                                # 1.0 mm front plate
m.cylinder_y(LX0 + 0.9, -4.5, 0.9, -61.2, 61.2, 20)             # rounded hinge-side edge
for s in (-1, 1):
    y0, y1 = (61.2, 62.4) if s > 0 else (-62.4, -61.2)
    box((PX, y0, ZF), (W, y1, 3.70))                            # wrap-around flange
    m.cylinder_y(PX, PZ, 3.3, y0, y1, 32)                       # rounded ear around the pin
    pin = (60.5, 61.2) if s > 0 else (-61.2, -60.5)
    m.cylinder_y(PX, PZ, 1.27, pin[0], pin[1], 20)              # hinge pin into the tray bar
    for x0, x1 in ((-46.0, -36.0), (46.0, 56.0)):               # booklet tabs
        ya, yb = (58.4, 61.2) if s > 0 else (-61.2, -58.4)
        # Tab with a rounded tip: half disc reaching toward the centre, extruded 0.3 mm.
        r = (x1 - x0) / 2; cx = (x0 + x1) / 2; base_y = yb if s > 0 else ya; tip = -s
        outline = [(x0, base_y), (x1, base_y)] + [(cx + r * math.cos(math.pi * k / 12), base_y + tip * (1.2 + r * math.sin(math.pi * k / 12))) for k in range(13)]
        outline = [(x1, base_y), (x1, base_y + tip * 1.2)] + outline[2:] + [(x0, base_y)]
        front = [(x, y, -3.05) for x, y in outline]; back = [(x, y, -2.75) for x, y in outline]
        c = (cx, base_y + tip * 2.5, -2.9)
        m.poly(front, outward_from=c); m.poly(list(reversed(back)), outward_from=c)
        for i in range(len(outline)):
            j = (i + 1) % len(outline)
            m.poly([front[i], front[j], back[j], back[i]], outward_from=(cx, base_y + tip * 2.0, -2.9))
    box((66.3, s * 32.6 - 0.9, -4.2), (68.1, s * 32.6 + 0.9, -3.4), 0.3)   # snap bump
box((69.95, -61.2, ZF), (W, 61.2, -3.3))                        # short right lip
m.end()

# 5. TRAY: 0.5 mm moulded sheet near the back with a raised hub (teeth through the
# disc hole), a support ledge under the disc rim, the hinge bar channel on the spine
# side (front face flush with the lid) and sloped side walls.
DX, DY, DR, DH = 5.0, 0.0, 60.0, 7.5          # CD centre, radius, hole radius
SHEET0, SHEET1 = 3.00, 3.50                   # tray sheet front/back
REST = -0.15                                  # disc back face rests here
TY = 60.5                                     # tray half height (pins enter the bar ends)
BAR_X0, BAR_FRONT_X1 = -69.5, -61.8
OUTER_FOLD_X = 67.4
m.begin(5, 0, 1.0, 0.15, CLEAR_LID)
m.plate_with_hole(-56.2, OUTER_FOLD_X, -TY, TY, SHEET0, -1, DX, DY, 17.0)
m.plate_with_hole(-56.2, OUTER_FOLD_X, -TY, TY, SHEET1, 1, DX, DY, DH - 0.2)
m.tube(DX, DY, 17.0, REST, SHEET0, 1, 96)                       # hub column
m.annulus(DX, DY, DH + 0.1, 17.0, REST, -1, 96)                 # hub top under the disc
m.tube(DX, DY, DH + 0.1, REST, SHEET1, -1, 64)
for k in range(12):                                             # spring teeth
    a = 2 * math.pi * k / 12; ca, sa = math.cos(a), math.sin(a)
    def P(r, t, z): return (DX + ca * r - sa * t, DY + sa * r + ca * t, z)
    prism([P(4.4, -1.0, -1.9), P(7.4, -1.0, REST), P(7.4, 1.0, REST), P(4.4, 1.0, -1.9)], (0, 0, 0.3))
# Support ledge under the rim, broken left and right by the finger notches that let
# a thumb get under the disc edge (the floor shows 2.4 mm deeper there).
NOTCH = 0.24                                                    # half angle of each gap, rad
def in_notch(a): return min(abs((a - c + math.pi) % (2 * math.pi) - math.pi) for c in (0.0, math.pi)) < NOTCH
LZ = REST + 0.6
for k in range(160):
    a0, a1 = 2 * math.pi * k / 160, 2 * math.pi * (k + 1) / 160
    if in_notch((a0 + a1) / 2): continue
    P = lambda r, a, z: (DX + r * math.cos(a), DY + r * math.sin(a), z)
    m.poly([P(58.6, a0, LZ), P(61.0, a0, LZ), P(61.0, a1, LZ), P(58.6, a1, LZ)], normal=(0, 0, -1))
    for r, out in ((58.6, -1), (61.0, 1)):
        m.poly([P(r, a0, LZ), P(r, a1, LZ), P(r, a1, SHEET0), P(r, a0, SHEET0)], outward_from=P(r - out, (a0 + a1) / 2, LZ))
    for a, nxt in ((a0, a0 - 0.01), (a1, a1 + 0.01)):           # end walls facing each notch
        if in_notch(nxt):
            m.poly([P(58.6, a, LZ), P(61.0, a, LZ), P(61.0, a, SHEET0), P(58.6, a, SHEET0)], outward_from=P(59.8, (a0 + a1) / 2, LZ))
# Hinge bar: folded channel beside the spine, notched top and bottom for the pins.
m.end()
m.begin(5, 0, 1.0, 0.15, (*CLEAR_LID[:3], 0.5))   # tint alpha 0.5 flags the hinge bar (ribbed when black)
wall_xz([(BAR_X0, ZF), (BAR_X0, SHEET1)], -0.5, -TY, TY)
wall_xz([(-70.15, ZF), (BAR_FRONT_X1, ZF), (-60.4, -1.0), (-56.2, SHEET0)], 0.5, -TY, TY)
m.end()
m.begin(5, 0, 1.0, 0.15, CLEAR_LID)
# Right side: sloped wall down to the front, meeting the lid lip.
wall_xz([(OUTER_FOLD_X, SHEET1), (69.4, SHEET1), (69.4, -3.3)], -0.5, -TY, TY, cap_start=False)
for s in (-1, 1):                                               # top/bottom lips
    y0, y1 = (TY - 0.5, TY) if s > 0 else (-TY, -TY + 0.5)
    box((-56.2, y0, 1.6), (69.4, y1, SHEET1), 0.15)
m.end()

# 4. CD: 120 mm, 15 mm hole, 1.2 mm thick, label toward the lid; planar UVs.
CD0, CD1 = REST - 1.2 - 0.05, REST - 0.05
m.begin(4, 3, 2.0, 1.0, (0.90, 0.92, 0.96, 1.0))
uvbox = (DX - DR, DY - DR, 2 * DR)
m.annulus(DX, DY, DH, DR, CD0, -1, 160, uvbox)
m.annulus(DX, DY, DH, DR, CD1, 1, 160, uvbox)
m.tube(DX, DY, DR, CD0, CD1, 1, 160)
m.tube(DX, DY, DH, CD0, CD1, -1, 48)
m.end()

# 3. Booklet: 120 x 120 mm under the lid (front face) and its back page.
FX0, FX1, FY0, FY1 = -55.3, 64.7, -59.8, 59.6
FRONT_Z, BOOK_Z = -4.05, -3.10
m.quad_art([(FX0, FY0, FRONT_Z), (FX1, FY0, FRONT_Z), (FX1, FY1, FRONT_Z), (FX0, FY1, FRONT_Z)],
           [(0, 1), (1, 1), (1, 0), (0, 0)], 3, 1)
m.quad_art([(FX0, FY0, BOOK_Z), (FX1, FY0, BOOK_Z), (FX1, FY1, BOOK_Z), (FX0, FY1, BOOK_Z)],
           [(1, 1), (0, 1), (0, 0), (1, 0)], 3, 5)

# 2 + 5. Rear inlay between tray sheet and back plate, spines folded along the walls.
BX0, BX1, BY0, BY1 = -69.9, 69.95, -60.3, 60.4
BACK_Z, TRAY_Z = 3.80, 3.65   # tray sheet 3.5 | tray paper | back paper | back plate 4.0
LZ0, RZ0 = -4.0, -2.6
def vflip(y): return 1 - (y - BY0) / (BY1 - BY0)
m.quad_art([(BX0, BY0, BACK_Z), (BX1, BY0, BACK_Z), (BX1, BY1, BACK_Z), (BX0, BY1, BACK_Z)],
           [(1, vflip(BY0)), (0, vflip(BY0)), (0, vflip(BY1)), (1, vflip(BY1))], 2, 2)
# (The Blender converter measured spine U along Blender Z, negated in the mesh.)
m.quad_art([(BX0, BY0, LZ0), (BX0, BY0, BACK_Z), (BX0, BY1, BACK_Z), (BX0, BY1, LZ0)],
           [(1, vflip(BY0)), (0, vflip(BY0)), (0, vflip(BY1)), (1, vflip(BY1))], 2, 6)
m.quad_art([(BX1, BY0, RZ0), (BX1, BY0, BACK_Z), (BX1, BY1, BACK_Z), (BX1, BY1, RZ0)],
           [(0, vflip(BY0)), (1, vflip(BY0)), (1, vflip(BY1)), (0, vflip(BY1))], 2, 7)
m.quad_art(list(reversed([(BX0, BY0, TRAY_Z), (BX1, BY0, TRAY_Z), (BX1, BY1, TRAY_Z), (BX0, BY1, TRAY_Z)])),
           list(reversed([(0, vflip(BY0)), (1, vflip(BY0)), (1, vflip(BY1)), (0, vflip(BY1))])), 5, 4)
m.quad_art(list(reversed([(BX0 + 0.1, BY0, LZ0), (BX0 + 0.1, BY0, BACK_Z), (BX0 + 0.1, BY1, BACK_Z), (BX0 + 0.1, BY1, LZ0)])),
           list(reversed([(0, vflip(BY0)), (1, vflip(BY0)), (1, vflip(BY1)), (0, vflip(BY1))])), 5, 9)   # tray flaps cross over: slot 9 is the left side
m.quad_art(list(reversed([(BX1 - 0.1, BY0, RZ0), (BX1 - 0.1, BY0, BACK_Z), (BX1 - 0.1, BY1, BACK_Z), (BX1 - 0.1, BY1, RZ0)])),
           list(reversed([(1, vflip(BY0)), (0, vflip(BY0)), (0, vflip(BY1)), (1, vflip(BY1))])), 5, 8)

# mm -> mesh units
m.vertices = [(v[0] * 0.01, v[1] * 0.01, v[2] * 0.01, *v[3:]) for v in m.vertices]
m.draws = [(*d[:7], [c * 0.01 for c in d[7]]) for d in m.draws]
radius = m.write(OUT)
assert len(m.indices) % 3 == 0 and max(m.indices) < len(m.vertices)
assert all(d[2] <= 9 and d[6] <= 6 for d in m.draws)
print(OUT.name, len(m.vertices), 'vertices', len(m.indices) // 3, 'triangles', len(m.draws), 'draws, radius', round(radius, 4))
