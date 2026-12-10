# Shapes for the shopping centre's props and products (tools/mall/make_mall.py, make_mall_kit.py): rounded
# (bevelled) boxes, lathes, tubes along a path, ellipsoids, quads with a picture - each with SMOOTH normals where
# the surface is curved and its own uv. A shape is built once into a Mesh (a template) and placed many times
# (`placed`: turned about the vertical, moved, scaled) - every chair, rail, garment and shelf of the centre is a
# copy of one template. Plain Python (mathutils-free), so it runs in Blender and anywhere else.
import math

TAU = 2.0 * math.pi


def v_add(a, b): return (a[0] + b[0], a[1] + b[1], a[2] + b[2])
def v_sub(a, b): return (a[0] - b[0], a[1] - b[1], a[2] - b[2])
def v_mul(a, s): return (a[0] * s, a[1] * s, a[2] * s)
def v_dot(a, b): return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
def v_cross(a, b): return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])
def v_len(a): return math.sqrt(v_dot(a, a))
def v_norm(a):
    l = v_len(a)
    return (a[0] / l, a[1] / l, a[2] / l) if l > 1e-12 else (0.0, 0.0, 1.0)


def planar_uv(p, n):
    """Metres on the plane the normal faces (z up): what a tiled material reads."""
    if abs(n[2]) > 0.7: return (p[0], -p[1])
    if abs(n[0]) > abs(n[1]): return (p[1] * (1 if n[0] > 0 else -1), -p[2])
    return (-p[0] * (1 if n[1] > 0 else -1), -p[2])


class Mesh:
    """Triangles as corner triples: (position, normal, uv); z is up (the script's frame)."""
    def __init__(self): self.c = []

    def tri(self, a, b, c, na=None, nb=None, nc=None, ta=None, tb=None, tc=None, uvf=None):
        fn = v_cross(v_sub(b, a), v_sub(c, a))
        if v_len(fn) < 1e-12: return
        fn = v_norm(fn)
        na, nb, nc = na or fn, nb or fn, nc or fn
        if uvf: ta, tb, tc = uvf(a, na), uvf(b, nb), uvf(c, nc)
        if ta is None: ta, tb, tc = planar_uv(a, fn), planar_uv(b, fn), planar_uv(c, fn)
        self.c += [(a, na, ta), (b, nb, tb), (c, nc, tc)]

    def quad(self, a, b, c, d, n=None, t=None, uvf=None):
        n = n or [None] * 4
        t = t or [None] * 4
        self.tri(a, b, c, n[0], n[1], n[2], t[0], t[1], t[2], uvf)
        self.tri(a, c, d, n[0], n[2], n[3], t[0], t[2], t[3], uvf)

    def extend(self, other): self.c += other.c; return self

    def tris(self): return len(self.c) // 3


def placed(m, at=(0, 0, 0), yaw=0.0, s=1.0, sx=None):
    """A copy of mesh m turned by yaw (radians, about z, counter-clockwise from +x), scaled, moved."""
    cs, sn = math.cos(yaw), math.sin(yaw)
    out = Mesh()
    sxx = s if sx is None else sx
    for (p, n, t) in m.c:
        x, y, z = p[0] * sxx, p[1] * s, p[2] * s
        nx, ny = n[0], n[1]
        out.c.append(((at[0] + x * cs - y * sn, at[1] + x * sn + y * cs, at[2] + z),
                      v_norm((nx * cs - ny * sn, nx * sn + ny * cs, n[2])) if sx is None else v_norm(((nx / sxx) * cs - (ny / s) * sn, (nx / sxx) * sn + (ny / s) * cs, n[2] / s)), t))
    return out


# ------------------------------------------------------------------ rounded box
def rbox(m, lo, hi, r=0.02, seg=2, uvf=None, faces='xXyYzZ'):
    """A box with rounded edges and corners (radius r, seg steps a quarter round). faces: which flat faces
    (x: -x, X: +x ...) - the rounded edges are always made."""
    x0, y0, z0 = (min(a, b) for a, b in zip(lo, hi)); x1, y1, z1 = (max(a, b) for a, b in zip(lo, hi))
    r = max(1e-4, min(r, (x1 - x0) / 2.01, (y1 - y0) / 2.01, (z1 - z0) / 2.01))
    lo_i = (x0 + r, y0 + r, z0 + r); hi_i = (x1 - r, y1 - r, z1 - r)
    def P(sx, sy, sz, d):           # a point of the surface: the inner corner (signs) out along d
        c = (hi_i[0] if sx > 0 else lo_i[0], hi_i[1] if sy > 0 else lo_i[1], hi_i[2] if sz > 0 else lo_i[2])
        return v_add(c, v_mul(d, r))
    def arc(a, b, k):               # the k-th of seg+1 directions from a to b
        return v_norm(v_add(v_mul(a, seg - k), v_mul(b, k)))
    ax = [(1, 0, 0), (0, 1, 0), (0, 0, 1)]
    # flat faces
    def flat(axis, sgn):
        u, v = [i for i in range(3) if i != axis]
        n = [0, 0, 0]; n[axis] = sgn; n = tuple(float(q) for q in n)
        def pt(a, b):
            q = [0.0, 0.0, 0.0]
            q[axis] = hi[axis] if sgn > 0 else lo[axis]
            q[axis] = (x1, y1, z1)[axis] if sgn > 0 else (x0, y0, z0)[axis]
            q[u] = (lo_i, hi_i)[a][u]; q[v] = (lo_i, hi_i)[b][v]
            return tuple(q)
        a, b, c, d = pt(0, 0), pt(1, 0), pt(1, 1), pt(0, 1)
        if v_dot(v_cross(v_sub(b, a), v_sub(c, a)), n) < 0: a, b, c, d = a, d, c, b
        m.quad(a, b, c, d, [n] * 4, uvf=uvf)
    for i, ch in enumerate('xyz'):
        if ch in faces: flat(i, -1)
        if ch.upper() in faces: flat(i, 1)
    # edges: along axis c, between faces of axes a and b
    for c in range(3):
        a, b = [i for i in range(3) if i != c]
        for sa in (-1, 1):
            for sb in (-1, 1):
                da = tuple(float(sa) * q for q in ax[a]); db = tuple(float(sb) * q for q in ax[b])
                for k in range(seg):
                    d0, d1 = arc(da, db, k), arc(da, db, k + 1)
                    def E(sc, d):
                        s = [0, 0, 0]; s[a] = sa; s[b] = sb; s[c] = sc
                        return P(s[0], s[1], s[2], d)
                    p00, p10, p11, p01 = E(-1, d0), E(-1, d1), E(1, d1), E(1, d0)
                    nn = [d0, d1, d1, d0]
                    mid = v_mul(v_add(d0, d1), 0.5)
                    if v_dot(v_cross(v_sub(p10, p00), v_sub(p11, p00)), mid) < 0:
                        p00, p10, p11, p01 = p00, p01, p11, p10; nn = [d0, d0, d1, d1]
                    m.quad(p00, p10, p11, p01, nn, uvf=uvf)
    # corners: an octant of a sphere, subdivided seg times
    for sx in (-1, 1):
        for sy in (-1, 1):
            for sz in (-1, 1):
                X, Y, Z = (float(sx), 0.0, 0.0), (0.0, float(sy), 0.0), (0.0, 0.0, float(sz))
                def D(i, j):     # i steps toward Y, j toward Z (i + j <= seg)
                    return v_norm(v_add(v_add(v_mul(X, seg - i - j), v_mul(Y, i)), v_mul(Z, j)))
                out = (sx, sy, sz)
                for i in range(seg):
                    for j in range(seg - i):
                        tri = [(i, j), (i + 1, j), (i, j + 1)]
                        ds = [D(*q) for q in tri]
                        ps = [P(sx, sy, sz, d) for d in ds]
                        if v_dot(v_cross(v_sub(ps[1], ps[0]), v_sub(ps[2], ps[0])), out) < 0: ps = [ps[0], ps[2], ps[1]]; ds = [ds[0], ds[2], ds[1]]
                        m.tri(ps[0], ps[1], ps[2], ds[0], ds[1], ds[2], uvf=uvf)
                        if i + j + 1 < seg:
                            tri = [(i + 1, j), (i + 1, j + 1), (i, j + 1)]
                            ds = [D(*q) for q in tri]
                            ps = [P(sx, sy, sz, d) for d in ds]
                            if v_dot(v_cross(v_sub(ps[1], ps[0]), v_sub(ps[2], ps[0])), out) < 0: ps = [ps[0], ps[2], ps[1]]; ds = [ds[0], ds[2], ds[1]]
                            m.tri(ps[0], ps[1], ps[2], ds[0], ds[1], ds[2], uvf=uvf)
    return m


# ------------------------------------------------------------------ turned shapes
def lathe(m, prof, seg=16, c=(0, 0, 0), cap0=False, cap1=False, uvf=None, sy=1.0, a0=0.0, a1=TAU):
    """A surface of revolution about the vertical through c: prof = [(radius, height), ...] bottom to top.
    Normals smooth round, from the profile's slope. sy squashes it along y (an oval section)."""
    full = abs(a1 - a0 - TAU) < 1e-6
    n_ang = seg
    def ring(i, k):
        r, z = prof[i]
        a = a0 + (a1 - a0) * k / n_ang
        return (c[0] + r * math.cos(a), c[1] + r * math.sin(a) * sy, c[2] + z)
    def nrm(i, k):
        i0, i1 = max(i - 1, 0), min(i + 1, len(prof) - 1)
        dr, dz = prof[i1][0] - prof[i0][0], prof[i1][1] - prof[i0][1]
        a = a0 + (a1 - a0) * k / n_ang
        nr, nz = dz, -dr                      # the profile's outward normal
        l = math.hypot(nr, nz) or 1.0
        return v_norm((nr / l * math.cos(a), nr / l * math.sin(a) / max(sy, 1e-3), nz / l))
    for i in range(len(prof) - 1):
        for k in range(n_ang):
            a, b, cc, d = ring(i, k), ring(i, k + 1), ring(i + 1, k + 1), ring(i + 1, k)
            na, nb, nc, nd = nrm(i, k), nrm(i, k + 1), nrm(i + 1, k + 1), nrm(i + 1, k)
            if uvf is None:
                ta, tb, tc, td = [(k / n_ang * 3.0, -prof[i][1]), ((k + 1) / n_ang * 3.0, -prof[i][1]), ((k + 1) / n_ang * 3.0, -prof[i + 1][1]), (k / n_ang * 3.0, -prof[i + 1][1])]
                m.quad(a, b, cc, d, [na, nb, nc, nd], [ta, tb, tc, td])
            else:
                m.quad(a, b, cc, d, [na, nb, nc, nd], [uvf(i, k), uvf(i, k + 1), uvf(i + 1, k + 1), uvf(i + 1, k)])
    for (cap, i, up) in ((cap0, 0, -1), (cap1, len(prof) - 1, 1)):
        if not cap or prof[i][0] < 1e-5: continue
        ctr = (c[0], c[1], c[2] + prof[i][1])
        for k in range(n_ang):
            a, b = ring(i, k), ring(i, k + 1)
            if up > 0: m.tri(ctr, a, b, uvf=None)
            else: m.tri(ctr, b, a, uvf=None)
    return m


def cyl(m, p0, p1, r, seg=12, caps=True, r1=None):
    """A smooth cylinder (or cone) between two points."""
    r1 = r if r1 is None else r1
    ax = v_norm(v_sub(p1, p0))
    u = v_cross(ax, (0, 0, 1))
    if v_len(u) < 1e-4: u = v_cross(ax, (1, 0, 0))
    u = v_norm(u); v = v_cross(ax, u)
    ring = [v_add(v_mul(u, math.cos(TAU * i / seg)), v_mul(v, math.sin(TAU * i / seg))) for i in range(seg)]
    for i in range(seg):
        a, b = ring[i], ring[(i + 1) % seg]
        m.quad(v_add(p0, v_mul(a, r)), v_add(p0, v_mul(b, r)), v_add(p1, v_mul(b, r1)), v_add(p1, v_mul(a, r1)), [a, b, b, a])
        if caps:
            m.tri(p0, v_add(p0, v_mul(b, r)), v_add(p0, v_mul(a, r)))
            m.tri(p1, v_add(p1, v_mul(a, r1)), v_add(p1, v_mul(b, r1)))
    return m


def tube(m, pts, r, seg=8, caps=False, closed=False):
    """A smooth tube along a path (bends get mitred rings)."""
    n = len(pts)
    if n < 2: return m
    frames = []
    prev_u = None
    for i in range(n):
        if closed: t = v_norm(v_sub(pts[(i + 1) % n], pts[(i - 1) % n]))
        else: t = v_norm(v_sub(pts[min(i + 1, n - 1)], pts[max(i - 1, 0)]))
        u = v_cross(t, (0, 0, 1)) if prev_u is None else v_sub(prev_u, v_mul(t, v_dot(prev_u, t)))
        if v_len(u) < 1e-4: u = v_cross(t, (1, 0, 0))
        u = v_norm(u); v = v_cross(t, u); prev_u = u
        frames.append([v_add(v_mul(u, math.cos(TAU * k / seg)), v_mul(v, math.sin(TAU * k / seg))) for k in range(seg)])
    last = n if closed else n - 1
    for i in range(last):
        j = (i + 1) % n
        for k in range(seg):
            a, b = frames[i][k], frames[i][(k + 1) % seg]
            c2, d2 = frames[j][(k + 1) % seg], frames[j][k]
            m.quad(v_add(pts[i], v_mul(a, r)), v_add(pts[i], v_mul(b, r)), v_add(pts[j], v_mul(c2, r)), v_add(pts[j], v_mul(d2, r)), [a, b, c2, d2])
    if caps and not closed:
        for (i, sgn) in ((0, -1), (n - 1, 1)):
            for k in range(seg):
                a, b = v_add(pts[i], v_mul(frames[i][k], r)), v_add(pts[i], v_mul(frames[i][(k + 1) % seg], r))
                if sgn > 0: m.tri(pts[i], a, b)
                else: m.tri(pts[i], b, a)
    return m


def arc_pts(c, r, a0, a1, n, plane='xz'):
    out = []
    for i in range(n + 1):
        a = a0 + (a1 - a0) * i / n
        if plane == 'xz': out.append((c[0] + r * math.cos(a), c[1], c[2] + r * math.sin(a)))
        elif plane == 'yz': out.append((c[0], c[1] + r * math.cos(a), c[2] + r * math.sin(a)))
        else: out.append((c[0] + r * math.cos(a), c[1] + r * math.sin(a), c[2]))
    return out


def ellip(m, c, rx, ry, rz, seg=12, rings=8, uvf=None):
    def P(i, j):
        th = math.pi * j / rings; ph = TAU * i / seg
        d = (math.sin(th) * math.cos(ph), math.sin(th) * math.sin(ph), math.cos(th))
        return (c[0] + rx * d[0], c[1] + ry * d[1], c[2] + rz * d[2]), v_norm((d[0] / rx, d[1] / ry, d[2] / rz))
    for j in range(rings):
        for i in range(seg):
            (a, na), (b, nb), (cc, nc), (d, nd) = P(i, j), P(i + 1, j), P(i + 1, j + 1), P(i, j + 1)
            if j > 0: m.tri(a, cc, b, na, nc, nb, uvf=uvf)
            if j < rings - 1: m.tri(a, d, cc, na, nd, nc, uvf=uvf)
    return m


def torus(m, c, R, r, seg=16, sides=8, plane='xy'):
    for i in range(seg):
        for k in range(sides):
            def P(ii, kk):
                a, b = TAU * ii / seg, TAU * kk / sides
                ring = (math.cos(a), math.sin(a))
                d = (ring[0] * math.cos(b), ring[1] * math.cos(b), math.sin(b))
                p = (ring[0] * (R + r * math.cos(b)), ring[1] * (R + r * math.cos(b)), r * math.sin(b))
                if plane == 'xz': p = (p[0], p[2], p[1]); d = (d[0], d[2], d[1])
                elif plane == 'yz': p = (p[2], p[0], p[1]); d = (d[2], d[0], d[1])
                return v_add(c, p), d
            (a, na), (b, nb), (cc, nc), (d, nd) = P(i, k), P(i + 1, k), P(i + 1, k + 1), P(i, k + 1)
            if plane == 'xy': m.tri(a, b, cc, na, nb, nc); m.tri(a, cc, d, na, nc, nd)
            else: m.tri(a, cc, b, na, nc, nb); m.tri(a, d, cc, na, nd, nc)      # (a swap of two axes mirrors: the winding turns)
    return m


def picture(m, a, b, c, d, uvs):
    """A quad a b c d (counter-clockwise seen from its front) with the atlas' uv at its corners."""
    m.quad(a, b, c, d, t=list(uvs))
    return m


def pbox(m, lo, hi, uvf=None):
    """A plain box (12 triangles): the products' coarser levels."""
    x0, y0, z0 = (min(a, b) for a, b in zip(lo, hi)); x1, y1, z1 = (max(a, b) for a, b in zip(lo, hi))
    P = [(x0, y0, z0), (x1, y0, z0), (x1, y1, z0), (x0, y1, z0), (x0, y0, z1), (x1, y0, z1), (x1, y1, z1), (x0, y1, z1)]
    for (a, b, c, d, n) in ((0, 1, 5, 4, (0, -1, 0)), (1, 2, 6, 5, (1, 0, 0)), (2, 3, 7, 6, (0, 1, 0)), (3, 0, 4, 7, (-1, 0, 0)), (4, 5, 6, 7, (0, 0, 1)), (3, 2, 1, 0, (0, 0, -1))):
        m.quad(P[a], P[b], P[c], P[d], [n] * 4, uvf=uvf)
    return m
