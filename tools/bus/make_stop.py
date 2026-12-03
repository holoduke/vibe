# The bus stop (2026-12-03): run in Blender -  blender -b --python tools/bus/make_stop.py
# Writes assets/bus/stop.mesh and stop.blend (it replaces the stop that make_bus.py's stop() wrote;
# the same footprint, so the NPC world's rules for where people wait hold: npc.cpp commuter_plan).
#
# A kerbed platform 9 m along the road and 3.4 m deep (its top 0.14 m over the ground at the kerb's
# middle) with a tactile strip at the kerb; a steel-and-glass shelter with a bench and a lit ceiling;
# the stop's pole at the kerb with its flag (a bus, the line's number - read from the road, both
# ways), under it the timetable, toward the platform; a lit route panel on the shelter's end;
# a bin; a lamp. All lettering is geometry (tools/signs/sign_lib.py).
# Origin: the middle of the kerb edge; the road toward -Y, the shelter behind (+Y); along X; Z up.
# Game coordinates: x = X, y = Z, z = -Y (as every model here).
import bpy, bmesh, math, os

_here = os.path.dirname(os.path.abspath(__file__))
_src = open(os.path.join(_here, 'make_bus.py')).read()
exec(_src[:_src.index('\ndef stop():')])        # (the helpers: tri, quad, box, rbox, cyl, write, to_blend; the materials' names)
exec(open(os.path.join(os.path.dirname(_here), 'signs', 'sign_lib.py')).read())

RES = 1          # (small print: a few centimetres high)
GREY, SIGN_B, SIGN_W, INK, PANEL = 'g_conc', 'g_p_blue', 'g_white', 'g_black', 'g_lcd'


def lay(g, tris, O, U, V, lift=0.0):
    """Flat triangles ((u, v) each) onto the plane through O spanned by U and V; seen from U x V."""
    O, U, V = Vector(O), Vector(U), Vector(V)
    N = U.cross(V).normalized()
    for t in tris:
        p = [O + U * u + V * v + N * lift for u, v in t]
        tri(g, p[0], p[1], p[2], (N, N, N))


def stop():
    # ---- the platform: pavers, a kerb all round (higher toward the road), the tactile strip at the kerb
    box(PAVER, (-4.5, 0.0, -0.4), (4.5, 3.4, 0.14))
    rbox('g_kerb', (-4.5, -0.16, -0.4), (4.5, 0.0, 0.16), 0.02)
    for x0, x1 in ((-4.62, -4.5), (4.5, 4.62)): box('g_kerb', (x0, -0.16, -0.4), (x1, 3.52, 0.15))
    box('g_kerb', (-4.5, 3.4, -0.4), (4.5, 3.52, 0.15))
    box(YELLOW, (-4.5, 0.0, 0.14), (4.5, 0.12, 0.145))
    for i in range(60):                                        # (tactile: a row of low domes' squares)
        x = -4.42 + 0.15 * i
        box('g_white', (x, 0.2, 0.14), (x + 0.07, 0.52, 0.146))
    # ---- the shelter: steel posts and rails, glass back and ends, a roof that reaches forward
    sx0, sx1, sy0, sy1, sh = -2.0, 2.0, 1.5, 2.9, 2.45
    for (x, y) in ((sx0, sy1), (sx1, sy1), (sx0, sy0), (sx1, sy0)):
        rbox(BLACK, (x - 0.04, y - 0.04, 0.14), (x + 0.04, y + 0.04, sh), 0.012)
    quad2(GLASS, (sx0 + 0.05, sy1, 0.34), (sx1 - 0.05, sy1, 0.34), (sx1 - 0.05, sy1, sh - 0.1), (sx0 + 0.05, sy1, sh - 0.1))
    for x in (sx0, sx1): quad2(GLASS, (x, sy0 + 0.35, 0.34), (x, sy1 - 0.05, 0.34), (x, sy1 - 0.05, sh - 0.1), (x, sy0 + 0.35, sh - 0.1))
    for x in (-0.67, 0.67): rbox(BLACK, (x - 0.02, sy1 - 0.02, 0.14), (x + 0.02, sy1 + 0.02, sh), 0.008)
    for z in (0.30, sh - 0.12):                                # (the rails the panes stand in)
        box(BLACK, (sx0, sy1 - 0.025, z), (sx1, sy1 + 0.025, z + 0.05))
        for x in (sx0, sx1): box(BLACK, (x - 0.025, sy0 + 0.33, z), (x + 0.025, sy1, z + 0.05))
    for k in range(9):                                         # (a row of dots on the glass at eye height: a pane is seen)
        box('g_white', (sx0 + 0.3 + 0.42 * k, sy1 - 0.004, 1.48), (sx0 + 0.42 + 0.42 * k, sy1 + 0.004, 1.54))
    rbox(BLACK, (sx0 - 0.25, sy0 - 0.7, sh), (sx1 + 0.25, sy1 + 0.2, sh + 0.10), 0.03)
    box(WHITE, (sx0 - 0.2, sy0 - 0.65, sh - 0.012), (sx1 + 0.2, sy1 + 0.15, sh))
    box(LIGHT, (-1.2, sy0 + 0.3, sh - 0.03), (1.2, sy0 + 0.5, sh - 0.012))
    # the stop's name band on the roof's front edge (read from the road)
    box(SIGN_B, (-1.5, sy0 - 0.715, sh + 0.005), (1.5, sy0 - 0.70, sh + 0.095))
    lay(SIGN_W, text('COAST ROAD SHUTTLE', 0.0, sh + 0.025, 0.05, 0.5), (0.0, sy0 - 0.716, 0.0), (1, 0, 0), (0, 0, 1))
    # ---- the bench: timber slats on two steel legs, a back rail
    for k in range(4): rbox(WOOD, (-1.5, sy1 - 0.62 + 0.11 * k, 0.58), (1.5, sy1 - 0.53 + 0.11 * k, 0.61), 0.008)
    for x in (-1.2, 1.2): rbox(STEEL, (x - 0.03, sy1 - 0.6, 0.14), (x + 0.03, sy1 - 0.2, 0.58), 0.01)
    rbox(WOOD, (-1.5, sy1 - 0.14, 0.85), (1.5, sy1 - 0.11, 0.97), 0.008)
    # ---- the route panel on the east end: a lit case, the line and its three places, read from inside the shelter
    rbox(BLACK, (sx1 - 0.06, sy0 + 0.4, 0.5), (sx1 + 0.02, sy1 - 0.1, 2.1), 0.015)
    box(PANEL, (sx1 - 0.065, sy0 + 0.5, 0.6), (sx1 - 0.06, sy1 - 0.2, 2.0))
    O, U, V = (sx1 - 0.066, sy1 - 0.2, 0.6), (0, -1, 0), (0, 0, 1)          # (u from the panel's left as read, 0 .. 0.7; v up, 0 .. 1.4)
    lay(INK, text('SHUTTLE 1', 0.35, 1.24, 0.075, 0.5) + text('Coast Road', 0.35, 1.14, 0.045, 0.5), O, U, V)
    lay(INK, stroke([(0.14, 0.34), (0.14, 0.98)], 0.022, False), O, U, V)
    for k, name in enumerate(('Airfield', 'Launch Site', 'Mine Road')):
        y = 0.98 - 0.32 * k
        lay(INK, disc(0.14, y, 0.042, 20), O, U, V)
        lay('g_white', disc(0.14, y, 0.024, 16), O, U, V, 0.0015)
        lay(INK, text(name, 0.23, y - 0.026, 0.052), O, U, V)
    lay(INK, text('Both ways round the coast road', 0.35, 0.20, 0.026, 0.5) + text('Day and night, about every 5 minutes', 0.35, 0.14, 0.026, 0.5), O, U, V)
    # ---- a bin
    cyl(STEEL, (-2.9, 2.2, 0.14), (-2.9, 2.2, 0.95), 0.2, 14); cyl(BLACK, (-2.9, 2.2, 0.95), (-2.9, 2.2, 1.0), 0.22, 14)
    # ---- the pole at the kerb: the flag across the road's direction (read by who drives or walks up, both ways)
    px, py = 3.2, 0.55
    cyl(STEEL, (px, py, 0.14), (px, py, 3.05), 0.04, 10)
    f0, f1, z0, z1 = py + 0.05, py + 0.75, 2.30, 3.00            # the flag: 0.7 x 0.7, out toward the platform
    box(STEEL, (px - 0.012, f0, z0), (px + 0.012, f1, z1))
    for face in (1.0, -1.0):
        O, U, V = (px + face * 0.013, 0.5 * (f0 + f1), z0), (0, face, 0), (0, 0, 1)
        lay(SIGN_B, rrect(-0.35, 0.0, 0.35, 0.70, 0.05), O, U, V)
        lay(SIGN_W, rrect(-0.30, 0.24, 0.30, 0.65, 0.04), O, U, V, 0.0015)
        lay(SIGN_B, xf(pic_bus(), 0.50, None, 0.0, 0.46), O, U, V, 0.003)
        lay(SIGN_W, xf(pic_bus_windows(), 0.50, None, 0.0, 0.46), O, U, V, 0.0045)
        lay(SIGN_W, text('BUS', -0.02, 0.05, 0.13, 1.0) + text('1', 0.20, 0.05, 0.13, 0.5), O, U, V, 0.0015)
    # ---- the timetable under it, toward the platform: a framed white sheet
    t0, t1, tz0, tz1 = px - 0.30, px + 0.30, 1.25, 2.15
    box(STEEL, (t0 - 0.02, py + 0.04, tz0 - 0.02), (t1 + 0.02, py + 0.07, tz1 + 0.02))
    box('g_white', (t0, py + 0.07, tz0), (t1, py + 0.075, tz1))
    O, U, V = (t1, py + 0.076, tz0), (-1, 0, 0), (0, 0, 1)                   # (read from the platform: u 0 .. 0.6 from its left, v up 0 .. 0.9)
    lay(SIGN_B, rect(0.0, 0.76, 0.60, 0.90), O, U, V)
    lay(SIGN_W, text('SHUTTLE 1', 0.03, 0.80, 0.06), O, U, V, 0.001)
    rows = (('Timetable', 0.034), ('Airfield - Launch Site - Mine Road', 0.021), ('and back, both ways round the coast road', 0.021), ('', 0.0),
            ('Every day', 0.028), ('05:30 - 07:00    every 10 min', 0.024), ('07:00 - 19:00    every  5 min', 0.024), ('19:00 - 23:30    every 10 min', 0.024),
            ('Night', 0.028), ('23:30 - 05:30    every  5 min', 0.024), ('', 0.0), ('Signal the driver. Pay on board.', 0.021))
    y = 0.70
    for s, h in rows:
        if h > 0.0: lay(INK, text(s, 0.03, y - h, h), O, U, V)
        y -= (h if h > 0.0 else 0.012) + 0.022
    lay(INK, rect(0.03, 0.045, 0.57, 0.049), O, U, V)
    # ---- a lamp at the platform's west end: a post, an arm toward the road, a lit head
    lx, ly = -4.1, 3.0
    cyl(STEEL, (lx, ly, 0.14), (lx, ly, 4.6), 0.055, 10)
    cyl(STEEL, (lx, ly, 4.55), (lx, ly - 1.5, 4.75), 0.035, 8)
    rbox(BLACK, (lx - 0.14, ly - 2.1, 4.70), (lx + 0.14, ly - 1.4, 4.82), 0.03)
    box(LIGHT, (lx - 0.10, ly - 2.04, 4.685), (lx + 0.10, ly - 1.46, 4.70))


def write(name):
    with open(os.path.join(OUT, name), 'w') as f:
        for g, v in G.items():
            f.write('mesh %s %d\n' % (g, len(v) // 3))
            for p, n, uv in v:
                f.write('%.4f %.4f %.4f %.3f %.3f %.3f %.4f %.4f\n' % (p.x, p.z, -p.y, n.x, n.z, -n.y, uv[0], uv[1]))
    return sum(len(v) for v in G.values()) // 3


def to_blend(col_name):
    col = bpy.data.collections.new(col_name); bpy.context.scene.collection.children.link(col)
    for g, v in G.items():
        me = bpy.data.meshes.new(col_name + '_' + g)
        me.from_pydata([tuple(p) for p, _, _ in v], [], [(i, i + 1, i + 2) for i in range(0, len(v), 3)]); me.update()
        col.objects.link(bpy.data.objects.new(col_name + '_' + g, me))


stop()
n = write('stop.mesh')
print('stop.mesh %d triangles' % n)
for g, v in sorted(G.items(), key=lambda kv: -len(kv[1])): print('   %-10s %6d' % (g, len(v) // 3))
to_blend('stop')
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'stop.blend'))
