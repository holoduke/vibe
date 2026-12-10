# The launch site's ground equipment (2026-12-03): the apron's rim, the flame deflector, the tank
# farm, the pipe rack and what hangs on it, the deluge ring, cabinets, hydrants, lightning masts.
# Not run on its own: tools/rocket/make_rocket.py exec()s it and shares its helpers (tri, quad, box,
# obox, lathe, disc, xf, T, RZ, RX, RY, truss, LIGHTS, MZ, TY, R) and calls build_pad_kit().
#
# Groups are written as `<zone>.<material>`. A zone named d<metres>_<name> is fine detail: the game
# draws it only within that many metres (rocket.cpp place_launch_site -> LevelMesh::show_m). The
# colliders go to assets/rocket/site.col (`box`, game space, from the pad's centre).
#
# Where things stand is tied to assets/rocket/site.nav (where the crew walks): nothing lower than
# 2.6 m crosses a way, the deflector's walls end inside the 14 m ring round the mount.
A = 0.35                    # the apron's top
COL = []                    # colliders: (lo, hi) in this script's frame
FACE = Matrix(((0, 0, 1, 0), (1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 0, 1)))      # a plate's frame (x right, y up, z out) on a radial frame (x out, z up)


class zn:                   # with zn('name'): ... writes its groups as `name.<material>`
    def __init__(self, n): self.n = n
    def __enter__(self): self.o = ZONE[0]; ZONE[0] = self.n
    def __exit__(self, *a): ZONE[0] = self.o


def collide(lo, hi): COL.append((tuple(lo), tuple(hi)))


def frame_z(p0, p1):
    p0 = Vector(p0); ax = Vector(p1) - p0; L = ax.length; ax = ax / L
    s = ax.cross(Vector((0, 0, 1)))
    if s.length < 1e-4: s = Vector((1, 0, 0))
    s.normalize(); t = ax.cross(s)
    m = Matrix((s, t, ax)).transposed().to_4x4(); m.translation = p0
    return m, L


def cyl(g, p0, p1, r, seg=12, caps=True, r1=None):
    m, L = frame_z(p0, p1); r1 = r if r1 is None else r1
    with xf(m):
        lathe(g, [(r, 0.0), (r1, L)], seg)
        if caps:
            if r1 > 1e-4: disc(g, (0, 0), L, 0.0, r1, seg, up=True)
            disc(g, (0, 0), 0.0, 0.0, r, seg, up=False)


def ball(g, c, r, seg=20, rings=10, sz=1.0):
    prof = [(r * math.sin(math.pi * i / rings), c[2] - r * sz * math.cos(math.pi * i / rings)) for i in range(rings + 1)]
    prof[0] = (0.0, prof[0][1]); prof[-1] = (0.0, prof[-1][1])
    lathe(g, prof, seg, c=(c[0], c[1]), uref=r)


def torus(g, p, axis, Rw, rw, seg=14, m=6):
    mt, _ = frame_z(p, Vector(p) + Vector(axis))
    prof = [(Rw + rw * math.cos(TAU * k / m), rw * math.sin(TAU * k / m)) for k in range(m + 1)]
    with xf(mt): lathe(g, prof, seg, sharp=-2.0)


def path_round(pts, Rb=0.5, n=4):
    P = [Vector(p) for p in pts]; out = [P[0]]
    for i in range(1, len(P) - 1):
        a, b, c = P[i - 1], P[i], P[i + 1]
        d0, d1 = a - b, c - b; l0, l1 = d0.length, d1.length
        d0 = d0 / l0; d1 = d1 / l1
        ang = math.acos(max(-1.0, min(1.0, d0.dot(d1))))
        if ang > math.pi - 0.05 or ang < 0.05: out.append(b); continue
        t = min(Rb / math.tan(ang / 2), 0.45 * l0, 0.45 * l1)
        Re = t * math.tan(ang / 2)
        ctr = b + (d0 + d1).normalized() * (Re / math.sin(ang / 2))
        v0, v1 = b + d0 * t - ctr, b + d1 * t - ctr
        for k in range(n + 1): out.append(ctr + v0.slerp(v1, k / n))
    out.append(P[-1]); return out


def sweep(g, P, r, seg=10):
    n = len(P); Tn = []
    for i in range(n): Tn.append((P[min(i + 1, n - 1)] - P[max(i - 1, 0)]).normalized())
    t0 = Tn[0]; ref = Vector((0, 0, 1)) if abs(t0.z) < 0.9 else Vector((1, 0, 0))
    nrm = t0.cross(ref).normalized()
    rings = []; v = 0.0
    for i in range(n):
        if i > 0:
            nrm = Tn[i - 1].rotation_difference(Tn[i]) @ nrm
            nrm = (nrm - Tn[i] * nrm.dot(Tn[i])).normalized(); v += (P[i] - P[i - 1]).length
        b = Tn[i].cross(nrm)
        ring = []
        for k in range(seg + 1):
            a = TAU * k / seg; d = nrm * math.cos(a) + b * math.sin(a)
            ring.append((P[i] + d * r, d, (a * r, v)))
        rings.append(ring)
    for i in range(n - 1):
        for k in range(seg):
            a, b_, c, d = rings[i][k], rings[i][k + 1], rings[i + 1][k + 1], rings[i + 1][k]
            quad(g, a[0], b_[0], c[0], d[0], [a[1], b_[1], c[1], d[1]], [a[2], b_[2], c[2], d[2]])


def pipe(g, pts, r, seg=10, bend=None, n=4):
    sweep(g, path_round(pts, bend if bend else 2.5 * r, n), r, seg)


def flange(g, p, axis, r, t=0.045, bolts=8, dz=None):
    # (2026-12-04: a pair of flanges round a gasket, the bolt circle baked on its faces, studs with nuts as mid and fine detail - gse_kit.py)
    return flange_pair(g, p, axis, r, t, dz)
    p = Vector(p); ax = Vector(axis).normalized()
    cyl(g, p - ax * t, p + ax * t, r * 1.7, 14)
    if bolts and dz:
        m, _ = frame_z(p - ax * (t + 0.025), p + ax)
        with zn(dz), xf(m):
            for k in range(bolts):
                a = TAU * (k + 0.5) / bolts; x, y = r * 1.42 * math.cos(a), r * 1.42 * math.sin(a); s = max(0.016, r * 0.11)
                box('steel_dark', (x - s, y - s, 0.0), (x + s, y + s, 2 * t + 0.05))


def valve(g, p, axis, r, act=None, dz=None, up=(0, 0, 1)):
    # (2026-12-04: a cast body, bolted bonnet, yoke, stem and gland, a spoked handwheel or a diaphragm actuator - gse_kit.py)
    return valve_body(g, p, axis, r, act, dz, up)
    p = Vector(p); ax = Vector(axis).normalized(); u = Vector(up)
    cyl(g, p - ax * (1.7 * r), p + ax * (1.7 * r), r * 1.4, 12)
    flange(g, p - ax * (1.7 * r), ax, r * 1.05, bolts=8, dz=dz); flange(g, p + ax * (1.7 * r), ax, r * 1.05, bolts=8, dz=dz)
    cyl(g, p, p + u * (r * 2.4), r * 0.85, 10)
    top = p + u * (r * 2.4)
    if act:                                                  # a pneumatic actuator on a yoke
        cyl('gse_steel', top, top + u * 0.22, r * 0.35, 6, caps=False)
        cyl(act, top + u * 0.22, top + u * 0.62, max(0.17, r * 1.2), 14)
        side = ax.cross(u).normalized()
        box_at('gse_cab', top + u * 0.3 + side * max(0.2, r * 1.3), 0.07)
    else:
        cyl('gse_steel', top, top + u * 0.3, r * 0.2, 6, caps=False)
        torus('g_p_red', top + u * 0.3, u, max(0.16, r * 1.5), 0.02, 14, 5)
        side = ax.cross(u).normalized()
        obox('g_p_red', top + u * 0.3 - side * max(0.16, r * 1.5), top + u * 0.3 + side * max(0.16, r * 1.5), 0.025, 0.02)
        obox('g_p_red', top + u * 0.3 - ax * max(0.16, r * 1.5), top + u * 0.3 + ax * max(0.16, r * 1.5), 0.025, 0.02)


def box_at(g, c, h):
    c = Vector(c); box(g, (c.x - h, c.y - h, c.z - h), (c.x + h, c.y + h, c.z + h))


def hcol(g, q, z0, z1, d, s=0.2):
    """An H column at q = (x, y), its web along the level direction d."""
    d = Vector((d[0], d[1], 0.0)).normalized()
    for sg in (-1, 1):
        o = d * (sg * s / 2)
        obox(g, (q[0] + o.x, q[1] + o.y, z0), (q[0] + o.x, q[1] + o.y, z1), s, 0.016, up=d)
    obox(g, (q[0], q[1], z0), (q[0], q[1], z1), 0.014, s, up=d)


def text_tris(s, size, align='CENTER'):
    cu = bpy.data.curves.new('txt', 'FONT')
    cu.body = s; cu.size = size; cu.align_x = align
    ob = bpy.data.objects.new('txt', cu)
    bpy.context.scene.collection.objects.link(ob)
    me = bpy.data.meshes.new_from_object(ob.evaluated_get(bpy.context.evaluated_depsgraph_get()))
    me.calc_loop_triangles()
    out = [[(me.vertices[i].co.x, me.vertices[i].co.y) for i in t.vertices] for t in me.loop_triangles]
    bpy.data.objects.remove(ob)
    return out


def label(g, s, size, M, align='CENTER', lift=0.003):
    with xf(M):
        for t in text_tris(s, size, align): tri(g, [(x, y, lift) for (x, y) in t], [(0, 0, 1)] * 3, t)


def plate(M, w, h, g='white', lines=(), tg='text'):
    """A flat sign: lines = (text, size, y)."""
    with xf(M): box(g, (-w / 2, -h / 2, -0.012), (w / 2, h / 2, 0.0))
    for (s, size, y) in lines: label(tg, s, size, M @ T(0.0, y, 0.0))


def diamond(M, s, nums):
    """The four-colour hazard diamond: nums = (health, fire, instability, special)."""
    with xf(M):
        quad('dark', (0, s * 1.08, -0.004), (-s * 1.08, 0, -0.004), (0, -s * 1.08, -0.004), (s * 1.08, 0, -0.004), [(0, 0, 1)] * 4)
        h = s / 2
        for g, c in (('g_p_red', (0, h)), ('g_p_blue', (-h, 0)), ('g_p_yellow', (h, 0)), ('white', (0, -h))):
            k = h * 0.94
            quad(g, (c[0], c[1] + k, 0.0), (c[0] - k, c[1], 0.0), (c[0], c[1] - k, 0.0), (c[0] + k, c[1], 0.0), [(0, 0, 1)] * 4)
    for txt, c, g in ((nums[1], (0, s / 2), 'white'), (nums[0], (-s / 2, 0), 'white'), (nums[2], (s / 2, 0), 'text'), (nums[3], (0, -s / 2), 'text')):
        if txt: label(g, txt, s * (0.42 if len(txt) == 1 else 0.26), M @ T(c[0], c[1] - s * (0.15 if len(txt) == 1 else 0.09), 0.0))


def wrap_v(g, s, size, c, Rt, a_mid, z0):
    """Lettering wrapped on an upright cylinder (centre c, radius Rt), its middle at angle a_mid."""
    def put(a, b, cc, depth):
        if depth < 5 and max((a - b).length, (b - cc).length, (cc - a).length) > 0.35:
            ab, bc, ca = (a + b) / 2, (b + cc) / 2, (cc + a) / 2
            put(a, ab, ca, depth + 1); put(ab, b, bc, depth + 1); put(ca, bc, cc, depth + 1); put(ab, bc, ca, depth + 1)
            return
        P, N = [], []
        for q in (a, b, cc):
            ang = a_mid + q.x / Rt
            P.append((c[0] + Rt * math.cos(ang), c[1] + Rt * math.sin(ang), z0 + q.y)); N.append((math.cos(ang), math.sin(ang), 0.0))
        tri(g, P, N, [(q.x, q.y) for q in (a, b, cc)])
    for t in text_tris(s, size): put(Vector(t[0]), Vector(t[1]), Vector(t[2]), 0)


def wrap_h(g, s, size, x0, cy, cz, Rt, phi0):
    """Lettering on a lying cylinder (axis along x through (cy, cz)), read from the +y side: the
    line's middle at x0, its baseline at the angle phi0 above level."""
    def put(a, b, cc, depth):
        if depth < 5 and max((a - b).length, (b - cc).length, (cc - a).length) > 0.35:
            ab, bc, ca = (a + b) / 2, (b + cc) / 2, (cc + a) / 2
            put(a, ab, ca, depth + 1); put(ab, b, bc, depth + 1); put(ca, bc, cc, depth + 1); put(ab, bc, ca, depth + 1)
            return
        P, N = [], []
        for q in (a, b, cc):
            ph = phi0 + q.y / Rt
            P.append((x0 - q.x, cy + Rt * math.cos(ph), cz + Rt * math.sin(ph))); N.append((0.0, math.cos(ph), math.sin(ph)))
        tri(g, P, N, [(q.x, q.y) for q in (a, b, cc)])
    for t in text_tris(s, size): put(Vector(t[0]), Vector(t[1]), Vector(t[2]), 0)


def handrail(g, pts, h=1.1, step=1.4):
    P = [Vector(p) for p in pts]
    for a, b in zip(P, P[1:]):
        L = (b - a).length; n = max(1, int(math.ceil(L / step)))
        for k in range(n + 1):
            q = a + (b - a) * (k / n)
            obox(g, q, q + Vector((0, 0, h)), 0.04, 0.04, up=(1, 0, 0))
        for z in (h, h * 0.55): obox(g, a + Vector((0, 0, z)), b + Vector((0, 0, z)), 0.04, 0.04)
        obox(g, a + Vector((0, 0, 0.06)), b + Vector((0, 0, 0.06)), 0.012, 0.12)      # toe board


def ladder(g, M, z0, z1, cage=True):
    """A ladder in the frame M (x out from the wall it stands 0.22 off, z up), from z0 to z1."""
    with xf(M):
        for s in (-1, 1):
            box(g, (0.20, s * 0.23 - 0.025, z0), (0.24, s * 0.23 + 0.025, z1 + 1.1))
            z = z0 + 1.5
            while z < z1: box(g, (0.0, s * 0.23 - 0.02, z), (0.22, s * 0.23 + 0.02, z + 0.04)); z += 3.0
        z = z0 + 0.3
        while z < z1 + 0.05: box(g, (0.205, -0.23, z - 0.012), (0.235, 0.23, z + 0.012)); z += 0.3
        if cage:
            cx, cr = 0.22 + 0.34, 0.37
            angs = [math.radians(-125 + 250 * k / 8) for k in range(9)]
            pts = [(cx + cr * math.cos(a), cr * math.sin(a)) for a in angs]
            z = z0 + 2.4
            while z < z1 + 1.15:
                for a, b in zip(pts, pts[1:]): obox(g, (a[0], a[1], z), (b[0], b[1], z), 0.012, 0.05)
                z += 1.0
            for k in (0, 2, 4, 6, 8): obox(g, (pts[k][0], pts[k][1], z0 + 2.4), (pts[k][0], pts[k][1], z1 + 1.1), 0.04, 0.008, up=(pts[k][0] - cx, pts[k][1], 0.0))


# ================================================================== the apron: top, rim, skirt
def rim(g, k, prof, t0=None, t1=None):
    """Strips of the apron's rim on side k (0 +x, 1 +y, 2 -x, 3 -y) along the profile (distance
    from the centre, height), listed from the inside out; along the side from t0 to t1 (None:
    mitred into the corner)."""
    with xf(RZ(k * math.pi / 2)):
        for (d0, z0), (d1, z1) in zip(prof, prof[1:]):
            a0 = -d0 if t0 is None else t0; a1 = -d1 if t0 is None else t0
            b0 = d0 if t1 is None else t1; b1 = d1 if t1 is None else t1
            quad(g, (d0, a0, z0), (d1, a1, z1), (d1, b1, z1), (d0, b0, z0))


def build_slab():
    E = 70.0
    with zn('slab'):
        quad('concrete', (-68.45, -68.45, A), (68.45, -68.45, A), (68.45, 68.45, A), (-68.45, 68.45, A), [(0, 0, 1)] * 4)
        for k in range(4):
            rim('dark', k, [(68.45, A), (68.45, A - 0.22), (68.75, A - 0.22), (68.75, A)])           # the drainage channel
            if k == 1:      # (north: the car park's asphalt lies against the edge from x 26 on - no chamfer there. Side 1's t is -x.)
                rim('concrete', k, [(68.75, A), (E - 0.12, A), (E, A - 0.12), (E, -2.5)], t0=-26.0)
                rim('concrete', k, [(68.75, A), (E - 0.12, A)], t1=-26.0)
                rim('concrete', k, [(E - 0.12, A), (E, A), (E, -2.5)], t1=-26.0)
                tri('concrete', ((E - 0.12, E - 0.12, A), (E, E, A - 0.12), (E, E, A)))
                with xf(RZ(math.pi / 2)): tri('concrete', ((E - 0.12, -26.0, A), (E, -26.0, A), (E, -26.0, A - 0.12)))
            else:
                rim('concrete', k, [(68.75, A), (E - 0.12, A), (E, A - 0.12), (E, -2.5)])
        # the skirt: gravel falling away from the edge into the ground (the ground's own relief
        # comes up through its outer part: no straight line where it ends). Not where the house's
        # path steps up (west, y 7.4 .. 9.8); under the car park's slab it is out of sight.
        sk = [(E, A - 0.15), (E + 0.4, A - 0.17), (E + 1.7, -0.5)]
        for k in range(4):
            if k == 2:
                rim('gravel', k, sk, t1=-9.8); rim('gravel', k, sk, t0=-7.4)
            else: rim('gravel', k, sk)
        # expansion joints: a sealed joint every 20 m, both ways
        for v in (-50.0, -30.0, -10.0, 10.0, 30.0, 50.0):
            box('dark', (v - 0.03, -68.4, A), (v + 0.03, 68.4, A + 0.006), skip='-z')
            box('dark', (-68.4, v - 0.03, A), (68.4, v + 0.03, A + 0.006), skip='-z')
        # the painted border: yellow with black bars, inside the channel
        for k in range(4):
            rim('hazard', k, [(67.2, A + 0.012), (67.75, A + 0.012)])
            with xf(RZ(k * math.pi / 2)):
                t = -66.6
                while t < 66.4:
                    quad('dark', (67.2, t, A + 0.02), (67.75, t + 0.55, A + 0.02), (67.75, t + 1.1, A + 0.02), (67.2, t + 0.55, A + 0.02), [(0, 0, 1)] * 4)
                    t += 2.2
    # the channel's grating, in 14 m lengths (fine detail)
    for k in range(4):
        for i in range(-5, 5):
            t0, t1 = max(14.0 * i, -68.6), min(14.0 * i + 14.0, 68.6)
            with zn('d110_grate%d_%d' % (k, i + 5)), xf(RZ(k * math.pi / 2)):
                for d in (68.47, 68.60, 68.73):
                    quad('grate', (d - 0.014, t0, A - 0.004), (d + 0.014, t0, A - 0.004), (d + 0.014, t1, A - 0.004), (d - 0.014, t1, A - 0.004), [(0, 0, 1)] * 4)
                t = t0 + 0.1
                while t < t1:
                    quad('grate', (68.45, t - 0.012, A - 0.006), (68.75, t - 0.012, A - 0.006), (68.75, t + 0.012, A - 0.006), (68.45, t + 0.012, A - 0.006), [(0, 0, 1)] * 4)
                    t += 0.2


# ================================================================== the flame deflector
def build_deflector():
    W = 2.0
    def zc(x): return A + 0.25 + 6.2 * ((9.0 - x) / 13.0) ** 2.2
    xs = [-4.0 + 13.0 * i / 14 for i in range(15)]
    with zn('deflector'):
        for a, b in zip(xs, xs[1:]):
            na = Vector((6.2 * 2.2 / 13.0 * ((9.0 - a) / 13.0) ** 1.2, 0.0, 1.0)).normalized()
            nb = Vector((6.2 * 2.2 / 13.0 * ((9.0 - b) / 13.0) ** 1.2, 0.0, 1.0)).normalized()
            quad('steel_plate', (a, -W, zc(a)), (b, -W, zc(b)), (b, W, zc(b)), (a, W, zc(a)), [na, nb, nb, na])
            for s in (-1, 1):
                quad('concrete_w', (a, s * W, A), (b, s * W, A), (b, s * W, zc(b)), (a, s * W, zc(a)), [(0, s, 0)] * 4)
        quad('concrete_w', (-4.0, -W, A), (-4.0, W, A), (-4.0, W, zc(-4.0)), (-4.0, -W, zc(-4.0)), [(-1, 0, 0)] * 4)
        box('steel_plate', (-4.1, -W - 0.06, zc(-4.0) - 0.05), (-3.9, W + 0.06, zc(-4.0) + 0.12))                # the lip
        for s in (-1, 1):                                                                                      # blast walls past the legs
            y0, y1 = (2.2, 2.75) if s > 0 else (-2.75, -2.2)
            box('concrete_w', (9.7, y0, A), (15.4, y1, A + 2.3))
            box('hazard', (15.4, y0, A + 0.9), (15.42, y1, A + 1.5), skip='-x')
            collide((9.7, y0, A), (15.4, y1, A + 2.3))
        # hazard hatching on the ground before the mouth
        for i in range(7):
            x = 16.2 + 1.1 * i
            quad('hazard', (x, -3.2, A + 0.012), (x + 0.45, -3.2, A + 0.012), (x + 1.4, 3.2, A + 0.012), (x + 0.95, 3.2, A + 0.012), [(0, 0, 1)] * 4)
    for i in range(4):
        x0, x1 = -4.0 + 3.25 * i, -4.0 + 3.25 * (i + 1)
        collide((x0, -W, A), (x1, W, zc(x1)))


# ================================================================== the tank farm
TANKS_V = [((-58.0, -52.0), 'LOX', 'LOX-101', 'LIQUID OXYGEN', ('3', '0', '0', 'OX'), 1),
           ((-49.8, -52.0), 'LOX', 'LOX-102', 'LIQUID OXYGEN', ('3', '0', '0', 'OX'), -1),
           ((-41.6, -52.0), 'LCH4', 'LNG-201', 'LIQUID METHANE', ('3', '4', '0', ''), 1),
           ((-33.4, -52.0), 'LCH4', 'LNG-202', 'LIQUID METHANE', ('3', '4', '0', ''), 1)]
TR, TH_ = 3.2, 17.0
ZS, ZT = A + 1.5, A + TH_          # the shell's foot (on its skirt), its top seam
TRENCH = []                        # (x, kind): where each vessel's line comes up at the rack


def tank_vertical(i, c, tag, num, what, nums, ss):
    cx, cy = c; r = TR
    def radial(deg): return T(cx, cy, 0.0) @ RZ(math.radians(deg))
    dz = 'd70_tank%d' % i
    with zn('tank%d' % i):
        lathe('steel_grey', [(r - 0.04, A), (r - 0.04, ZS)], 40, c=c)                                        # the skirt
        lathe('steel_grey', [(r + 0.24, A), (r + 0.24, A + 0.05), (r - 0.04, A + 0.05)], 40, c=c)           # its base ring
        prof = [(r, ZS), (r, ZT)] + [(r * math.cos(math.pi / 2 * k / 8), ZT + 0.5 * r * math.sin(math.pi / 2 * k / 8)) for k in range(1, 9)]
        prof[-1] = (0.0, prof[-1][1])
        lathe('tank_clad', prof, 48, c=c)
        for z in (ZS, 0.5 * (ZS + ZT), ZT):                                                                 # closing bands
            lathe('gse_steel', [(r, z - 0.07), (r + 0.025, z - 0.06), (r + 0.025, z + 0.06), (r, z + 0.07)], 48, c=c)
        with xf(radial(180.0)): box('dark', (r - 0.06, -0.35, A + 0.25), (r - 0.03, 0.35, A + 1.15), skip='-x')    # the skirt's access opening
        wrap_v('text', tag, 1.5, c, r + 0.012, math.radians(90.0), A + 9.2)
        wrap_v('text', num, 0.42, c, r + 0.012, math.radians(90.0), A + 8.3)
        # the manway
        with xf(radial(142.0)):
            cyl('tank_clad', (r - 0.1, 0, ZS + 1.2), (r + 0.3, 0, ZS + 1.2), 0.36, 16, caps=False)
            cyl('gse_steel', (r + 0.3, 0, ZS + 1.2), (r + 0.36, 0, ZS + 1.2), 0.45, 16)
            obox('gse_steel', (r + 0.2, 0.55, ZS + 0.8), (r + 0.2, 0.55, ZS + 1.75), 0.05, 0.05, up=(1, 0, 0))    # the davit
            obox('gse_steel', (r + 0.2, 0.55, ZS + 1.72), (r + 0.42, 0.0, ZS + 1.72), 0.05, 0.05)
        # the level gauge: a column beside the shell
        with xf(radial(62.0)):
            cyl('gse_steel', (r + 0.2, 0, ZS + 0.5), (r + 0.2, 0, ZT - 0.8), 0.035, 8)
            z = ZS + 0.6
            while z < ZT - 0.7: box('gse_steel', (r, -0.03, z), (r + 0.2, 0.03, z + 0.05)); z += 2.4
        # the fill and drain line: out of the shell low down, a valve, down into the covered trench
        ang = 90.0 - ss * 40.0
        zl = ZS + 0.6
        with xf(radial(ang)):
            cyl('tank_white', (r - 0.1, 0, zl), (r + 0.45, 0, zl), 0.16, 12, caps=False)
            valve('gse_steel', (r + 0.82, 0, zl), (1, 0, 0), 0.16, act='gse_blue', dz=dz)
            pipe('tank_white', [(r + 1.05, 0, zl), (r + 1.55, 0, zl), (r + 1.55, 0, A)], 0.16, 12)
            box('steel_plate', (r + 1.2, -0.35, A), (r + 1.9, 0.35, A + 0.03))
            if tag == 'LOX': cyl('frost', (r + 0.05, 0, zl), (r + 0.4, 0, zl), 0.172, 12, caps=False)
        a = math.radians(ang)
        TRENCH.append((cx + (r + 1.55) * math.cos(a), cy + (r + 1.55) * math.sin(a), tag))
        # on the head: the vent stack, two relief valves
        zh = ZT + 0.5 * r
        cyl('gse_steel', (cx, cy, zh - 0.05), (cx, cy, zh + 0.35), 0.16, 12); flange('gse_steel', (cx, cy, zh + 0.35), (0, 0, 1), 0.16)
        pipe('gse_steel', [(cx, cy, zh + 0.35), (cx, cy, zh + 0.9), (cx + 0.9, cy, zh + 0.9), (cx + 0.9, cy, zh + 3.4)], 0.09, 10)
        cyl('gse_steel', (cx + 0.9, cy, zh + 3.4), (cx + 0.9, cy, zh + 3.75), 0.2, 12, r1=0.09)
        if tag == 'LOX': cyl('frost', (cx + 0.9, cy, zh + 1.3), (cx + 0.9, cy, zh + 3.4), 0.104, 10, caps=False)
        for s in (-1, 1):
            p = (cx - 0.5, cy + s * 0.7, zh - 0.16)
            cyl('gse_steel', p, (p[0], p[1], p[2] + 0.45), 0.07, 8); cyl('g_p_red', (p[0], p[1], p[2] + 0.45), (p[0], p[1], p[2] + 0.85), 0.11, 10)
            cyl('gse_steel', (p[0], p[1], p[2] + 0.6), (p[0] - 0.4, p[1], p[2] + 0.6), 0.05, 8)
        box('steel_dark', (cx - 0.08, cy - 1.3, zh - 0.5), (cx + 0.08, cy - 1.14, zh + 0.5)); box('lamp_red', (cx - 0.15, cy - 1.37, zh + 0.5), (cx + 0.15, cy - 1.07, zh + 0.9))
        LIGHTS.append(('red', (cx, cy - 1.22, zh + 0.7), (0, 0, 0)))
    with zn(dz):
        for k in range(20):                                                                                 # anchor bolts on their chairs
            with xf(radial(360.0 * (k + 0.5) / 20)):
                box('gse_steel', (r - 0.04, -0.07, A + 0.05), (r + 0.2, -0.05, A + 0.3)); box('gse_steel', (r - 0.04, 0.05, A + 0.05), (r + 0.2, 0.07, A + 0.3))
                box('gse_steel', (r - 0.04, -0.07, A + 0.3), (r + 0.2, 0.07, A + 0.32)); cyl('steel_dark', (r + 0.11, 0, A + 0.05), (r + 0.11, 0, A + 0.42), 0.022, 6)
        with xf(radial(142.0)):                                                                             # the manway's bolts
            for k in range(16):
                a = TAU * k / 16
                box('steel_dark', (r + 0.355, 0.39 * math.cos(a) - 0.018, ZS + 1.2 + 0.39 * math.sin(a) - 0.018), (r + 0.385, 0.39 * math.cos(a) + 0.018, ZS + 1.2 + 0.39 * math.sin(a) + 0.018))
        # the nameplate and the hazard diamond, on stand-offs beside where a technician stands
        M = radial(72.0) @ T(r + 0.05, 0.0, A + 1.95) @ FACE
        plate(M, 0.95, 0.66, 'tank_white', [(num, 0.14, 0.13), (what, 0.075, 0.01), ('VOL 548 M3   MAWP 3.4 BAR', 0.05, -0.10),
                                             ('MIN -196 C   INSP 03-2026', 0.05, -0.19), ('VIBE GROUND SYSTEMS', 0.04, -0.28)])
        M = radial(108.0) @ T(r + 0.05, 0.0, A + 1.95) @ FACE
        diamond(M, 0.36, nums)
        M = radial(108.0) @ T(r + 0.05, 0.0, A + 1.36) @ FACE
        plate(M, 0.9, 0.2, 'g_p_yellow', [('NO SMOKING  NO OPEN FLAME' if tag != 'LOX' else 'OXIDISER  NO OIL  NO GREASE', 0.06, -0.025)])
    # the instruments at eye height (gse_kit.py): a rail with three gauges and a level indicator beside the nameplate,
    # a sight glass with its scale at the level column
    lvl = (0.87, 0.64, 0.42, 0.91)[i]
    instrument_rail(radial(90.0) @ T(r, 0.0, A + 1.62), '%.1f' % (lvl * 100.0), dz, vals=(0.40 + 0.05 * i, 0.30 + 0.5 * lvl, 0.07 if tag == 'LOX' else 0.16))
    level_glass(radial(62.0) @ T(r + 0.24, 0.11, A + 1.22) @ FACE, 0.62, lvl, dz)
    # a bulkhead work lamp over them (site.lights 'work': lights.cpp), and one over the fill valve
    for deg in (92.0, 62.0):
        ML = radial(deg) @ T(r, 0.0, A + 3.1)
        with xf(ML):
            box('steel_dark', (0.0, -0.09, -0.02), (0.22, 0.09, 0.10)); box('lamp_in', (0.05, -0.07, -0.045), (0.20, 0.07, -0.02))
            cyl('steel_dark', (0.03, 0.0, 0.10), (0.03, 0.0, 0.5), 0.012, 6)
        LIGHTS.append(('work', tuple(ML @ Vector((0.45, 0.0, -0.10))), tuple(ML.to_3x3() @ Vector((0.42, 0.0, -0.91)))))
    with zn(dz):
        # the earthing strap: off the base ring to a rod in the slab
        with xf(radial(118.0)):
            obox('copper', (r + 0.24, 0, A + 0.03), (r + 0.75, 0, A + 0.012), 0.035, 0.006)
            cyl('copper', (r + 0.75, 0, A), (r + 0.75, 0, A + 0.1), 0.012, 6)
    collide((cx - r, cy - r, A), (cx + r, cy + r, ZT + 0.5 * r))


def tank_farm():
    for i, (c, tag, num, what, nums, ss) in enumerate(TANKS_V): tank_vertical(i, c, tag, num, what, nums, ss)
    # the walkway along the row's heads, and the caged ladder up to it
    cy = -52.0; yd0, yd1 = cy + TR + 0.1, cy + TR + 1.15; zd = ZT + 0.15
    x0, x1 = TANKS_V[0][0][0] - 2.9, TANKS_V[-1][0][0] + 1.4
    with zn('walk'):
        box('gse_steel', (x0, yd0, zd - 0.04), (x1, yd1, zd))
        for y in (yd0 + 0.05, yd1 - 0.05): obox('gse_steel', (x0, y, zd - 0.14), (x1, y, zd - 0.14), 0.08, 0.2)
        for (c, *_r) in TANKS_V:
            for dx in (-1.2, 1.2):
                obox('gse_steel', (c[0] + dx, yd1 - 0.05, zd - 0.2), (c[0] + dx, cy + TR * 0.93, zd - 1.7), 0.08, 0.08)
                obox('gse_steel', (c[0] + dx, yd1 - 0.05, zd - 0.2), (c[0] + dx, cy + TR * 0.93, zd - 0.2), 0.08, 0.08)
    with zn('d240_walk'):
        handrail('gse_steel', [(x0, yd0, zd), (x0, yd1, zd), (x1, yd1, zd), (x1, yd0, zd)])
        for (a, *_r), (b, *_r2) in zip(TANKS_V, TANKS_V[1:]):
            handrail('gse_steel', [(a[0] + 1.9, yd0, zd), (b[0] - 1.9, yd0, zd)])
        c0 = TANKS_V[0][0]
        ladder('gse_steel', T(c0[0], c0[1], 0.0) @ RZ(math.radians(125.0)) @ T(TR, 0.0, 0.0), A, zd)
    # two lying vessels of liquid nitrogen on saddles
    for i in range(2):
        bx, by, bz, r = -52.0 + 20.0 * i, -38.0, A + 3.5, 2.2
        dz = 'd70_bullet%d' % i
        with zn('bullet%d' % i):
            prof = [(r * math.sin(math.pi / 2 * k / 6), -7.0 - 1.5 * math.cos(math.pi / 2 * k / 6)) for k in range(7)] + \
                   [(r * math.cos(math.pi / 2 * k / 6), 7.0 + 1.5 * math.sin(math.pi / 2 * k / 6)) for k in range(7)]
            prof[0] = (0.0, prof[0][1]); prof[-1] = (0.0, prof[-1][1])
            with xf(T(bx, by, bz) @ RY(math.pi / 2)):
                lathe('tank_white', prof, 36)
                for z in (-5.0, 5.0): lathe('gse_steel', [(r + 0.03, z - 0.3), (r + 0.03, z + 0.3)], 12, a0=math.radians(-62), a1=math.radians(62))      # the saddles' wear plates
                for z in (-7.0, 0.0, 7.0): lathe('gse_steel', [(r + 0.012, z - 0.05), (r + 0.012, z + 0.05)], 36)
            for sx in (-5.0, 5.0):
                box('concrete_w', (bx + sx - 0.45, by - 2.0, A), (bx + sx + 0.45, by + 2.0, A + 1.35))
                for s in (-1, 1):                                # the saddle: a web each side up to the shell
                    box('steel_grey', (bx + sx - 0.3, by + s * 1.0 - 0.9, A + 1.35), (bx + sx + 0.3, by + s * 1.0 + 0.9, bz - 2.0 + (0.0 if abs(s) < 0 else 0.05)))
                    box('steel_grey', (bx + sx - 0.3, by + s * 1.75 - 0.2, A + 1.35), (bx + sx + 0.3, by + s * 1.75 + 0.2, bz - 1.25))
            # on top: a manway, relief valves, the vent
            cyl('tank_white', (bx - 2.0, by, bz + r - 0.1), (bx - 2.0, by, bz + r + 0.3), 0.36, 16, caps=False); cyl('gse_steel', (bx - 2.0, by, bz + r + 0.3), (bx - 2.0, by, bz + r + 0.36), 0.45, 16)
            for dx in (1.5, 2.3):
                cyl('gse_steel', (bx + dx, by, bz + r - 0.05), (bx + dx, by, bz + r + 0.4), 0.07, 8); cyl('g_p_red', (bx + dx, by, bz + r + 0.4), (bx + dx, by, bz + r + 0.8), 0.11, 10)
            pipe('gse_steel', [(bx + 4.0, by, bz + r - 0.05), (bx + 4.0, by, bz + r + 2.2)], 0.07, 8); cyl('gse_steel', (bx + 4.0, by, bz + r + 2.2), (bx + 4.0, by, bz + r + 2.45), 0.16, 10, r1=0.07)
            cyl('frost', (bx + 4.0, by, bz + r + 0.8), (bx + 4.0, by, bz + r + 2.2), 0.082, 8, caps=False)
            wrap_h('text', 'LN2', 1.3, bx - 1.5, by, bz, r + 0.012, math.radians(-12.0))
            wrap_h('text', 'LIN-30%d' % (i + 1), 0.36, bx - 1.5, by, bz, r + 0.012, math.radians(-24.0))
            # the withdrawal line: off the east head, up to the rack's upper tier
            xr = bx + 6.2
            pipe('tank_white', [(xr, by, bz + r * 0.72), (xr, by, ZR2 + 0.75), (xr, RACK_Y - 0.2, ZR2 + 0.75), (xr, RACK_Y - 0.2, ZR2 + 0.1)], 0.09, 10)
            valve('gse_steel', (xr, by + 2.2, ZR2 + 0.75), (0, 1, 0), 0.09, dz=dz)
            cyl('frost', (xr, by, bz + r * 0.72 + 0.2), (xr, by, bz + r * 0.72 + 1.2), 0.102, 10, caps=False)
            # a platform at the manway, its ladder on the north side
            box('gse_steel', (bx - 3.0, by + 0.5, bz + r + 0.02), (bx - 1.0, by + 2.45, bz + r + 0.06))
            for x in (bx - 2.9, bx - 1.1): obox('gse_steel', (x, by + 2.35, bz + r), (x, by + 1.6, bz + 1.55), 0.07, 0.07)
        with zn('d240_bullet%d' % i):
            handrail('gse_steel', [(bx - 3.0, by + 0.5, bz + r + 0.06), (bx - 3.0, by + 2.45, bz + r + 0.06)])
            handrail('gse_steel', [(bx - 1.0, by + 0.5, bz + r + 0.06), (bx - 1.0, by + 2.45, bz + r + 0.06), (bx - 1.6, by + 2.45, bz + r + 0.06)])
            ladder('gse_steel', T(bx - 2.3, by + 2.45, 0.0) @ RZ(math.pi / 2), A, bz + r + 0.06, cage=False)
        with zn(dz):
            for k in range(16):
                a = TAU * k / 16
                box('steel_dark', (bx - 2.0 + 0.39 * math.cos(a) - 0.018, by + 0.39 * math.sin(a) - 0.018, bz + r + 0.355), (bx - 2.0 + 0.39 * math.cos(a) + 0.018, by + 0.39 * math.sin(a) + 0.018, bz + r + 0.385))
            for sx in (-5.0, 5.0):
                for s in (-1, 1):
                    for ex in (-0.3, 0.3): cyl('steel_dark', (bx + sx + ex, by + s * 1.85, A + 1.35), (bx + sx + ex, by + s * 1.85, A + 1.47), 0.025, 6)
            M = T(bx + 1.2, by + 1.86, A + 1.95) @ RZ(math.pi / 2) @ FACE
            for py in (-0.25, 0.25): obox('gse_steel', (bx + 1.2 + py, by + 1.6, A + 1.95), (bx + 1.2 + py, by + 1.85, A + 1.95), 0.03, 0.03)
            plate(M, 0.95, 0.66, 'tank_white', [('LIN-30%d' % (i + 1), 0.14, 0.13), ('LIQUID NITROGEN', 0.075, 0.01), ('VOL 212 M3   MAWP 10 BAR', 0.05, -0.10),
                                                 ('MIN -196 C   INSP 03-2026', 0.05, -0.19), ('VIBE GROUND SYSTEMS', 0.04, -0.28)])
            M = T(bx + 2.3, by + 1.86, A + 1.95) @ RZ(math.pi / 2) @ FACE
            obox('gse_steel', (bx + 2.3, by + 1.6, A + 1.95), (bx + 2.3, by + 1.85, A + 1.95), 0.03, 0.03)
            diamond(M, 0.36, ('3', '0', '0', 'SA'))
            obox('copper', (bx - 5.0, by + 2.0, A + 0.3), (bx - 5.0, by + 2.5, A + 0.012), 0.035, 0.006); cyl('copper', (bx - 5.0, by + 2.5, A), (bx - 5.0, by + 2.5, A + 0.1), 0.012, 6)
        collide((bx - 8.5, by - r, A), (bx + 8.5, by + r, bz + r))
    # a sphere of high-pressure nitrogen gas on six legs
    sx, sy, sr = -25.2, -52.0, 3.6; sz = A + 5.6
    with zn('sphere'):
        ball('tank_white', (sx, sy, sz), sr, 40, 20)
        lathe('gse_steel', [(sr + 0.02, sz - 0.12), (sr + 0.02, sz + 0.12)], 40, c=(sx, sy))
        legs = [(sx + (sr + 0.02) * math.cos(TAU * (k + 0.5) / 6), sy + (sr + 0.02) * math.sin(TAU * (k + 0.5) / 6)) for k in range(6)]
        for (lx, ly) in legs:
            cyl('steel_grey', (lx, ly, A), (lx, ly, sz + 0.3), 0.19, 12); cyl('steel_grey', (lx, ly, A), (lx, ly, A + 0.04), 0.36, 12)
        for a, b in zip(legs, legs[1:] + legs[:1]):
            cyl('gse_steel', (a[0], a[1], A + 0.4), (b[0], b[1], sz - 1.6), 0.03, 6, caps=False); cyl('gse_steel', (b[0], b[1], A + 0.4), (a[0], a[1], sz - 1.6), 0.03, 6, caps=False)
        cyl('gse_steel', (sx, sy, sz + sr - 0.05), (sx, sy, sz + sr + 0.4), 0.16, 12); cyl('g_p_red', (sx, sy, sz + sr + 0.4), (sx, sy, sz + sr + 0.85), 0.13, 10)
        box('lamp_red', (sx + 0.5, sy - 0.15, sz + sr - 0.1), (sx + 0.8, sy + 0.15, sz + sr + 0.25)); LIGHTS.append(('red', (sx + 0.65, sy, sz + sr + 0.1), (0, 0, 0)))
        pipe('fin', [(sx, sy, sz - sr + 0.05), (sx, sy, A + 0.5), (sx, sy + 3.0, A + 0.5), (sx, sy + 3.0, A)], 0.07, 8)
        box('steel_plate', (sx - 0.3, sy + 2.7, A), (sx + 0.3, sy + 3.3, A + 0.03))
        valve('gse_steel', (sx, sy + 1.6, A + 0.5), (0, 1, 0), 0.07, dz='d70_sphere')
        gauge(T(sx, sy + 0.75, A + 0.5 + 0.07 + 0.262) @ RZ(math.pi / 2) @ FACE @ T(0, 0, 0.0224), 'dial_hp', 0.63, 0.16, 'd70_sphere', stem=0.148)
        # a board on posts, to the lane
        for dx in (-0.55, 0.55): obox('gse_steel', (sx + 3.6 + dx, sy + 4.6, A), (sx + 3.6 + dx, sy + 4.6, A + 2.3), 0.05, 0.05, up=(1, 0, 0))
        TRENCH.append((sx, sy + 3.0, 'GN2'))
    with zn('d70_sphere'):
        M = T(sx + 3.6, sy + 4.63, A + 1.85) @ RZ(math.pi / 2) @ FACE
        plate(M, 1.3, 0.8, 'tank_white', [('GN2-401', 0.14, 0.2), ('NITROGEN GAS  250 BAR', 0.06, 0.07), ('VOL 195 M3   INSP 03-2026', 0.04, -0.03)])
        diamond(M @ T(-0.38, -0.2, 0.0), 0.15, ('0', '0', '0', 'SA'))
        label('g_p_red', 'HIGH PRESSURE', 0.07, M @ T(0.18, -0.27, 0.0))
        for (lx, ly) in legs:
            for k in range(6): cyl('steel_dark', (lx + 0.29 * math.cos(TAU * k / 6), ly + 0.29 * math.sin(TAU * k / 6), A + 0.04), (lx + 0.29 * math.cos(TAU * k / 6), ly + 0.29 * math.sin(TAU * k / 6), A + 0.1), 0.022, 6)
    collide((sx - 2.9, sy - 2.9, A), (sx + 2.9, sy + 2.9, sz + sr))
    # the pump house (deluge pumps): its door, louvres, a sign
    with zn('pumphouse'):
        box('white', (-66.0, -48.0, 0.0), (-62.0, -40.0, 3.4)); box('steel_dark', (-66.2, -48.2, 3.4), (-61.8, -39.8, 3.6))
        # (its door: a leaf of the doors' kit, LOCKED - the pumps' room is not built; it was a panel painted on the wall. 2026-12-04)
        SITE_DOORS.append(('steel', 's', LOCKED, (-61.975, -44.9, A), 90.0, 1.0, 2.1, -100.0, 1.0, 4.0, 'steel'))
        box('dark', (-62.0, -46.9, A + 2.2), (-61.97, -45.5, A + 2.9), skip='-x')
        for k in range(6): box('gse_steel', (-62.0, -46.9, A + 2.22 + 0.11 * k), (-61.93, -45.5, A + 2.26 + 0.11 * k), skip='-x')
    with zn('d70_pumphouse'):
        plate(T(-61.95, -42.9, A + 1.9) @ FACE, 1.1, 0.34, 'g_p_red', [('DELUGE PUMPS', 0.1, 0.02), ('KEEP CLEAR', 0.05, -0.1)], tg='white')
        box('gse_steel', (-61.96, -44.0, A + 1.0), (-61.9, -43.96, A + 1.14))
    collide((-66.0, -48.0, A), (-62.0, -40.0, 3.6))
    # covered trenches from the vessels to the rack (chequer plate), and the lines up out of them
    for (x, y, tag) in TRENCH:
        with zn('trench'):
            yy = y + 0.35
            while yy < RACK_Y - 1.75:
                y2 = min(yy + 1.5, RACK_Y - 1.7)
                box('steel_plate', (x - 0.3, yy + 0.01, A), (x + 0.3, y2 - 0.01, A + 0.012), skip='-z'); yy += 1.5
            box('steel_plate', (x - 0.35, RACK_Y - 1.7, A), (x + 0.35, RACK_Y - 1.0, A + 0.03))
            if tag == 'GN2': pipe('fin', [(x, RACK_Y - 1.35, A), (x, RACK_Y - 1.35, ZR2 + 0.07), (x, RACK_Y - 0.45, ZR2 + 0.07)], 0.05, 8)
            else:
                yl = RACK_Y + (0.55 if tag == 'LOX' else 0.05)
                pipe('tank_white', [(x, RACK_Y - 1.35, A), (x, RACK_Y - 1.35, ZR1 + 0.22), (x, yl, ZR1 + 0.22)], 0.15, 12)
                if tag == 'LOX': cyl('frost', (x, RACK_Y - 1.35, A + 0.2), (x, RACK_Y - 1.35, A + 1.6), 0.162, 12, caps=False)
    # lightning protection over the farm: two masts and the wire between their heads
    m0, m1, mh = (-64.6, -52.0), (-19.4, -52.0), A + 44.0
    with zn('lmast'):
        for (mx, my) in (m0, m1):
            box('concrete_w', (mx - 0.8, my - 0.8, A), (mx + 0.8, my + 0.8, A + 0.5))
            cyl('gse_steel', (mx, my, A + 0.5), (mx, my, mh), 0.34, 12, r1=0.11); cyl('gse_steel', (mx, my, A + 0.5), (mx, my, A + 0.56), 0.5, 12)
            cyl('gse_steel', (mx, my, mh), (mx, my, mh + 3.0), 0.03, 6); box('lamp_red', (mx - 0.14, my - 0.14, mh - 0.6), (mx + 0.14, my + 0.14, mh - 0.25))
            LIGHTS.append(('red', (mx + 0.2, my, mh - 0.4), (0, 0, 0)))
            collide((mx - 0.8, my - 0.8, A), (mx + 0.8, my + 0.8, A + 6.0))
    with zn('d260_lwire'):
        pts = []
        for k in range(25):
            t = k / 24.0
            pts.append(Vector((m0[0] + (m1[0] - m0[0]) * t, m0[1], mh - 0.3 - 7.0 * 4.0 * t * (1.0 - t))))
        sweep('steel_dark', pts, 0.022, 5)
        for (mx, my) in (m0, m1):
            cyl('copper', (mx + 0.36, my, A + 0.5), (mx + 0.2, my, A + 18.0), 0.012, 5, caps=False)
            for k in range(8): cyl('steel_dark', (mx + 0.43 * math.cos(TAU * k / 8), my + 0.43 * math.sin(TAU * k / 8), A + 0.56), (mx + 0.43 * math.cos(TAU * k / 8), my + 0.43 * math.sin(TAU * k / 8), A + 0.64), 0.025, 6)


# ================================================================== the pipe rack
ZR1, ZR2 = A + 2.9, A + 3.9        # the tiers' beam tops (the lower beam's underside 2.7 m over the apron: walked under)
RACK_Y, RACK_X = -31.8, -11.0      # the run from the farm (along x), the run to the tower (along y)
RACK_COLS = set()


def off(o, z, x0=-58.0, y1=8.6):
    """The rack's centre line moved o to the left (north on the first run, west on the second)."""
    return [(x0, RACK_Y + o, z), (RACK_X - o, RACK_Y + o, z), (RACK_X - o, y1, z)]


def rack_frame(p, along, hw=0.9):
    ax = Vector((along[0], along[1], 0.0)); side = Vector((-along[1], along[0], 0.0))
    for s in (-1, 1):
        q = Vector((p[0], p[1], 0.0)) + side * (s * hw)
        key = (round(q.x, 2), round(q.y, 2))
        if key in RACK_COLS: continue
        RACK_COLS.add(key)
        hcol('gse_steel', (q.x, q.y), A + 0.16, ZR2, side)
        box('concrete_w', (q.x - 0.25, q.y - 0.25, A), (q.x + 0.25, q.y + 0.25, A + 0.16))
        obox('gse_steel', q + Vector((0, 0, ZR1 - 1.0)), q - side * (s * 0.7) + Vector((0, 0, ZR1 - 0.2)), 0.07, 0.07)      # knee brace
        collide((q.x - 0.14, q.y - 0.14, A), (q.x + 0.14, q.y + 0.14, ZR2))
    c = Vector((p[0], p[1], 0.0))
    for z in (ZR1, ZR2):
        obox('gse_steel', c - side * (hw + 0.3) + Vector((0, 0, z - 0.1)), c + side * (hw + 0.3) + Vector((0, 0, z - 0.1)), 0.14, 0.2)


def bands(g, pts, r, step=1.5):
    for a, b in zip(pts, pts[1:]):
        a, b = Vector(a), Vector(b); L = (b - a).length
        if L < 2.0: continue
        d = (b - a) / L; s = 0.9
        while s < L - 0.6:
            m, _ = frame_z(a + d * s, a + d * (s + 1.0))
            with xf(m):
                aband('band', r + 0.007, -0.02, 0.02, 12)                    # (the band from the atlas: its rivets; gse_kit.py)
                with zn('d16_lines'): box('gse_zinc', (-0.016, -r - 0.016, -0.024), (0.016, -r - 0.006, 0.024)); box('gse_zinc', (-0.006, -r - 0.021, -0.018), (0.006, -r - 0.016, 0.03))      # its buckle and the toggle
            s += step


def build_rack():
    xs = [-58.0 + 6.0 * k for k in range(8)]
    ys = [-28.0 + 6.0 * k for k in range(7)]
    with zn('rack_a'):
        for x in xs: rack_frame((x, RACK_Y), (1, 0))
        rack_frame((RACK_X + 0.9, RACK_Y), (1, 0))
        for z in (ZR1, ZR2):
            for s in (-1, 1): obox('gse_steel', (xs[0], RACK_Y + s * 0.9, z - 0.3), (RACK_X + 0.9, RACK_Y + s * 0.9, z - 0.3), 0.1, 0.16)
        # the far side of the expansion loops rests on two posts
        for x in (-23.4, -21.2):
            hcol('gse_steel', (x, RACK_Y + 3.3), A, ZR1 - 0.2, (1, 0), 0.16); collide((x - 0.12, RACK_Y + 3.18, A), (x + 0.12, RACK_Y + 3.42, ZR1))
        obox('gse_steel', (-24.6, RACK_Y + 3.3, ZR1 - 0.1), (-17.4, RACK_Y + 3.3, ZR1 - 0.1), 0.14, 0.2)
    with zn('rack_b'):
        rack_frame((RACK_X, RACK_Y - 0.9), (0, 1))
        for y in ys: rack_frame((RACK_X, y), (0, 1))
        for z in (ZR1, ZR2):
            for s in (-1, 1): obox('gse_steel', (RACK_X + s * 0.9, RACK_Y - 0.9, z - 0.3), (RACK_X + s * 0.9, ys[-1], z - 0.3), 0.1, 0.16)
    z1 = ZR1 + 0.22
    # ---- liquid oxygen and liquid methane, jacketed; each with an expansion loop on the first run,
    #      on to the tower, up its south-west leg and along the service arm to the vehicle
    lox = [(-58.0, RACK_Y + 0.55, z1), (-24.2, RACK_Y + 0.55, z1), (-24.2, RACK_Y + 3.45, z1), (-17.8, RACK_Y + 3.45, z1), (-17.8, RACK_Y + 0.55, z1),
           (RACK_X - 0.55, RACK_Y + 0.55, z1), (RACK_X - 0.55, 9.2, z1), (-4.8, 9.2, z1), (-4.8, 9.2, MZ + 29.75), (-0.4, 9.2, MZ + 29.75), (-0.4, 6.2, MZ + 29.75)]
    lng = [(-58.0, RACK_Y + 0.05, z1), (-23.6, RACK_Y + 0.05, z1), (-23.6, RACK_Y + 2.85, z1), (-18.4, RACK_Y + 2.85, z1), (-18.4, RACK_Y + 0.05, z1),
           (RACK_X - 0.05, RACK_Y + 0.05, z1), (RACK_X - 0.05, 8.7, z1), (-4.2, 8.7, z1), (-4.2, 8.7, MZ + 29.15), (0.4, 8.7, MZ + 29.15), (0.4, 6.2, MZ + 29.15)]
    with zn('lines_a'):
        pipe('tank_white', lox[:7], 0.20, 12, bend=0.6); pipe('tank_white', lng[:7], 0.20, 12, bend=0.6)
        for p in (lox[0], lng[0]): cyl('gse_steel', (p[0] - 0.06, p[1], p[2]), p, 0.21, 12)                    # blind ends
    with zn('lines_t'):
        pipe('tank_white', lox[6:], 0.20, 12, bend=0.6); pipe('tank_white', lng[6:], 0.20, 12, bend=0.6)
        z = 9.0
        while z < MZ + 29.0:                                 # the risers' brackets to the tower's leg
            box('gse_steel', (-5.1, 8.5, z), (-3.9, 9.5, z + 0.06)); z += 6.0
    # pipe shoes and U-bolts where the two cryogenic lines cross a frame (gse_kit.py)
    for x in xs:
        if -25.0 < x < -17.0: continue                        # (the expansion loops leave the line there)
        for yl in (RACK_Y + 0.55, RACK_Y + 0.05):
            with zn('lines_a'): box('gse_p_grey', (x - 0.09, yl - 0.07, ZR1), (x + 0.09, yl + 0.07, z1 - 0.195))
            u_bolt(T(x, yl, z1) @ RZ(math.pi / 2), 0.20, 'd70_lines', drop=0.42)
    for y in ys:
        for xl in (RACK_X - 0.55, RACK_X - 0.05):
            with zn('lines_t'): box('gse_p_grey', (xl - 0.07, y - 0.09, ZR1), (xl + 0.07, y + 0.09, z1 - 0.195))
            u_bolt(T(xl, y, z1), 0.20, 'd70_lines', drop=0.42)
    with zn('d140_lines'):
        bands('gse_steel', lox[:8], 0.20); bands('gse_steel', lng[:8], 0.20)
        bands('gse_steel', lox[8:10], 0.20, 3.0); bands('gse_steel', lng[8:10], 0.20, 3.0)
    with zn('lines_f'):
        for (L, ys_v, frost) in ((lox, -18.0, True), (lng, -6.0, False)):
            x = L[5][0]; yl = L[0][1]
            for fx in (-47.0, -34.0, -14.5):
                flange('gse_steel', (fx, yl, z1), (1, 0, 0), 0.20, dz='d70_lines')
                if frost: cyl('frost', (fx - 0.45, yl, z1), (fx + 0.45, yl, z1), 0.213, 12, caps=False)
            for fy in (-24.0, -12.0, 0.0):
                flange('gse_steel', (x, fy, z1), (0, 1, 0), 0.20, dz='d70_lines')
                if frost: cyl('frost', (x, fy - 0.45, z1), (x, fy + 0.45, z1), 0.213, 12, caps=False)
            valve('gse_steel', (x, ys_v, z1), (0, 1, 0), 0.20, act='gse_blue', dz='d70_lines')
            if frost: cyl('frost', (x, ys_v - 1.3, z1), (x, ys_v + 1.3, z1), 0.213, 12, caps=False)
        cyl('frost', (-4.8, 9.2, MZ + 22.0), (-4.8, 9.2, MZ + 29.2), 0.213, 12, caps=False)
    # ---- the deluge main (red): from the pump house onto the rack, off it at the mount, up a leg
    #      to the table's ring and round the mount on the ground
    zd = ZR1 + 0.19
    F = (10.0 * math.cos(math.radians(210.0)), 10.0 * math.sin(math.radians(210.0)))
    with zn('deluge'):
        pipe('pipe', [(-64.0, -40.0, A + 1.6), (-64.0, RACK_Y - 0.5, A + 1.6), (-64.0, RACK_Y - 0.5, zd), (RACK_X + 0.5, RACK_Y - 0.5, zd),
                      (RACK_X + 0.5, F[1], zd), (F[0], F[1], zd)], 0.17, 12, bend=0.5)
        hcol('gse_steel', (-64.0, -36.0), A, A + 1.43, (1, 0), 0.14)
        cyl('pipe', (F[0], F[1], A + 0.45), (F[0], F[1], MZ - 2.9), 0.17, 12)
        for z in (5.0, 10.0, 15.0): obox('gse_steel', (F[0], F[1], z), (F[0] * 0.9, F[1] * 0.9, z), 0.08, 0.08)
        flange('gse_steel', (-30.0, RACK_Y - 0.5, zd), (1, 0, 0), 0.17, dz='d70_lines'); valve('gse_steel', (RACK_X + 0.5, -14.0, zd), (0, 1, 0), 0.17, dz='d70_lines')
        ring = [Vector((12.6 * math.cos(math.radians(a)), 12.6 * math.sin(math.radians(a)), A + 0.45)) for a in list(range(22, 63, 4)) + list(range(118, 339, 4))]      # (a straight piece past the tower's foot, 62 .. 118 degrees)
        sweep('pipe', ring, 0.15, 10)
        for p in (ring[0], ring[-1]): ball('pipe', (p.x, p.y, p.z), 0.155, 10, 6)
        pipe('pipe', [(F[0], F[1], A + 0.45), (12.6 * math.cos(math.radians(210.0)), 12.6 * math.sin(math.radians(210.0)), A + 0.45)], 0.15, 10)
        for a in list(range(30, 61, 15)) + list(range(120, 331, 15)):
            x, y = 12.6 * math.cos(math.radians(a)), 12.6 * math.sin(math.radians(a))
            box('concrete_w', (x - 0.2, y - 0.2, A), (x + 0.2, y + 0.2, A + 0.3))
        # the nozzles: nine risers round the ring, its head turned up at the vehicle's foot
        for a in (30, 55, 125, 150, 180, 232, 262, 292, 322):
            ca, sa = math.cos(math.radians(a)), math.sin(math.radians(a))
            x, y = 12.6 * ca, 12.6 * sa
            pipe('pipe', [(x, y, A + 0.45), (x, y, A + 3.2), (x - 0.75 * ca, y - 0.75 * sa, A + 3.75)], 0.11, 10, bend=0.3)
            p0 = Vector((x - 0.75 * ca, y - 0.75 * sa, A + 3.75)); d = Vector((-ca, -sa, 0.7)).normalized()
            flange('gse_steel', p0, d, 0.11); cyl('gse_steel', p0, p0 + d * 0.75, 0.10, 12, r1=0.2); cyl('dark', p0 + d * 0.75, p0 + d * 0.752, 0.17, 12)
            collide((x - 0.2, y - 0.2, A), (x + 0.2, y + 0.2, A + 3.3))
    # ---- the upper tier: a cable tray, and three small gas lines down to a purge panel at its end
    z2 = ZR2 + 0.02
    with zn('tray'):
        for a, b in ((off(0.45, z2)[0], off(0.45, z2)[1]), (off(0.45, z2)[1], off(0.45, z2)[2])):
            a, b = Vector(a), Vector(b); d = (b - a).normalized(); a2 = a - d * 0.27; b2 = b + d * 0.27
            obox('gse_steel', a2, b2, 0.5, 0.012)
            side = d.cross(Vector((0, 0, 1)))
            for s in (-1, 1): obox('gse_steel', a2 + side * (s * 0.25) + Vector((0, 0, 0.04)), b2 + side * (s * 0.25) + Vector((0, 0, 0.04)), 0.012, 0.09)
        for k, o in enumerate((0.3, 0.45, 0.6)):
            pts = off(o, z2 + 0.045)[:]
            pts[2] = (pts[2][0], 9.0 - 0.15 * k, pts[2][2])
            pts += [(-16.2 + 0.15 * k, 9.0 - 0.15 * k, z2 + 0.045), (-16.2 + 0.15 * k, 11.9, z2 + 0.045), (-16.2 + 0.15 * k, 11.9, A + 2.1)]
            pipe('dark', pts, 0.035, 6, bend=0.25)
        for k, (o, g, r) in enumerate(((-0.2, 'fin', 0.05), (-0.45, 'fin', 0.04), (-0.7, 'hazard', 0.05))):
            pts = off(o, z2 + r + 0.01)[:]
            pts[2] = (pts[2][0], 9.95, pts[2][2]); pts.append((pts[2][0], 9.95, A + 1.7))
            pipe(g, pts, r, 8, bend=0.3)
        box('gse_cab', (-10.9, 9.7, A + 0.1), (-10.0, 10.2, A + 1.7)); box('concrete_w', (-11.0, 9.6, A), (-9.9, 10.3, A + 0.1))
        collide((-11.0, 9.6, A), (-9.9, 10.3, A + 1.7))
    with zn('d70_tray'):
        plate(T(-10.45, 10.21, A + 1.25) @ RZ(math.pi / 2) @ FACE, 0.6, 0.22, 'white', [('PURGE PANEL PP-2', 0.05, 0.02), ('GN2  GHE  CH4 IGN', 0.03, -0.06)])
        for k in range(3): cyl('dark', (-10.7 + 0.25 * k, 10.2, A + 0.8), (-10.7 + 0.25 * k, 10.23, A + 0.8), 0.07, 12)
        for k in range(3): cyl('white', (-10.7 + 0.25 * k, 10.23, A + 0.8), (-10.7 + 0.25 * k, 10.233, A + 0.8), 0.06, 12)


# ================================================================== cabinets, hydrants, clamps
def build_small():
    # the electrical row west of the tower: six cabinets on a plinth, facing the tower
    x0, x1 = -16.6, -15.8
    with zn('cabinets'):
        box('concrete_w', (x0 - 0.1, 11.4, A), (x1 + 0.1, 18.8, A + 0.12))
        box('steel_dark', (x0 - 0.15, 11.35, A + 2.12), (x1 + 0.35, 18.85, A + 2.17))
        for k in range(6):
            y = 11.5 + 1.2 * k
            box('gse_cab', (x0, y + 0.01, A + 0.12), (x1, y + 1.19, A + 2.12))
        collide((x0 - 0.1, 11.4, A), (x1 + 0.1, 18.8, A + 2.17))
    with zn('d70_cabinets'):
        names = ('MCC-1', 'MCC-2', 'UPS-A', 'UPS-B', 'PLC-GSE', 'COMMS')
        for k in range(6):
            y = 11.5 + 1.2 * k
            box('dark', (x1, y + 0.595, A + 0.2), (x1 + 0.004, y + 0.605, A + 2.05), skip='-x')
            for s in (-1, 1): box('steel_dark', (x1, y + 0.6 + s * 0.08 - 0.012, A + 1.05), (x1 + 0.035, y + 0.6 + s * 0.08 + 0.012, A + 1.25))
            for j in range(4): box('dark', (x1, y + 0.12, A + 0.3 + 0.05 * j), (x1 + 0.006, y + 0.5, A + 0.325 + 0.05 * j), skip='-x')
            plate(T(x1 + 0.014, y + 0.3, A + 1.8) @ FACE, 0.36, 0.1, 'white', [(names[k], 0.05, -0.02)])
            if k < 4:
                M = T(x1 + 0.006, y + 0.9, A + 1.6) @ FACE
                with xf(M): tri('g_p_yellow', ((-0.11, -0.09, 0.0), (0.11, -0.09, 0.0), (0.0, 0.1, 0.0)), [(0, 0, 1)] * 3)
                label('text', '!', 0.11, M @ T(0.0, -0.065, 0.0))
                plate(T(x1 + 0.014, y + 0.9, A + 1.42) @ FACE, 0.3, 0.07, 'g_p_yellow', [('DANGER 480 V', 0.032, -0.012)])
    # hydrants round the apron, each between two bollards
    with zn('hydrants'):
        for (x, y) in ((66.0, 22.0), (66.0, -24.0), (-66.0, 26.0), (-66.0, -22.0), (22.0, -66.0), (-22.0, -66.0), (-22.0, 66.0), (14.0, 66.0)):
            lathe('g_p_red', [(0.13, A), (0.13, A + 0.05), (0.085, A + 0.08), (0.085, A + 0.56), (0.105, A + 0.59), (0.105, A + 0.67), (0.06, A + 0.75), (0.0, A + 0.79)], 12, c=(x, y))
            tx, ty = (0.0, 1.0) if abs(x) > abs(y) else (1.0, 0.0)
            cyl('g_p_red', (x - 0.16 * tx, y - 0.16 * ty, A + 0.46), (x + 0.16 * tx, y + 0.16 * ty, A + 0.46), 0.05, 8)
            cyl('gse_steel', (x, y, A + 0.79), (x, y, A + 0.83), 0.025, 6)
            for s in (-1, 1): cyl('hazard', (x + s * 0.7 * tx, y + s * 0.7 * ty, A), (x + s * 0.7 * tx, y + s * 0.7 * ty, A + 0.9), 0.07, 10)
            collide((x - 0.15, y - 0.15, A), (x + 0.15, y + 0.15, A + 0.8))
    # the hold-down clamps' rams, behind each clamp on the table
    with zn('d140_clamps'):
        for k in range(20):
            with xf(RZ(TAU * k / 20)):
                cyl('gse_steel', (5.5, 0, MZ + 0.2), (6.2, 0, MZ + 0.2), 0.09, 8); cyl('fin', (5.2, 0, MZ + 0.2), (5.5, 0, MZ + 0.2), 0.04, 6, caps=False)
                box('hazard', (4.62, -0.22, MZ + 0.42), (5.5, 0.22, MZ + 0.43), skip='-z')


def build_pad_kit():
    build_slab()
    build_deflector()
    build_rack()          # (before the farm: the trenches end at the rack)
    tank_farm()
    build_small()


def write_site_col(path):
    with open(path, 'w') as f:
        f.write('# the launch site: what a walker bumps into - game space (x east, y up, z south), from the pad\'s centre (tools/rocket/pad_kit.py)\n')
        for lo, hi in COL:
            f.write('box %.3f %.3f %.3f %.3f %.3f %.3f\n' % (min(lo[0], hi[0]), min(lo[2], hi[2]), min(-lo[1], -hi[1]), max(lo[0], hi[0]), max(lo[2], hi[2]), max(-lo[1], -hi[1])))
        # (the place package launch_site since 2026-12-10: the colliders that were written in rocket.cpp - the apron, the
        #  mount's six legs, the table's ring of twelve, the tower, the four mast posts; MZ is the table's height)
        f.write('box -70 -2.5 -70 70 0.35 70\n')
        for k in range(6):
            a = 6.2831853 * (k + 0.5) / 6.0; x, z = 7.8 * math.cos(a), -7.8 * math.sin(a)
            f.write('box %.3f 0 %.3f %.3f %.3f %.3f\n' % (x - 1.6, z - 1.6, x + 1.6, 20.0 - 3.6, z + 1.6))
        for k in range(12):
            a = 6.2831853 * k / 12.0; x, z = 7.3 * math.cos(a), 7.3 * math.sin(a)
            f.write('box %.3f %.3f %.3f %.3f %.3f %.3f\n' % (x - 2.1, 20.0 - 3.6, z - 2.1, x + 2.1, 20.0, z + 2.1))
        f.write('box -5 0 -19.5 5 108.6 -9.5\n')
        for sx in (-1, 1):
            for sz in (-1, 1):
                f.write('box %d 0 %d %d 34 %d\n' % (sx * 63 - 1, sz * 63 - 1, sx * 63 + 1, sz * 63 + 1))
    print('SITE.COL', len(COL))
