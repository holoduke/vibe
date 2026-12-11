# The intro's lizard and its stone (story mode; second version 2026-12-11): run in Blender -
#   blender -b --python tools/story/make_lizard.py
# Writes assets/story/lizard/<part>.mesh (one file per moving part, each about its own joint) and stone.mesh,
# plus lizard.blend to look at. The parts are posed in code every frame (game/story_lizard.h, joints kept in step):
#   body          origin on the ground under the middle of the trunk; the trunk and the neck
#   head          origin at the neck joint; the head, the eyes, the brows, the lip line, nostrils, ears
#   tongue        origin at the snout's tip; forked, 2.4 cm out (the code scales it along its length to flick it)
#   tail1..tail5  origin at each segment's root (tail1 at the vent): five, so the tail can follow in a curve
#   leg_fl, leg_fr, leg_bl, leg_br   origin at the shoulder / hip: upper limb out to the side, the elbow / knee
#                 bent, the lower limb down to a hand / foot flat on the ground, five splayed toes with claws
# A sand lizard of about 28 cm: snout to vent 11.5 cm, the tail 17 cm; the trunk 3.6 cm across, 2.5 cm high, the
# belly half a centimetre off the ground. It looks along +Y (game -z: yaw 0 = forward).
# Game coordinates: x = X, y = Z, z = -Y (as every model here). Materials (rocket.cpp kMats):
#   l_skin   the scaled skin: NO texture - the scales, their relief and the mottled colour are worked out in the
#            shader from the uv (shaders/skin_finish.glsl, index -34): u = the way round the body (0 / 1 the belly's
#            middle, 0.5 the spine), v = metres along it (one v for trunk and tail: the pattern runs on across joints)
#   l_eye    the eye (-35): glossy; its uv.y is the cosine from the eye's axis (pupil, golden iris, dark rim)
#   l_claw, l_mouth, l_tongue, l_stone (-36: the stone's surface, worked out from its place in the world)
import bpy, math, os, random
from mathutils import Vector

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'assets', 'story', 'lizard')
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi
G = {}

# ---- the joints (Blender coordinates, metres). Keep in step with game/story_lizard.h liz::
NECK = Vector((0.0, 0.060, 0.0190))
SNOUT = Vector((0.0, 0.0905, 0.0172))
TAIL = [Vector((0.0, -0.026, 0.0118)), Vector((0.0, -0.058, 0.0082)), Vector((0.0, -0.092, 0.0060)),
        Vector((0.0, -0.126, 0.0047)), Vector((0.0, -0.160, 0.0038))]
TAIL_END = Vector((0.0, -0.198, 0.0030))
TAIL_R = [0.0108, 0.0076, 0.0054, 0.0036, 0.0021, 0.0004]
LEG = {'fl': Vector((-0.0115, 0.040, 0.0140)), 'fr': Vector((0.0115, 0.040, 0.0140)),
       'bl': Vector((-0.0125, -0.016, 0.0120)), 'br': Vector((0.0125, -0.016, 0.0120))}


# ---- geometry helpers --------------------------------------------------------------------------------------------
def catmull(p0, p1, p2, p3, t):
    t2, t3 = t * t, t * t * t
    return 0.5 * ((2 * p1) + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t2 + (-p0 + 3 * p1 - 3 * p2 + p3) * t3)


def smooth_sections(S, step=0.0016):
    """Sections (centre Vector, hw, hh, flat) resampled every `step` metres along a Catmull-Rom through them:
    a smooth body, not a string of cones."""
    out = []
    n = len(S)
    for k in range(n - 1):
        a, b = S[k], S[k + 1]
        p0, p3 = S[max(k - 1, 0)], S[min(k + 2, n - 1)]
        m = max(1, int(math.ceil((b[0] - a[0]).length / step)))
        for i in range(m):
            t = i / m
            c = catmull(p0[0], a[0], b[0], p3[0], t)
            vals = [max(0.0, catmull(p0[j], a[j], b[j], p3[j], t)) for j in (1, 2, 3)]
            out.append((c, vals[0], vals[1], vals[2]))
    out.append(S[-1])
    return out


def loft(g, sections, ring=28, ref=None, v0=None, origin=Vector((0, 0, 0)), cap0=True, cap1=True, smooth=True):
    """A tube through cross-sections (centre, half-width, half-height, flat belly 0..1). The ring is an ellipse whose
    lower half is pressed flat by `flat`. Vertex normals from the surface itself; uv: u = the way round (0 / 1 at
    the bottom's middle, 0.5 on top), v = metres along (from v0, or -Y: the trunk and tail share one v)."""
    S = smooth_sections(sections) if smooth else sections
    n = len(S)
    rings, frames = [], []
    for k, (c, hw, hh, flat) in enumerate(S):
        nxt = S[min(k + 1, n - 1)][0]; prv = S[max(k - 1, 0)][0]
        ax = nxt - prv
        ax = ax.normalized() if ax.length > 1e-9 else Vector((0, 1, 0))
        r = ref if ref is not None else Vector((0, 0, 1))
        if abs(ax.dot(r)) > 0.92: r = Vector((0, 1, 0)) if abs(ax.y) < 0.9 else Vector((1, 0, 0))
        side = ax.cross(r).normalized()
        up = side.cross(ax).normalized()
        pts = []
        for i in range(ring + 1):
            a = -0.5 * math.pi + TAU * i / ring
            ca, sa = math.cos(a), math.sin(a)
            z = sa * hh
            if sa < 0: z *= (1.0 - 0.55 * flat)
            pts.append(c + side * (ca * hw) + up * z)
        rings.append(pts); frames.append((c, ax))
    # v along
    vs = []
    acc = 0.0
    for k in range(n):
        if k: acc += (S[k][0] - S[k - 1][0]).length
        vs.append((-S[k][0].y) if v0 is None else v0 + acc)
    # normals: across x along, outward
    N = []
    for k in range(n):
        row = []
        for i in range(ring + 1):
            ii = i % ring
            pa = rings[k][(ii + 1) % ring]; pb = rings[k][(ii - 1) % ring]
            qa = rings[min(k + 1, n - 1)][ii]; qb = rings[max(k - 1, 0)][ii]
            nn = (pa - pb).cross(qa - qb)
            c, ax = frames[k]
            if nn.length < 1e-12 or (S[k][1] < 2e-5):
                nn = ax * (1.0 if k == n - 1 else -1.0)
            nn.normalize()
            if nn.dot(rings[k][ii] - c) < 0 and S[k][1] >= 2e-5: nn = -nn
            row.append(nn)
        N.append(row)
    for k in range(n - 1):
        for i in range(ring):
            q = [(k, i), (k, i + 1), (k + 1, i + 1), (k + 1, i)]
            P = [rings[a][b] - origin for a, b in q]
            NN = [N[a][b] for a, b in q]
            UV = [(b / ring, vs[a]) for a, b in q]
            put(g, (P[0], P[1], P[2]), (NN[0], NN[1], NN[2]), (UV[0], UV[1], UV[2]))
            put(g, (P[0], P[2], P[3]), (NN[0], NN[2], NN[3]), (UV[0], UV[2], UV[3]))
    for end, k in ((cap0, 0), (cap1, n - 1)):
        if not end or S[k][1] < 2e-5: continue
        c, ax = frames[k]
        d = ax * (-1.0 if k == 0 else 1.0)
        tip = c + d * 0.6 * min(S[k][1], S[k][2]) - origin
        for i in range(ring):
            P = [rings[k][i] - origin, rings[k][i + 1] - origin, tip]
            NN = [N[k][i], N[k][i + 1], d]
            UV = [(i / ring, vs[k]), ((i + 1) / ring, vs[k]), (0.5, vs[k])]
            if k == 0: P.reverse(); NN.reverse(); UV.reverse()
            put(g, P, NN, UV)


def put(g, P, N, UV):
    a, b, c = P
    fn = (b - a).cross(c - a)
    if fn.length < 1e-14: return
    # (wind the triangle so its face looks the way its normals do)
    if fn.dot(N[0] + N[1] + N[2]) < 0:
        P = (P[0], P[2], P[1]); N = (N[0], N[2], N[1]); UV = (UV[0], UV[2], UV[1])
    G.setdefault(g, []).extend([(Vector(P[j]), Vector(N[j]).normalized(), UV[j]) for j in range(3)])


def ellipsoid(g, c, r, seg=16, axis_uv=None, origin=Vector((0, 0, 0)), squash=None):
    """An ellipsoid (radii r = (x, y, z)). uv: u round, v = the cosine from axis_uv (an eye), or metres up."""
    rows = seg // 2
    P, Nn, UV = [], [], []
    for j in range(rows + 1):
        th = math.pi * j / rows
        row, nrow, uvr = [], [], []
        for i in range(seg + 1):
            ph = TAU * i / seg
            d = Vector((math.sin(th) * math.cos(ph), math.sin(th) * math.sin(ph), math.cos(th)))
            p = Vector((d.x * r[0], d.y * r[1], d.z * r[2]))
            if squash: p = squash(p)
            nrm = Vector((d.x / r[0], d.y / r[1], d.z / r[2])).normalized()
            row.append(c + p - origin); nrow.append(nrm)
            uvr.append((i / seg, d.dot(axis_uv) if axis_uv is not None else 0.5 + 0.5 * d.z))
        P.append(row); Nn.append(nrow); UV.append(uvr)
    for j in range(rows):
        for i in range(seg):
            q = [(j, i), (j, i + 1), (j + 1, i + 1), (j + 1, i)]
            for t3 in ((q[0], q[1], q[2]), (q[0], q[2], q[3])):
                put(g, [P[a][b] for a, b in t3], [Nn[a][b] for a, b in t3], [UV[a][b] for a, b in t3])


def limb(g, pts, radii, ring=14, ref=None, v0=1.0, origin=Vector((0, 0, 0)), flat=0.0):
    secs = [(Vector(p), r, r, flat) for p, r in zip(pts, radii)]
    loft(g, secs, ring, ref=ref, v0=v0, origin=origin)


def write(name):
    with open(os.path.join(OUT, name), 'w', newline='\n') as f:
        for g, v in G.items():
            f.write('mesh %s %d\n' % (g, len(v) // 3))
            for p, n, uv in v:
                f.write('%.5f %.5f %.5f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
    n = sum(len(v) for v in G.values()) // 3
    print('%-14s %6d triangles' % (name, n))
    return n


def to_blend(col_name, off):
    col = bpy.data.collections.new(col_name); bpy.context.scene.collection.children.link(col)
    for g, v in G.items():
        me = bpy.data.meshes.new(col_name + '_' + g)
        me.from_pydata([tuple(p + off) for p, _, _ in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)]); me.update()
        col.objects.link(bpy.data.objects.new(col_name + '_' + g, me))


def part(name, build, off):
    G.clear(); build(); write(name + '.mesh'); to_blend(name, off)


# ---- the parts ---------------------------------------------------------------------------------------------------
def body():
    # the neck's root (inside the head) to the vent (inside tail1): thick neck, broad belly, the hips narrowing
    S = []
    for y, z, hw, hh, fl in ((0.068, 0.0200, 0.0080, 0.0076, 0.3), (0.060, 0.0192, 0.0104, 0.0094, 0.4),
                             (0.051, 0.0180, 0.0122, 0.0102, 0.5), (0.040, 0.0164, 0.0148, 0.0110, 0.6),
                             (0.024, 0.0150, 0.0172, 0.0118, 0.7), (0.007, 0.0145, 0.0182, 0.0120, 0.75),
                             (-0.008, 0.0141, 0.0174, 0.0116, 0.75), (-0.018, 0.0134, 0.0150, 0.0106, 0.65),
                             (-0.026, 0.0122, 0.0118, 0.0095, 0.5), (-0.032, 0.0114, 0.0102, 0.0088, 0.4)):
        S.append((Vector((0.0, y, z)), hw, hh, fl))
    loft('l_skin', S, 36)


def head():
    o = NECK
    S = []
    for y, z, hw, hh, fl in ((0.050, 0.0186, 0.0098, 0.0090, 0.3), (0.058, 0.0192, 0.0108, 0.0092, 0.35),
                             (0.065, 0.0196, 0.0106, 0.0088, 0.35), (0.071, 0.0197, 0.0094, 0.0078, 0.3),
                             (0.077, 0.0193, 0.0080, 0.0066, 0.25), (0.083, 0.0185, 0.0064, 0.0052, 0.2),
                             (0.087, 0.0179, 0.0049, 0.0040, 0.1), (0.0897, 0.0174, 0.0030, 0.0026, 0.0),
                             (0.0909, 0.0172, 0.0003, 0.0003, 0.0)):
        S.append((Vector((0.0, y, z)), hw, hh, fl))
    loft('l_skin', S, 32, origin=o)
    for sx in (-1, 1):
        # the eye: a glossy bead standing out of the head's side, in a scaly lid; a brow ridge over it
        ec = Vector((sx * 0.0069, 0.0728, 0.0222))
        axis = Vector((sx * 0.92, 0.18, 0.34)).normalized()
        ellipsoid('l_skin', ec - axis * 0.0006, (0.0029, 0.0031, 0.0026), 16, origin=o)
        ellipsoid('l_eye', ec + axis * 0.0007, (0.0022, 0.0022, 0.0022), 18, axis_uv=axis, origin=o)
        limb('l_skin', [Vector((sx * 0.0054, 0.0690, 0.0240)), Vector((sx * 0.0062, 0.0730, 0.0247)), Vector((sx * 0.0052, 0.0775, 0.0238))],
             [0.0007, 0.0009, 0.0006], 10, v0=0.3, origin=o)
        # the lip line: a thin dark seam from the corner of the mouth to the snout
        lip = []
        for k in range(9):
            y = 0.064 + (0.0898 - 0.064) * k / 8.0
            # (on the head's side at a third of its height below the middle - read off the sections above)
            hw = 0.0106 - (0.0106 - 0.0021) * ((y - 0.064) / 0.0258) ** 1.6
            lip.append(Vector((sx * hw * 0.97, y, 0.0168 - 0.0006 * k / 8.0)))
        limb('l_mouth', lip, [0.00032] * 8 + [0.00016], 6, v0=0.5, origin=o)
        ellipsoid('l_mouth', Vector((sx * 0.0019, 0.0880, 0.0196)), (0.0005, 0.0006, 0.0004), 8, origin=o)       # nostril
        ellipsoid('l_mouth', Vector((sx * 0.0100, 0.0605, 0.0200)), (0.0010, 0.0013, 0.0015), 8, origin=o)       # the ear opening


def tongue():
    o = SNOUT
    S = [(Vector((0, 0.0875, 0.0168)), 0.0010, 0.0005, 0.0), (Vector((0, 0.100, 0.0168)), 0.0009, 0.0004, 0.0),
         (Vector((0, 0.108, 0.0168)), 0.0007, 0.0004, 0.0)]
    loft('l_tongue', S, 8, origin=o, v0=0.0, smooth=False)
    for sx in (-1, 1):
        loft('l_tongue', [(Vector((0, 0.108, 0.0168)), 0.0005, 0.0003, 0.0), (Vector((sx * 0.0016, 0.1135, 0.0169)), 0.0002, 0.0002, 0.0)],
             6, origin=o, v0=0.0, smooth=False)


def tail_seg(k):
    a = TAIL[k]; b = TAIL[k + 1] if k + 1 < len(TAIL) else TAIL_END
    S = []
    for i in range(7):
        t = i / 6
        c = a + (b - a) * t
        rr = TAIL_R[k] + (TAIL_R[k + 1] - TAIL_R[k]) * t
        S.append((c, rr, rr * 0.86, 0.3))
    if k + 1 < len(TAIL):         # (overlap the next segment's root a little: no gap when it bends)
        S.append((b + (b - a).normalized() * 0.0035, TAIL_R[k + 1] * 0.97, TAIL_R[k + 1] * 0.83, 0.3))
    loft('l_skin', S, 24 if k < 2 else 18, origin=a, cap1=(k + 1 == len(TAIL)), smooth=False)


def leg(key):
    o = LEG[key]
    sx = -1.0 if key[1] == 'l' else 1.0
    front = key[0] == 'f'
    out = Vector((sx, 0, 0))
    if front:
        elbow = o + Vector((sx * 0.0135, -0.0040, -0.0010))
        wrist = elbow + Vector((sx * 0.0030, 0.0060, -0.0098))
        r_up, r_el, r_wr = 0.0044, 0.0031, 0.0022
        toes = ((-25, 0.0028), (0, 0.0042), (25, 0.0052), (50, 0.0048), (82, 0.0032))
        toe_r = 0.00095
    else:
        elbow = o + Vector((sx * 0.0160, 0.0055, 0.0006))           # (the knee)
        wrist = elbow + Vector((sx * 0.0045, -0.0105, -0.0100))     # (the ankle)
        r_up, r_el, r_wr = 0.0060, 0.0039, 0.0025
        toes = ((-12, 0.0034), (12, 0.0055), (36, 0.0075), (58, 0.0098), (118, 0.0046))
        toe_r = 0.00105
    # the shoulder / hip: a round root sunk into the trunk; the upper limb out, the lower limb down
    ellipsoid('l_skin', o + out * 0.001, (r_up * 1.15, r_up * 1.25, r_up * 1.05), 14, origin=o)
    mid = (o + elbow) * 0.5 + Vector((0, 0, 0.0012))
    limb('l_skin', [o, mid, elbow], [r_up, (r_up + r_el) * 0.5 * 1.05, r_el], 16, ref=Vector((0, 0, 1)), v0=1.0, origin=o)
    ellipsoid('l_skin', elbow, (r_el, r_el, r_el), 12, origin=o)
    mid2 = (elbow + wrist) * 0.5 + out * 0.0006
    limb('l_skin', [elbow, mid2, wrist], [r_el * 0.96, (r_el + r_wr) * 0.5, r_wr], 14, ref=out, v0=1.1, origin=o)
    # the hand / foot: a flat pad on the ground
    pad = wrist + Vector((sx * 0.0012, 0.0018 if front else -0.0005, -0.0012))
    pad.z = max(pad.z, 0.0017)
    ellipsoid('l_skin', pad, (r_wr * 1.25, r_wr * 1.35, r_wr * 0.62), 12, origin=o)
    for ang, ln in toes:
        a = math.radians(ang)
        d = Vector((sx * math.sin(a), math.cos(a), 0.0)).normalized()
        base = pad + d * r_wr * 0.8
        knuckle = base + d * ln * 0.55 + Vector((0, 0, 0.0007))
        tip = base + d * ln
        tip.z = 0.0007
        limb('l_skin', [base, knuckle, tip], [toe_r, toe_r * 0.80, toe_r * 0.52], 8, v0=1.3, origin=o)
        claw = tip + d * 0.0011 + Vector((0, 0, -0.0002))
        limb('l_claw', [tip - d * 0.0002, claw], [toe_r * 0.45, 0.00008], 6, v0=1.4, origin=o)


def stone():
    """A field stone worn round: about 48 x 38 cm, its top 10.5 cm over the ground and a little flatter where the
    lizard lies; lumps and facets of its own, its foot sunk a few cm into the ground. Origin on the ground under its
    middle. Surface: material l_stone (-36), worked out in the shader from the place in the world."""
    rnd = random.Random(11)
    seg, rows = 96, 48
    lumps = [(Vector((rnd.uniform(-1, 1), rnd.uniform(-1, 1), rnd.uniform(-0.3, 1))).normalized(), rnd.uniform(0.04, 0.09), rnd.uniform(2.0, 3.6)) for _ in range(9)]
    facets = [(Vector((rnd.uniform(-1, 1), rnd.uniform(-1, 1), rnd.uniform(-0.2, 1))).normalized(), rnd.uniform(0.80, 0.93)) for _ in range(7)]

    def shape(d):
        # a superellipsoid a little boxy, lumped, the planes of old breaks taking off its rounder bulges
        r = 1.0
        for ld, amp, sharp in lumps: r += amp * max(0.0, d.dot(ld)) ** sharp
        r += 0.018 * math.sin(d.x * 9.0 + 1.3) * math.sin(d.y * 7.0 + 0.4) * math.cos(d.z * 6.0)
        p = Vector((d.x * 0.235, d.y * 0.185, d.z * 0.135)) * r
        for fd, k in facets:
            # (a soft plane: the stone's own breaks, worn round at their edges)
            s = p.dot(fd) - k * 0.20
            if s > 0: p -= fd * s * 0.75
        if p.z > 0: p.z *= 0.78 + 0.22 * min(1.0, (p.x * p.x / 0.035 + p.y * p.y / 0.025))      # (a flatter top)
        return p + Vector((0, 0, -0.025))                                                        # (sunk into the ground)

    P = []
    for j in range(rows + 1):
        th = math.pi * j / rows
        row = []
        for i in range(seg + 1):
            ph = TAU * i / seg
            d = Vector((math.sin(th) * math.cos(ph), math.sin(th) * math.sin(ph), math.cos(th)))
            row.append(shape(d))
        P.append(row)
    for j in range(rows):
        for i in range(seg):
            for tri_ in (((j, i), (j + 1, i), (j + 1, i + 1)), ((j, i), (j + 1, i + 1), (j, i + 1))):
                pts = [P[a][b] for a, b in tri_]
                if max(p.z for p in pts) < -0.02: continue          # (under the ground: never seen)
                nn = []
                for a, b in tri_:
                    aa, bb = min(max(a, 1), rows - 1), b % seg
                    du = P[aa][(bb + 1) % seg] - P[aa][(bb - 1) % seg]
                    dv = P[min(a + 1, rows)][bb] - P[max(a - 1, 0)][bb]
                    n = du.cross(dv)
                    if a == 0: n = Vector((0, 0, 1))
                    if n.length < 1e-12: n = P[a][b].normalized()
                    n.normalize()
                    if n.dot(P[a][b] - Vector((0, 0, -0.025))) < 0: n = -n
                    nn.append(n)
                put('l_stone', pts, nn, [(p.x, p.y) for p in pts])


# ---- write -------------------------------------------------------------------------------------------------------
for ob in list(bpy.data.objects): bpy.data.objects.remove(ob)
for f in os.listdir(OUT):          # (the first version's three tail parts: gone)
    if f.endswith('.mesh'): os.remove(os.path.join(OUT, f))

part('body', body, Vector((0, 0, 0)))
part('head', head, NECK)
part('tongue', tongue, SNOUT)
for k in range(len(TAIL)):
    part('tail%d' % (k + 1), lambda k=k: tail_seg(k), TAIL[k])
for key in ('fl', 'fr', 'bl', 'br'):
    part('leg_' + key, lambda key=key: leg(key), LEG[key])
part('stone', stone, Vector((0.3, 0, 0)))
if os.environ.get('LIZ_BLEND'):
    bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'lizard.blend'))
