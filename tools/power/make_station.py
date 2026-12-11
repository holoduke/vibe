# Builds the NUCLEAR POWER STATION on the coast north of the airfield - two natural-draught cooling towers, two
# reactor buildings, the turbine hall, transformers, the switchyard, the offices, and the security round it
# (double fence, patrol strip, guard towers, the gate with its lock) - for the game:
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/power/make_station.py
# Output (the place package assets/places/power_station/ - its manifest place.pkg is kept by hand; engine/place_package.h):
#   station.mesh       everything, one block per "<zone>.<material>[@<show metres>]" (tools/power/power_lib.py)
#   station_far.mesh   the same place in a few thousand triangles: what stands on the horizon while the model
#                      itself is not loaded (the towers, the domes, the stack, the hall)
#   station.col        colliders ("box"), floodlights ("light"), lamps under roofs ("lightin"), red aviation
#                      lights ("beacon"), roofs ("shelter"), and its own: "gate x y z" (the middle of the
#                      gateway between the two fences, on the road), "tower x y z r h" (a cooling tower: its
#                      foot's middle, the radius of its mouth, its height - the steam), "line x y z yaw" (where
#                      the switchyard's line gantry stands: the power line begins there)
#   station.nav        where its guards and staff stand and walk (src/npc add_site)
#   preview_station_*.png   pictures of the model (Blender's workbench), to look at
#
# THE PLOT: 280 m (x) by 600 m (z), the origin at its CENTRE, the ground at y = 0; the paving's top at +0.06.
# The sea is EAST (+X). North (+Y): the cooling towers. South-east corner: the public forecourt and the gate.
# Keep in step with src/engine/power_station.h (the plot, the gate, the towers).
import bpy, math, os, random, sys

bpy.ops.wm.read_factory_settings(use_empty=True)
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'assets', 'places', 'power_station')
os.makedirs(OUT, exist_ok=True)
exec(open(os.path.join(ROOT, 'tools', 'power', 'power_lib.py')).read())
# PAINT (2026-12-11; engine/paint.h): the markings on the roads and the forecourt - edge lines, centre dashes, the car
# park's bays, the stop line and STOP before the lock, the stripes before the anti-vehicle blocks - are station.paint,
# projected onto the asphalt by the engine, no longer triangles of the model. (The yellow edge of the wedge barriers'
# steel plates and the signs' p_paint_* stay in the model: paint on steel, or not on the ground.)
exec(open(os.path.join(ROOT, 'tools', 'paint', 'paint_lib.py')).read())
LINE_COLOUR = {'p_line_w': 'white', 'p_line_y': 'yellow'}
RNG = random.Random(41)
PREVIEWS = os.environ.get('POWER_NO_PREVIEW') is None

HX, HY = 140.0, 300.0     # the plot's half sizes
TOP = 0.06                # the paving's top
SPOTS = []; NODES = []; LINKS = []; SEATS = []
TOWERS = []               # (x, y, mouth radius, height)
NAME = 'CAPE VIBE NUCLEAR POWER STATION'
OPERATOR = 'COASTAL GRID AUTHORITY'

# the security perimeter: the inner fence's corners (counter-clockwise from the south-west), the outer fence 8 m outside it
INNER = [(-128.0, -288.0), (8.0, -288.0), (8.0, -223.0), (128.0, -223.0), (128.0, 288.0), (-128.0, 288.0)]
OUTER = [(-136.0, -296.0), (16.0, -296.0), (16.0, -231.0), (136.0, -231.0), (136.0, 296.0), (-136.0, 296.0)]
GATE_X = 60.0             # the road through the gate runs north along this x
GATE_HALF = 6.5           # half the gateway's width


# ================================================================== the ground: paving, roads, markings
def rect(g, x0, y0, x1, y1, z, show=0):
    if g in LINE_COLOUR:      # (paint on the asphalt, whose top is TOP + 0.03)
        p_rect(x0, -y1, x1, -y0, TOP + 0.03, LINE_COLOUR[g]); return
    quad(g, (x0, y0, z), (x1, y0, z), (x1, y1, z), (x0, y1, z), None, show)


def dashes(x0, y0, x1, y1, z, w=0.14, dash=3.0, gap=6.0, g='p_line_w'):
    if g in LINE_COLOUR:      # (paint: one dashed line, its first dash at (x0, y0))
        p_line((x0, TOP + 0.03, -y0), (x1, TOP + 0.03, -y1), w, LINE_COLOUR[g], dash=(dash, gap)); return
    L = math.hypot(x1 - x0, y1 - y0); ux, uy = (x1 - x0) / L, (y1 - y0) / L; nx, ny = -uy * w * 0.5, ux * w * 0.5
    s = 0.0
    while s < L:
        e = min(s + dash, L)
        a = (x0 + ux * s, y0 + uy * s); b = (x0 + ux * e, y0 + uy * e)
        quad(g, (a[0] - nx, a[1] - ny, z), (b[0] - nx, b[1] - ny, z), (b[0] + nx, b[1] + ny, z), (a[0] + nx, a[1] + ny, z), None, 260)
        s += dash + gap


def road(x0, y0, x1, y1, w=7.0, centre=True):
    """A straight internal road (axis-aligned), its edge lines and centre dashes."""
    z = TOP + 0.03
    if abs(x1 - x0) < 0.01:
        rect('p_asphalt', x0 - w / 2, min(y0, y1), x0 + w / 2, max(y0, y1), z)
        for s in (-1, 1): rect('p_line_w', x0 + s * (w / 2 - 0.35) - 0.07, min(y0, y1), x0 + s * (w / 2 - 0.35) + 0.07, max(y0, y1), z + 0.02, 260)
    else:
        rect('p_asphalt', min(x0, x1), y0 - w / 2, max(x0, x1), y0 + w / 2, z)
        for s in (-1, 1): rect('p_line_w', min(x0, x1), y0 + s * (w / 2 - 0.35) - 0.07, max(x0, x1), y0 + s * (w / 2 - 0.35) + 0.07, z + 0.02, 260)
    if centre: dashes(x0, y0, x1, y1, z + 0.02)


PARK = []      # (x, y, yaw, toward): the forecourt's bays a parked car may stand in


def ground():
    zone('ground')
    # the whole plot: stone chippings; a skirt into the ground on three sides, the sea wall on the east
    rect('p_gravel', -HX, -HY, HX, HY, TOP)
    for (a, b) in (((-HX, -HY), (HX, -HY)), ((-HX, HY), (-HX, -HY)), ((HX, HY), (-HX, HY))):
        quad('p_conc', (a[0], a[1], -0.8), (b[0], b[1], -0.8), (b[0], b[1], TOP), (a[0], a[1], TOP))
    zone('seawall')
    # THE SEA WALL: the plot's east edge stands in the sea - a concrete wall down to the bed, a wave return on top, buttresses
    quad('p_conc_d', (HX, -HY, -16.0), (HX, HY, -16.0), (HX, HY, TOP), (HX, -HY, TOP))
    for y in range(-290, 300, 20):
        box('p_conc', (HX, y - 0.6, -16.0), (HX + 1.4, y + 0.6, -0.6))
    box('p_conc', (HX - 0.9, -HY, TOP), (HX + 0.5, HY, 1.3), col=True)
    for (ya, yb) in ((-HY, -HY), (HY, HY)):
        quad2('p_conc_d', (HX - 30.0, ya, -16.0), (HX, ya, -16.0), (HX, ya, TOP), (HX - 30.0, ya, TOP))
    zone('roads')
    # the ring road inside the inner fence, the spine from the gate, cross roads
    ring = [(-118.0, -278.0), (-2.0, -278.0), (-2.0, -213.0), (118.0, -213.0), (118.0, 278.0), (-118.0, 278.0)]
    for i in range(len(ring)):
        a, b = ring[i], ring[(i + 1) % len(ring)]
        road(a[0], a[1], b[0], b[1], 6.0, centre=False)
    road(GATE_X, -HY, GATE_X, -213.0, 7.0)                 # from the plot's edge through the forecourt and the gate
    road(GATE_X, -213.0, GATE_X, -60.0, 7.0)               # the spine north to the reactor yard
    road(-118.0, -60.0, 118.0, -60.0, 7.0)                 # south of the hall
    road(-118.0, 140.0, 118.0, 140.0, 7.0)                 # between the hall and the towers
    road(-88.0, -60.0, -88.0, 140.0, 6.0, centre=False)    # the transformers' road
    road(18.0, -60.0, 18.0, 140.0, 6.0, centre=False)      # between the hall and the reactors
    # concrete aprons round the reactors and the hall
    rect('p_conc', -60.0, -45.0, 132.0, 130.0, TOP + 0.015)
    # the patrol strip between the fences: raked sand
    zone('strip')
    for i in range(len(INNER)):
        a, b, c, d = INNER[i], INNER[(i + 1) % len(INNER)], OUTER[(i + 1) % len(OUTER)], OUTER[i]
        quad('p_sand', (d[0], d[1], TOP + 0.02), (c[0], c[1], TOP + 0.02), (b[0], b[1], TOP + 0.02), (a[0], a[1], TOP + 0.02))
    zone('forecourt')
    # the forecourt and the car park (public side of the fence)
    rect('p_asphalt', 18.0, -294.0, 134.0, -233.0, TOP + 0.03)
    for i in range(16):
        x = 72.0 + i * 2.7
        for (y0, y1) in ((-292.0, -287.0), (-262.0, -257.0), (-257.0, -252.0)):
            rect('p_line_w', x - 0.06, y0, x + 0.06, y1, TOP + 0.05, 200)
    # THE VISITORS' AND STAFF'S CARS (2026-12-10; the owner: "the car park at the power station is empty"): the bays a
    # parked car may stand in (parking.col `bay x y z yaw toward`; place.pkg `parked`). Not the six bays before the big
    # sign, not where the visitor centre's wall closes a bay or its people stand.
    for i in range(15):
        x = 72.0 + (i + 0.5) * 2.7
        if x > 89.5: PARK.append((x, -289.5, yaw_of(0.0, -1.0), 0.0))                      # the row at the plot's edge
        if abs(x - 86.0) > 2.0: PARK.append((x, -259.5, yaw_of(0.0, 1.0), 1.0))           # the double row by the visitor centre
        if x < 94.0: PARK.append((x, -254.5, yaw_of(0.0, -1.0), 1.0))
    rect('p_line_y', 54.0, -246.0, 66.0, -245.6, TOP + 0.05, 200)        # the stop line before the lock
    p_text((GATE_X + 1.75, TOP + 0.03, -(-249.0 + 0.8)), 0.0, 1.6, 'white', 'STOP')      # (read from the south; the stroke font's letters h high from the origin)


# ================================================================== fences
def fence_run(a, b, H, coil, arms_out, zone_name, opening=None, mesh=True):
    """A security fence from a to b: posts every 3 m, rails, welded mesh (fine), barbed wire or a razor coil on top."""
    zone(zone_name)
    (xa, ya), (xb, yb) = a, b
    L = math.hypot(xb - xa, yb - ya); ux, uy = (xb - xa) / L, (yb - ya) / L
    nx, ny = arms_out
    runs = [(0.0, L)]
    if opening: runs = [(0.0, opening[0]), (opening[1], L)]
    z0 = TOP
    for (s0, s1) in runs:
        if s1 - s0 < 0.5: continue
        P = lambda s, z: (xa + ux * s, ya + uy * s, z)
        m = max(1, int(round((s1 - s0) / 3.0)))
        for i in range(m + 1):
            s = s0 + (s1 - s0) * i / m
            x, y, _ = P(s, 0)
            box('p_galv', (x - 0.05, y - 0.05, z0 - 0.3), (x + 0.05, y + 0.05, z0 + H))
            if not coil:      # a Y of two arms with three strands each
                for sg in (1, -1): beam('p_galv', (x, y, z0 + H), (x + nx * 0.42 * sg, y + ny * 0.42 * sg, z0 + H + 0.45), 0.035, show=260)
        for h in (0.12, H * 0.5, H - 0.06): beam('p_galv', P(s0, z0 + h), P(s1, z0 + h), 0.045, show=500, ends=False)
        # the concrete kerb the mesh is set in (nothing digs under it)
        k0, k1 = P(s0, 0), P(s1, 0)
        box('p_conc', (min(k0[0], k1[0]) - 0.12, min(k0[1], k1[1]) - 0.12, z0 - 0.3), (max(k0[0], k1[0]) + 0.12, max(k0[1], k1[1]) + 0.12, z0 + 0.14))
        collide((min(k0[0], k1[0]) - 0.1, min(k0[1], k1[1]) - 0.1, z0 - 0.3), (max(k0[0], k1[0]) + 0.1, max(k0[1], k1[1]) + 0.1, z0 + H + 0.6), see=True)      # (see=True: the mesh is seen through - sight passes, nothing else: the sidecar's `box .. see`)
        # welded mesh: close uprights, wires across (thin two-sided strips; fine detail)
        nv = int((s1 - s0) / 0.5) if mesh else -1
        for i in range(nv + 1):
            s = s0 + (s1 - s0) * i / max(nv, 1)
            quad2('p_wire', P(s - 0.007, z0 + 0.14), P(s + 0.007, z0 + 0.14), P(s + 0.007, z0 + H - 0.04), P(s - 0.007, z0 + H - 0.04), 150)
        for k in range(int(H / 0.3)):
            h = 0.2 + k * 0.3
            quad2('p_wire', P(s0, z0 + h), P(s1, z0 + h), P(s1, z0 + h + 0.012), P(s0, z0 + h + 0.012), 220)
        if coil:              # a razor coil along the top: rings of flat tape
            n = int((s1 - s0) / 1.0)
            for i in range(n):
                s = s0 + (i + 0.5) * (s1 - s0) / n
                c = Vector(P(s, z0 + H + 0.36)); r = 0.34
                lean = 0.3 * (1 if i % 2 else -1)
                for j in range(5):
                    t0, t1 = TAU * j / 5, TAU * (j + 1) / 5
                    p0 = c + Vector((nx * math.cos(t0) * r + ux * lean * math.cos(t0), ny * math.cos(t0) * r + uy * lean * math.cos(t0), math.sin(t0) * r))
                    p1 = c + Vector((nx * math.cos(t1) * r + ux * lean * math.cos(t1), ny * math.cos(t1) * r + uy * lean * math.cos(t1), math.sin(t1) * r))
                    w = Vector((ux, uy, 0)) * 0.02
                    quad2('p_wire', p0 - w, p1 - w, p1 + w, p0 + w, 130)
            beam('p_galv', P(s0, z0 + H + 0.36), P(s1, z0 + H + 0.36), 0.02, show=260, ends=False)
        else:
            for sg in (1, -1):
                for k in range(3):
                    f = (k + 1) / 3.0
                    o = (nx * 0.42 * sg * f, ny * 0.42 * sg * f)
                    a3, b3 = P(s0, z0 + H + 0.45 * f), P(s1, z0 + H + 0.45 * f)
                    beam('p_wire', (a3[0] + o[0], a3[1] + o[1], a3[2]), (b3[0] + o[0], b3[1] + o[1], b3[2]), 0.016, show=180, ends=False)


def warning_sign(x, y, face, zone_name):
    zone(zone_name)
    fx, fy = face
    r = (-fy, fx, 0.0)
    o = Vector((x + fx * 0.09, y + fy * 0.09, TOP + 1.75))
    R, U = Vector(r), Vector((0, 0, 1))
    quad('p_paint_y', o - R * 0.45 - U * 0.6, o + R * 0.45 - U * 0.6, o + R * 0.45 + U * 0.6, o - R * 0.45 + U * 0.6, None, 160)
    trefoil('p_paint_y', 'p_paint_k', o + U * 0.2 + Vector((fx, fy, 0)) * 0.004, r, (0, 0, 1), 0.3, show=110)
    text('p_paint_k', 'DANGER', o - U * 0.34 + Vector((fx, fy, 0)) * 0.004, r, (0, 0, 1), 0.13, show=70, weight=0.16, out=(fx, fy, 0))
    text('p_paint_k', 'NO ENTRY', o - U * 0.52 + Vector((fx, fy, 0)) * 0.004, r, (0, 0, 1), 0.1, show=70, weight=0.16, out=(fx, fy, 0))


def fences():
    n = len(INNER)
    for i in range(n):
        for (poly, H, coil, tag) in ((INNER, 3.6, True, 'fin'), (OUTER, 3.2, False, 'fout')):
            a, b = poly[i], poly[(i + 1) % n]
            L = math.hypot(b[0] - a[0], b[1] - a[1]); ux, uy = (b[0] - a[0]) / L, (b[1] - a[1]) / L
            out = (uy, -ux)                                # (counter-clockwise polygon: outward is to the right)
            opening = None
            if i == 2 and poly is INNER: opening = (GATE_X - GATE_HALF - a[0], GATE_X + GATE_HALF - a[0])
            if i == 2 and poly is OUTER: opening = (GATE_X - GATE_HALF - a[0], GATE_X + GATE_HALF - a[0])
            # long sides are cut into stretches of about 100 m: each a zone of its own (culled and simplified by itself)
            parts = max(1, int(round(L / 100.0)))
            for k in range(parts):
                s0, s1 = L * k / parts, L * (k + 1) / parts
                pa = (a[0] + ux * s0, a[1] + uy * s0); pb = (a[0] + ux * s1, a[1] + uy * s1)
                op = None
                if opening and opening[0] < s1 and opening[1] > s0: op = (max(opening[0] - s0, 0.0), min(opening[1] - s0, s1 - s0))
                fence_run(pa, pb, H, coil, out, '%s%d_%d' % (tag, i, k), op)
                if poly is OUTER:
                    m = max(1, int((s1 - s0) / 40.0))
                    for j in range(m):
                        s = s0 + (j + 0.5) * (s1 - s0) / m
                        if opening and opening[0] - 3 < s < opening[1] + 3: continue
                        warning_sign(a[0] + ux * s, a[1] + uy * s, out, '%s%d_%d' % (tag, i, k))


# ================================================================== the cooling towers
def ct_radius(z, H=150.0):
    zt, rt, b = 0.75 * H, 31.0, 71.5
    return rt * math.sqrt(1.0 + ((z - zt) / b) ** 2)


def cooling_tower(cx, cy, name, H=150.0, far=False):
    zone(name)
    seg = 24 if far else 72
    lint = 9.5
    step = 12.0 if far else 1.6
    zs = [lint]
    while zs[-1] + step < H - 0.5: zs.append(zs[-1] + step)
    zs.append(H)
    # the shell in one piece (a coarser level of it must not open up); every pour of the climbing formwork shows as
    # a fine dark line round it, every sixth as a band of slightly other concrete
    lathe('p_conc', cx, cy, [(ct_radius(z, H), z) for z in ([lint] + list(range(12, int(H), 3 if not far else 14)) + [H])], seg)
    if not far:
        for k in range(1, len(zs) - 1):
            if k % 6 == 0: lathe('p_conc_b', cx, cy, [(ct_radius(zs[k], H) + 0.03, zs[k]), (ct_radius(zs[k + 1], H) + 0.03, zs[k + 1])], seg, show=1200)
            if k % 2 == 0: lathe('p_form', cx, cy, [(ct_radius(zs[k], H) + 0.045, zs[k] - 0.05), (ct_radius(zs[k], H) + 0.045, zs[k] + 0.05)], seg, show=500)
    rtop = ct_radius(H, H)
    if far:
        disc('p_conc_d', cx, cy, H - 3.0, rtop - 0.5, seg)
        lathe('p_conc_d', cx, cy, [(ct_radius(0.0, H) + 2.0, 0.0), (ct_radius(lint, H), lint)], seg)
        return
    # the inside (dark, damp), the rim, the drift eliminators as a floor low inside
    lathe('p_conc_in', cx, cy, [(ct_radius(z, H) - 0.9, z) for z in range(12, int(H) + 1, 6)] + [(rtop - 0.35, H)], 48, inward=True)
    disc('p_conc', cx, cy, H, rtop, seg, r_in=rtop - 0.35)
    lathe('p_conc', cx, cy, [(rtop + 0.45, H - 1.1), (rtop + 0.45, H + 0.1), (rtop, H + 0.1)], seg)       # the stiffening ring at the mouth
    disc('p_conc', cx, cy, H - 1.1, rtop + 0.45, seg, r_in=rtop - 0.2, down=True)
    disc('p_fill', cx, cy, 12.5, ct_radius(12.5, H) - 1.0, 48)
    disc('p_fill', cx, cy, lint + 0.2, ct_radius(lint, H) - 0.2, 48, down=True)
    # the lintel ring and the diagonal columns that carry the shell over the air inlet
    rl = ct_radius(lint, H)
    lathe('p_conc', cx, cy, [(rl + 0.5, lint - 1.2), (rl + 0.5, lint + 0.4), (rl, lint + 0.4)], seg)
    disc('p_conc', cx, cy, lint - 1.2, rl + 0.5, seg, r_in=rl - 0.9, down=True)
    nb = 44; rb = rl + 3.4
    for i in range(nb):
        a0 = TAU * i / nb; a1 = TAU * (i + 0.5) / nb; a2 = TAU * (i + 1) / nb
        top = (cx + rl * math.cos(a1) * 0.995, cy + rl * math.sin(a1) * 0.995, lint - 1.1)
        for a in (a0, a2):
            cyl('p_conc', (cx + rb * math.cos(a), cy + rb * math.sin(a), 0.4), top, 0.42, 8, caps=False)
    for i in range(nb):       # a pedestal under each pair
        a = TAU * i / nb
        x, y = cx + rb * math.cos(a), cy + rb * math.sin(a)
        cyl('p_conc', (x, y, TOP), (x, y, 0.75), 1.0, 8, caps=True)
    # the basin: a ring wall, the water in it, the sill
    rw = rb + 4.5
    lathe('p_conc', cx, cy, [(rw + 0.4, TOP), (rw + 0.4, 1.5), (rw, 1.5), (rw, 0.9)], seg)
    disc('p_water', cx, cy, 0.9, rw, 48)
    for k in range(24): collide((cx + rw * math.cos(TAU * k / 24) - 2.2, cy + rw * math.sin(TAU * k / 24) - 2.2, 0.0), (cx + rw * math.cos(TAU * k / 24) + 2.2, cy + rw * math.sin(TAU * k / 24) + 2.2, 1.6))
    # solid for whatever flies or drives into it: boxes inside the shell, by height
    for (z0, z1) in ((1.0, 30.0), (30.0, 60.0), (60.0, 95.0), (95.0, 125.0), (125.0, H)):
        r = min(ct_radius(z0, H), ct_radius(z1, H), ct_radius((z0 + z1) / 2, H)) * 0.72
        collide((cx - r, cy - r, z0), (cx + r, cy + r, z1))
        r2 = r * 1.27
        for k in range(8):
            a = TAU * (k + 0.5) / 8
            collide((cx + r2 * math.cos(a) - 5.0, cy + r2 * math.sin(a) - 5.0, z0), (cx + r2 * math.cos(a) + 5.0, cy + r2 * math.sin(a) + 5.0, z1))
    # weather: dark streaks down from the mouth and from the throat, pale lime runs low on the shell
    for k in range(90):
        a = RNG.uniform(0, TAU); w = RNG.uniform(0.5, 2.6)
        if k < 55: zt, ln, g = H - 0.6, RNG.uniform(8.0, 55.0), 'p_streak'
        elif k < 75: zt, ln, g = RNG.uniform(70.0, 110.0), RNG.uniform(10.0, 40.0), 'p_streak'
        else: zt, ln, g = RNG.uniform(22.0, 45.0), RNG.uniform(8.0, 22.0), 'p_lime'
        n = max(2, int(ln / 5.0))
        for j in range(n):
            za, zb = zt - ln * j / n, zt - ln * (j + 1) / n
            if zb < lint + 0.5: break
            wa, wb = w * (1.0 - 0.75 * j / n), w * (1.0 - 0.75 * (j + 1) / n)
            ra, rb2 = ct_radius(za, H) + 0.04, ct_radius(zb, H) + 0.04
            def P(r, z, off): return (cx + r * math.cos(a + off / r), cy + r * math.sin(a + off / r), z)
            quad(g, P(rb2, zb, -wb / 2), P(rb2, zb, wb / 2), P(ra, za, wa / 2), P(ra, za, -wa / 2), None, 1500)
    # a stair tower up the shell to a door, the ladder cage on to the rim; aviation lights
    a = math.radians(205.0)
    for z in (H + 0.5, 0.5 * H, 0.75 * H):
        nl = 8 if z > H else 4
        for i in range(nl):
            b = TAU * (i + 0.5) / nl
            r = ct_radius(min(z, H), H) + 0.5
            p = (cx + r * math.cos(b), cy + r * math.sin(b), z)
            box('p_galv', (p[0] - 0.12, p[1] - 0.12, p[2] - 0.5), (p[0] + 0.12, p[1] + 0.12, p[2]), show=600)
            ball('p_lamp_r', (p[0], p[1], p[2] + 0.22), 0.34, 8, 5)
            BEACONS.append((p[0], p[1], p[2] + 0.22))
    for z in range(2, int(H), 3):
        r = ct_radius(max(z, lint), H) + 0.45
        p = Vector((cx + r * math.cos(a), cy + r * math.sin(a), float(z)))
        t = Vector((-math.sin(a), math.cos(a), 0.0))
        beam('p_galv', p - t * 0.3, p + t * 0.3, 0.05, show=350)
        if z + 3 < H:
            r2 = ct_radius(max(z + 3, lint), H) + 0.45
            q = Vector((cx + r2 * math.cos(a), cy + r2 * math.sin(a), float(z + 3)))
            for s in (-0.3, 0.3): beam('p_galv', p + t * s, q + t * s, 0.05, show=500, ends=False)
    # the big circulating-water pipes into the basin and the riser at the middle
    ang = math.atan2(-cy + 100.0, -cx)       # toward the hall
    for s in (-3.0, 3.0):
        px, py = cx + (rw + 0.2) * math.cos(ang) - math.sin(ang) * s, cy + (rw + 0.2) * math.sin(ang) + math.cos(ang) * s
        qx, qy = cx + (rw + 14.0) * math.cos(ang) - math.sin(ang) * s, cy + (rw + 14.0) * math.sin(ang) + math.cos(ang) * s
        cyl('p_pipe', (px, py, 2.2), (qx, qy, 2.2), 1.5, 16)
        cyl('p_pipe', (qx, qy, 2.2), (qx, qy, -0.5), 1.5, 16)
        for f in (0.3, 0.7):
            mx_, my_ = px + (qx - px) * f, py + (qy - py) * f
            box('p_conc', (mx_ - 1.9, my_ - 1.9, TOP), (mx_ + 1.9, my_ + 1.9, 0.9))
        collide((min(px, qx) - 1.5, min(py, qy) - 1.5, 0.0), (max(px, qx) + 1.5, max(py, qy) + 1.5, 3.8))
    TOWERS.append((cx, cy, rtop - 1.0, H))


# ================================================================== buildings
def windows_row(g_frame, g_glass, a, b, z0, z1, n, lit_every=0, out=0.06, lit='p_win_lit', show=0):
    """n windows between a and b on a wall (a -> b along the wall, the outward side to the right of a -> b)."""
    (xa, ya), (xb, yb) = a, b
    L = math.hypot(xb - xa, yb - ya); ux, uy = (xb - xa) / L, (yb - ya) / L
    nx, ny = uy, -ux
    w = L / n
    for i in range(n):
        s0, s1 = i * w + w * 0.14, (i + 1) * w - w * 0.14
        g = lit if (lit_every and (i * 7 + int(z0 * 3)) % lit_every == 0) else g_glass
        P = lambda s, z, o: (xa + ux * s + nx * o, ya + uy * s + ny * o, z)
        quad(g, P(s0, z0, out), P(s1, z0, out), P(s1, z1, out), P(s0, z1, out), None, show)
        f = 0.08
        for (p0, p1) in ((P(s0, z0, out), P(s1, z0, out)), (P(s0, z1, out), P(s1, z1, out)), (P(s0, z0, out), P(s0, z1, out)), (P(s1, z0, out), P(s1, z1, out))):
            beam(g_frame, p0, p1, f, f, show=300, ends=False)


def building(name, x0, y0, x1, y1, h, wall='p_clad', plinth=1.2, roof='p_roof', parapet=0.6, band=None, col=True):
    zone(name)
    box('p_conc', (x0 - 0.15, y0 - 0.15, TOP), (x1 + 0.15, y1 + 0.15, plinth), top=False)
    box(wall, (x0, y0, plinth), (x1, y1, h), top=False)
    if band: box(band, (x0 - 0.04, y0 - 0.04, h - 1.6), (x1 + 0.04, y1 + 0.04, h - 0.5), top=False)
    rect(roof, x0, y0, x1, y1, h - 0.25)
    for (a, b) in (((x0, y0), (x1, y0)), ((x1, y0), (x1, y1)), ((x1, y1), (x0, y1)), ((x0, y1), (x0, y0))):
        box('p_galv', (min(a[0], b[0]) - 0.12, min(a[1], b[1]) - 0.12, h - 0.3), (max(a[0], b[0]) + 0.12, max(a[1], b[1]) + 0.12, h + parapet - 0.3))
    if col: collide((x0, y0, 0.0), (x1, y1, h))
    SHELTERS.append((x0, y0, x1, y1, h))


def door(g, x, y, face, w=1.1, h=2.2, lamp=True):
    fx, fy = face
    r = Vector((-fy, fx, 0.0)); o = Vector((x + fx * 0.07, y + fy * 0.07, TOP))
    quad(g, o - r * w / 2, o + r * w / 2, o + r * w / 2 + Vector((0, 0, h)), o - r * w / 2 + Vector((0, 0, h)), None, 400)
    box('p_conc', (x - abs(r.x) * w * 0.7 - abs(fx) * 0.1 + min(fx, 0) * 1.2, y - abs(r.y) * w * 0.7 - abs(fy) * 0.1 + min(fy, 0) * 1.2, TOP),
        (x + abs(r.x) * w * 0.7 + abs(fx) * 0.1 + max(fx, 0) * 1.2, y + abs(r.y) * w * 0.7 + abs(fy) * 0.1 + max(fy, 0) * 1.2, TOP + 0.12))
    if lamp:
        box('p_lamp_w', (x + fx * 0.1 - 0.12, y + fy * 0.1 - 0.12, h + 0.35), (x + fx * 0.22 + 0.12, y + fy * 0.22 + 0.12, h + 0.5), bottom=True, show=500)
        LIGHTS_IN.append((x + fx * 1.2, y + fy * 1.2, h + 0.2, 0.6))


def louvre(x, y, z0, z1, face, w, g='p_galv', show=350):
    fx, fy = face
    r = Vector((-fy, fx, 0.0)); o = Vector((x, y, 0.0)); f = Vector((fx, fy, 0.0))
    n = int((z1 - z0) / 0.22)
    for i in range(n):
        z = z0 + i * 0.22
        quad2(g, o - r * w / 2 + f * 0.03 + Vector((0, 0, z)), o + r * w / 2 + f * 0.03 + Vector((0, 0, z)), o + r * w / 2 + f * 0.14 + Vector((0, 0, z + 0.16)), o - r * w / 2 + f * 0.14 + Vector((0, 0, z + 0.16)), show)
    for s in (-1, 1): beam(g, o + r * s * w / 2 + f * 0.08 + Vector((0, 0, z0)), o + r * s * w / 2 + f * 0.08 + Vector((0, 0, z1)), 0.08, 0.16, show=show)
    quad('p_paint_k', o - r * w / 2 + f * 0.02 + Vector((0, 0, z0)), o + r * w / 2 + f * 0.02 + Vector((0, 0, z0)), o + r * w / 2 + f * 0.02 + Vector((0, 0, z1)), o - r * w / 2 + f * 0.02 + Vector((0, 0, z1)))


def reactor(cx, cy, name, far=False):
    zone(name)
    R, HW, HD = 21.0, 44.0, 15.0
    seg = 20 if far else 64
    # the containment: a post-tensioned concrete cylinder under a dome
    lathe('p_conc_w', cx, cy, [(R, 0.0), (R, HW)], seg)
    if not far:
        z = 2.2
        while z < HW - 1.0:
            lathe('p_form', cx, cy, [(R + 0.03, z - 0.035), (R + 0.03, z + 0.035)], seg, show=500)
            z += 2.2
    nd = 4 if far else 14
    prof = [(R * math.cos(math.radians(90.0 * i / nd)), HW + HD * math.sin(math.radians(90.0 * i / nd))) for i in range(nd + 1)]
    prof[-1] = (0.01, HW + HD)
    lathe('p_conc_w', cx, cy, prof, seg)
    if far: return
    lathe('p_conc', cx, cy, [(R + 0.7, HW - 2.2), (R + 0.7, HW + 0.2), (R - 0.3, HW + 1.2)], seg)        # the ring beam at the springing
    for i in range(4):                                            # the tendons' buttresses
        a = TAU * (i + 0.5) / 4
        c, s = math.cos(a), math.sin(a)
        for j in range(2):
            pass
        p = [(cx + (R - 0.3) * c - 1.6 * -s, cy + (R - 0.3) * s - 1.6 * c), (cx + (R + 1.1) * c - 1.6 * -s, cy + (R + 1.1) * s - 1.6 * c),
             (cx + (R + 1.1) * c + 1.6 * -s, cy + (R + 1.1) * s + 1.6 * c), (cx + (R - 0.3) * c + 1.6 * -s, cy + (R - 0.3) * s + 1.6 * c)]
        for e in range(4):
            a2, b2 = p[e], p[(e + 1) % 4]
            quad('p_conc', (a2[0], a2[1], 0.0), (b2[0], b2[1], 0.0), (b2[0], b2[1], HW + 0.2), (a2[0], a2[1], HW + 0.2))
        quad('p_conc', (p[0][0], p[0][1], HW + 0.2), (p[1][0], p[1][1], HW + 0.2), (p[2][0], p[2][1], HW + 0.2), (p[3][0], p[3][1], HW + 0.2))
    # rain streaks under the ring beam and down the dome
    for k in range(40):
        a = RNG.uniform(0, TAU); w = RNG.uniform(0.3, 1.2); ln = RNG.uniform(4.0, 22.0)
        zt = HW - 2.3
        def P(z_, off): return (cx + (R + 0.035) * math.cos(a + off / R), cy + (R + 0.035) * math.sin(a + off / R), z_)
        quad('p_streak', P(zt - ln, -w * 0.15), P(zt - ln, w * 0.15), P(zt, w / 2), P(zt, -w / 2), None, 900)
    # the equipment hatch (east: toward the sea road) with its platform, the personnel lock, a lightning rod, a beacon
    hx, hy = cx + R + 0.25, cy
    for i in range(20):
        t0, t1 = TAU * i / 20, TAU * (i + 1) / 20
        tri('p_paint_g', (hx, hy, 15.0), (hx, hy + 3.4 * math.cos(t0), 15.0 + 3.4 * math.sin(t0)), (hx, hy + 3.4 * math.cos(t1), 15.0 + 3.4 * math.sin(t1)))
        beam('p_steel', (hx + 0.1, hy + 3.5 * math.cos(t0), 15.0 + 3.5 * math.sin(t0)), (hx + 0.1, hy + 3.5 * math.cos(t1), 15.0 + 3.5 * math.sin(t1)), 0.3, show=600)
    box('p_grate', (cx + R, cy - 5.0, 11.2), (cx + R + 7.0, cy + 5.0, 11.4), bottom=True)
    for (px, py) in ((cx + R + 6.7, cy - 4.7), (cx + R + 6.7, cy + 4.7)):
        box('p_steel', (px - 0.15, py - 0.15, TOP), (px + 0.15, py + 0.15, 11.2))
    for (a3, b3) in (((cx + R + 7.0, cy - 5.0), (cx + R + 7.0, cy + 5.0)), ((cx + R, cy - 5.0), (cx + R + 7.0, cy - 5.0)), ((cx + R, cy + 5.0), (cx + R + 7.0, cy + 5.0))):
        for h in (11.95, 12.5): beam('p_paint_y', (a3[0], a3[1], h), (b3[0], b3[1], h), 0.05, show=300)
    cyl('p_steel', (cx, cy, HW + HD), (cx, cy, HW + HD + 4.0), 0.06, 6)
    ball('p_lamp_r', (cx, cy, HW + HD + 0.5), 0.3, 8, 5); BEACONS.append((cx, cy, HW + HD + 0.5))
    # the auxiliary building wrapped round its west and north (toward the hall): boxes with louvres and doors
    zone(name + 'aux')
    box('p_clad', (cx - R - 14.0, cy - 16.0, 1.0), (cx - R + 6.0, cy + 16.0, 16.0)); box('p_conc', (cx - R - 14.15, cy - 16.15, TOP), (cx - R + 6.15, cy + 16.15, 1.0), top=False)
    box('p_clad_b', (cx - R - 14.05, cy - 16.05, 14.2), (cx - R + 6.05, cy + 16.05, 15.2), top=False)
    box('p_clad', (cx - 12.0, cy + R - 4.0, 1.0), (cx + 14.0, cy + R + 10.0, 11.0)); box('p_conc', (cx - 12.15, cy + R - 4.15, TOP), (cx + 14.15, cy + R + 10.15, 1.0), top=False)
    collide((cx - R - 14.0, cy - 16.0, 0.0), (cx - R + 6.0, cy + 16.0, 16.0)); collide((cx - 12.0, cy + R - 4.0, 0.0), (cx + 14.0, cy + R + 10.0, 11.0))
    for yy in (-10.0, 0.0, 10.0): louvre(cx - R - 14.0, cy + yy, 9.0, 12.5, (-1, 0), 5.0)
    door('p_paint_g', cx - R - 14.0, cy - 13.0, (-1, 0)); door('p_paint_g', cx + 8.0, cy + R + 10.0, (0, 1))
    for xx in (-6.0, 2.0, 10.0): louvre(cx + xx, cy + R + 10.0, 6.5, 9.0, (0, 1), 4.0)
    # the steam tunnel to the hall: a concrete bridge with the four main steam lines' relief stacks on it
    box('p_conc', (-5.0, cy - 6.0, 17.0), (cx - R - 14.0, cy + 6.0, 26.0), bottom=True)
    for (px, py) in ((2.0, cy - 5.0), (2.0, cy + 5.0), (12.0, cy - 5.0), (12.0, cy + 5.0)):
        box('p_conc', (px - 0.6, py - 0.6, TOP), (px + 0.6, py + 0.6, 17.0), col=True)
    for i in range(4):
        px = 0.0 + i * 4.2
        cyl('p_steel', (px, cy - 3.0, 26.0), (px, cy - 3.0, 30.5), 0.38, 10); cyl('p_steel', (px, cy + 3.0, 26.0), (px, cy + 3.0, 30.5), 0.38, 10)
    # the solid body: boxes in the drum and the dome
    r = R * 0.72
    collide((cx - r, cy - r, 0.0), (cx + r, cy + r, HW + 6.0)); collide((cx - R, cy - 7.0, 0.0), (cx + R, cy + 7.0, HW)); collide((cx - 7.0, cy - R, 0.0), (cx + 7.0, cy + R, HW))
    for k in range(4):
        a = TAU * (k + 0.5) / 4
        collide((cx + 17.0 * math.cos(a) - 3.2, cy + 17.0 * math.sin(a) - 3.2, 0.0), (cx + 17.0 * math.cos(a) + 3.2, cy + 17.0 * math.sin(a) + 3.2, HW))
    collide((cx - 9.0, cy - 9.0, HW), (cx + 9.0, cy + 9.0, HW + HD - 1.5))
    # the unit's number, large, on the drum toward the gate road
    a = math.radians(-90.0)
    text('p_paint_k', name[-1], (cx + (R + 0.05) * math.cos(a), cy + (R + 0.05) * math.sin(a), 30.0), (1, 0, 0), (0, 0, 1), 6.0, show=900, weight=0.14, out=(0, -1, 0))


def turbine_hall(far=False):
    zone('hall')
    x0, y0, x1, y1, h = -45.0, -35.0, -5.0, 125.0, 30.0
    if far:
        box('p_clad', (x0, y0, 0.0), (x1, y1, h)); return
    box('p_conc', (x0 - 0.2, y0 - 0.2, TOP), (x1 + 0.2, y1 + 0.2, 6.0), top=False)
    box('p_clad', (x0, y0, 6.0), (x1, y1, h), top=False)
    box('p_clad_b', (x0 - 0.05, y0 - 0.05, h - 3.2), (x1 + 0.05, y1 + 0.05, h - 1.2), top=False)
    # a shallow pitched roof with a ridge ventilator
    xm = (x0 + x1) / 2
    quad('p_roof', (x0 - 0.6, y0 - 0.6, h), (xm, y0 - 0.6, h + 2.4), (xm, y1 + 0.6, h + 2.4), (x0 - 0.6, y1 + 0.6, h))
    quad('p_roof', (xm, y0 - 0.6, h + 2.4), (x1 + 0.6, y0 - 0.6, h), (x1 + 0.6, y1 + 0.6, h), (xm, y1 + 0.6, h + 2.4))
    for y in (y0, y1): tri('p_clad', (x0, y, h), (x1, y, h), (xm, y, h + 2.4)) if y == y0 else tri('p_clad', (x1, y, h), (x0, y, h), (xm, y, h + 2.4))
    for i in range(10):
        ya = y0 + 8.0 + i * 15.2
        box('p_galv', (xm - 1.8, ya, h + 2.2), (xm + 1.8, ya + 11.0, h + 4.0))
        louvre(xm - 1.8, ya + 5.5, h + 2.6, h + 3.8, (-1, 0), 10.0, show=500); louvre(xm + 1.8, ya + 5.5, h + 2.6, h + 3.8, (1, 0), 10.0, show=500)
    for i in range(6):
        ya = y0 + 14.0 + i * 26.0
        for xx in (x0 + 8.0, x1 - 8.0):
            cyl('p_galv', (xx, ya, h + 1.0), (xx, ya, h + 2.6), 1.1, 12); cyl('p_galv', (xx, ya, h + 2.6), (xx, ya, h + 2.9), 1.5, 12)
    # tall windows down both long sides (lit at night), pilasters between them, downpipes
    n = 16
    for (xw, face) in ((x0, (-1, 0)), (x1, (1, 0))):
        for i in range(n):
            ya = y0 + 4.0 + i * (y1 - y0 - 8.0) / n
            yb = ya + (y1 - y0 - 8.0) / n
            a, b = ((xw, yb), (xw, ya)) if face[0] < 0 else ((xw, ya), (xw, yb))
            g = 'p_win_lit' if i % 3 != 1 else 'p_win'
            windows_row('p_galv', g, a, b, 9.0, 24.0, 1, lit='p_win_lit')
            for zz in (12.75, 16.5, 20.25): beam('p_galv', (xw + face[0] * 0.07, ya + 1.0, zz), (xw + face[0] * 0.07, yb - 1.0, zz), 0.07, show=400)
            box('p_clad_d', (xw + face[0] * 0.02 - 0.2, ya - 0.3, 6.0), (xw + face[0] * 0.3 + 0.2 * face[0], ya + 0.3, h - 3.2), top=False)
        for i in range(0, n + 1, 4):
            ya = y0 + 4.0 + i * (y1 - y0 - 8.0) / n
            cyl('p_galv', (xw + face[0] * 0.5, ya + 0.6, 0.3), (xw + face[0] * 0.5, ya + 0.6, h - 0.2), 0.09, 6, caps=False, show=500)
    # the south gable: the great door for the turbine rotors, a personnel door, the station's name
    quad('p_paint_g', (xm - 5.0, y0 - 0.08, TOP), (xm + 5.0, y0 - 0.08, TOP), (xm + 5.0, y0 - 0.08, 10.0), (xm - 5.0, y0 - 0.08, 10.0))
    for k in range(9): beam('p_steel', (xm - 5.0, y0 - 0.12, 1.0 + k * 1.05), (xm + 5.0, y0 - 0.12, 1.0 + k * 1.05), 0.06, show=300)
    door('p_paint_g', xm + 9.0, y0, (0, -1))
    text('p_paint_k', 'TURBINE HALL', (xm, y0 - 0.1, 12.5), (1, 0, 0), (0, 0, 1), 1.6, show=500, out=(0, -1, 0))
    windows_row('p_galv', 'p_win', (x0 + 4.0, y0), (x1 - 4.0, y0), 16.0, 24.0, 6, lit_every=2)
    windows_row('p_galv', 'p_win', (x1 - 4.0, y1), (x0 + 4.0, y1), 16.0, 24.0, 6, lit_every=3)
    collide((x0, y0, 0.0), (x1, y1, h + 2.0)); SHELTERS.append((x0, y0, x1, y1, h))
    # the electrical annex along the west side; stair towers at the corners
    zone('annex')
    box('p_conc', (x0 - 12.2, y0 + 5.8, TOP), (x0, y1 - 5.8, 1.0), top=False)
    box('p_clad', (x0 - 12.0, y0 + 6.0, 1.0), (x0, y1 - 6.0, 11.0)); box('p_clad_b', (x0 - 12.05, y0 + 5.95, 9.6), (x0, y1 - 5.95, 10.4), top=False)
    windows_row('p_galv', 'p_win', (x0 - 12.0, y1 - 8.0), (x0 - 12.0, y0 + 8.0), 6.2, 8.2, 28, lit_every=3, show=700)
    for yy in (y0 + 12.0, 45.0, y1 - 12.0): door('p_paint_g', x0 - 12.0, yy, (-1, 0))
    collide((x0 - 12.0, y0 + 6.0, 0.0), (x0, y1 - 6.0, 11.0))
    for (sx, sy) in ((x0 - 3.0, y0 - 5.0), (x1 - 3.0, y1)):
        box('p_conc', (sx, sy, TOP), (sx + 6.0, sy + 5.0, h + 3.0), col=True)
        windows_row('p_galv', 'p_win', (sx + 0.5, sy if sy < 0 else sy + 5.0), (sx + 5.5, sy if sy < 0 else sy + 5.0), 3.0, h, 1, show=600) if sy < 0 else None


def stack(x, y, H=110.0, far=False):
    zone('stack')
    seg = 8 if far else 20
    lathe('p_conc_w', x, y, [(3.0, 0.0), (2.6, 20.0), (2.1, 60.0), (1.7, H)], seg)
    if far: return
    disc('p_paint_k', x, y, H - 0.5, 1.6, seg)
    for (z0, z1) in ((H - 12.0, H - 6.0), (H - 24.0, H - 18.0)): lathe('p_paint_r', x, y, [(1.9 + (H - z0) * 0.008, z0), (1.9 + (H - z1) * 0.008, z1)], seg)
    for z in (H - 2.0, 0.66 * H, 0.33 * H):
        r = 3.0 - (3.0 - 1.7) * z / H + 0.2
        lathe('p_grate', x, y, [(r, z - 0.1), (r + 1.2, z - 0.1)], 12); lathe('p_grate', x, y, [(r + 1.2, z - 0.1), (r, z - 0.12)], 12)
        for i in range(12):
            a = TAU * i / 12; a2 = TAU * (i + 1) / 12
            beam('p_galv', (x + (r + 1.2) * math.cos(a), y + (r + 1.2) * math.sin(a), z), (x + (r + 1.2) * math.cos(a), y + (r + 1.2) * math.sin(a), z + 1.1), 0.05, show=400)
            beam('p_galv', (x + (r + 1.2) * math.cos(a), y + (r + 1.2) * math.sin(a), z + 1.1), (x + (r + 1.2) * math.cos(a2), y + (r + 1.2) * math.sin(a2), z + 1.1), 0.05, show=400)
        for i in range(4):
            a = TAU * i / 4
            p = (x + (r + 1.2) * math.cos(a), y + (r + 1.2) * math.sin(a), z + 1.35)
            ball('p_lamp_r', p, 0.3, 8, 5); BEACONS.append(p)
    for z in range(1, int(H) - 2):
        beam('p_galv', (x - 0.25, y - 3.05 + 1.3 * z / H, z), (x + 0.25, y - 3.05 + 1.3 * z / H, z), 0.04, show=250)
    collide((x - 2.4, y - 2.4, 0.0), (x + 2.4, y + 2.4, H))
    box('p_clad', (x - 7.0, y + 3.0, 1.0), (x + 7.0, y + 15.0, 8.0)); box('p_conc', (x - 7.15, y + 2.85, TOP), (x + 7.15, y + 15.15, 1.0), top=False)
    cyl('p_galv', (x, y + 9.0, 8.0), (x, y + 9.0, 12.0), 1.2, 12); cyl('p_galv', (x, y + 9.0, 12.0), (x, y + 2.4, 12.0), 1.2, 12)
    collide((x - 7.0, y + 3.0, 0.0), (x + 7.0, y + 15.0, 8.0))


def tank(x, y, r, h, name, g='p_paint_w'):
    zone(name)
    lathe(g, x, y, [(r, 0.3), (r, h), (r * 0.6, h + r * 0.22), (0.01, h + r * 0.3)], 32)
    lathe('p_conc', x, y, [(r + 0.5, TOP), (r + 0.5, 0.3), (r, 0.3)], 32)
    for z in (h * 0.33, h * 0.66): lathe('p_galv', x, y, [(r + 0.04, z - 0.06), (r + 0.04, z + 0.06)], 32, show=600)
    for i in range(int(h / 0.3)):
        z = 0.4 + i * 0.3
        beam('p_galv', (x + r + 0.12, y - 0.25, z), (x + r + 0.12, y + 0.25, z), 0.035, show=200)
    for s in (-0.25, 0.25): beam('p_galv', (x + r + 0.12, y + s, 0.3), (x + r + 0.12, y + s, h + 1.0), 0.04, show=350)
    for k in range(8):
        a = TAU * (k + 0.5) / 8
        collide((x + r * 0.62 * math.cos(a) - r * 0.36, y + r * 0.62 * math.sin(a) - r * 0.36, 0.0), (x + r * 0.62 * math.cos(a) + r * 0.36, y + r * 0.62 * math.sin(a) + r * 0.36, h))
    collide((x - r * 0.6, y - r * 0.6, 0.0), (x + r * 0.6, y + r * 0.6, h + 1.0))


def pipe_rack(a, b, h=6.0, name='rack', pipes=((-1.4, 0.35, 'p_pipe'), (-0.5, 0.25, 'p_pipe_y'), (0.3, 0.3, 'p_galv'), (1.3, 0.4, 'p_pipe'))):
    zone(name)
    (xa, ya), (xb, yb) = a, b
    L = math.hypot(xb - xa, yb - ya); ux, uy = (xb - xa) / L, (yb - ya) / L; nx, ny = -uy, ux
    n = max(1, int(round(L / 8.0)))
    for i in range(n + 1):
        s = L * i / n; x, y = xa + ux * s, ya + uy * s
        for sg in (-2.0, 2.0):
            px, py = x + nx * sg, y + ny * sg
            box('p_steel', (px - 0.14, py - 0.14, TOP), (px + 0.14, py + 0.14, h + 1.2)); box('p_conc', (px - 0.4, py - 0.4, TOP), (px + 0.4, py + 0.4, 0.45))
            collide((px - 0.2, py - 0.2, 0.0), (px + 0.2, py + 0.2, h + 1.2))
        for z in (h, h + 1.2): beam('p_steel', (x - nx * 2.0, y - ny * 2.0, z), (x + nx * 2.0, y + ny * 2.0, z), 0.2)
        beam('p_steel', (x - nx * 2.0, y - ny * 2.0, h), (x + nx * 2.0, y + ny * 2.0, h + 1.2), 0.1, show=500)
        if i < n:
            x2, y2 = xa + ux * L * (i + 1) / n, ya + uy * L * (i + 1) / n
            for sg in (-2.0, 2.0):
                beam('p_steel', (x + nx * sg, y + ny * sg, h + 1.2), (x2 + nx * sg, y2 + ny * sg, h), 0.08, show=500)
                beam('p_steel', (x + nx * sg, y + ny * sg, h), (x2 + nx * sg, y2 + ny * sg, h), 0.16)
    for (off, r, g) in pipes:
        cyl(g, (xa + nx * off, ya + ny * off, h + 0.12 + r), (xb + nx * off, yb + ny * off, h + 0.12 + r), r, 10)
    for (off, r, g) in pipes[:2]:
        cyl(g, (xa + nx * off, ya + ny * off, h + 1.35 + r * 0.7), (xb + nx * off, yb + ny * off, h + 1.35 + r * 0.7), r * 0.7, 8)


# ================================================================== the high voltage plant
def insulator(x, y, z0, z1, r=0.16, g='p_insul', sheds=6, seg=6, show=0):
    """A post insulator: a ribbed porcelain column from z0 to z1."""
    prof = []
    for i in range(sheds):
        za = z0 + (z1 - z0) * i / sheds; zb = z0 + (z1 - z0) * (i + 0.55) / sheds
        prof += [(r * 0.55, za), (r * 1.25, zb)]
    prof.append((r * 0.55, z1))
    lathe(g, x, y, prof, seg, show=show)


def post(x, y, h_steel=2.6, h_ins=3.6, cap=True):
    """A lattice pedestal with a post insulator on it; returns the top's height."""
    for (sx, sy) in ((-0.3, -0.3), (0.3, -0.3), (0.3, 0.3), (-0.3, 0.3)):
        beam('p_galv', (x + sx, y + sy, TOP), (x + sx * 0.5, y + sy * 0.5, h_steel), 0.06)
    for k in range(3):
        za, zb = TOP + (h_steel - TOP) * k / 3, TOP + (h_steel - TOP) * (k + 1) / 3
        fa, fb = 1.0 - 0.5 * k / 3, 1.0 - 0.5 * (k + 1) / 3
        c = [(-0.3, -0.3), (0.3, -0.3), (0.3, 0.3), (-0.3, 0.3)]
        for e in range(4):
            p, q = c[e], c[(e + 1) % 4]
            beam('p_galv', (x + p[0] * fa, y + p[1] * fa, za), (x + q[0] * fb, y + q[1] * fb, zb), 0.035, show=300)
    box('p_galv', (x - 0.22, y - 0.22, h_steel - 0.04), (x + 0.22, y + 0.22, h_steel + 0.04), bottom=True)
    box('p_conc', (x - 0.55, y - 0.55, TOP), (x + 0.55, y + 0.55, 0.3))
    insulator(x, y, h_steel + 0.04, h_steel + h_ins)
    if cap: cyl('p_alu', (x, y, h_steel + h_ins), (x, y, h_steel + h_ins + 0.12), 0.14, 8)
    collide((x - 0.35, y - 0.35, 0.0), (x + 0.35, y + 0.35, h_steel + h_ins))
    return h_steel + h_ins + 0.12


def wire(a, b, sag=0.0, r=0.02, g='p_alu', n=6, show=700):
    a, b = Vector(a), Vector(b)
    prev = a
    for i in range(1, n + 1):
        t = i / n
        p = a + (b - a) * t - Vector((0, 0, sag * 4.0 * t * (1.0 - t)))
        beam(g, prev, p, r * 2.0, show=show, ends=False)
        prev = p


def gantry(x, y0, y1, h=17.0, name=None, beams_only=False):
    """A steel portal across a row of bays: lattice legs at y0 and y1 (and between), a lattice beam at h."""
    n = max(1, int(round((y1 - y0) / 18.0)))
    for i in range(n + 1):
        y = y0 + (y1 - y0) * i / n
        for (sx, sy) in ((-0.9, -0.5), (0.9, -0.5), (0.9, 0.5), (-0.9, 0.5)):
            beam('p_galv', (x + sx, y + sy, TOP), (x + sx * 0.45, y + sy * 0.8, h + 1.0), 0.12)
        for k in range(8):
            za, zb = h * k / 8, h * (k + 1) / 8
            fa, fb = 1.0 - 0.55 * k / 8, 1.0 - 0.55 * (k + 1) / 8
            for sy in (-0.5, 0.5):
                sgn = 1 if k % 2 else -1
                beam('p_galv', (x - 0.9 * fa * sgn, y + sy, za + 0.1), (x + 0.9 * fb * sgn, y + sy, zb), 0.06, show=500)
            for sx in (-1, 1): beam('p_galv', (x + 0.9 * fa * sx, y - 0.5, za + 0.1), (x + 0.9 * fb * sx, y + 0.5, zb), 0.05, show=350)
        box('p_conc', (x - 1.3, y - 0.9, TOP), (x + 1.3, y + 0.9, 0.4)); collide((x - 1.0, y - 0.7, 0.0), (x + 1.0, y + 0.7, h + 1.0))
        cyl('p_galv', (x, y, h + 1.0), (x, y, h + 5.0), 0.05, 6, show=600)          # an earth wire peak
    for (sx, sz) in ((-0.5, 0.0), (0.5, 0.0), (-0.5, 1.0), (0.5, 1.0)):
        beam('p_galv', (x + sx, y0, h + sz), (x + sx, y1, h + sz), 0.1)
    m = int((y1 - y0) / 1.5)
    for i in range(m):
        ya, yb = y0 + (y1 - y0) * i / m, y0 + (y1 - y0) * (i + 1) / m
        sgn = 0.5 if i % 2 else -0.5
        beam('p_galv', (x - sgn, ya, h), (x + sgn, yb, h + 1.0), 0.05, show=400)
        beam('p_galv', (x - 0.5, ya, h + (0.0 if i % 2 else 1.0)), (x - 0.5, yb, h + (1.0 if i % 2 else 0.0)), 0.05, show=400)
        beam('p_galv', (x + 0.5, ya, h + (0.0 if i % 2 else 1.0)), (x + 0.5, yb, h + (1.0 if i % 2 else 0.0)), 0.05, show=400)


def string_ins(p, length=3.4, g='p_insul_g', show=600):
    """A string of cap-and-pin discs hanging from p; returns its lower end."""
    x, y, z = p
    n = int(length / 0.17)
    prof = []
    for i in range(n):
        za = z - length * i / n; zb = z - length * (i + 0.5) / n
        prof += [(0.03, za), (0.13, zb)]
    prof.append((0.03, z - length)); prof.reverse()
    lathe(g, x, y, prof, 6, show=show)
    return (x, y, z - length)


def breaker(x, y):
    """A live-tank circuit breaker pole: a support column, the interrupter across its head."""
    top = post(x, y, 2.4, 3.2, cap=False)
    box('p_paint_g', (x - 0.3, y - 0.3, top - 0.1), (x + 0.3, y + 0.3, top + 0.4), bottom=True)
    for sg in (-1, 1):
        prof = [(0.12, 0.0), (0.24, 0.12)] * 6 + [(0.12, 1.5)]
        for i in range(6):
            xa, xb = x + sg * (0.3 + 1.5 * i / 6), x + sg * (0.3 + 1.5 * (i + 0.5) / 6); xc = x + sg * (0.3 + 1.5 * (i + 1) / 6)
            cyl('p_insul', (xa, y, top + 0.15), (xb, y, top + 0.15), 0.13, 8, caps=False, r1=0.26); cyl('p_insul', (xb, y, top + 0.15), (xc, y, top + 0.15), 0.26, 8, caps=False, r1=0.13)
        cyl('p_alu', (x + sg * 1.8, y, top + 0.15), (x + sg * 1.95, y, top + 0.15), 0.16, 8)
    box('p_paint_g', (x - 0.35, y + 0.4, 0.5), (x + 0.35, y + 0.9, 1.7), bottom=True)        # the drive cabinet
    return top + 0.15


def disconnector(x, y):
    """A centre-break disconnector pole: two posts, the blades between."""
    t = post(x - 1.2, y, 2.6, 3.4); post(x + 1.2, y, 2.6, 3.4)
    beam('p_galv', (x - 1.5, y, 2.5), (x + 1.5, y, 2.5), 0.14)
    beam('p_alu', (x - 1.2, y, t + 0.05), (x - 0.02, y + 0.2, t + 0.05), 0.07); beam('p_alu', (x + 1.2, y, t + 0.05), (x + 0.02, y - 0.2, t + 0.05), 0.07)
    return t + 0.05


def transformer(x, y, name, big=True):
    """A generator transformer in its bund between two fire walls; its high voltage side to the west."""
    zone(name)
    L, W, Hh = (9.0, 4.2, 4.6) if big else (5.0, 2.8, 3.2)
    rect('p_gravel_d', x - 9.0, y - 8.0, x + 9.0, y + 8.0, TOP + 0.04) if big else None
    bx, by = (8.5, 7.2) if big else (5.5, 4.6)
    for (a, b) in (((x - bx, y - by), (x + bx, y - by)), ((x - bx, y + by), (x + bx, y + by)), ((x - bx, y - by), (x - bx, y + by)), ((x + bx, y - by), (x + bx, y + by))):
        box('p_conc', (min(a[0], b[0]) - 0.12, min(a[1], b[1]) - 0.12, TOP), (max(a[0], b[0]) + 0.12, max(a[1], b[1]) + 0.12, 0.55), col=True)
    box('p_paint_g', (x - W / 2, y - L / 2, 0.6), (x + W / 2, y + L / 2, 0.6 + Hh), bottom=True, col=True)
    for k in range(int(L / 0.9)):                           # the tank's stiffening ribs
        yy = y - L / 2 + 0.45 + k * 0.9
        for sx in (-1, 1): box('p_paint_g', (x + sx * W / 2, yy - 0.06, 0.8), (x + sx * (W / 2 + 0.12), yy + 0.06, 0.4 + Hh), show=500)
    box('p_paint_g', (x - W / 2 - 0.1, y - L / 2 - 0.1, 0.6 + Hh), (x + W / 2 + 0.1, y + L / 2 + 0.1, 0.75 + Hh))
    # the conservator on its brackets, the pipe down to the tank
    cz = 0.6 + Hh + 1.9
    cyl('p_paint_g', (x + 0.6, y - L * 0.42, cz), (x + 0.6, y + L * 0.42, cz), 0.75 if big else 0.5, 14)
    for yy in (y - L * 0.3, y + L * 0.3): box('p_paint_g', (x + 0.45, yy - 0.08, 0.7 + Hh), (x + 0.75, yy + 0.08, cz - 0.5))
    # radiator banks north and south: plate fins, header pipes, fans under them
    for sg in (-1, 1):
        y0r = y + sg * (L / 2 + 0.5)
        nf = 16 if big else 9
        for k in range(nf):
            xx = x - W / 2 + 0.2 + k * (W - 0.4) / (nf - 1)
            box('p_paint_g', (xx - 0.035, min(y0r, y0r + sg * 1.7), 1.2), (xx + 0.035, max(y0r, y0r + sg * 1.7), 0.2 + Hh), bottom=True, show=700)
        for zz in (1.1, 0.3 + Hh): cyl('p_paint_g', (x - W / 2, y0r + sg * 0.85, zz), (x + W / 2, y0r + sg * 0.85, zz), 0.11, 8)
        box('p_paint_g', (x - W / 2, min(y0r, y0r + sg * 1.7), 1.15), (x + W / 2, max(y0r, y0r + sg * 1.7), 0.25 + Hh), show=0) if False else None
        for k in range(3 if big else 2):
            xx = x - W / 2 + (k + 0.5) * W / (3 if big else 2)
            cyl('p_paint_k', (xx, y0r + sg * 0.85, 0.75), (xx, y0r + sg * 0.85, 0.95), 0.5, 10, show=400)
        collide((x - W / 2, min(y0r, y0r + sg * 1.7), 0.5), (x + W / 2, max(y0r, y0r + sg * 1.7), 0.3 + Hh))
    # high voltage bushings (west), leaning out; low voltage ducts (east) to the annex
    tops = []
    for k in (-1, 0, 1):
        yy = y + k * (L * 0.3)
        b0 = Vector((x - W / 2 + 0.7, yy, 0.7 + Hh)); b1 = b0 + Vector((-1.1, 0, 3.6 if big else 2.2))
        d = (b1 - b0)
        ns = 9 if big else 6
        for i in range(ns):
            pa, pb, pc = b0 + d * (i / ns), b0 + d * ((i + 0.5) / ns), b0 + d * ((i + 1) / ns)
            cyl('p_insul', pa, pb, 0.13, 8, caps=False, r1=0.27); cyl('p_insul', pb, pc, 0.27, 8, caps=False, r1=0.13)
        ball('p_alu', b1, 0.22, 8, 5); tops.append(tuple(b1))
        if big:
            cyl('p_galv', (x + W / 2, yy, 0.2 + Hh), (-57.0, yy, 0.2 + Hh), 0.45, 10)
    if big:
        for xx in range(int(x + W / 2 + 3), -58, 6): box('p_steel', (xx - 0.1, y - L * 0.3 - 0.6, TOP), (xx + 0.1, y + L * 0.3 + 0.6, Hh - 0.3), show=0)
    return tops


def firewall(x0, x1, y, h=9.0):
    box('p_conc', (x0, y - 0.3, TOP), (x1, y + 0.3, h), col=True)
    for xx in (x0 + 0.2, (x0 + x1) / 2, x1 - 0.2): box('p_conc', (xx - 0.35, y - 0.55, TOP), (xx + 0.35, y + 0.55, h + 0.1))
    quad('p_streak', (x0 + 1.0, y - 0.32, h - 3.0), (x0 + 2.2, y - 0.32, h - 3.5), (x0 + 2.4, y - 0.32, h - 0.1), (x0 + 0.8, y - 0.32, h - 0.1), None, 500)


def transformer_yard():
    hv = []
    for (cy, nm) in ((85.0, 'tx1'), (5.0, 'tx2')):
        tops = transformer(-71.0, cy, nm, True)
        zone(nm)
        firewall(-81.0, -59.0, cy - 9.5); firewall(-81.0, -59.0, cy + 9.5)
        transformer(-71.0, cy + 18.0, nm + 'a', False)
        zone(nm)
        firewall(-78.0, -62.0, cy + 24.0, 6.5)
        # from the bushings up to a take-off gantry, then south along the yard's west side to the switchyard
        gantry(-97.0, cy - 9.0, cy + 9.0, 15.0)
        for k, t in enumerate(tops):
            yy = cy + (k - 1) * 5.0
            e = string_ins((-97.0, yy, 15.0), 3.0)
            wire(t, e, 0.5, 0.018)
            hv.append((-97.0, yy, e[2], cy))
    # the overhead connection: three conductors a unit, on a row of posts down to the switchyard's incoming gantry
    zone('txline')
    for (cy, off) in ((85.0, -3.0), (5.0, 3.0)):
        for k in (-1, 0, 1):
            x = -104.0 + off + k * 0.0 + (1.6 * k)
            pts = [(-97.0, cy + k * 5.0, 12.0)]
            y = cy - 14.0
            while y > -84.0:
                t = post(x, y, 3.2, 3.6)
                pts.append((x, y, t)); y -= 22.0
            pts.append((x, -95.0, 13.6))
            for (a, b) in zip(pts[:-1], pts[1:]): wire(a, b, 0.35, 0.02)
    return hv


def switchyard():
    """The 400 kV yard: six bays north to south, two busbars across them, the lines leave to the west."""
    x0, y0, x1, y1 = -124.0, -276.0, -10.0, -92.0
    zone('swyard')
    rect('p_gravel_d', x0, y0, x1, y1, TOP + 0.03)
    # its own fence (plain: the yard is inside the perimeter)
    for (a, b, o) in (((x0, y0), (x1, y0), (0, -1)), ((x1, y0), (x1, y1), (1, 0)), ((x1, y1), (x0, y1), (0, 1)), ((x0, y1), (x0, y0), (-1, 0))):
        op = None
        if a[0] == x1 and b[0] == x1: op = (84.0, 92.0)
        fence_run(a, b, 2.4, False, o, 'swfence', op, mesh=False)       # (a plain wire fence: no welded mesh)
    zone('swyard')
    for (lx, ly) in ((x0 + 6, y0 + 6), (x1 - 6, y0 + 6), (x1 - 6, y1 - 6), (x0 + 6, y1 - 6), ((x0 + x1) / 2, (y0 + y1) / 2 + 9)):
        cyl('p_galv', (lx, ly, TOP), (lx, ly, 28.0), 0.22, 8, r1=0.06); box('p_conc', (lx - 0.6, ly - 0.6, TOP), (lx + 0.6, ly + 0.6, 0.4)); collide((lx - 0.3, ly - 0.3, 0.0), (lx + 0.3, ly + 0.3, 28.0))
    # the two busbars: aluminium tubes on posts, the whole length of the yard, three phases each
    bus_x = (-52.0, -34.0)
    for bi, bx in enumerate(bus_x):
        zone('bus%d' % bi)
        for k in (-1, 0, 1):
            x = bx + k * 4.0
            y = y0 + 10.0
            top = 0.0
            while y <= y1 - 8.0:
                top = post(x, y, 4.2, 3.6); y += 18.0
            cyl('p_alu', (x, y0 + 7.0, top + 0.1), (x, y1 - 5.0, top + 0.1), 0.1, 8)
    bus_top = 4.2 + 3.6 + 0.22
    # the bays: line bays (west side, to the line gantry) and generator bays (from the north gantry)
    line_y = (-232.0, -196.0)
    gen_y = (-150.0, -122.0)
    zone('swgantry')
    gantry(-116.0, -250.0, -178.0, 20.0)                     # the outgoing lines' gantry (the power line begins here)
    gantry(-20.0, -160.0, -106.0, 16.0)                      # the incoming gantry from the transformers
    for bi, cy in enumerate(line_y + gen_y):
        zone('bay%d' % bi)
        west = bi < 2
        xs = (-108.0, -98.0, -88.0, -76.0, -64.0) if west else (-70.0, -80.0, -90.0, -100.0, -110.0)
        for k in (-1, 0, 1):
            y = cy + k * 4.5
            if west:
                e = string_ins((-116.0, y, 20.0), 3.4)
                t0 = post(xs[0], y, 2.6, 3.6)                 # a voltage transformer / surge arrester
                box('p_paint_g', (xs[0] - 0.3, y - 0.3, 2.3), (xs[0] + 0.3, y + 0.3, 2.9), bottom=True)
                t1 = disconnector(xs[1], y); t2 = post(xs[2], y, 2.4, 3.2); t3 = breaker(xs[3], y); t4 = disconnector(xs[4], y)
                wire(e, (xs[0], y, t0), 0.4); wire((xs[0], y, t0), (xs[1] - 1.2, y, t1), 0.15); wire((xs[1] + 1.2, y, t1), (xs[2], y, t2), 0.15)
                wire((xs[2], y, t2), (xs[3] - 1.9, y, t3), 0.15); wire((xs[3] + 1.9, y, t3), (xs[4] - 1.2, y, t4), 0.15)
                # droppers onto a busbar phase (alternately bus 0 / bus 1)
                bx = bus_x[bi % 2] + k * 4.0
                wire((xs[4] + 1.2, y, t4), (bx, y, bus_top + 2.2), 0.5); wire((bx, y, bus_top + 2.2), (bx, y, bus_top), 0.0)
            else:
                # from the north gantry down to the bay, breaker, disconnector, onto the busbars
                xg = -20.0
                e = string_ins((xg, y + 16.0 if bi == 2 else y - 10.0, 16.0), 3.0)
                t3 = breaker(-24.0 - 0.0, y) if False else None
                tb = breaker(-24.0, y); td = disconnector(-14.0, y) if False else post(-16.0, y, 2.6, 3.6)
                wire(e, (-16.0, y, td), 0.4); wire((-16.0, y, td), (-22.1, y, tb), 0.15)
                bx = bus_x[bi % 2] + k * 4.0
                wire((-25.9, y, tb), (bx, y, bus_top + 2.4), 0.5); wire((bx, y, bus_top + 2.4), (bx, y, bus_top), 0.0)
    # the relay house, cable trenches (concrete covers), the yard's lights
    building('relay', -112.0, -122.0, -92.0, -110.0, 4.2, wall='p_clad', plinth=0.5)
    door('p_paint_g', -102.0, -122.0, (0, -1)); louvre(-96.0, -122.0, 2.4, 3.6, (0, -1), 2.0)
    text('p_paint_k', '400 KV SWITCHYARD', (-102.0, -122.06, 3.0), (1, 0, 0), (0, 0, 1), 0.32, show=120, out=(0, -1, 0))
    zone('swyard')
    for yy in (-262.0, -214.0, -168.0, -136.0): rect('p_conc', x0 + 3.0, yy - 0.5, x1 - 3.0, yy + 0.5, TOP + 0.06, 700)
    trefoil('p_paint_y', 'p_paint_k', (x1 + 0.1, -180.0, 1.7), (0, 1, 0), (0, 0, 1), 0.0) if False else None
    return (-116.0, -214.0)


# ================================================================== security
def guard_tower(x, y, name, look):
    zone(name)
    h = 11.0
    for (sx, sy) in ((-1.5, -1.5), (1.5, -1.5), (1.5, 1.5), (-1.5, 1.5)):
        box('p_steel', (x + sx - 0.11, y + sy - 0.11, TOP), (x + sx + 0.11, y + sy + 0.11, h)); box('p_conc', (x + sx - 0.4, y + sy - 0.4, TOP), (x + sx + 0.4, y + sy + 0.4, 0.4))
    c = [(-1.5, -1.5), (1.5, -1.5), (1.5, 1.5), (-1.5, 1.5)]
    for k in range(4):
        za, zb = h * k / 4, h * (k + 1) / 4
        for e in range(4):
            p, q = c[e], c[(e + 1) % 4]
            a, b = (p, q) if k % 2 else (q, p)
            beam('p_steel', (x + a[0], y + a[1], za + 0.2), (x + b[0], y + b[1], zb), 0.07, show=600)
            beam('p_steel', (x + p[0], y + p[1], zb), (x + q[0], y + q[1], zb), 0.09, show=900)
    box('p_grate', (x - 2.6, y - 2.6, h), (x + 2.6, y + 2.6, h + 0.14), bottom=True)
    box('p_cabin', (x - 1.9, y - 1.9, h + 0.14), (x + 1.9, y + 1.9, h + 1.15)); box('p_cabin', (x - 1.9, y - 1.9, h + 2.35), (x + 1.9, y + 1.9, h + 2.7), bottom=True)
    for (sx, sy) in c: box('p_cabin', (x + sx * 1.24 - 0.07, y + sy * 1.24 - 0.07, h + 1.15), (x + sx * 1.24 + 0.07, y + sy * 1.24 + 0.07, h + 2.35))
    for e in range(4):
        p, q = c[e], c[(e + 1) % 4]
        quad2('p_win', (x + p[0] * 1.24, y + p[1] * 1.24, h + 1.15), (x + q[0] * 1.24, y + q[1] * 1.24, h + 1.15), (x + q[0] * 1.24, y + q[1] * 1.24, h + 2.35), (x + p[0] * 1.24, y + p[1] * 1.24, h + 2.35))
        for hh in (h + 0.7, h + 1.25): beam('p_paint_y', (x + p[0] * 1.72, y + p[1] * 1.72, hh), (x + q[0] * 1.72, y + q[1] * 1.72, hh), 0.05, show=350)
    box('p_roof', (x - 2.4, y - 2.4, h + 2.7), (x + 2.4, y + 2.4, h + 2.85), bottom=True)
    lx, ly = look
    box('p_lamp_w', (x + lx * 2.2 - 0.25, y + ly * 2.2 - 0.25, h + 2.9), (x + lx * 2.2 + 0.25, y + ly * 2.2 + 0.25, h + 3.3), bottom=True)
    LIGHTS.append((x + lx * 6.0, y + ly * 6.0, h + 2.0))
    LIGHTS_IN.append((x, y, h + 2.2, 0.5))
    # a caged ladder up one side
    for z in range(1, int(h * 3.3)):
        beam('p_galv', (x - 2.3, y - 0.25, z * 0.3), (x - 2.3, y + 0.25, z * 0.3), 0.03, show=160)
    for s in (-0.25, 0.25): beam('p_galv', (x - 2.3, y + s, TOP), (x - 2.3, y + s, h + 1.1), 0.045, show=400)
    collide((x - 1.7, y - 1.7, 0.0), (x + 1.7, y + 1.7, 1.2)); collide((x - 2.6, y - 2.6, h), (x + 2.6, y + 2.6, h + 2.9))
    SHELTERS.append((x - 2.4, y - 2.4, x + 2.4, y + 2.4, h + 2.7))


def light_mast(x, y, aim, h=18.0, name='masts'):
    zone(name)
    cyl('p_galv', (x, y, TOP), (x, y, h), 0.2, 8, r1=0.1); box('p_conc', (x - 0.5, y - 0.5, TOP), (x + 0.5, y + 0.5, 0.5))
    beam('p_galv', (x - 0.9, y, h), (x + 0.9, y, h), 0.08); beam('p_galv', (x, y - 0.9, h), (x, y + 0.9, h), 0.08)
    ax, ay = aim
    L = math.hypot(ax - x, ay - y) or 1.0
    ux, uy = (ax - x) / L, (ay - y) / L
    for s in (-0.6, 0.6):
        cx, cy = x - uy * s + ux * 0.25, y + ux * s + uy * 0.25
        box('p_paint_k', (cx - 0.28, cy - 0.28, h - 0.05), (cx + 0.28, cy + 0.28, h + 0.35))
        box('p_lamp_w', (cx - 0.24, cy - 0.24, h - 0.09), (cx + 0.24, cy + 0.24, h - 0.05), bottom=True)
    LIGHTS.append((x + ux * 5.0, y + uy * 5.0, h - 1.0))
    collide((x - 0.25, y - 0.25, 0.0), (x + 0.25, y + 0.25, h))


def cctv(x, y, aim):
    zone('cctv')
    cyl('p_galv', (x, y, TOP), (x, y, 6.5), 0.09, 6, show=700)
    ax, ay = aim
    for sg in (-1, 1):
        dx, dy = ax * sg, ay * sg
        beam('p_galv', (x, y, 6.3), (x + dx * 0.5, y + dy * 0.5, 6.3), 0.04, show=300)
        box('p_paint_w', (x + dx * 0.5 - 0.09 - abs(dx) * 0.16, y + dy * 0.5 - 0.09 - abs(dy) * 0.16, 6.05), (x + dx * 0.5 + 0.09 + abs(dx) * 0.16, y + dy * 0.5 + 0.09 + abs(dy) * 0.16, 6.27), bottom=True, show=300)
    collide((x - 0.12, y - 0.12, 0.0), (x + 0.12, y + 0.12, 6.5))


def bollard(x, y, g='p_paint_y'):
    cyl(g, (x, y, TOP), (x, y, 1.05), 0.16, 10, show=600); cyl('p_paint_k', (x, y, 0.7), (x, y, 0.85), 0.165, 10, caps=False, show=200)
    collide((x - 0.17, y - 0.17, 0.0), (x + 0.17, y + 0.17, 1.05))


def block(x, y, w=2.4, d=0.8, h=0.95):
    """A concrete anti-vehicle block with a chamfered top and hazard stripes."""
    p = [(x - w / 2, y - d / 2), (x + w / 2, y - d / 2), (x + w / 2, y + d / 2), (x - w / 2, y + d / 2)]
    q = [(x - w / 2 + 0.12, y - d / 2 + 0.2), (x + w / 2 - 0.12, y - d / 2 + 0.2), (x + w / 2 - 0.12, y + d / 2 - 0.2), (x - w / 2 + 0.12, y + d / 2 - 0.2)]
    for e in range(4):
        a, b, c2, d2 = p[e], p[(e + 1) % 4], q[(e + 1) % 4], q[e]
        quad('p_conc', (a[0], a[1], TOP), (b[0], b[1], TOP), (b[0], b[1], 0.45), (a[0], a[1], 0.45)); quad('p_conc', (a[0], a[1], 0.45), (b[0], b[1], 0.45), (c2[0], c2[1], h), (d2[0], d2[1], h))
    quad('p_conc', (q[0][0], q[0][1], h), (q[1][0], q[1][1], h), (q[2][0], q[2][1], h), (q[3][0], q[3][1], h))
    for k in range(4):
        xa = x - w / 2 + 0.15 + k * (w - 0.3) / 4
        quad('p_paint_y' if k % 2 else 'p_paint_k', (xa, y - d / 2 - 0.01, 0.08), (xa + (w - 0.3) / 4, y - d / 2 - 0.01, 0.08), (xa + (w - 0.3) / 4, y - d / 2 - 0.01, 0.42), (xa, y - d / 2 - 0.01, 0.42), None, 200)
    collide((x - w / 2, y - d / 2, 0.0), (x + w / 2, y + d / 2, h))


def gate_complex():
    """The lock between the two fences: the sliding gate in the outer one (stood open by day), the gatehouse, the
    booms' island (the booms themselves are the game's: gates.cpp), bollards, the chicane before it, the canopy."""
    zone('gate')
    gx = GATE_X
    yo, yi = -231.0, -223.0
    # gate posts in both fences, the sliding leaf slid aside along the outer fence (east), its track and motor
    for (yy, h) in ((yo, 3.4), (yi, 3.8)):
        for s in (-1, 1):
            box('p_steel', (gx + s * GATE_HALF - 0.15, yy - 0.15, TOP), (gx + s * GATE_HALF + 0.15, yy + 0.15, h), col=True)
            box('p_lamp_a', (gx + s * GATE_HALF - 0.1, yy - 0.1, h), (gx + s * GATE_HALF + 0.1, yy + 0.1, h + 0.18))
    lx0, lx1 = gx + GATE_HALF + 0.4, gx + GATE_HALF + 13.6
    yl = yo + 0.45
    for h in (0.25, 1.6, 3.0): beam('p_paint_k', (lx0, yl, h), (lx1, yl, h), 0.1)
    n = int((lx1 - lx0) / 0.14)
    for i in range(n + 1):
        xx = lx0 + (lx1 - lx0) * i / n
        beam('p_paint_k', (xx, yl, 0.25), (xx, yl, 3.0), 0.028, show=180, ends=False)
    for i in range(int((lx1 - lx0) / 0.3)):
        xx = lx0 + 0.15 + i * 0.3
        tri('p_wire', (xx - 0.05, yl, 3.05), (xx + 0.05, yl, 3.05), (xx, yl, 3.3), None, 120); tri('p_wire', (xx + 0.05, yl, 3.05), (xx - 0.05, yl, 3.05), (xx, yl, 3.3), None, 120)
    beam('p_steel', (gx - GATE_HALF, yl, TOP + 0.03), (lx1, yl, TOP + 0.03), 0.08, 0.05)
    box('p_paint_g', (lx0 - 0.3, yl + 0.3, TOP), (lx0 + 0.5, yl + 0.9, 1.1), col=True)
    collide((lx0, yl - 0.1, 0.0), (lx1, yl + 0.1, 3.2))
    # a rising wedge barrier in each lane, down (flush) - steel plates in the road
    for s in (-1, 1):
        rect('p_steel', gx + s * 1.75 - 1.5, yo - 5.2, gx + s * 1.75 + 1.5, yo - 4.0, TOP + 0.055, 300)
        rect('p_paint_y', gx + s * 1.75 - 1.5, yo - 5.3, gx + s * 1.75 + 1.5, yo - 5.2, TOP + 0.056, 200)
    # the island between the lanes inside the lock, with the booms' posts (gates.cpp hinges them 3.55 m either side)
    # ... and the gatehouse on the west side, its window to the lane, a canopy over both lanes
    building('gatehouse', gx - GATE_HALF - 7.0, yi - 0.5, gx - GATE_HALF - 1.0, yi + 6.5, 3.4, wall='p_cabin', plinth=0.4)
    zone('gatehouse')
    windows_row('p_galv', 'p_win_lit', (gx - GATE_HALF - 1.0, yi + 0.2), (gx - GATE_HALF - 1.0, yi + 5.8), 1.2, 2.5, 3)
    windows_row('p_galv', 'p_win_lit', (gx - GATE_HALF - 6.5, yi - 0.5), (gx - GATE_HALF - 1.5, yi - 0.5), 1.2, 2.5, 3)
    door('p_paint_g', gx - GATE_HALF - 4.0, yi + 6.5, (0, 1))
    text('p_paint_k', 'SECURITY', (gx - GATE_HALF - 4.0, yi - 0.56, 2.85), (1, 0, 0), (0, 0, 1), 0.3, show=150, out=(0, -1, 0))
    zone('gate')
    for (px, py) in ((gx - GATE_HALF - 0.6, yi - 0.2), (gx + GATE_HALF + 0.6, yi - 0.2), (gx - GATE_HALF - 0.6, yi + 7.0), (gx + GATE_HALF + 0.6, yi + 7.0)):
        box('p_steel', (px - 0.14, py - 0.14, TOP), (px + 0.14, py + 0.14, 5.4), col=True)
    box('p_roof', (gx - GATE_HALF - 1.6, yi - 1.2, 5.4), (gx + GATE_HALF + 1.6, yi + 8.0, 5.75), bottom=True)
    box('p_paint_w', (gx - GATE_HALF - 1.65, yi - 1.25, 5.3), (gx + GATE_HALF + 1.65, yi + 8.05, 5.45), top=False)
    for xx in (gx - 3.2, gx + 3.2):
        for yy in (yi + 1.0, yi + 5.6):
            box('p_lamp_w', (xx - 0.5, yy - 0.12, 5.34), (xx + 0.5, yy + 0.12, 5.4), bottom=True); LIGHTS_IN.append((xx, yy, 4.6, 1.0))
    SHELTERS.append((gx - GATE_HALF - 1.6, yi - 1.2, gx + GATE_HALF + 1.6, yi + 8.0, 5.4))
    text('p_paint_k', 'ALL VEHICLES STOP - IDENTITY CHECK', (gx, yi - 1.27, 5.33), (1, 0, 0), (0, 0, 1), 0.2, show=160, weight=0.16, out=(0, -1, 0)) if False else None
    # bollards: across the lock's sides and along the forecourt's kerb; the chicane of blocks on the approach
    for yy in (yo + 1.6, yo + 3.2, yo + 4.8, yo + 6.4):
        for s in (-1, 1): bollard(gx + s * (GATE_HALF - 0.45), yy)
    for i in range(9):
        for s in (-1, 1): bollard(gx + s * 5.2, yo - 8.0 - i * 2.4) if i > 2 else None
    block(gx - 4.6, yo - 14.0); block(gx + 4.6, yo - 22.0); block(gx - 4.6, yo - 30.0); block(gx + 4.6, yo - 38.0)
    for (bx, by) in ((gx - 4.6, yo - 14.0), (gx + 4.6, yo - 22.0), (gx - 4.6, yo - 30.0), (gx + 4.6, yo - 38.0)):
        for k in range(3): rect('p_line_y', bx - 1.6 + k * 1.2, by - 1.6, bx - 1.2 + k * 1.2, by - 0.6, TOP + 0.055, 150)
    # the big sign by the road at the plot's edge; flag poles
    zone('sign')
    sx, sy = gx + 12.0, -286.0
    box('p_conc', (sx - 0.6, sy - 0.5, TOP), (sx + 16.6, sy + 0.5, 0.9), col=True)
    box('p_paint_b', (sx, sy - 0.18, 0.9), (sx + 16.0, sy + 0.18, 4.4), bottom=True, col=True)
    text('p_paint_w', NAME[:9], (sx + 6.2, sy - 0.2, 3.2), (1, 0, 0), (0, 0, 1), 0.72, show=500, out=(0, -1, 0))
    text('p_paint_w', NAME[10:], (sx + 8.0, sy - 0.2, 2.2), (1, 0, 0), (0, 0, 1), 0.5, show=400, out=(0, -1, 0))
    text('p_paint_y', OPERATOR, (sx + 8.0, sy - 0.2, 1.35), (1, 0, 0), (0, 0, 1), 0.3, show=250, out=(0, -1, 0))
    trefoil('p_paint_y', 'p_paint_k', (sx + 14.2, sy - 0.2, 3.4), (1, 0, 0), (0, 0, 1), 0.62, show=400)
    for k in range(3):
        px = sx + 20.0 + k * 2.5
        cyl('p_galv', (px, sy, TOP), (px, sy, 9.0), 0.07, 6, r1=0.04, show=800); collide((px - 0.1, sy - 0.1, 0.0), (px + 0.1, sy + 0.1, 9.0))
        quad2(('p_paint_b', 'p_paint_w', 'p_paint_y')[k], (px + 0.05, sy, 7.6), (px + 1.9, sy + 0.25, 7.5), (px + 1.9, sy + 0.2, 8.7), (px + 0.05, sy, 8.85), 500)
    for (ty, tx) in ((-270.0, gx - 6.0), (-250.0, gx + 6.0)):
        zone('sign')
        cyl('p_galv', (tx, ty, TOP), (tx, ty, 2.6), 0.045, 6, show=300)
        o = (tx, ty - 0.05, 2.1)
        quad('p_paint_w', (tx - 0.6, ty - 0.05, 1.5), (tx + 0.6, ty - 0.05, 1.5), (tx + 0.6, ty - 0.05, 2.7), (tx - 0.6, ty - 0.05, 2.7), None, 250)
        text('p_paint_r', 'RESTRICTED', (tx, ty - 0.06, 2.35), (1, 0, 0), (0, 0, 1), 0.14, show=90, weight=0.17, out=(0, -1, 0))
        text('p_paint_k', 'AREA', (tx, ty - 0.06, 2.1), (1, 0, 0), (0, 0, 1), 0.14, show=90, weight=0.17, out=(0, -1, 0))
        text('p_paint_k', 'ARMED GUARDS', (tx, ty - 0.06, 1.75), (1, 0, 0), (0, 0, 1), 0.1, show=70, weight=0.17, out=(0, -1, 0))
        collide((tx - 0.08, ty - 0.08, 0.0), (tx + 0.08, ty + 0.08, 2.6))


def offices():
    # the administration building inside the fence, the visitor centre on the forecourt
    building('admin', 76.0, -206.0, 126.0, -186.0, 11.4, wall='p_render', plinth=0.6, band='p_clad_b')
    zone('admin')
    for fl in range(3):
        z0 = 1.5 + fl * 3.4
        windows_row('p_galv', 'p_win', (76.0, -206.0), (126.0, -206.0), z0, z0 + 1.8, 20, lit_every=3, show=900)
        windows_row('p_galv', 'p_win', (126.0, -186.0), (76.0, -186.0), z0, z0 + 1.8, 20, lit_every=4, show=900)
        windows_row('p_galv', 'p_win', (76.0, -186.0), (76.0, -206.0), z0, z0 + 1.8, 7, lit_every=2, show=900)
    box('p_roof', (97.0, -210.0, 3.3), (105.0, -206.0, 3.55), bottom=True)
    for xx in (97.4, 104.6): cyl('p_galv', (xx, -209.6, TOP), (xx, -209.6, 3.3), 0.09, 8); collide((xx - 0.1, -209.7, 0.0), (xx + 0.1, -209.5, 3.3))
    quad('p_win_lit', (98.5, -206.07, TOP + 0.1), (103.5, -206.07, TOP + 0.1), (103.5, -206.07, 3.0), (98.5, -206.07, 3.0)); LIGHTS_IN.append((101.0, -208.5, 3.0, 1.0))
    text('p_paint_k', 'ADMINISTRATION', (101.0, -206.08, 10.2), (1, 0, 0), (0, 0, 1), 0.55, show=350, out=(0, -1, 0))
    for (x0, y0) in ((84.0, -200.0), (108.0, -196.0)):
        box('p_galv', (x0, y0, 11.1), (x0 + 6.0, y0 + 4.0, 12.9), show=900); louvre(x0 + 3.0, y0, 11.4, 12.6, (0, -1), 5.0)
    building('visitor', 96.0, -252.0, 124.0, -238.0, 5.2, wall='p_render', plinth=0.4, band='p_clad_b')
    zone('visitor')
    windows_row('p_galv', 'p_win_lit', (96.0, -252.0), (124.0, -252.0), 0.7, 4.0, 8)
    windows_row('p_galv', 'p_win', (96.0, -238.0), (96.0, -252.0), 0.7, 4.0, 4, lit_every=2)
    text('p_paint_k', 'VISITOR CENTRE', (110.0, -252.08, 4.45), (1, 0, 0), (0, 0, 1), 0.36, show=250, out=(0, -1, 0))
    for xx in (30.0, 60.0 + 14.0, 100.0, 128.0): light_mast(xx, -272.0, (xx, -262.0), 9.0, 'forecourt_l')


def small_plant():
    # the spent fuel building, the emergency diesel houses, the pump house on the sea wall, the workshop and stores
    building('fuel', 88.0, 108.0, 128.0, 134.0, 22.0, wall='p_conc_w', plinth=0.0, band='p_clad_b')
    zone('fuel')
    text('p_paint_k', 'FUEL STORE', (108.0, 107.94, 18.0), (1, 0, 0), (0, 0, 1), 1.2, show=500, out=(0, -1, 0))
    quad('p_paint_g', (100.0, 107.93, TOP), (116.0, 107.93, TOP), (116.0, 107.93, 9.0), (100.0, 107.93, 9.0))
    trefoil('p_paint_y', 'p_paint_k', (95.0, 107.9, 3.0), (1, 0, 0), (0, 0, 1), 1.0, show=400)
    for (i, y0) in enumerate((-36.0, -14.0)):
        nm = 'diesel%d' % i
        building(nm, 96.0, y0, 128.0, y0 + 16.0, 8.5, wall='p_conc', plinth=0.0)
        zone(nm)
        for xx in (102.0, 112.0, 122.0): louvre(xx, y0, 3.0, 7.0, (0, -1), 5.0)
        for xx in (104.0, 120.0):
            cyl('p_steel', (xx, y0 + 8.0, 8.3), (xx, y0 + 8.0, 13.0), 0.4, 10); cyl('p_paint_k', (xx, y0 + 8.0, 13.0), (xx, y0 + 8.0, 13.3), 0.5, 10)
        door('p_paint_g', 96.0, y0 + 4.0, (-1, 0))
        text('p_paint_k', 'DIESEL %d' % (i + 1), (96.0 - 0.06, y0 + 11.0, 6.0), (0, -1, 0), (0, 0, 1), 0.6, show=250, out=(-1, 0, 0))
        tank(90.0, y0 + 13.0, 1.6, 4.2, nm + 't', 'p_paint_y') if False else None
    building('pump', 100.0, 150.0, 132.0, 176.0, 12.0, wall='p_clad', plinth=1.5, band='p_clad_b')
    zone('pump')
    for yy in (156.0, 163.0, 170.0): louvre(100.0, yy, 7.0, 10.0, (-1, 0), 5.0)
    door('p_paint_g', 100.0, 152.5, (-1, 0))
    text('p_paint_k', 'PUMP HOUSE', (99.94, 163.0, 4.5), (0, -1, 0), (0, 0, 1), 0.7, show=300, out=(-1, 0, 0))
    building('workshop', -122.0, -40.0, -98.0, 10.0, 8.0, wall='p_clad', plinth=0.8, band='p_clad_b')
    zone('workshop')
    for yy in (-30.0, -15.0, 0.0):
        quad('p_paint_g', (-98.0 + 0.06, yy - 3.0, TOP), (-98.0 + 0.06, yy + 3.0, TOP), (-98.0 + 0.06, yy + 3.0, 5.0), (-98.0 + 0.06, yy - 3.0, 5.0))
        for k in range(8): beam('p_steel', (-97.9, yy - 3.0, 0.5 + k * 0.6), (-97.9, yy + 3.0, 0.5 + k * 0.6), 0.04, show=200)
    text('p_paint_k', 'WORKSHOPS AND STORES', (-97.93, -15.0, 6.3), (0, 1, 0), (0, 0, 1), 0.5, show=300, out=(1, 0, 0))
    # water tanks (west), a row of gas cylinders' store, the fire water pumps
    tank(-106.0, 118.0, 8.0, 12.0, 'tank0'); tank(-106.0, 96.0, 8.0, 12.0, 'tank1'); tank(-108.0, 74.0, 5.5, 9.0, 'tank2', 'p_paint_g')
    zone('tank0'); text('p_paint_k', 'DEMIN WATER', (-98.0, 118.0, 9.0), (0, 1, 0), (0, 0, 1), 0.8, show=350, out=(1, 0, 0)) if False else None
    # pipe bridges: hall -> tanks, hall -> the towers' road, the pump house along the east side
    pipe_rack((-57.0, 108.0), (-96.0, 108.0), 6.0, 'rack0')
    pipe_rack((-25.0, 126.0), (-25.0, 152.0), 7.0, 'rack1')
    pipe_rack((98.0, 163.0), (30.0, 163.0), 7.0, 'rack2')
    pipe_rack((30.0, 163.0), (-25.0, 152.0), 7.0, 'rack2')


def sea_works():
    """What stands in the sea off the wall: the cooling water intake (a caisson with screens and a rake gantry),
    the outfall's flume with its weir. Sea level is 9.1 m below the plot (the engine's plot stands at 30 m)."""
    zone('intake')
    x0, x1, y0, y1 = HX, HX + 26.0, 148.0, 180.0
    box('p_conc_d', (x0, y0, -18.0), (x1, y1, -4.0)); box('p_conc', (x0, y0, -4.0), (x1, y1, 0.4), col=True)
    collide((x0, y0, -18.0), (x1, y1, 0.4))
    for k in range(5):                        # the screen bays in the sea face
        ya = y0 + 2.0 + k * 5.8
        quad('p_paint_k', (x1 + 0.02, ya, -13.0), (x1 + 0.02, ya + 4.2, -13.0), (x1 + 0.02, ya + 4.2, -5.5), (x1 + 0.02, ya, -5.5))
        for j in range(12): beam('p_steel', (x1 + 0.08, ya + 0.2 + j * 0.35, -13.0), (x1 + 0.08, ya + 0.2 + j * 0.35, -5.5), 0.05, show=300)
        box('p_conc', (x1, ya - 0.9, -18.0), (x1 + 1.6, ya - 0.2, -4.2))
    box('p_clad', (x0 + 4.0, y0 + 4.0, 0.4), (x1 - 8.0, y1 - 4.0, 6.0)); box('p_roof', (x0 + 3.6, y0 + 3.6, 6.0), (x1 - 7.6, y1 - 3.6, 6.25), bottom=True)
    collide((x0 + 4.0, y0 + 4.0, 0.4), (x1 - 8.0, y1 - 4.0, 6.0))
    # the rake gantry on rails along the sea face
    for yy in (y0 + 6.0, y0 + 12.0):
        for xx in (x1 - 6.0, x1 - 1.0): box('p_paint_y', (xx - 0.15, yy - 0.15, 0.4), (xx + 0.15, yy + 0.15, 6.5))
        beam('p_paint_y', (x1 - 6.0, yy, 6.5), (x1 + 2.5, yy, 6.5), 0.3)
    beam('p_paint_y', (x1 + 1.5, y0 + 6.0, 6.5), (x1 + 1.5, y0 + 12.0, 6.5), 0.3); cyl('p_steel', (x1 + 1.5, y0 + 9.0, 6.3), (x1 + 1.5, y0 + 9.0, -2.0), 0.03, 5, show=200)
    for xx in (x1 - 6.0, x1 - 1.0): beam('p_steel', (xx, y0 + 0.5, 0.44), (xx, y1 - 0.5, 0.44), 0.1, 0.08)
    for (a, b) in (((x0, y0), (x1, y0)), ((x1, y0), (x1, y1)), ((x1, y1), (x0, y1))):
        for h in (0.95, 1.5): beam('p_paint_y', (a[0], a[1], h), (b[0], b[1], h), 0.05, show=300)
        n = int(math.hypot(b[0] - a[0], b[1] - a[1]) / 2.0)
        for i in range(n + 1): beam('p_paint_y', (a[0] + (b[0] - a[0]) * i / n, a[1] + (b[1] - a[1]) * i / n, 0.4), (a[0] + (b[0] - a[0]) * i / n, a[1] + (b[1] - a[1]) * i / n, 1.5), 0.05, show=300)
    LIGHTS.append((x1 - 4.0, (y0 + y1) / 2, 7.0))
    # THE OUTFALL: two culverts through the wall into a stilling basin, a weir, the flume into the sea
    zone('outfall')
    oy = -120.0
    for s in (-3.0, 3.0):
        lathe('p_conc', HX + 0.02, oy + s, [(0.01, -6.2)], 4) if False else None
        for i in range(16):
            t0, t1 = TAU * i / 16, TAU * (i + 1) / 16
            tri('p_paint_k', (HX + 0.03, oy + s, -6.2), (HX + 0.03, oy + s + 1.5 * math.cos(t0), -6.2 + 1.5 * math.sin(t0)), (HX + 0.03, oy + s + 1.5 * math.cos(t1), -6.2 + 1.5 * math.sin(t1)))
            beam('p_conc', (HX + 0.2, oy + s + 1.7 * math.cos(t0), -6.2 + 1.7 * math.sin(t0)), (HX + 0.2, oy + s + 1.7 * math.cos(t1), -6.2 + 1.7 * math.sin(t1)), 0.4)
    for yy in (oy - 6.5, oy + 6.5): box('p_conc', (HX, yy - 0.4, -18.0), (HX + 34.0, yy + 0.4, -6.5), col=True)
    box('p_conc', (HX, oy - 6.5, -18.0), (HX + 34.0, oy + 6.5, -9.6))
    box('p_conc', (HX + 16.0, oy - 6.5, -9.6), (HX + 16.8, oy + 6.5, -8.2))
    rect('p_water', HX, oy - 6.1, HX + 16.0, oy + 6.1, -8.45)
    rect('p_foam', HX + 16.8, oy - 6.1, HX + 34.0, oy + 6.1, -8.95)
    quad('p_foam', (HX + 16.8, oy - 6.1, -8.95), (HX + 16.8, oy + 6.1, -8.95), (HX + 16.8, oy + 6.1, -8.2), (HX + 16.8, oy - 6.1, -8.2))
    for h in (0.95, 1.5): beam('p_paint_y', (HX + 0.5, oy - 9.0, h + 1.3), (HX + 0.5, oy + 9.0, h + 1.3), 0.05, show=300)
    text('p_paint_k', 'OUTFALL', (HX - 0.95, oy, 0.6), (0, 1, 0), (0, 0, 1), 0.4, show=150, out=(-1, 0, 0))


def security():
    gts = [(-122.0, -282.0, (1, 1)), (-122.0, 282.0, (1, -1)), (122.0, 282.0, (-1, -1)), (122.0, -217.0, (-1, 1)), (-122.0, 0.0, (1, 0)), (122.0, 40.0, (-1, 0)), (14.0, -282.0, (-1, 1))]
    for i, (x, y, look) in enumerate(gts):
        guard_tower(x, y, 'gt%d' % i, look)
        SPOTS.append(('guard', x + look[0] * 4.5, y + look[1] * 4.5, TOP, -look[0], -look[1]))
    # floodlight masts along the ring road, light toward the fence; cameras on the strip
    k = 0
    for y in range(-250, 280, 66):
        for (x, ax) in ((-112.0, -132.0), (112.0, 132.0)):
            light_mast(x, float(y), (ax, float(y)), 16.0, 'masts%d' % (k // 6)); k += 1
    for x in (-70.0, -10.0, 60.0):
        light_mast(x, 270.0, (x, 292.0), 16.0, 'masts%d' % (k // 6)); k += 1
    for x in (-90.0, -45.0):
        light_mast(x, -284.5, (x, -292.0), 16.0, 'masts%d' % (k // 6)); k += 1
    for (x, y) in ((-60.0, 150.0), (30.0, 150.0), (25.0, 45.0), (-92.0, 45.0), (25.0, -50.0), (-60.0, -72.0), (90.0, -70.0), (40.0, -150.0), (100.0, -160.0)):
        light_mast(x, y, (x + 1.0, y - 1.0), 20.0, 'masts%d' % (k // 6)); k += 1
    n = len(INNER)
    for i in range(n):
        a, b = INNER[i], INNER[(i + 1) % n]
        L = math.hypot(b[0] - a[0], b[1] - a[1]); ux, uy = (b[0] - a[0]) / L, (b[1] - a[1]) / L
        m = max(1, int(L / 48.0))
        for j in range(m):
            s = (j + 0.5) * L / m
            x, y = a[0] + ux * s + uy * 4.0, a[1] + uy * s - ux * 4.0
            if abs(x - GATE_X) < 9.0 and abs(y + 227.0) < 6.0: continue
            cctv(x, y, (ux, uy))


def people():
    # the gate's guards (the lock), the patrols' way round the ring road, staff by the offices
    gx = GATE_X
    NODES.extend([('gate', gx - 5.0, -227.0, TOP), ('gate_in', gx - 5.0, -214.0, TOP), ('gate_out', gx - 5.0, -240.0, TOP)])
    LINKS.extend([('gate', 'gate_in'), ('gate', 'gate_out')])
    for (x, y, fx, fy) in ((gx - 4.4, -229.0, 0.3, -1.0), (gx + 4.6, -226.0, -0.3, -1.0), (gx - 4.4, -220.5, 1.0, 0.0), (gx + 5.4, -236.0, -1.0, -0.4)):
        SPOTS.append(('guard', x, y, TOP, fx, fy))
    ring = [('r0', -118.0, -278.0), ('r1', -2.0, -278.0), ('r2', -2.0, -213.0), ('r3', 55.0, -213.0), ('r4', 118.0, -213.0), ('r5', 118.0, -60.0), ('r6', 118.0, 140.0), ('r7', 118.0, 278.0),
            ('r8', 0.0, 278.0), ('r9', -118.0, 278.0), ('r10', -118.0, 140.0), ('r11', -118.0, -60.0)]
    for (nm, x, y) in ring: NODES.append((nm, x, y, TOP))
    for i in range(len(ring)): LINKS.append((ring[i][0], ring[(i + 1) % len(ring)][0]))
    LINKS.append(('gate_in', 'r3'))
    NODES.extend([('yard_s', 55.0, -60.0, TOP), ('yard_n', 18.0, 140.0, TOP), ('adm', 101.0, -212.0, TOP)])
    LINKS.extend([('r3', 'yard_s'), ('yard_s', 'r5'), ('yard_s', 'r11'), ('yard_n', 'r6'), ('yard_n', 'r10'), ('yard_s', 'yard_n'), ('adm', 'r4'), ('adm', 'r3')])
    for (x, y, fx, fy) in ((-118.0, -150.0, -1, 0), (-118.0, 60.0, -1, 0), (-118.0, 220.0, -1, 0), (118.0, -120.0, 1, 0), (118.0, 90.0, 1, 0), (118.0, 230.0, 1, 0),
                           (-40.0, 278.0, 0, 1), (60.0, 278.0, 0, 1), (-60.0, -278.0, 0, -1), (40.0, -60.0, 0, -1), (-5.0, 140.0, 0, 1)):
        SPOTS.append(('guard', x, y, TOP, fx, fy))
    for (x, y, fx, fy) in ((99.0, -209.0, 0, -1), (103.5, -210.5, -1, 0.3), (90.0, -182.0, 0, 1)): SPOTS.append(('group', x, y, TOP, fx, fy))
    for (x, y, fx, fy) in ((-93.0, -15.0, 1, 0), (-55.0, 45.0, -1, 0), (22.0, 90.0, 1, 0), (95.0, 160.0, -1, 0), (-88.0, -130.0, 1, 0)): SPOTS.append(('tech', x, y, TOP, fx, fy))
    for (x, y, fx, fy) in ((108.0, -254.5, 0, -1), (86.0, -262.0, 1, 0)): SPOTS.append(('group', x, y, TOP, fx, fy))


# ================================================================== BUILD
ground()
fences()
cooling_tower(-62.0, 215.0, 'ct1')
cooling_tower(62.0, 215.0, 'ct2')
reactor(60.0, 85.0, 'unit1')
reactor(60.0, 5.0, 'unit2')
turbine_hall()
stack(106.0, 52.0)
small_plant()
transformer_yard()
LINE_AT = switchyard()
gate_complex()
offices()
security()
sea_works()
people()

tris = write_mesh(os.path.join(OUT, 'station.mesh'))
paint_write(os.path.join(OUT, 'station.paint'), 5101, "the power station's markings, in the place's frame (as station.col). Written by tools/power/make_station.py.")
HALF_X, HALF_Z, SLAB_TOP = 140.0, 300.0, 0.06      # (the plot and its paving's top: engine/power_station.h)
with open(os.path.join(OUT, 'station.col'), 'w') as f:
    f.write('# station.mesh: colliders, lights, roofs; the gate, the cooling towers, the line gantry - game space (x east, y up, z south), from the plot\'s centre on the ground\n')
    col_lines(f)
    f.write('gate %.3f %.3f %.3f\n' % (GATE_X, TOP, 223.0))
    for (x, y, r, h) in TOWERS: f.write('tower %.3f %.3f %.3f %.3f %.3f\n' % (x, 0.0, -y, r, h))
    f.write('line %.3f %.3f %.3f %.4f\n' % (LINE_AT[0], 0.0, -LINE_AT[1], yaw_of(0.0, 1.0)))
    # (for the packages' loader: the plot's paving is a pad cars and people stand on, and no grass grows through it)
    f.write('pad %.3f %.3f %.3f %.3f %.3f %.3f\n' % (-HALF_X, -HALF_Z, HALF_X, HALF_Z, SLAB_TOP, SLAB_TOP))
    f.write('nograss %.3f %.3f %.3f %.3f\n' % (-HALF_X - 0.4, -HALF_Z - 0.4, HALF_X + 0.4, HALF_Z + 0.4))
with open(os.path.join(OUT, 'parking.col'), 'w') as f:
    f.write('# the power station\'s forecourt: the bays a parked car may stand in (the packages\' loader; place.pkg `parked`) -\n')
    f.write('# `bay x y z yaw toward`, game space from the plot\'s centre on the ground\n')
    for (x, y, yw, toward) in PARK: f.write('bay %.3f %.3f %.3f %.4f %.2f\n' % (x, TOP + 0.03, -y, yw, toward))
# (a roof's sixth number: metres of paving round it kept clear of snow - the packages' loader reads it)
_col = os.path.join(OUT, 'station.col')
_lines = [(ln.rstrip('\n') + ' 6.000\n') if ln.startswith('shelter ') and len(ln.split()) == 6 else ln for ln in open(_col)]
open(_col, 'w').writelines(_lines)
with open(os.path.join(OUT, 'station.nav'), 'w') as f:
    f.write('# the power station: where its guards and staff stand and walk - game space (x east, y up, z south), from the plot\'s centre on the ground\n')
    for (nm, x, y, z) in NODES: f.write('node %s %.3f %.3f %.3f\n' % (nm, x, z, -y))
    for (a, b) in LINKS: f.write('link %s %s\n' % (a, b))
    for (k, x, y, z, fx, fy) in SPOTS: f.write('spot %s %.3f %.3f %.3f %.4f\n' % (k, x, z, -y, yaw_of(fx, fy)))
zones = {}
for g, v in G.items(): zones[g.split('.')[0]] = zones.get(g.split('.')[0], 0) + len(v) // 3
print('STATION', tris, 'triangles in', len(G), 'groups,', len(zones), 'zones;', 'colliders', len(COL), 'lights', len(LIGHTS), len(LIGHTS_IN), 'beacons', len(BEACONS), 'spots', len(SPOTS))
print('ZONES', sorted(zones.items(), key=lambda kv: -kv[1])[:24])

FULL = dict(G); G.clear()
cooling_tower(-62.0, 215.0, 'far', far=True); cooling_tower(62.0, 215.0, 'far', far=True)
reactor(60.0, 85.0, 'far', far=True); reactor(60.0, 5.0, 'far', far=True)
turbine_hall(far=True); stack(106.0, 52.0, far=True)
zone('far')
box('p_conc_w', (88.0, 108.0, 0.0), (128.0, 134.0, 22.0)); box('p_render', (76.0, -206.0, 0.0), (126.0, -186.0, 11.4)); box('p_clad', (100.0, 150.0, 0.0), (132.0, 176.0, 12.0))
box('p_clad', (-57.0, -29.0, 0.0), (-45.0, 119.0, 11.0)); rect('p_gravel', -HX, -HY, HX, HY, TOP)
quad('p_conc_d', (HX, -HY, -16.0), (HX, HY, -16.0), (HX, HY, TOP), (HX, -HY, TOP))
for (x, y, z) in BEACONS[::4]:
    zone('far'); ball('p_lamp_r', (x, y, z), 0.9, 6, 4)
far_tris = write_mesh(os.path.join(OUT, 'station_far.mesh'))
print('FAR', far_tris, 'triangles')
FAR = dict(G); G.clear(); G.update(FULL)

PREVIEW = {
    'p_conc': (0.62, 0.61, 0.58), 'p_conc_b': (0.58, 0.57, 0.54), 'p_conc_d': (0.40, 0.40, 0.38), 'p_conc_in': (0.22, 0.22, 0.21), 'p_conc_w': (0.74, 0.73, 0.70), 'p_conc_w2': (0.70, 0.69, 0.66),
    'p_streak': (0.30, 0.29, 0.27), 'p_form': (0.42, 0.41, 0.39), 'p_lime': (0.80, 0.80, 0.76), 'p_fill': (0.12, 0.12, 0.12), 'p_gravel': (0.52, 0.50, 0.47), 'p_gravel_d': (0.44, 0.43, 0.41), 'p_sand': (0.72, 0.66, 0.52),
    'p_asphalt': (0.14, 0.14, 0.15), 'p_line_w': (0.9, 0.9, 0.86), 'p_line_y': (0.9, 0.72, 0.1), 'p_clad': (0.70, 0.73, 0.75), 'p_clad_b': (0.10, 0.28, 0.52), 'p_clad_d': (0.36, 0.39, 0.42),
    'p_render': (0.80, 0.78, 0.72), 'p_roof': (0.18, 0.19, 0.21), 'p_steel': (0.38, 0.39, 0.41), 'p_galv': (0.62, 0.63, 0.64), 'p_wire': (0.5, 0.51, 0.52), 'p_grate': (0.33, 0.34, 0.35),
    'p_paint_r': (0.7, 0.07, 0.05), 'p_paint_w': (0.86, 0.86, 0.84), 'p_paint_y': (0.9, 0.7, 0.05), 'p_paint_k': (0.03, 0.03, 0.03), 'p_paint_g': (0.36, 0.42, 0.40), 'p_paint_b': (0.06, 0.16, 0.36),
    'p_win': (0.10, 0.15, 0.20), 'p_win_lit': (0.95, 0.85, 0.55), 'p_lamp_w': (1.0, 0.97, 0.9), 'p_lamp_r': (1.0, 0.1, 0.05), 'p_lamp_a': (1.0, 0.55, 0.05), 'p_insul': (0.36, 0.20, 0.14),
    'p_insul_g': (0.55, 0.60, 0.60), 'p_alu': (0.78, 0.79, 0.80), 'p_pipe': (0.68, 0.70, 0.71), 'p_pipe_y': (0.85, 0.65, 0.08), 'p_water': (0.05, 0.14, 0.16), 'p_foam': (0.75, 0.82, 0.82),
    'p_cabin': (0.84, 0.84, 0.80),
}
if PREVIEWS:
    try:
        preview(os.path.join(OUT, 'preview_station_'), [
            ('air', (330.0, -520.0, 300.0), (0.0, 0.0, 30.0), 28.0), ('gate', (66.0, -275.0, 3.0), (58.0, -225.0, 2.5), 22.0), ('towers', (0.0, 60.0, 30.0), (-30.0, 215.0, 60.0), 20.0),
            ('reactor', (140.0, -40.0, 20.0), (40.0, 50.0, 25.0), 24.0), ('switch', (-140.0, -300.0, 30.0), (-70.0, -190.0, 6.0), 24.0), ('fence', (-150.0, -200.0, 5.0), (-128.0, -120.0, 2.0), 24.0),
            ('tx', (-110.0, 60.0, 9.0), (-71.0, 85.0, 4.0), 24.0), ('sea', (260.0, 60.0, 30.0), (120.0, 60.0, 10.0), 20.0), ('bay', (-120.0, -190.0, 4.0), (-80.0, -214.0, 6.0), 20.0)], PREVIEW)
    except Exception as e:
        import traceback; traceback.print_exc()
