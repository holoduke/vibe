# KESTREL COURT, OUTSIDE ITS PLOT (2026-12-10, agent "mallroad") - read by make_mall.py into its own namespace (exec), so
# it uses that script's frame (X, Y, Z up from the terrace; game x = X, z = -Y since 2026-12-11), its levels, sets and writers.
#
# What stands and is painted ALONG THE CENTRE'S TWO ROADS (assets/places/mall/mall.roads: `mall/main` off the south
# highway at the road works depot's crossroads, `mall/west` off the coast road - since 2026-12-11 - asphalt, lines and give-way dashes are the ground's, drawn by the road
# system): kerbed pavements raised 12 cm with dropped kerbs, zebra crossings, stop lines and arrows, the splitter
# island with the entrance sign before the main gate, street lamps, direction signs, trees on the verges - and the
# places for signal heads, stop lines and crossings as `mark` lines of the sidecar for whoever stands lights there.
#
# THE ROADS ARE NOT COPIED HERE. The script asks the game's own road builder for them: `vibe_roadbake --print` (every
# road's centre line as built) and `vibe_roadbake --at <file>` (the ground's height, roads and places' shapes
# included, at the points this model stands on). So a road moved in mall.roads moves everything here with it: run
# vibe_roadbake's build first, then this script. The exe: $VIBE_ROADBAKE, else the newest build*/vibe_roadbake.exe.
import glob as _glob, subprocess as _sp, tempfile as _tf

ORG = (1358.5, 70.5, 1734.5)                 # the plot's origin in the world (mall.places `at`; 2026-12-11: was (1350, 70.5, 1685))
BUS_AT = (1036.0, 1582.2)                    # the bus's place on the coast road (mall.roads `busstop coast`)
GATE_X = 60.0                                # the main gate on the SOUTH edge (this frame's X = the game's x; the world's x 1418.5)
# THE WEST GATE on the WEST edge (this frame's Y; the game's z -1.1, the world's z 1733.4). 2026-12-11, agent "mall5": it lay
# 11 m further south (Y -9.9), in line with the road before the front - and a car coming in joined the ring road's west leg
# PAST the way into the first aisle (the one by the plaza): only two of the six half aisles lay ahead of it, the rest a lap
# away. Now the gate is north of the front road: who comes in turns south down the leg and has all three aisles of the
# west half before him; who leaves comes off the front road, 10 m north up the leg (two-way between the front road and the
# gate) and out. Keep mall.roads (`road west`: arrive) and engine/mall_park.h (kWestGateZ) in step.
GATE_E_Y = 1.1
WEST_ZEBRA = (GATE_E_Y + 3.3, GATE_E_Y + 6.3)   # the walkers' zebra over the leg, NORTH of the gate (no car drives there): this frame's Y
EXT_Y1 = GATE_E_Y + 7.4                      # the plaza's west end runs on to the leg up to here (make_mall.py car_park), the zebra lands on it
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
    # (the package is refused whole - its roads with it - while a file its manifest names is missing: a first run on a
    #  tree without the paint file writes an empty one for the road builder to pass)
    _pf = os.path.join(OUT, 'mall.paint')
    if not os.path.exists(_pf):
        with open(_pf, 'w', newline='\n') as f: f.write('vibe-paint 1\nwear_seed 5211\n')
    out = _sp.run([_exe(), '--print'], cwd=ROOT, capture_output=True, text=True).stdout
    cur = None
    for ln in out.splitlines():
        t = ln.split()
        if not t: continue
        if t[0] == 'road': cur = _NET.setdefault(t[1], [])
        elif t[0] == 'junction': cur = None
        elif cur is not None and len(t) == 4: cur.append((float(t[0]), float(t[2])))
    for r in ('mall/main', 'mall/west', 'works_depot/access', 'south', 'course'):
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


def S(wx, wz, z=None): return (wx - ORG[0], ORG[2] - wz, gh(wx, wz) if z is None else z)      # the world -> this frame (game x = X, z = -Y: make_mall.py gp)
def Wd(X, Y): return (ORG[0] + X, ORG[2] - Y)
def Sdir(tx, tz): return (tx, -tz)                     # a direction of the world -> this frame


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
    """A patch laid on the ground's asphalt as triangles: from sa to sb along the road, oa to ob across. Only the TACTILE
    STRIPS at dropped kerbs and in the refuges' gaps are made so now (studded paving, not paint); zebras, stop lines
    and arrows are the paint file's (zebra, stop_bar, arrow)."""
    ns, no = max(1, int(math.ceil(abs(sb - sa) / step))), max(1, int(math.ceil(abs(ob - oa) / step)))
    def P(i, j):
        (x, z), _ = road.at(sa + (sb - sa) * i / ns, oa + (ob - oa) * j / no)
        return S(x, z, gh(x, z) + LIFT)
    for i in range(ns):
        for j in range(no): face_to(g, P(i, j), P(i + 1, j), P(i + 1, j + 1), P(i, j + 1), (0, 0, 1))


def ppt(road, s, off):
    """A point on a road's surface, `off` right of its centre line at s, in the PACKAGE'S frame (for the paint file)."""
    (x, z), t = road.at(s, off)
    return (x - ORG[0], gh(x, z), z - ORG[2]), t


def zebra(road, sa, sb, oa, ob):
    """A zebra crossing across a road between the offsets oa and ob: bars along the traffic's way, 50 cm of every metre.
    PAINT (2026-12-11, agent "mall5"; was quads laid on the ground): the engine's zebra repeats its bars along its yaw -
    here the way one WALKS, across the road."""
    c, (tx, tz) = ppt(road, 0.5 * (sa + sb), 0.5 * (oa + ob))
    if mp_on(): p_zebra(c, yaw_of(-tz, tx), ob - oa, sb - sa, 0.5, 0.5, 'white')


def stop_bar(road, sa, sb, oa, ob):
    """A stop line across a road's lane(s): from sa to sb along it (its depth), oa to ob across. Paint."""
    a, _ = ppt(road, 0.5 * (sa + sb), oa); b, _ = ppt(road, 0.5 * (sa + sb), ob)
    if mp_on(): p_line(a, b, abs(sb - sa), 'white')


def arrow(road, s, off, way):
    """A straight arrow on a lane, pointing the way the traffic goes (way 1: along the road's metres). Paint, 3.6 m."""
    c, (tx, tz) = ppt(road, s + way * 1.8, off)
    if mp_on(): p_arrow(c, yaw_of(way * tx, way * tz), 'ahead', 3.6, 'white')


def street_lamp(wx, wz, to_road, h=7.0):
    """A street lamp at a point of the world, its arm toward the road (a unit vector, the world's x and z)."""
    X, Y, Z = S(wx, wz)
    ax, ay = Sdir(*to_road)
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

DEPOT_ORG = (1581.0, 53.0, 2025.0)           # the road works depot's origin (works_depot/depot.places `at`): its arm's marks go in its sidecar
DEPOT_MARKS = []                             # (lines for assets/places/works_depot/depot.col: make_mall.py writes them there)


def mark(kind, wx, wz, yaw, *more, depot=False):
    """A place for somebody else's furniture (signal heads; where a stop line or a crossing is): the plot's frame, the
    game's axes and yaw (forward = (sin, ., -cos)). depot: a mark of the depot's arm of the crossroads - in ITS sidecar and
    frame (depot.col)."""
    tail = ''.join(' ' + str(m) for m in more)
    if depot:
        if LOD == 0 and not skip(): DEPOT_MARKS.append('mark %s %.2f %.2f %.2f %.4f%s' % (kind, wx - DEPOT_ORG[0], gh(wx, wz) + ORG[1] - DEPOT_ORG[1], wz - DEPOT_ORG[2], yaw, tail))
        else: gh(wx, wz)
        return
    rec(TXT, 'mark %s %.2f %.2f %.2f %.4f%s' % (kind, wx - ORG[0], gh(wx, wz), wz - ORG[2], yaw, tail))


def walk_mark(wx, wz, y=None):
    """A point of the way from the bus stop to the doors (`mark walk .. bus`, in order: crossings.cpp mall_bus_routes).
    y: the surface's height in the plot's frame for a point INSIDE the plot (the asphalt TOP, the plaza FL - the ground
    under the paving lies 40 cm lower: mall.places `mall_paving`); else the pavement on the ground there."""
    rec(TXT, 'mark walk %.2f %.2f %.2f 0.0000 bus' % (wx - ORG[0], gh(wx, wz) + PAVE_H if y is None else y, wz - ORG[2]))


def yaw_of(tx, tz): return math.atan2(tx, -tz)


def corner(k_half, r):
    """The kerb's distance from a side road's centre line round its mouth's corner of radius r (s: metres from the public
    road's edge, where the side road's metres begin)."""
    return lambda s: k_half - KERB_IN + (r - math.sqrt(max(0.0, r * r - (r - s) ** 2)) if s < r else 0.0)


def junction_set(road, name, k_half, pave_r, pave_l, drops_at, stop_s, lamps_r=(), lamps_l=(), d0_r=None, d0_l=None, refuge=False, depot=False, arrows=True):
    """What every entrance has: pavements, a zebra by the public road, the stop line of the way out with its arrow, an
    arrow on the way in - and the marks. k_half: the asphalt's half width. pave_r / pave_l: (s0, s1) of the pavement on the
    right / left, or None. drops_at: (sa, sb) of the zebra by the public road. refuge: an island in the road's middle
    either side of that zebra (2026-12-10, agent "mall4": a road of 11 m is two crossings, not one) - its first nose 3 m
    before the zebra (a turn in from the public road is over by then), its second 4 m beyond, past the stop line.
    d0_r / d0_l: the kerb's distance (a function of s: round a mouth's corner). depot: the depot's arm of the crossroads -
    its marks in the depot's sidecar. Everything here is in the MID model too: a junction 200 m from the plot is never
    within the near model's distance (place.pkg `level near`)."""
    sa, sb = drops_at
    kerb = k_half - KERB_IN
    with upto(1):
        if pave_r: pavement(road, pave_r[0], pave_r[1], 1, d0_r or kerb, drops=(drops_at,) + pave_r[2:], ramp_end=pave_r[1] > road.len - 1.0, lamps=lamps_r)
        if pave_l: pavement(road, pave_l[0], pave_l[1], -1, d0_l or kerb, drops=(drops_at,) + pave_l[2:], ramp_end=pave_l[1] > road.len - 1.0, lamps=lamps_l)
        zebra(road, sa, sb, -kerb + 0.1, kerb - 0.1)
        stop_bar(road, stop_s, stop_s + 0.4, -kerb + 0.15, -(REFUGE_HALF + 0.2) if refuge else -0.15)      # the way OUT is the left half
        if refuge:
            rg = refuge_island(road, sa - 3.0, sa - 0.1, REFUGE_HALF, taper0=True)
            keep_right_post(rg[1][4])
            refuge_island(road, sb + 0.1, sb + 4.0, REFUGE_HALF)
            with part('p'): paint('line_y@60', road, sa + 0.1, sb - 0.1, -0.2, 0.2)      # the tactile strip in the gap
        if arrows: arrow(road, stop_s + 9.0, -0.5 * k_half, -1); arrow(road, stop_s + 9.0, 0.5 * k_half, 1)
    # the marks: the stop line of the way out and a pole at its kerb; the zebra; a pole each side of the zebra
    # (a signal's yaw: THE WAY THE TRAFFIC IT CONTROLS DRIVES - 2026-12-10, agent "mall3": the way out's was the way in)
    (px, pz), (tx, tz) = road.at(stop_s, -0.5 * k_half)
    mark('stopline', px, pz, yaw_of(-tx, -tz), '%.2f' % (k_half - 0.4), name, depot=depot)
    (qx, qz), _ = road.at(stop_s + 0.3, -(k_half + 0.9))
    mark('signal', qx, qz, yaw_of(-tx, -tz), name + ':out', depot=depot)
    (cx, cz), _ = road.at(0.5 * (sa + sb), 0.0)
    mark('crossing', cx, cz, yaw_of(-tz, tx), '%.2f' % (2.0 * k_half), '%.2f' % (sb - sa), name, *(('refuge',) if refuge else ()), depot=depot)
    for sd in (-1, 1):
        (wx, wz), _ = road.at(sa - 0.5, sd * (k_half + 0.9))
        mark('signal', wx, wz, yaw_of(sd * tz, -sd * tx), name + ':walk', depot=depot)


def plant_at(road, s, o):
    (x, z), _ = road.at(s, o)
    X, Y, Z = S(x, z)
    plant('tree', X, Y, Z, 5.0 + 1.6 * RNG.random())


# THE CROSSROADS ON THE SOUTH HIGHWAY (2026-12-11, agent "mall4"; the owner: "make the entrance at the same place as the
# roadworks company, other side"): mall/main leaves the highway's west side at the very point where works_depot/access
# leaves its east side (both `leave 1491 2025`: the builder squares each off the same centre point), so the two side
# roads are one line across it. The centre's model lays out the whole crossroads' furniture - its own arm's pavements,
# zebra, refuge, stop line, arrows, the splitter island and sign at its gate; a zebra with a refuge over the highway's
# north arm; the depot arm's zebra, stop line and a pavement on its north side to the depot's gate - and the marks for
# the lights: the centre's arm and the highway's in mall.col (`main*`), the depot's arm in depot.col (`access*`).
HW_BOX = (1400.0, 1900.0, 1600.0, 2150.0)    # the stretch of the south highway round the crossroads (roadbake --print)
NORTH_ZEBRA = (15.0, 18.0)                   # the zebra over the highway's north arm: metres north of the crossroads' middle
HW_KERB = 5.2                                # the pavement's kerb along the highway's verge, from its centre line


def roads_outside():
    main, west = Road('mall/main'), Road('mall/west')
    hw = Road('south', HW_BOX)
    depot = Road('works_depot/access')
    # ---- THE MAIN ENTRANCE (off the south highway at the crossroads; in on the right half, out on the left)
    L = main.len
    zg = (L - 5.6, L - 2.4)                              # the zebra before the gate, on the level stretch
    rc = corner(5.5, 8.0)                                # (round the mouth's corners: 8 m, mall.roads `mouth`)
    junction_set(main, 'main', 5.5, (0.6, L, zg), (0.6, L, zg), (11.0, 14.0), 15.4, lamps_r=(24.0, 62.0, 100.0, 138.0, 176.0), lamps_l=(43.0, 81.0, 119.0, 157.0, L - 7.5),
                 d0_r=rc, d0_l=rc, refuge=True)
    with upto(1): zebra(main, zg[0], zg[1], -5.05, 5.05)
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
    for (s, o) in MAIN_TREES: plant_at(main, s, o)
    junction_poles(hw, main, 'main', 8.4, 1.4, POLE_VERGE, near=True)
    totem(main, TOTEM_MAIN[0], TOTEM_MAIN[1], hw)
    crossroads(main, hw, depot, rc)
    # direction boards on the highway's verges, 70 m before the crossroads either way, for who comes along it
    sj, _ = hw.project(*main.at(0.0)[0])
    sw = 1 if hw_right_is_west(hw, sj) else -1          # (the offset sign of the highway's west verge)
    for (north, face) in ((True, 'N'), (False, 'S')):
        s_far = sj + (70.0 if (hw.at(sj + 70.0)[0][1] < hw.at(sj)[0][1]) == north else -70.0)
        (sx, sz), _ = hw.at(s_far, (11.5 if north else -11.5) * sw)      # (on the right of the traffic it faces: the west verge for who comes from the north)
        direction_sign(sx, sz, face, (('KESTREL COURT', 0.36), ('SHOPPING  P 300', 0.30)))
    # ---- THE WEST ENTRANCE, the second (off the coast road; the bus stop's riders and the coast's traffic come in here):
    # in on the right half, out on the left; the pavement to the plot is the left one (on the plot's side), the right
    # one goes round the mouth's west corner to the coast road's pavement to the bus stop
    L = west.len
    wc = corner(3.5, 6.0)
    junction_set(west, 'west', 3.5, (0.6, 17.0), (0.6, L), (10.5, 13.5), 14.9, lamps_l=(30.0, 70.0, 110.0, 150.0, 190.0), d0_r=wc, d0_l=wc)
    for (s, o) in WEST_TREES: plant_at(west, s, o)
    C = Road('course', (960.0, 1480.0, 1420.0, 1640.0))
    junction_poles(C, west, 'west', 6.0, 1.0, 5.95, near=True, near_verge=POLE_VERGE)
    # (5.95 m: the coast road's far verge is 45 cm of ground - the deck of the ramp from the south highway, interchange/r4, runs
    #  8.8 m north of the centre line and 5.6 m over the road; a pole further out would stand in it)
    totem(west, TOTEM_WEST[0], TOTEM_WEST[1], C)
    (sx, sz), _ = west.at(7.0, -11.5)
    direction_sign(sx, sz, 'W', (('KESTREL COURT', 0.36), ('SHOPPING  P 300', 0.30)))
    gate_portal(west, L - GATE_PORTAL_BACK)
    coast_walk(west, wc)


def hw_right_is_west(hw, sj):
    """Does the highway's right (of its metres' way) lie west at s?"""
    (ax, az), (tx, tz) = hw.at(sj, 0.0)
    (bx, bz), _ = hw.at(sj, 1.0)
    return bx < ax


def crossroads(main, hw, depot, rc):
    """The rest of the crossroads: the zebra with a refuge over the highway's north arm and the pavements to it on both
    verges, the depot arm's zebra, stop line, arrows, the pavement along its north side to the yard's gate, and the
    marks: the highway's two stop lines (`main:sb`, `main:nb`, 20 m before the middle - signals.cpp kBack), the north
    zebra (`main:north`, two walkers' heads), the depot arm (`access*`, in the depot's sidecar)."""
    (jx, jz), _ = main.at(0.0)
    sj, _ = hw.project(jx, jz)
    # the highway's metres run which way? n: +1 if its metres run NORTH (toward smaller z)
    (ax, az), _ = hw.at(sj - 5.0); (bx, bz), _ = hw.at(sj + 5.0)
    n = 1 if bz < az else -1
    west_r = hw_right_is_west(hw, sj)
    sw = 1 if west_r else -1                              # (offset sign of the WEST verge)
    s_n0, s_n1 = sj + n * NORTH_ZEBRA[0], sj + n * NORTH_ZEBRA[1]
    za, zb = min(s_n0, s_n1), max(s_n0, s_n1)
    # the highway's half width there (the mouths' corners end ~13.5 m from the middle; the zebra lies beyond them)
    with upto(1):
        zebra(hw, za, zb, -HW_KERB + 0.4, HW_KERB - 0.4)
        rg = refuge_island(hw, za - 4.0, za - 0.1, REFUGE_HALF); keep_right_post(rg[0][4])
        rg = refuge_island(hw, zb + 0.1, zb + 4.0, REFUGE_HALF); keep_right_post(rg[-1][4])
        with part('p'): paint('line_y@60', hw, za + 0.1, zb - 0.1, -0.2, 0.2)
        # the verges' pavements from the corners' ends to past the zebra (kerb dropped at it)
        s_c = sj + n * 13.0; s_e = sj + n * (NORTH_ZEBRA[1] + 3.0)
        for side in (1, -1):
            pavement(hw, min(s_c, s_e), max(s_c, s_e), side, HW_KERB, drops=((za, zb),))
    (cx, cz), (tx, tz) = hw.at(0.5 * (za + zb))
    mark('crossing', cx, cz, yaw_of(-tz, tx), '%.2f' % (2.0 * HW_KERB), '%.2f' % (zb - za), 'main:north', 'refuge')
    for sd in (-1, 1):
        (wx, wz), _ = hw.at(za - 0.5 if n < 0 else zb + 0.5, sd * (HW_KERB + 0.9))
        mark('signal', wx, wz, yaw_of(sd * tz, -sd * tx), 'main:north:walk')
    # the highway's stop lines (the lights' code lays and paints them: here only where)
    for way in (1, -1):                                   # 1: the way its metres run
        s = sj - way * 20.0
        (px, pz), (ux, uz) = hw.at(s, 1.9 * way)
        mark('stopline', px, pz, yaw_of(way * ux, way * uz), '3.80', 'main:' + ('nb' if way == n else 'sb'))
    # THE DEPOT'S ARM: 6 m, its mouth's corners 4 m (depot.roads) - a zebra 8 m in, the stop line behind it, a pavement on
    # its north side from the north corner to the yard's gate (the zebra over the highway lands there)
    dc = corner(3.0, 4.0)
    # (which side of the depot's road is north: its metres run east, from the highway)
    (p0x, p0z), _ = depot.at(10.0, 0.0); (p1x, p1z), _ = depot.at(10.0, 1.0)
    dn = 1 if p1z < p0z else -1                           # (the offset sign of its north side)
    pr, pl = ((0.6, depot.len - 0.5), (0.6, 12.0)) if dn > 0 else ((0.6, 12.0), (0.6, depot.len - 0.5))
    junction_set(depot, 'access', 3.0, pr, pl, (8.0, 11.0), 12.4, d0_r=dc, d0_l=dc, depot=True, arrows=False)
    junction_poles(hw, depot, 'access', 6.0, 1.0, 9.0, depot=True, far=False)
    # the way from the bus... (none here: the bus runs on the coast road)


TOTEM_MAIN = (17.0, 12.0)                    # (the crossroads' north-west corner, beyond the pavement: faces along the highway)
TOTEM_WEST = (4.5, 11.5)                     # (the west entrance's mouth, its east corner)
GATE_PORTAL_BACK = 5.0
MAIN_TREES = ((30.0, -11.5), (50.0, -11.5), (70.0, -11.8), (90.0, -11.5), (110.0, 11.5), (130.0, 11.8), (150.0, 11.5), (170.0, -11.5))
WEST_TREES = ((40.0, -8.6), (60.0, -8.6), (80.0, -8.6), (100.0, -8.6), (120.0, -8.6), (140.0, -8.6))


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
    n = Sdir(tx, tz)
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
    u = Sdir(tx, tz)
    v = (-u[1], u[0])
    with upto(1):
        obox('panel_k', (X, Y), v, 6.6, 0.18, Z + 5.0, Z + 6.6)
        for sd in (1, -1):
            nn = (u[0] * sd, u[1] * sd)
            brand_quad('brand', (X + nn[0] * 0.185, Y + nn[1] * 0.185, Z + 5.1), nn, 5.6, 1.4, MB.WORD['kestrel_court'])


POLE_VERGE = 5.6                             # a way's own signal pole: this far from the public road's centre line. The lane's middle is
                                             # at 1.9 m and the mast arm reaches 3.75 m (tools/signal/make_signal.py): from 5.6 m its
                                             # heads hang over the lane (2026-12-11, agent "roadfix": at 9.0 m they hung 7 m right of it,
                                             # over the verge). 10 cm clear of the asphalt's edge (5.5 m).


def junction_poles(pub, road, name, c_off, s_corner, far_verge, depot=False, far=True, near=False, near_verge=None):
    """The poles of a junction's two ways along the public road `pub` (2026-12-10, agent "mall3"; the traffic's wish).
    A signal's yaw is THE WAY THE TRAFFIC IT CONTROLS DRIVES: the corner pole upstream of the mouth on the side road's
    side is the NEAR way's (the lane the side road leaves from, the side road on its right) - `<name>:corner_near` - the
    other corner's the FAR way's, `<name>:corner_far` (2026-12-11: named by role; were by compass). And `<name>:far`: a
    pole on the public road's FAR verge, a metre past the far way's stop line (20 m before the mouth's middle:
    signals.cpp kBack) - on that way's own right, its mast arm over its lane. c_off: the corners' poles that far either
    side of the side road's centre line, s_corner metres along it."""
    (mx, mz), _ = road.at(0.0)
    sj, _ = pub.project(mx, mz)
    side = 1 if pub.project(*road.at(min(14.0, road.len))[0])[1] > 0 else -1      # (the side road lies right of the public road's metres: the near way drives with them)
    _, (ux, uz) = pub.at(sj)
    nx, nz = side * ux, side * uz                            # the near way's drive
    # which corner is upstream for the near way: the one it meets first
    cs = sorted((c_off, -c_off), key=lambda o: (road.at(s_corner, o)[0][0] - mx) * nx + (road.at(s_corner, o)[0][1] - mz) * nz)
    for i, o in enumerate(cs):
        mark('signal', *road.at(s_corner, o)[0], yaw_of(nx, nz) if i == 0 else yaw_of(-nx, -nz), name + (':corner_near' if i == 0 else ':corner_far'), depot=depot)
    if far:
        (fx, fz), _ = pub.at(sj + side * 19.0, -side * far_verge)
        mark('signal', fx, fz, yaw_of(-nx, -nz), name + ':far', depot=depot)
    if near:
        # `<name>:near` (2026-12-11, agent "mall5"; the traffic's wish): the NEAR way's own pole as `:far` is the far way's - on
        # its right verge (the side road's side), a metre past its stop line, its yaw the way that traffic drives there
        # (near_verge: its own distance from the centre line where the far verge's is another - the coast road's far verge is
        #  held to 5.95 m by a ramp's deck. `west:near` since 2026-12-11: without it the near way's head stood on the corner
        #  pole, 14 m past its stop line)
        (fx, fz), (vx, vz) = pub.at(sj - side * 19.0, side * (far_verge if near_verge is None else near_verge))
        mark('signal', fx, fz, yaw_of(side * vx, side * vz), name + ':near', depot=depot)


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


def coast_walk(road, d0r):
    """The pavement along the coast road's south side from the west entrance to the bus stop (mall.roads `busstop coast`:
    where the interchange's slip lanes have ended), behind the slip lane and then behind the lay-by's own footway; the
    zebra over the coast road between the two stops, with its stop lines; the marks - and THE WAY FROM THE STOP TO THE
    DOORS (`mark walk .. bus`): along this pavement, over the west road's zebra at its mouth, down its east pavement, over
    the ring road at the west gate and along the plaza to the doors."""
    C = Road('course', (960.0, 1480.0, 1320.0, 1640.0))
    bx, bz = BUS_AT
    sj, _ = C.project(bx, bz)                             # the bus's place: the stops stand 12 m before it each way
    (qx, qz), _ = road.at(0.6, d0r(0.6) + PAVE_W)
    s0, o0 = C.project(qx, qz)
    side = 1 if o0 > 0 else -1                            # (the centre's side of the coast road)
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
    n = max(1, int(abs(b - a) / 46.0))
    # (all of it also in the MID model: the stop lies far from the plot, where the near model is never drawn - place.pkg `level near`)
    with upto(1):
        pavement(C, a, b, side, d0, lamps=[a + (b - a) * (i + 0.5) / n for i in range(n)], cells=(2, (0.5,), 1.25), nograss=True)
        # the zebra between the stops, kerb to kerb (the lay-bys' tapers make the road 16.6 m there), kerb ramps, stop lines
        zebra(C, sj - 1.5, sj + 1.5, -8.2, 8.2)
        stop_bar(C, sj - 3.6, sj - 3.2, 0.8, 5.3); stop_bar(C, sj + 3.2, sj + 3.6, -5.3, -0.8)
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
    # THE WAY TO THE DOORS (in order): from the zebra's end on the centre's side along the pavement's middle ...
    s = sj - way * 1.5
    pts = []
    while (s - s0) * way > 0.0:
        pts.append(C.at(s, side * (d0(s) + 0.5 * PAVE_W))[0]); s -= way * 6.0
    pts.append(C.at(s0, side * (d0(s0) + 0.5 * PAVE_W))[0])
    # ... round the west road's west corner to its zebra, over it, and down its east pavement to the gate ...
    for sr in (4.0, 9.0, 12.0): pts.append(road.at(sr, d0r(sr) + 0.5 * PAVE_W)[0])
    pts.append(road.at(12.0, -(d0r(12.0) + 0.5 * PAVE_W))[0])
    sr = 18.0
    while sr < road.len - 1.5: pts.append(road.at(sr, -(d0r(sr) + 0.5 * PAVE_W))[0]); sr += 6.0
    pts.append(road.at(road.len - 0.8, -(d0r(road.len) + 0.5 * PAVE_W))[0])
    # ... over the ring road's west leg at the gate's zebra (park:west), along the plaza to the doors (plot frame: x, z)
    for (x, z) in pts: walk_mark(x, z)
    zc = -0.5 * (WEST_ZEBRA[0] + WEST_ZEBRA[1])
    for (x, z, y) in ((-77.0, zc, TOP), (-70.6, zc, TOP), (-68.4, zc, FL), (-63.0, zc + 1.5, FL), (-57.0, -1.4, FL), (-40.0, -1.4, FL), (-22.0, -1.4, FL), (-5.0, -1.4, FL),
                      (0.0, -3.0, FL), (0.0, -9.0, FL)):
        walk_mark(ORG[0] + x, ORG[2] + z, y)


def park_walks():
    """Inside the plot (flat, the asphalt's top): the marked walkway from the main gate's west pavement to the plaza, its
    zebras over every aisle, and the west gate's crossing to the plaza's end. (Plot frame, written straight: x = X, z = -Y.)
    All of it PAINT (2026-12-11, agent "mall5"): zebras with their bars across the walk, the walkway between the bays two
    yellow lines with a white hatch (four hatched polygons), the gates' give-way bars."""
    x0, x1 = WALK
    xc = 0.5 * (x0 + x1)
    if mp_on():
        for (ya, yb) in ((-PY + 0.3, -74.0), (-67.0, -60.5), (-47.75, -41.25), (-28.5, -22.0), (-14.0, -7.0)):      # zebras over the aisles
            p_zebra((xc, TOP, -(0.5 * (ya + yb) + 0.1)), 0.0, yb - ya - 0.4, x1 - x0 - 0.2, 0.5, 0.5, 'white')
        for (ya, yb) in ((-74.0, -67.0), (-60.5, -47.75), (-41.25, -28.5), (-22.0, -14.0)):                         # between the bays: a hatched lane
            mp_rect(x0 + 0.02, ya, x0 + 0.14, yb, 'yellow'); mp_rect(x1 - 0.14, ya, x1 - 0.02, yb, 'yellow')
            p_hatch([(x0 + 0.3, TOP, -ya - 0.3), (x1 - 0.3, TOP, -ya - 0.3), (x1 - 0.3, TOP, -yb + 0.3), (x0 + 0.3, TOP, -yb + 0.3)], 0.12, 1.34, 152.9, 'white')
        # the west gate: a zebra over the ring road's leg to the plaza's end (north of the gate), give-way bars at both
        # gates for who drives out
        p_zebra((-0.5 * (PX + 69.6), TOP, -0.5 * (WEST_ZEBRA[0] + WEST_ZEBRA[1])), 1.5708, PX - 69.6 - 0.6, WEST_ZEBRA[1] - WEST_ZEBRA[0], 0.5, 0.5, 'white')
        mp_rect(-PX + 0.5, GATE_E_Y + 0.2, -PX + 0.9, GATE_E_Y + 3.3, 'white')
        mp_rect(GATE_X - 5.3, -PY + 0.5, GATE_X - 0.2, -PY + 0.9, 'white')
    for (ya, yb, name) in ((-PY + 0.3, -74.0, 'park:ring'), (-67.0, -60.5, 'park:aisle1'), (-47.75, -41.25, 'park:aisle2'), (-28.5, -22.0, 'park:aisle3'), (-14.0, -7.0, 'park:front')):
        rec(TXT, 'mark crossing %.2f %.2f %.2f %.4f %.2f %.2f %s' % (0.5 * (x0 + x1), TOP, -0.5 * (ya + yb), 0.0, yb - ya, x1 - x0, name))
    rec(TXT, 'mark crossing %.2f %.2f %.2f %.4f %.2f %.2f %s' % (-(PX - 4.2), TOP, -0.5 * (WEST_ZEBRA[0] + WEST_ZEBRA[1]), 1.5708, 8.4, 3.0, 'park:west'))
    rec(TXT, 'mark crossing %.2f %.2f %.2f %.4f %.2f %.2f %s' % (0.05, TOP, 10.5, 0.0, 6.2, 8.5, 'park:doors'))      # (the crossing before the doors: make_mall.py car_park)
