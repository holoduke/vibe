# The airfield's TAXI NETWORK - what the aircraft that live on the ground follow (src/npc/taxi.h) -
# and the paint that shows it:
#   blender -b --python tools/airfield/make_taxi.py
# Output (assets/airfield/):
#   taxi.net          nodes and one-way edges, game space from the airfield's origin (x east, z south),
#                     as airfield.col: "node <name> <x> <z> <kind> <corner radius>", "edge <a> <b> <m/s>",
#                     "runway <x0> <x1> <z> <half width>"
#   airfield.paint    (its section `taxi`; engine/paint.h - painted markings, since 2026-12-11; before, the
#                     triangles of taxi_marks.mesh) yellow centre lines of the apron's lanes, the arcs of every turn,
#                     taxi-holding bars at every way out onto a taxiway, direction arrows, the fuel point's box and
#                     letters, the hangar stop, the stand numbers at their turn-offs
# It stands beside make_airfield.py and uses that script's measures (Blender X east, Y north; game
# x = X + 1200, z = -Y - 450): run both again when the apron is moved.
#
# THE LAYOUT (ONE WAY everywhere - so two aircraft never meet nose to nose):
#   the parallel taxiway (Y 0)        eastbound, from connector B to connector A
#   connector A (X 100)               OUT to the runway: the holding point HA short of the hold line
#   the runway (Y -120)               westbound from A to B (and the line-up point LU for a take-off on 27)
#   connector B (X -140)              IN from the runway
#   the entry lane (X 52.5)           north from the taxiway onto the apron
#   the back lane (Y 104)             westbound behind the stands, past the hangar's doors (the stop H1)
#   the west lane (X -88)             south past the refuellers (the fuel point F1) back to the taxiway
#   stands S3, S4 (from the back lane, nose south, out ahead onto the taxiway) and S6 (round from the
#   entry lane). Stands 2 and 5 hold the aircraft a player flies; stand 1 is the refuellers' corner.
# A corner's arc: radius r, but never longer along either leg than half of it (the same rule in
# src/npc/taxi.cpp TaxiPath::build - the paint and the aircraft's way are the same curve).
import bpy, math, os
from mathutils import Vector

bpy.ops.wm.read_factory_settings(use_empty=True)
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), 'assets', 'airfield')
PKG = os.path.join(os.path.dirname(OUT), 'places', 'airfield')      # (airfield.paint is the place package's; so are the colliders read below)
exec(open(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'paint', 'paint_lib.py')).read())
PAVE = 0.04
LIFT = 0.016            # (over the model's own paint at 0.012 / 0.013)
YEL = 'a_paint_y'
G = {}

# name: (X, Y, kind, corner radius)
BACK, ENTRY, WEST = 104.0, 52.5, -88.0
NODES = {
    'PB': (-140.0, 0.0, 'way', 15.0), 'PW': (WEST, 0.0, 'way', 12.0), 'P3': (-35.0, 0.0, 'way', 12.0), 'P4': (0.0, 0.0, 'way', 12.0),
    'PL': (ENTRY, 0.0, 'way', 12.0), 'P6': (70.0, 0.0, 'way', 12.0), 'PA': (100.0, 0.0, 'way', 15.0),
    'E1': (ENTRY, BACK, 'way', 12.0), 'B6': (70.0, BACK, 'way', 12.0), 'B4': (0.0, BACK, 'way', 12.0), 'B3': (-35.0, BACK, 'way', 12.0),
    'H1': (-50.0, BACK, 'hangar', 12.0), 'BW': (WEST, BACK, 'way', 12.0), 'F1': (WEST, 82.0, 'fuel', 12.0),
    'S3': (-35.0, 60.0, 'stand', 12.0), 'S4': (0.0, 60.0, 'stand', 12.0), 'S6': (70.0, 60.0, 'stand', 12.0),
    'HA': (100.0, -37.0, 'hold', 12.0), 'RA': (100.0, -120.0, 'runway', 22.0), 'RB': (-140.0, -120.0, 'runway', 22.0),
    'LU': (40.0, -120.0, 'lineup', 22.0),
}
# (from, to, m/s, painted here)
EDGES = [
    ('PB', 'PW', 11.0, False), ('PW', 'P3', 11.0, False), ('P3', 'P4', 11.0, False), ('P4', 'PL', 11.0, False), ('PL', 'P6', 11.0, False), ('P6', 'PA', 11.0, False),
    ('PL', 'E1', 8.0, True), ('E1', 'B6', 4.0, True), ('B6', 'S6', 5.0, True), ('S6', 'P6', 7.0, True),
    ('E1', 'B4', 8.0, True), ('B4', 'B3', 8.0, True), ('B3', 'H1', 6.0, True), ('H1', 'BW', 7.0, True), ('BW', 'F1', 5.0, True), ('F1', 'PW', 8.0, True),
    ('B4', 'S4', 5.0, True), ('S4', 'P4', 7.0, True), ('B3', 'S3', 5.0, True), ('S3', 'P3', 7.0, True),
    ('PA', 'HA', 9.0, False), ('HA', 'RA', 8.0, False), ('RA', 'RB', 14.0, False), ('RB', 'PB', 10.0, False), ('RA', 'LU', 8.0, False),
]
RWY = (-1020.0, 180.0, -120.0, 22.5)
HALF_LEN, HALF_SPAN = 4.8, 4.8          # the aircraft's outline (src/npc/taxi.h TaxiParams)


def tri(g, a, b, c):
    a, b, c = Vector(a), Vector(b), Vector(c)
    if (b - a).cross(c - a).z < 0: b, c = c, b
    n = Vector((0.0, 0.0, 1.0))
    G.setdefault(g, []).extend([(a, n, (a.x, a.y)), (b, n, (b.x, b.y)), (c, n, (c.x, c.y))])


def quad(g, a, b, c, d):
    tri(g, a, b, c); tri(g, a, c, d)


def stroke(g, p, q, w=0.15):
    """Paint: a line w wide from p to q (X, Y)."""
    p_line((p[0], PAVE, -p[1]), (q[0], PAVE, -q[1]), w, 'yellow')
    return
    dx, dy = q[0] - p[0], q[1] - p[1]; L = math.hypot(dx, dy)
    if L < 1e-6: return
    nx, ny = -dy / L * w * 0.5, dx / L * w * 0.5
    z = PAVE + LIFT
    quad(g, (p[0] - nx, p[1] - ny, z), (q[0] - nx, q[1] - ny, z), (q[0] + nx, q[1] + ny, z), (p[0] + nx, p[1] + ny, z))


def rect(g, x0, y0, x1, y1):
    z = PAVE + LIFT
    quad(g, (x0, y0, z), (x1, y0, z), (x1, y1, z), (x0, y1, z))


def text(g, body, size, pos, face):
    """Letters lying on the paving. face: the way somebody reads them is heading - 'N', 'S', 'E', 'W'."""
    # (paint: Blender's font has capitals 0.69 x size tall from the baseline, centred along the line)
    up = {'N': (0.0, 1.0), 'S': (0.0, -1.0), 'E': (1.0, 0.0), 'W': (-1.0, 0.0)}[face]
    p_text((pos[0] + up[0] * 0.345 * size, PAVE, -(pos[1] + up[1] * 0.345 * size)), math.atan2(up[0], up[1]), 0.69 * size, 'yellow', body)
    return
    cu = bpy.data.curves.new('t', 'FONT')
    cu.body = body; cu.size = size; cu.extrude = 0.0; cu.align_x = 'CENTER'
    ob = bpy.data.objects.new('t', cu)
    bpy.context.scene.collection.objects.link(ob)
    me = bpy.data.meshes.new_from_object(ob.evaluated_get(bpy.context.evaluated_depsgraph_get()))
    me.calc_loop_triangles()
    ox, oy = pos; z = PAVE + LIFT
    def W(q):
        a, u = q.x, q.y
        if face == 'E': return (ox + u, oy - a, z)
        if face == 'W': return (ox - u, oy + a, z)
        if face == 'S': return (ox - a, oy - u, z)
        return (ox + a, oy + u, z)
    for t in me.loop_triangles: tri(g, *[W(me.vertices[i].co) for i in t.vertices])
    bpy.data.objects.remove(ob)


def corner(a, n, b):
    """The arc at node n between the legs a -> n and n -> b: (tangent point in, tangent point out, points)."""
    A, N, B = Vector(NODES[a][:2]), Vector(NODES[n][:2]), Vector(NODES[b][:2])
    din, dout = (N - A), (B - N)
    lin, lout = din.length, dout.length
    din.normalize(); dout.normalize()
    th = math.atan2(din.x * dout.y - din.y * dout.x, din.dot(dout))       # (> 0: a left turn, seen from above with Y north)
    if abs(th) < 1e-3: return N, N, [N]
    t = min(NODES[n][3] * math.tan(abs(th) * 0.5), 0.5 * lin, 0.5 * lout)
    r = t / math.tan(abs(th) * 0.5)
    p0, p1 = N - din * t, N + dout * t
    side = Vector((-din.y, din.x)) * (1.0 if th > 0 else -1.0)
    c = p0 + side * r
    a0 = math.atan2(p0.y - c.y, p0.x - c.x)
    k = max(4, int(abs(th) * r / 0.6))
    return p0, p1, [Vector((c.x + r * math.cos(a0 + th * i / k), c.y + r * math.sin(a0 + th * i / k))) for i in range(k + 1)]


ins = {n: [e[0] for e in EDGES if e[1] == n] for n in NODES}
outs = {n: [e[1] for e in EDGES if e[0] == n] for n in NODES}
painted = {(e[0], e[1]) for e in EDGES if e[3]}

# ---- the centre lines of the lanes painted here, and the arc of every turn that begins or ends on one
for (a, b, v, paint) in EDGES:
    if paint: stroke(YEL, NODES[a][:2], NODES[b][:2])
for n in NODES:
    if NODES[n][2] in ('runway', 'lineup'): continue          # (the runway has its own lead-off lines)
    for a in ins[n]:
        for b in outs[n]:
            if (a, n) not in painted and (n, b) not in painted: continue
            p0, p1, pts = corner(a, n, b)
            if len(pts) >= 2: p_polyline([(p[0], PAVE, -p[1]) for p in pts], 0.15, 'yellow')      # (a straight way on: no arc)

# ---- taxi-holding bars (a dashed and a solid line across, the dashes on the side one waits at) 14 m short
#      of every node an aircraft may have to wait before: the ways out onto the taxiway, the lanes' merges
HOLD = 14.0
def hold_bar(a, n):
    A, N = Vector(NODES[a][:2]), Vector(NODES[n][:2])
    d = (N - A).normalized(); s = Vector((-d.y, d.x))
    c = N - d * (HOLD - HALF_LEN - 1.6)            # (the bar under the nose of an aircraft that waits: its middle is HOLD short)
    stroke(YEL, c - s * 5.0, c + s * 5.0, 0.2)
    u = -5.0
    while u < 5.0:
        stroke(YEL, c - d * 0.6 + s * u, c - d * 0.6 + s * min(u + 0.9, 5.0), 0.2); u += 1.8
for (a, n) in (('S3', 'P3'), ('S4', 'P4'), ('S6', 'P6'), ('F1', 'PW'), ('PL', 'E1')):
    hold_bar(a, n)

# ---- direction arrows on the one-way lanes
def arrow(x, y, dx, dy, L=3.0, w=1.2):
    p_arrow((x, PAVE, -y), math.atan2(dx, dy), 'ahead', L, 'yellow')      # (Blender (dx, dy), Y north: yaw = atan2(east, north))
    return
    d = Vector((dx, dy)).normalized(); s = Vector((-d.y, d.x)); c = Vector((x, y)); z = PAVE + LIFT
    quad(YEL, tuple(c - d * L * 0.5 - s * 0.12) + (z,), tuple(c + d * 0.2 - s * 0.12) + (z,), tuple(c + d * 0.2 + s * 0.12) + (z,), tuple(c - d * L * 0.5 + s * 0.12) + (z,))
    tri(YEL, tuple(c + d * 0.2 - s * w * 0.5) + (z,), tuple(c + d * L * 0.5) + (z,), tuple(c + d * 0.2 + s * w * 0.5) + (z,))
for (x, y, dx, dy) in ((ENTRY + 1.6, 30.0, 0, 1), (ENTRY + 1.6, 75.0, 0, 1), (30.0, BACK + 1.6, -1, 0), (-18.0, BACK + 1.6, -1, 0), (-70.0, BACK + 1.6, -1, 0),
                       (WEST + 1.6, 60.0, 0, -1), (WEST + 1.6, 30.0, 0, -1), (-35.0 + 1.6, 95.0, 0, -1), (0.0 + 1.6, 95.0, 0, -1), (70.0 + 1.6, 95.0, 0, -1)):
    arrow(x, y, dx, dy)

# ---- the fuel point: a box round where the aircraft stands, FUEL read from the lane; the hangar stop: a bar and H1
fx, fy = NODES['F1'][:2]
for (p, q) in (((fx - 6.5, fy - 7.0), (fx + 6.5, fy - 7.0)), ((fx + 6.5, fy - 7.0), (fx + 6.5, fy + 7.0)), ((fx + 6.5, fy + 7.0), (fx - 6.5, fy + 7.0)), ((fx - 6.5, fy + 7.0), (fx - 6.5, fy - 7.0))):
    stroke(YEL, p, q, 0.2)
stroke(YEL, (fx - 3.0, fy - HALF_LEN - 1.6), (fx + 3.0, fy - HALF_LEN - 1.6), 0.3)        # (the stop bar under the nose)
text(YEL, 'FUEL', 2.2, (fx + 3.6, fy + 12.0), 'S')
hx, hy = NODES['H1'][:2]
stroke(YEL, (hx - HALF_LEN - 1.6, hy - 3.0), (hx - HALF_LEN - 1.6, hy + 3.0), 0.3)
text(YEL, 'H1', 2.2, (hx + 9.0, hy + 3.4), 'W')
# the stands' numbers where their turn-offs leave the lanes (read by somebody heading along the lane), and a
# stop bar under the nose of an aircraft that stands there
text(YEL, '4', 2.2, (17.0, BACK + 3.4), 'W'); text(YEL, '3', 2.2, (-18.0, BACK - 5.6), 'W'); text(YEL, '6', 2.2, (ENTRY - 3.4, 84.0), 'N')
for s in ('S3', 'S4', 'S6'):
    sx, sy = NODES[s][:2]
    stroke(YEL, (sx - 3.0, sy - HALF_LEN - 1.6), (sx + 3.0, sy - HALF_LEN - 1.6), 0.3)

# ---- write
def gz(y): return -y
with open(os.path.join(OUT, 'taxi.net'), 'w') as f:
    f.write('# The airfield\'s taxi network (tools/airfield/make_taxi.py; read by src/npc/taxi.h): game space from the airfield\'s origin\n')
    f.write('# (engine/airfield.h kOriginX/Z; x east, z south). ONE WAY: an edge is driven from its first node to its second.\n')
    f.write('# node <name> <x> <z> <kind: way stand hangar fuel hold runway lineup> <corner radius>;  edge <from> <to> <m/s>\n')
    for n, (x, y, kind, r) in NODES.items(): f.write('node %s %.3f %.3f %s %.2f\n' % (n, x, gz(y), kind, r))
    for (a, b, v, _) in EDGES: f.write('edge %s %s %.1f\n' % (a, b, v))
    f.write('runway %.3f %.3f %.3f %.3f\n' % (RWY[0], RWY[1], gz(RWY[2]), RWY[3]))
tris = 0      # (no triangles of paint any more: the markings are airfield.paint's section `taxi`)
paint_write(os.path.join(PKG, 'airfield.paint'), 7101,
            "the airfield's markings, in the place's frame (as airfield.col). Sections: `field` by tools/airfield/make_airfield.py,\n`taxi` by tools/airfield/make_taxi.py - each script writes its own.", section='taxi')

# ---- WINGS CLEAR OF WHAT STANDS THERE: the aircraft's outline along every way (legs and arcs) against the
#      model's colliders (airfield.col, vehicles.col) that reach into its height
boxes = []
for name in ('airfield.col', 'vehicles.col'):
    try:
        for line in open(os.path.join(PKG, name)):
            w = line.split()
            if len(w) == 7 and w[0] == 'box':
                x0, y0, z0, x1, y1, z1 = [float(k) for k in w[1:]]
                if y1 > 0.5 and y0 < 3.5: boxes.append((x0, -z1, x1, -z0, name))      # (X0, Y0, X1, Y1 in Blender's plan)
    except OSError: pass
def clearance(p, d):
    best = (1e9, None)
    s = Vector((-d.y, d.x))
    for u in (-HALF_LEN, -HALF_LEN * 0.5, 0.0, HALF_LEN * 0.5, HALF_LEN):
        for w in (-HALF_SPAN, -HALF_SPAN * 0.5, 0.0, HALF_SPAN * 0.5, HALF_SPAN):
            q = p + d * u + s * w
            for b in boxes:
                ex = max(b[0] - q.x, 0.0, q.x - b[2]); ey = max(b[1] - q.y, 0.0, q.y - b[3])
                c = math.hypot(ex, ey)
                if c < best[0]: best = (c, b)
    return best
worst = (1e9, None, None)
for (a, b, v, _) in EDGES:
    if NODES[a][2] in ('runway',) and NODES[b][2] in ('runway', 'lineup'): continue
    A, Bp = Vector(NODES[a][:2]), Vector(NODES[b][:2]); d = (Bp - A).normalized(); L = (Bp - A).length
    u = 0.0
    while u <= L:
        c = clearance(A + d * u, d)
        if c[0] < worst[0]: worst = (c[0], c[1], '%s-%s at %.0f m' % (a, b, u))
        u += 1.0
for n in NODES:
    for a in ins[n]:
        for b in outs[n]:
            p0, p1, pts = corner(a, n, b)
            for (p, q) in zip(pts[:-1], pts[1:]):
                c = clearance(p, (q - p).normalized())
                if c[0] < worst[0]: worst = (c[0], c[1], 'the turn %s-%s-%s' % (a, n, b))
print('TAXI', len(NODES), 'nodes,', len(EDGES), 'edges,', tris, 'triangles of paint; least clearance of the outline (%.1f x %.1f m) to a collider: %.2f m on %s (%s)'
      % (2 * HALF_LEN, 2 * HALF_SPAN, worst[0], worst[2], worst[1]))
