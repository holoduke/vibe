# KESTREL COURT, OUTSIDE ITS PLOT (2026-12-10, agent "mallroad") - read by make_mall.py into its own namespace (exec), so
# it uses that script's frame (X, Y, Z up from the terrace; game x = -X, z = Y), its levels, sets and writers.
#
# What stands and is painted ALONG THE CENTRE'S TWO ROADS (assets/places/mall/mall.roads: `mall/main` off the coast
# road, `mall/east` off the south highway - asphalt, lines and give-way dashes are the ground's, drawn by the road
# system): kerbed pavements raised 12 cm with dropped kerbs, zebra crossings, stop lines and arrows, the splitter
# island with the entrance sign before the main gate, street lamps, direction signs, trees on the verges - and the
# places for signal heads, stop lines and crossings as `mark` lines of the sidecar for whoever stands lights there.
#
# THE ROADS ARE NOT COPIED HERE. The script asks the game's own road builder for them: `vibe_roadbake --print` (every
# road's centre line as built) and `vibe_roadbake --at <file>` (the ground's height, roads and places' shapes
# included, at the points this model stands on). So a road moved in mall.roads moves everything here with it: run
# vibe_roadbake's build first, then this script. The exe: $VIBE_ROADBAKE, else the newest build*/vibe_roadbake.exe.
import glob as _glob, subprocess as _sp, tempfile as _tf

ORG = (1350.0, 70.5, 1685.0)                 # the plot's origin in the world (mall.places `at`)
BUS_AT = (1036.0, 1582.2)                    # the bus's place on the coast road (mall.roads `busstop coast`)
GATE_X = 60.0                                # the main gate on the north edge (this frame's X; the world's x 1290)
GATE_E_Y = -9.9                              # the east gate on the east edge (the world's z 1675.1)
WALK = (51.58, 54.14)                        # the marked walkway from the main gate's pavement to the plaza: one column of bays (HALF[1], bay 18)
PAVE_H, PAVE_W = 0.12, 2.4                   # a pavement: that high over the road's edge, that wide
LIFT = 0.025                                 # paint on the ground's asphalt lies this far over it
KERB_IN = 0.35                               # a pavement's kerb stands this far INSIDE the road's nominal edge (2026-12-10, agent "mall3": the ground's
                                             # asphalt ends in a strip of edge dust short of its width - with the kerb 20 cm outside it, a strip of verge lay between)
REFUGE_HALF = 0.6                            # the bus stop's refuge island: its half width

_NET = {}; _GH = {}; _WANT = []
NOG = []                                     # rectangles of no grass beyond the plot's own (this frame: x0, y0, x1, y1)


def _exe():
    e = os.environ.get('VIBE_ROADBAKE')
    if e: return e
    c = sorted(_glob.glob(os.path.join(ROOT, 'build*', 'vibe_roadbake.exe')), key=os.path.getmtime)
    if not c: raise SystemExit('mall_roads.py: no vibe_roadbake.exe (build it: bld.sh <name> --all; or set VIBE_ROADBAKE)')
    return c[-1]


def roads_read():
    out = _sp.run([_exe(), '--print'], cwd=ROOT, capture_output=True, text=True).stdout
    cur = None
    for ln in out.splitlines():
        t = ln.split()
        if not t: continue
        if t[0] == 'road': cur = _NET.setdefault(t[1], [])
        elif t[0] == 'junction': cur = None
        elif cur is not None and len(t) == 4: cur.append((float(t[0]), float(t[2])))
    for r in ('mall/main', 'mall/east'):
        if len(_NET.get(r, ())) < 4: raise SystemExit('mall_roads.py: the road builder made no ' + r)


def heights_read():
    """Asks for every height the dry pass wanted."""
    want = sorted(set(_WANT)); _WANT.clear()
    if not want: return
    with _tf.NamedTemporaryFile('w', suffix='.txt', delete=False) as f:
        for (x, z) in want: f.write('%.2f %.2f\n' % (x, z))
        name = f.name
    out = _sp.run([_exe(), '--at', name], cwd=ROOT, capture_output=True, text=True).stdout
    os.remove(name)
    rows = [ln.split() for ln in out.splitlines() if len(ln.split()) == 4]
    if len(rows) != len(want): raise SystemExit('mall_roads.py: asked %d heights, got %d' % (len(want), len(rows)))
    for k, t in zip(want, rows): _GH[k] = float(t[3])


def gh(wx, wz):
    """The ground (with its roads) at a point of the world, in this frame's Z."""
    k = (round(wx, 2), round(wz, 2))
    v = _GH.get(k)
    if v is None: _WANT.append(k); return 0.0
    return v - ORG[1]


def S(wx, wz, z=None): return (ORG[0] - wx, wz - ORG[2], gh(wx, wz) if z is None else z)      # the world -> this frame
def Wd(X, Y): return (ORG[0] - X, ORG[2] + Y)


class Road:
    """A road's centre line, by metres from its first point. R: the right of the way it runs (the side one drives IN on)."""
    def __init__(self, rid, box=None):
        self.p = [q for q in _NET[rid] if box is None or (box[0] < q[0] < box[2] and box[1] < q[1] < box[3])]; self.s = [0.0]
        for a, b in zip(self.p, self.p[1:]): self.s.append(self.s[-1] + math.hypot(b[0] - a[0], b[1] - a[1]))
        self.len = self.s[-1]

    def project(self, x, z):
        """The metres along it of its point nearest (x, z), and how far right of it that lies."""
        best = (1e30, 0.0, 0.0)
        for i in range(len(self.p) - 1):
            a, b = self.p[i], self.p[i + 1]
            d = self.s[i + 1] - self.s[i]
            tx, tz = (b[0] - a[0]) / d, (b[1] - a[1]) / d
            t = min(max((x - a[0]) * tx + (z - a[1]) * tz, 0.0), d)
            ox, oz = x - a[0] - tx * t, z - a[1] - tz * t
            q = ox * ox + oz * oz
            if q < best[0]: best = (q, self.s[i] + t, -ox * tz + oz * tx)
        return best[1], best[2]

    def _pos(self, s):
        s = min(max(s, 0.0), self.len)
        i = 0
        while i + 2 < len(self.s) and self.s[i + 1] < s: i += 1
        a, b = self.p[i], self.p[i + 1]
        t = (s - self.s[i]) / max(self.s[i + 1] - self.s[i], 1e-6)
        return (a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t)

    def at(self, s, off=0.0):
        """The point `off` metres to the right of the centre line at s, and the way the road runs there (the tangent
        across 3 m, so that an offset line has no teeth at the line's joints)."""
        s = min(max(s, 0.0), self.len)
        (x, z), a, b = self._pos(s), self._pos(max(s - 1.5, 0.0)), self._pos(min(s + 1.5, self.len))
        n = max(math.hypot(b[0] - a[0], b[1] - a[1]), 1e-6)
        tx, tz = (b[0] - a[0]) / n, (b[1] - a[1]) / n
        return (x - tz * off, z + tx * off), (tx, tz)


def face_to(g, a, b, c, d, toward):
    """A quad whose front looks the way `toward` points."""
    n = (Vector(b) - Vector(a)).cross(Vector(c) - Vector(a))
    if n.dot(Vector(toward)) >= 0: quad(g, a, b, c, d)
    else: quad(g, d, c, b, a)


def cell(X, Y, z0, z1, h=0.5):
    collide((X - h, Y - h, z0), (X + h, Y + h, z1))


def pavement(road, s0, s1, side, d0, drops=(), ramp_end=False, width=PAVE_W, lamps=(), cells=(1, (0.27, 0.77), 0.62), nograss=False):
    """A kerbed pavement beside a road from s0 to s1 (metres along it), on its right (side 1) or left (-1), its kerb d0 from
    the centre line. drops: stretches (sa, sb) where the kerb is dropped (a crossing). ramp_end: it runs down to the
    paving at s1 (the plot's edge). d0 may be a function of s (round a mouth's corner, behind a lay-by). cells: its boxes
    for who walks on it - one every that many metres, at those shares of its width, that large."""
    d0f = d0 if callable(d0) else (lambda s: d0)
    n = max(2, int(round((s1 - s0) / 1.0)))
    st = []
    for i in range(n + 1):
        s = s0 + (s1 - s0) * i / n
        d = d0f(s)
        (ix, iz), (tx, tz) = road.at(s, side * d)
        (ox, oz), _ = road.at(s, side * (d + width))
        (kx, kz), _ = road.at(s, side * (d + 0.15))
        lift = 1.0
        for (sa, sb) in drops: lift = min(lift, min(max((sa - s) / 1.2, (s - sb) / 1.2, 0.0), 1.0))
        if ramp_end: lift = min(lift, min(max((s1 - 0.3 - s) / 1.5, 0.0), 1.0))
        g0 = gh(ix, iz)
        top = g0 + 0.015 + PAVE_H * lift
        to = min(max(gh(ox, oz), g0 - 0.25), g0 + 0.25) + 0.015 + PAVE_H * lift      # (it lies on the ground across too: a verge falls away, a cutting's foot rises)
        st.append((S(ix, iz, top), S(kx, kz, top), S(ox, oz, to), S(ix, iz, g0 - 0.3), S(ox, oz, to - 0.8), s, lift))
    up = (0, 0, 1)
    with upto(1):
        for a, b in zip(st, st[1:]):
            out = Vector(a[2]) - Vector(a[0]); out.z = 0
            face_to('kerb', a[0], b[0], b[1], a[1], up); face_to('paver', a[1], b[1], b[2], a[2], up)
            face_to('kerb', a[3], b[3], b[0], a[0], -out)
            face_to('kerb', a[4], b[4], b[2], a[2], out)
        for e, back in ((st[0], st[1]), (st[-1], st[-2])):
            face_to('kerb', e[3], e[4], e[2], e[0], Vector(e[0]) - Vector(back[0]))
    for a, b in list(zip(st, st[1:]))[::cells[0]]:        # walked on: boxes
        for f in cells[1]:
            c = (Vector(a[0]) + Vector(b[0])) * 0.5 * (1 - f) + (Vector(a[2]) + Vector(b[2])) * 0.5 * f
            cell(c.x, c.y, c.z - 0.8, c.z, cells[2])
            if nograss: rec(NOG, c.x - cells[2] - 0.3, c.y - cells[2] - 0.3, c.x + cells[2] + 0.3, c.y + cells[2] + 0.3)      # (beyond a road's verge the grass is the land's: none through the pavers)
    with part('p'):
        for (sa, sb) in drops:                           # a tactile strip at a dropped kerb
            dm = d0f(0.5 * (sa + sb))
            (ax, az), _ = road.at(sa, side * (dm + 0.2)); (bx, bz), _ = road.at(sb, side * (dm + 0.2))
            (cx, cz), _ = road.at(sb, side * (dm + 0.6)); (dx, dz), _ = road.at(sa, side * (dm + 0.6))
            z = gh(*road.at(0.5 * (sa + sb), side * dm)[0]) + 0.03
            face_to('line_y@60', S(ax, az, z), S(bx, bz, z), S(cx, cz, z), S(dx, dz, z), up)
    for s in lamps:
        (lx, lz), (tx, tz) = road.at(s, side * (d0f(s) + width - 0.35))
        street_lamp(lx, lz, (side * tz, -side * tx))


def paint(g, road, sa, sb, oa, ob, step=1.0):
    """A patch of paint on the ground's asphalt: from sa to sb along the road, oa to ob across, laid on the ground."""
    ns, no = max(1, int(math.ceil(abs(sb - sa) / step))), max(1, int(math.ceil(abs(ob - oa) / step)))
    def P(i, j):
        (x, z), _ = road.at(sa + (sb - sa) * i / ns, oa + (ob - oa) * j / no)
        return S(x, z, gh(x, z) + LIFT)
    for i in range(ns):
        for j in range(no): face_to(g, P(i, j), P(i + 1, j), P(i + 1, j + 1), P(i, j + 1), (0, 0, 1))


def zebra(road, sa, sb, oa, ob):
    """A zebra crossing across a road between the offsets oa and ob: bars along the traffic's way, 50 cm of every metre."""
    with part('p'):
        o = oa + 0.25
        while o + 0.5 <= ob: paint('line@150', road, sa, sb, o, o + 0.5); o += 1.0


def arrow(road, s, off, way):
    """A straight arrow on a lane, pointing the way the traffic goes (way 1: along the road's metres)."""
    with part('p'):
        paint('line@110', road, s, s + way * 2.2, off - 0.09, off + 0.09)
        (ax, az), _ = road.at(s + way * 3.6, off); (bx, bz), _ = road.at(s + way * 2.2, off - 0.45); (cx, cz), _ = road.at(s + way * 2.2, off + 0.45)
        a, b, c = S(ax, az, gh(ax, az) + LIFT), S(bx, bz, gh(bx, bz) + LIFT), S(cx, cz, gh(cx, cz) + LIFT)
        if (Vector(b) - Vector(a)).cross(Vector(c) - Vector(a)).z < 0: b, c = c, b
        tri('line@110', a, b, c)


def street_lamp(wx, wz, to_road, h=7.0):
    """A street lamp at a point of the world, its arm toward the road (a unit vector, the world's x and z)."""
    X, Y, Z = S(wx, wz)
    ax, ay = -to_road[0], to_road[1]
    with part('p'):
        cyl('metal_d@260', (X, Y, Z), (X, Y, Z + h), 0.08, 8, True, 0.055)
        cyl('metal_d@260', (X, Y, Z + h - 0.05), (X + ax * 1.6, Y + ay * 1.6, Z + h + 0.12), 0.04, 6)
        box('metal_d@260', (X + ax * 1.6 - 0.3, Y + ay * 1.6 - 0.3, Z + h + 0.02), (X + ax * 1.6 + 0.3, Y + ay * 1.6 + 0.3, Z + h + 0.14), bottom=True)
    with upto(1): fD('lamp', X + ax * 1.6 - 0.24, Y + ay * 1.6 - 0.24, X + ax * 1.6 + 0.24, Y + ay * 1.6 + 0.24, Z + h + 0.015)
    collide((X - 0.1, Y - 0.1, Z), (X + 0.1, Y + 0.1, Z + h))
    light_out(X + ax * 1.6, Y + ay * 1.6, Z + h - 0.5)


def direction_sign(wx, wz, face, lines):
    """A board on two posts: white letters on blue, the centre's MARK at its left (2026-12-10, agent "brand": a lit tile of
    the brand atlas; the board 1 m longer for it). face: the way it looks in this frame ('E' = the world's west ...)."""
    X, Y, Z = S(wx, wz)
    along_x = face in ('S', 'N')
    nx, ny = FACE_N[face]
    rx, ry = -ny, nx                                     # (its right, seen from its front)
    with upto(1):
        for k in (-1.3, 1.3):
            px, py = (X + k, Y) if along_x else (X, Y + k)
            cyl('steel', (px, py, Z), (px, py, Z + 3.9), 0.06, 8)
            collide((px - 0.07, py - 0.07, Z), (px + 0.07, py + 0.07, Z + 3.9))
        if along_x: box('panel_b', (X - 2.2, Y - 0.04, Z + 2.2), (X + 2.2, Y + 0.04, Z + 3.9), bottom=True)
        else: box('panel_b', (X - 0.04, Y - 2.2, Z + 2.2), (X + 0.04, Y + 2.2, Z + 3.9), bottom=True)
        brand_face('brand', X - rx * 1.5, Y - ry * 1.5, Z + 2.47, 1.16, face, MB.MARK['kestrel_court'], 0.045)
    d = (nx * 0.05 + rx * 0.62, ny * 0.05 + ry * 0.62)
    for i, (body, size) in enumerate(lines):
        text('sign_w', body, size, (X + d[0], Y + d[1], Z + 3.35 - i * 0.62), face, 0.0, 0.8)


def mark(kind, wx, wz, yaw, *more):
    """A place for somebody else's furniture (signal heads; where a stop line or a crossing is): the plot's frame, the
    game's axes and yaw (forward = (sin, ., -cos))."""
    rec(TXT, 'mark %s %.2f %.2f %.2f %.4f%s' % (kind, wx - ORG[0], gh(wx, wz), wz - ORG[2], yaw, ''.join(' ' + str(m) for m in more)))


def yaw_of(tx, tz): return math.atan2(tx, -tz)


def junction_set(road, name, k_half, pave_r, pave_l, drops_at, stop_s, lamps_r=(), lamps_l=(), d0_r=None, refuge=False):
    """What every entrance has: pavements, a zebra by the public road, the stop line of the way out with its arrow, an
    arrow on the way in - and the marks. k_half: the asphalt's half width. pave_r / pave_l: (s0, s1) of the pavement on the
    right / left, or None. drops_at: (sa, sb) of the zebra by the public road. refuge: an island in the road's middle
    either side of that zebra (2026-12-10, agent "mall4": a road of 11 m is two crossings, not one) - its first nose 3 m
    before the zebra (a turn in from the public road is over by then), its second 4 m beyond, past the stop line."""
    sa, sb = drops_at
    kerb = k_half - KERB_IN
    if pave_r: pavement(road, pave_r[0], pave_r[1], 1, d0_r or kerb, drops=(drops_at,) + pave_r[2:], ramp_end=pave_r[1] > road.len - 1.0, lamps=lamps_r)
    if pave_l: pavement(road, pave_l[0], pave_l[1], -1, kerb, drops=(drops_at,) + pave_l[2:], ramp_end=pave_l[1] > road.len - 1.0, lamps=lamps_l)
    zebra(road, sa, sb, -kerb + 0.1, kerb - 0.1)
    with part('p'): paint('line@150', road, stop_s, stop_s + 0.4, -kerb + 0.15, -(REFUGE_HALF + 0.2) if refuge else -0.15)      # the way OUT is the left half
    if refuge:
        rg = refuge_island(road, sa - 3.0, sa - 0.1, REFUGE_HALF, taper0=True)
        keep_right_post(rg[1][4])
        refuge_island(road, sb + 0.1, sb + 4.0, REFUGE_HALF)
        with part('p'): paint('line_y@60', road, sa + 0.1, sb - 0.1, -0.2, 0.2)      # the tactile strip in the gap
    arrow(road, stop_s + 9.0, -0.5 * k_half, -1); arrow(road, stop_s + 9.0, 0.5 * k_half, 1)
    # the marks: the stop line of the way out and a pole at its kerb; the zebra; a pole each side of the zebra
    # (a signal's yaw: THE WAY THE TRAFFIC IT CONTROLS DRIVES - 2026-12-10, agent "mall3": the way out's was the way in)
    (px, pz), (tx, tz) = road.at(stop_s, -0.5 * k_half)
    mark('stopline', px, pz, yaw_of(-tx, -tz), '%.2f' % (k_half - 0.4), name)
    (qx, qz), _ = road.at(stop_s + 0.3, -(k_half + 0.9))
    mark('signal', qx, qz, yaw_of(-tx, -tz), name + ':out')
    (cx, cz), _ = road.at(0.5 * (sa + sb), 0.0)
    mark('crossing', cx, cz, yaw_of(-tz, tx), '%.2f' % (2.0 * k_half), '%.2f' % (sb - sa), name, *(('refuge',) if refuge else ()))
    for sd in (-1, 1):
        (wx, wz), _ = road.at(sa - 0.5, sd * (k_half + 0.9))
        mark('signal', wx, wz, yaw_of(sd * tz, -sd * tx), name + ':walk')


def roads_outside():
    main, east = Road('mall/main'), Road('mall/east')
    # ---- THE MAIN ENTRANCE (off the coast road; in on the west half, out on the east half)
    L = main.len
    zg = (L - 5.6, L - 2.4)                              # the zebra before the gate, on the level stretch
    # (the west pavement begins at the coast road's own edge and goes round the mouth's corner: 8 m, mall.roads `mouth`)
    def west(s): return 5.5 - KERB_IN + (8.0 - math.sqrt(max(0.0, 64.0 - (6.5 - s) ** 2)) if s < 6.5 else 0.0)
    junction_set(main, 'main', 5.5, (1.8, L, zg), (7.5, L, zg), (11.0, 14.0), 15.4, lamps_r=(20.0, 48.0), lamps_l=(34.0, L - 7.5), d0_r=west, refuge=True)
    coast_walk(main, west)
    zebra(main, zg[0], zg[1], -5.05, 5.05)
    (cx, cz), (tx, tz) = main.at(0.5 * (zg[0] + zg[1]))
    # (`refuge`: the splitter island runs up to this zebra and a nose of it stands beyond - one walks through the island
    #  at the road's level, each half of the road a crossing of its own: npc/crossing.h)
    mark('crossing', cx, cz, yaw_of(-tz, tx), '11.00', '%.2f' % (zg[1] - zg[0]), 'main:gate', 'refuge')
    # the splitter island before that zebra, with the entrance sign: a kerbed island in the middle of the road - and
    # (2026-12-10, agent "mall3") its nose beyond the zebra, so that the zebra's middle is a REFUGE between two kerbs
    ring = refuge_island(main, L - 15.0, zg[0] - 0.1, 0.8, taper0=True)
    refuge_island(main, zg[1] + 0.1, L - 0.9, 0.8)
    with part('p'):
        for o in (-0.55, 0.55): paint('line_y@60', main, zg[0] + 0.1, zg[1] - 0.1, o - 0.2, o + 0.2)      # tactile strips in the gap
    X, Y, Z = ring[len(ring) // 2][4]; Z += 0.15
    # THE ENTRANCE SIGN: a dark slab with the centre's BANNER (the kestrel over KESTREL COURT, gold frame - the brand atlas,
    # self-lit) on both faces, a blue P under it (2026-12-10, agent "brand"; were letters and two bars)
    with upto(1):
        box('clad_d', (X - 0.62, Y - 0.16, Z), (X + 0.62, Y + 0.16, Z + 3.4))
        box('panel_k', (X - 0.7, Y - 0.2, Z + 0.95), (X + 0.7, Y + 0.2, Z + 3.4), bottom=True)
        for f in ('S', 'N'):
            brand_face('brand', X, Y, Z + 1.0, 2.35, f, MB.BANNER['kestrel_court'], 0.205, w=0.94)
            box('panel_b', (X - 0.32, Y - 0.17, Z + 0.15), (X + 0.32, Y + 0.17, Z + 0.79), bottom=True)
            text('sign_w', 'P', 0.5, (X, Y + (0.175 if f == 'N' else -0.175), Z + 0.27), f, 0.0)
    collide((X - 0.7, Y - 0.2, Z - 0.3), (X + 0.7, Y + 0.2, Z + 3.4))
    keep_right_post(ring[1][4])                          # keep right of it: a post with a blue band at its nose
    # the direction sign for the coast road's eastbound traffic, and trees on the verges
    (sx, sz), _ = main.at(7.0, 13.0)
    direction_sign(sx, sz, 'E', (('KESTREL COURT', 0.36), ('SHOPPING  P 300', 0.30)))
    for (s, o) in ((18.0, -11.5), (30.0, -11.5), (42.0, -11.8), (54.0, -11.5), (24.0, 11.5), (40.0, 11.8), (56.0, 11.5)):
        (x, z), _ = main.at(s, o)
        plant('tree', ORG[0] - x, z - ORG[2], gh(x, z), 5.0 + 1.6 * RNG.random())
    junction_poles(Road('course', (960.0, 1480.0, 1420.0, 1640.0)), main, 'main', ((8.4, 'main:corner_west'), (-8.4, 'main:corner_east')), 1.4, 5.95)
    # the centre's TOTEM at the junction with the coast road, its faces along the coast road (2026-12-10, agent "brand")
    totem(main, TOTEM_MAIN[0], TOTEM_MAIN[1], Road('course', (960.0, 1480.0, 1420.0, 1640.0)))
    # (5.95 m: the coast road's far verge is 45 cm of ground - the deck of the ramp from the south highway, interchange/r4, runs
    #  8.8 m north of the centre line and 5.6 m over the road; a pole further out would stand in it)
    # ---- THE EAST ENTRANCE (off the south highway; in on the north half, out on the south half)
    L = east.len
    junction_set(east, 'east', 3.5, (7.0, 17.0), (7.0, L), (10.5, 13.5), 14.9, lamps_l=(22.0, 46.0))
    (sx, sz), _ = east.at(3.0, 9.5)
    direction_sign(sx, sz, 'S', (('KESTREL COURT', 0.36), ('SHOPPING  P 300', 0.30)))
    for (s, o) in ((26.0, -8.6), (40.0, -8.6), (54.0, -8.6), (30.0, 6.5), (48.0, 6.5)):
        (x, z), _ = east.at(s, o)
        plant('tree', ORG[0] - x, z - ORG[2], gh(x, z), 5.0 + 1.6 * RNG.random())
    junction_poles(Road('south', (1440.0, 1560.0, 1560.0, 1780.0)), east, 'east', ((5.8, 'east:corner_north'), (-5.8, 'east:corner_south')), 0.8, 9.2)      # (9.2 m: beyond the slip lane interchange/r2, whose sheet reaches 8.1 m)
    totem(east, TOTEM_EAST[0], TOTEM_EAST[1], Road('south', (1440.0, 1560.0, 1560.0, 1780.0)))
    gate_portal(east, L - GATE_PORTAL_BACK)


# THE CENTRE'S SIGNS AT ITS JUNCTIONS (2026-12-10, agent "brand"; the owner: "nice logos and branding for the shopping
# centre, also shown outside"). Where: (metres along the side road, metres to its right) - on the verge beyond the
# pavement, clear of the poles' marks, the zebra, the direction board and the trees; and under no deck (the east road
# passes under the flyover of the ramp from the coast road at s 8 - 15 - roadbake --print; the totem and the portal stand clear of it).
TOTEM_MAIN = (13.0, 11.6)
TOTEM_EAST = (4.5, -11.5)                    # (in the mouth's south corner, between the south highway and the flyover of interchange/r3 - which crosses the east road at s 8 - 15, its deck 6.7 m over it: west of it the deck would hide the totem from the highway)
GATE_PORTAL_BACK = 5.0


def obox(g, c, u, hu, hv, z0, z1, top=True):
    """A box turned to the horizontal unit u (the script's x, y): hu along it, hv across, from z0 to z1."""
    ux, uy = u; vx, vy = -uy, ux
    P = lambda su, sv, z: (c[0] + ux * su * hu + vx * sv * hv, c[1] + uy * su * hu + vy * sv * hv, z)
    for (a, b, out) in (((-1, -1), (1, -1), (-vx, -vy)), ((1, -1), (1, 1), (ux, uy)), ((1, 1), (-1, 1), (vx, vy)), ((-1, 1), (-1, -1), (-ux, -uy))):
        face_to(g, P(*a, z0), P(*b, z0), P(*b, z1), P(*a, z1), (out[0], out[1], 0))
    if top: face_to(g, P(-1, -1, z1), P(1, -1, z1), P(1, 1, z1), P(-1, 1, z1), (0, 0, 1))


def totem(road, s, off, pub):
    """A TOTEM by a junction: the brand atlas' pylon panel (the centre's lockup over its two anchors, 1 : 3) 2.4 x 7.2 m on
    both faces, self-lit, in a steel frame on a stone plinth - its faces look along the public road `pub` both ways, so the
    traffic on it reads it from either side. Near and mid model; a collider round it."""
    (wx, wz), _ = road.at(s, off)
    X, Y, Z = S(wx, wz)
    sj, _ = pub.project(wx, wz)
    _, (tx, tz) = pub.at(sj)
    n = (-tx, tz)                                        # (the world's direction -> this frame: x turned round)
    ln = math.hypot(*n); n = (n[0] / ln, n[1] / ln)
    v = (-n[1], n[0])                                    # (across: along the panel)
    with upto(1):
        obox('conc_p', (X, Y), v, 1.6, 0.5, Z - 0.4, Z + 0.7)                    # the plinth (dressed stone)
        obox('metal_d', (X, Y), v, 1.32, 0.22, Z + 0.7, Z + 8.25)                # the steel frame round the panel
        for sd in (1, -1):
            nn = (n[0] * sd, n[1] * sd)
            brand_quad('brand', (X + nn[0] * 0.225, Y + nn[1] * 0.225, Z + 0.92), nn, 2.4, 7.2, MB.PYLON)
    for k in range(-3, 4):                               # (a turned box: colliders in a row along it)
        cx, cy = X + v[0] * k * 0.45, Y + v[1] * k * 0.45
        collide((cx - 0.35, cy - 0.35, Z - 0.4), (cx + 0.35, cy + 0.35, Z + 8.25))


def gate_portal(road, s):
    """A PORTAL over the east road just outside the plot: two steel posts beyond its pavements and a charcoal beam with the
    centre's wordmark on both faces - who drives in reads it before the gate, who drives out as he leaves. 5.0 m clear."""
    for sd in (1, -1):
        (wx, wz), _ = road.at(s, sd * 6.4)
        X, Y, Z = S(wx, wz)
        with upto(1): cyl('metal_d', (X, Y, Z - 0.3), (X, Y, Z + 6.7), 0.17, 10)
        collide((X - 0.18, Y - 0.18, Z - 0.3), (X + 0.18, Y + 0.18, Z + 6.7))
    (wx, wz), (tx, tz) = road.at(s)
    X, Y, _ = S(wx, wz)
    Z = max(gh(*road.at(s, 6.4)[0]), gh(*road.at(s, -6.4)[0]), gh(wx, wz))
    u = (-tx, tz)
    v = (-u[1], u[0])
    with upto(1):
        obox('panel_k', (X, Y), v, 6.6, 0.18, Z + 5.0, Z + 6.6)
        for sd in (1, -1):
            nn = (u[0] * sd, u[1] * sd)
            brand_quad('brand', (X + nn[0] * 0.185, Y + nn[1] * 0.185, Z + 5.1), nn, 5.6, 1.4, MB.WORD['kestrel_court'])


def junction_poles(pub, road, name, corners, s_corner, far_verge):
    """The poles of a junction's two ways along the public road `pub` (2026-12-10, agent "mall3"; the traffic's wish).
    A signal's yaw is THE WAY THE TRAFFIC IT CONTROLS DRIVES: the corner pole upstream of the mouth on the side road's
    side is the NEAR way's (the lane the side road leaves from, the side road on its right), the other corner's the FAR
    way's (they were the side road's own way, which no light there controls). And `<name>:far`: a pole on the public
    road's FAR verge, a metre past the far way's stop line (20 m before the mouth's middle: signals.cpp kBack) - on
    that way's own right, its mast arm over its lane."""
    (mx, mz), _ = road.at(0.0)
    sj, _ = pub.project(mx, mz)
    side = 1 if pub.project(*road.at(min(14.0, road.len))[0])[1] > 0 else -1      # (the side road lies right of the public road's metres: the near way drives with them)
    _, (ux, uz) = pub.at(sj)
    nx, nz = side * ux, side * uz                            # the near way's drive
    # which corner is upstream for the near way: the one it meets first
    cs = sorted(corners, key=lambda c: (road.at(s_corner, c[0])[0][0] - mx) * nx + (road.at(s_corner, c[0])[0][1] - mz) * nz)
    for i, (o, nm) in enumerate(cs):
        mark('signal', *road.at(s_corner, o)[0], yaw_of(nx, nz) if i == 0 else yaw_of(-nx, -nz), nm)
    (fx, fz), _ = pub.at(sj + side * 19.0, -side * far_verge)
    mark('signal', fx, fz, yaw_of(-nx, -nz), name + ':far')


def refuge_island(road, s0, s1, half, taper0=False, set_='s', levels=1):
    """A kerbed island in the middle of a road from s0 to s1 (pavers, 15 cm kerbs, `half` wide either side of the
    centre line; taper0: a pointed nose at s0), with its boxes for who walks. Returns its sections (the middle's point
    last)."""
    n = max(2, int(round(s1 - s0))); ring = []
    for i in range(n + 1):
        s = s0 + (s1 - s0) * i / n
        w = half * (min(1.0, 0.25 + (s - s0) / 2.0) if taper0 else 1.0)
        (ax, az), _ = road.at(s, -w); (bx, bz), _ = road.at(s, w); (mx, mz), _ = road.at(s)
        z = gh(mx, mz)
        ring.append((S(ax, az, z + 0.15), S(bx, bz, z + 0.15), S(ax, az, z - 0.3), S(bx, bz, z - 0.3), S(mx, mz, z)))
    with upto(levels):
        for a, b in zip(ring, ring[1:]):
            face_to('paver', a[0], b[0], b[1], a[1], (0, 0, 1))
            face_to('kerb', a[2], b[2], b[0], a[0], Vector(a[0]) - Vector(a[1])); face_to('kerb', a[3], b[3], b[1], a[1], Vector(a[1]) - Vector(a[0]))
        for e, o in ((ring[0], ring[1]), (ring[-1], ring[-2])): face_to('kerb', e[2], e[3], e[1], e[0], Vector(e[4]) - Vector(o[4]))
    for a in ring[::1]: cell(a[4][0], a[4][1], a[4][2] - 0.3, a[4][2] + 0.15, min(0.6, half))
    return ring


def keep_right_post(p):
    """A white post with a blue band at an island's nose."""
    with part('p'):
        nx, ny, nz = p
        cyl('sign_w@120', (nx, ny, nz + 0.15), (nx, ny, nz + 1.05), 0.07, 8); cyl('panel_b@120', (nx, ny, nz + 0.7), (nx, ny, nz + 0.95), 0.075, 8, False)


def coast_walk(main, west):
    """The pavement along the coast road's south side from the main entrance to the bus stop (mall.roads `busstop coast`:
    230 m west, where the interchange's slip lanes have ended), behind the slip lane and then behind the lay-by's own
    footway; the zebra over the coast road between the two stops, with its stop lines; the marks."""
    C = Road('course', (960.0, 1480.0, 1320.0, 1640.0))
    bx, bz = BUS_AT
    sj, _ = C.project(bx, bz)                             # the bus's place: the stops stand 12 m before it each way
    (qx, qz), _ = main.at(1.8, west(1.8) + PAVE_W)
    s0, o0 = C.project(qx, qz)
    side = 1 if o0 > 0 else -1                            # (the mall's side of the coast road)
    way = 1 if sj > s0 else -1                            # (the way along the road's metres that goes to the stop)
    stop_s = sj + way * 12.0                              # this side's stop
    def bay(s):
        av = abs(s - stop_s)
        t = min(max((av - 10.0) / 14.0, 0.0), 1.0)
        return 3.0 * (1.0 - t * t * (3.0 - 2.0 * t))
    taper = stop_s - way * 24.0
    def d0(s):
        along = (s - taper) * way                         # metres past the lay-by's first taper
        if along >= 0.0: return 5.5 + bay(s) + 1.72
        return 7.22 + 1.58 * min(-along / 15.0, 1.0)      # (8.8 beside the slip lane, whose sheet reaches 8.3 m)
    a, b = (s0, stop_s - way * 4.6) if way > 0 else (stop_s - way * 4.6, s0)
    n = int(abs(b - a) / 46.0)
    # (all of it also in the MID model: the stop lies 235 m from the plot, where the near model is never drawn - place.pkg `level near`)
    with upto(1):
        pavement(C, a, b, side, d0, lamps=[a + (b - a) * (i + 0.5) / n for i in range(n)], cells=(2, (0.5,), 1.25), nograss=True)
        # the zebra between the stops, kerb to kerb (the lay-bys' tapers make the road 16.6 m there), kerb ramps, stop lines
        zebra(C, sj - 1.5, sj + 1.5, -8.2, 8.2)
        with part('p'):
            paint('line@150', C, sj - 3.6, sj - 3.2, 0.8, 5.3); paint('line@150', C, sj + 3.2, sj + 3.6, -5.3, -0.8)
        # A REFUGE in the road's middle (2026-12-10, agent "mall3"; 16.6 m is two crossings, not one): two kerbed islands
        # 1.2 m wide with the zebra's 3 m between them at the road's level, tactile strips in the gap, a keep-right post
        # at each outer nose. No wider: the lanes run 1.9 m from the middle (npc_world.cpp) and a bus is 2.5 m wide.
        for (ia, ib, nose) in ((sj - 6.2, sj - 1.6, 0), (sj + 1.6, sj + 6.2, -1)):
            rg = refuge_island(C, ia, ib, REFUGE_HALF)
            keep_right_post(rg[nose][4])
        with part('p'): paint('line_y@60', C, sj - 1.4, sj + 1.4, -0.2, 0.2)
    with upto(1):
        for sd in (-1, 1):
            P = lambda s, o, dz: S(*C.at(s, sd * o)[0], gh(*C.at(s, sd * o)[0]) + dz)
            face_to('kerb', P(sj - 1.5, 7.7, 0.02), P(sj + 1.5, 7.7, 0.02), P(sj + 1.5, 8.36, 0.17), P(sj - 1.5, 8.36, 0.17), (0, 0, 1))
    (cx, cz), (tx, tz) = C.at(sj)
    mark('crossing', cx, cz, yaw_of(-tz, tx), '16.60', '3.00', 'coast:busstop', 'refuge')
    for (ss, oo, w) in ((sj - 3.4, 2.75, 1), (sj + 3.4, -2.75, -1)):
        (px, pz), (ux, uz) = C.at(ss, oo)
        mark('stopline', px, pz, yaw_of(w * ux, w * uz), '5.10', 'coast:busstop')
    for w in (1, -1):                                     # the two stops: the kerb's middle, the way the bus drives (vk_engine/places/rocket.cpp, npc.cpp)
        (px, pz), (ux, uz) = C.at(sj - 12.0 * w, w * 8.5)
        mark('busstop', px, pz, yaw_of(w * ux, w * uz), 'coast:' + ('with' if w > 0 else 'against'))


def park_walks():
    """Inside the plot (flat, the asphalt's top): the marked walkway from the main gate's east pavement to the plaza, its
    zebras over every aisle, and the east gate's crossing to the plaza's end."""
    z = TOP + 0.012
    x0, x1 = WALK
    with part('p'):
        for (ya, yb) in ((-PY + 0.3, -74.0), (-67.0, -60.5), (-47.75, -41.25), (-28.5, -22.0), (-14.0, -7.0)):      # zebras over the aisles
            y = ya + 0.3
            while y + 0.5 <= yb - 0.1: fU('line@150', x0 + 0.1, y, x1 - 0.1, y + 0.5, z); y += 1.0
        for (ya, yb) in ((-74.0, -67.0), (-60.5, -47.75), (-41.25, -28.5), (-22.0, -14.0)):                         # between the bays: a hatched lane
            fU('line_y@150', x0 + 0.02, ya, x0 + 0.14, yb, z); fU('line_y@150', x1 - 0.14, ya, x1 - 0.02, yb, z)
            y = ya + 0.4
            while y + 1.1 <= yb: quad('line@110', (x0 + 0.3, y, z), (x0 + 0.5, y, z), (x1 - 0.3, y + 0.9, z), (x1 - 0.5, y + 0.9, z)); y += 1.5
        # the east gate: a zebra over the ring road to the plaza's end, give-way bars at both gates for who drives out
        x = -PX + 0.5
        while x + 0.5 <= -69.6: fU('line@150', x, -6.6, x + 0.5, -3.6, z); x += 1.0
        fU('line@150', -PX + 0.5, GATE_E_Y + 0.2, -PX + 0.9, GATE_E_Y + 3.3, z)
        fU('line@150', GATE_X - 5.3, -PY + 0.5, GATE_X - 0.2, -PY + 0.9, z)
    for (ya, yb, name) in ((-PY + 0.3, -74.0, 'park:ring'), (-67.0, -60.5, 'park:aisle1'), (-47.75, -41.25, 'park:aisle2'), (-28.5, -22.0, 'park:aisle3'), (-14.0, -7.0, 'park:front')):
        rec(TXT, 'mark crossing %.2f %.2f %.2f %.4f %.2f %.2f %s' % (-0.5 * (x0 + x1), TOP, 0.5 * (ya + yb), 0.0, yb - ya, x1 - x0, name))
    rec(TXT, 'mark crossing %.2f %.2f %.2f %.4f %.2f %.2f %s' % (PX - 4.2, TOP, -5.1, 1.5708, 8.4, 3.0, 'park:east'))
    rec(TXT, 'mark crossing %.2f %.2f %.2f %.4f %.2f %.2f %s' % (-0.05, TOP, -10.5, 0.0, 6.2, 8.5, 'park:doors'))      # (the crossing before the doors: make_mall.py car_park)
