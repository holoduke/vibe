# Builds what the POWER LINES are made of - the lattice transmission towers (suspension, tall suspension, angle /
# terminal), the aerial marker balls, the substation at a line's end - for the game:
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/power/make_pylons.py
# Output (assets/power/):
#   pylons.mesh       one block per "<kind>.<material>[@<show metres>]": kinds sus, tall, ang, ball_r, ball_w, sub.
#                     Material p_sil is a kind's SILHOUETTE: the engine draws it only from far (in place of the
#                     lattice), everything else only near - a tower is a few hundred triangles on the horizon.
#   pylons.def        per kind what the engine has to know: "kind <name> <height> <half width at the foot>", then
#                     "att <x> <y> <dz>" six times (where a conductor is fixed: x across the line, y up, dz along it -
#                     a tension tower holds the span that arrives at -dz and the one that leaves at +dz), "earth
#                     <x> <y> <dz>", "foot <x> <z> <half>" (the concrete feet), "box x0 y0 z0 x1 y1 z1" (solid).
#                     The substation's two gantries are kinds "sub_a" / "sub_b" with "at <z>" (where along the yard).
#   preview_pylon_*.png
# A tower stands at its origin, the line runs along the game's z (script Y), the cross-arms along x.
# Script space: X across the line, Y along it, Z up. Game: x = X, y = Z, z = -Y.
import bpy, math, os, random

bpy.ops.wm.read_factory_settings(use_empty=True)
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'assets', 'power')
os.makedirs(OUT, exist_ok=True)
exec(open(os.path.join(ROOT, 'tools', 'power', 'power_lib.py')).read())
PREVIEWS = os.environ.get('POWER_NO_PREVIEW') is None
DEF = []
TOP = 0.0


def disc_string(p0, p1, n=14, r=0.14, g='p_insul_g', show=350):
    """A string of cap-and-pin insulator discs from p0 to p1."""
    p0, p1 = Vector(p0), Vector(p1)
    d = p1 - p0
    for i in range(n):
        a, b, c = p0 + d * (i / n), p0 + d * ((i + 0.45) / n), p0 + d * ((i + 1) / n)
        cyl(g, a, b, 0.035, 6, caps=False, r1=r, show=show); cyl(g, b, c, r, 6, caps=False, r1=0.035, show=show)


def tower(kind, ext=0.0, tension=False):
    zone(kind)
    H = 46.0 + ext
    b0 = (4.4 if not tension else 5.2) + ext * 0.09
    # the body's half width by height: a straight taper to the waist under the lowest arm, then a slim shaft
    waist_z, waist_w, top_w = 21.5 + ext, 1.15 if not tension else 1.45, 0.75
    def hw(z):
        if z <= waist_z: return b0 + (waist_w - b0) * z / waist_z
        return waist_w + (top_w - waist_w) * (z - waist_z) / (H - 4.0 - waist_z) if z < H - 4.0 else top_w * max(0.0, (H - z) / 4.0)
    levels = [0.0]
    step = 6.2
    while levels[-1] + step < waist_z - 1.0:
        levels.append(levels[-1] + step); step = max(3.2, step * 0.86)
    levels.append(waist_z)
    arms = [(waist_z + 2.0, 8.0 if not tension else 8.6), (waist_z + 10.0, 10.5 if not tension else 11.0), (waist_z + 18.0, 7.6 if not tension else 8.2)]
    z = waist_z
    while z + 2.7 < H - 4.0:
        z += 2.7 if abs(z + 2.7 - (H - 4.0)) > 1.0 else (H - 4.0 - z)
        levels.append(z)
    if levels[-1] < H - 4.0: levels.append(H - 4.0)
    leg = 0.24 if not tension else 0.3
    c4 = [(-1, -1), (1, -1), (1, 1), (-1, 1)]
    # the four legs (main members), from the feet to the shaft's top; the earth wire peak
    for (sx, sy) in c4:
        for (za, zb) in zip(levels[:-1], levels[1:]):
            beam('p_galv', (sx * hw(za), sy * hw(za), za), (sx * hw(zb), sy * hw(zb), zb), leg if za < waist_z else leg * 0.7, ends=False)
        beam('p_galv', (sx * hw(H - 4.0), sy * hw(H - 4.0), H - 4.0), (0.0, 0.0, H), leg * 0.6, ends=False)
    # the faces' bracing: a cross a panel with a horizontal at every level (K bracing in the tall bottom panels)
    for k, (za, zb) in enumerate(zip(levels[:-1], levels[1:])):
        wa, wb = hw(za), hw(zb)
        big = za < waist_z
        for e in range(4):
            (ax, ay), (bx, by) = c4[e], c4[(e + 1) % 4]
            A0, B0 = (ax * wa, ay * wa, za), (bx * wa, by * wa, za)
            A1, B1 = (ax * wb, ay * wb, zb), (bx * wb, by * wb, zb)
            w = 0.13 if big else 0.09
            if big and zb - za > 4.5:
                M = ((A1[0] + B1[0]) / 2, (A1[1] + B1[1]) / 2, zb)
                beam('p_galv', A0, M, w, ends=False); beam('p_galv', B0, M, w, ends=False)
                # redundant members to the legs' middles (fine)
                for (P0, P1) in ((A0, A1), (B0, B1)):
                    mid = tuple((P0[i] + P1[i]) / 2 for i in range(3)); q = tuple((P0[i] if P0 is A0 else B0[i]) * 0.5 + M[i] * 0.5 for i in range(3))
                    angle_bar('p_galv', mid, q, 0.07, show=260)
            else:
                beam('p_galv', A0, B1, w, ends=False)
                if big or k % 2 == 0: beam('p_galv', B0, A1, w, ends=False)
            beam('p_galv', A1, B1, w, ends=False)
    # plan bracing at the waist (a diaphragm)
    wz = hw(waist_z)
    beam('p_galv', (-wz, -wz, waist_z), (wz, wz, waist_z), 0.08, ends=False, show=400); beam('p_galv', (wz, -wz, waist_z), (-wz, wz, waist_z), 0.08, ends=False, show=400)
    # the cross-arms: a tapering truss either side, the insulators at its tip
    atts = []
    for side in (-1, 1):
        for (az, al) in arms:
            w0 = hw(az); w1 = hw(az + 2.4)
            tip = Vector((side * al, 0.0, az + 0.25))
            for sy in (-1, 1):
                beam('p_galv', (side * w0, sy * w0, az), tip, 0.13, ends=False)               # the lower chords
                beam('p_galv', (side * w1, sy * w1, az + 2.4), tip, 0.1, ends=False)          # the hangers
                n = 4
                for i in range(1, n):
                    f = i / n
                    lo = Vector((side * w0, sy * w0, az)).lerp(tip, f); up = Vector((side * w1, sy * w1, az + 2.4)).lerp(tip, f)
                    angle_bar('p_galv', lo, up, 0.06, show=400)
                    lo2 = Vector((side * w0, sy * w0, az)).lerp(tip, (i - 1) / n)
                    angle_bar('p_galv', lo2, up, 0.06, show=400)
            for i in range(1, 4):
                f = i / 4
                a = Vector((side * w0, -w0, az)).lerp(tip, f); b = Vector((side * w0, w0, az)).lerp(tip, f)
                angle_bar('p_galv', a, b, 0.06, show=400)
                a2 = Vector((side * w0, -w0, az)).lerp(tip, (i - 1) / 4)
                angle_bar('p_galv', a2, b, 0.05, show=260)
            box('p_galv', (tip.x - 0.2, -0.25, tip.z - 0.12), (tip.x + 0.2, 0.25, tip.z + 0.1), bottom=True, show=400)
            if tension:
                L = 3.6
                for sy in (-1, 1):
                    for o in (-0.22, 0.22):
                        disc_string((tip.x + o, sy * 0.3, tip.z - 0.1), (tip.x + o, sy * L, tip.z - 0.35), 13)
                    box('p_galv', (tip.x - 0.3, sy * L - 0.05, tip.z - 0.42), (tip.x + 0.3, sy * L + 0.05, tip.z - 0.28), bottom=True, show=300)
                # the jumper: the conductor's loop under the arm from one span to the next
                prev = None
                for i in range(9):
                    t = i / 8.0
                    p = (tip.x, -L + 2.0 * L * t, tip.z - 0.4 - 2.6 * math.sin(math.pi * t))
                    if prev: beam('p_alu', prev, p, 0.06, show=300, ends=False)
                    prev = p
                atts.append((tip.x, tip.z - 0.35, L))
            else:
                L = 3.9
                disc_string((tip.x, 0.0, tip.z - 0.12), (tip.x, 0.0, tip.z - L), 18)
                # the clamp and the twin conductors' yoke
                beam('p_galv', (tip.x - 0.24, 0.0, tip.z - L - 0.05), (tip.x + 0.24, 0.0, tip.z - L - 0.05), 0.07, show=300)
                for o in (-0.22, 0.22): beam('p_alu', (tip.x + o, -0.7, tip.z - L - 0.1), (tip.x + o, 0.7, tip.z - L - 0.1), 0.07, show=300)
                # grading rings
                for i in range(10):
                    a0, a1 = TAU * i / 10, TAU * (i + 1) / 10
                    beam('p_alu', (tip.x + 0.3 * math.cos(a0), 0.3 * math.sin(a0), tip.z - L + 0.25), (tip.x + 0.3 * math.cos(a1), 0.3 * math.sin(a1), tip.z - L + 0.25), 0.03, show=160, ends=False)
                atts.append((tip.x, tip.z - L - 0.1, 0.0))
    # the feet: a concrete pad a leg (deep: the ground under a tower is seldom level), the stub on it
    feet = []
    for (sx, sy) in c4:
        fx, fy = sx * (b0 + 0.05), sy * (b0 + 0.05)
        box('p_conc', (fx - 0.95, fy - 0.95, -4.5), (fx + 0.95, fy + 0.95, 0.5))
        box('p_conc', (fx - 0.5, fy - 0.5, 0.5), (fx + 0.5, fy + 0.5, 0.85))
        for (bx, by) in ((-0.3, -0.3), (0.3, 0.3), (-0.3, 0.3), (0.3, -0.3)): cyl('p_steel', (fx + bx, fy + by, 0.85), (fx + bx, fy + by, 0.97), 0.04, 6, show=40)
        feet.append((fx, fy, 0.95))
        # the climbing guard: a collar of barbed bars round each leg, three metres up
        z0 = 3.2; w = hw(z0)
        cx, cy = sx * w, sy * w
        for i in range(8):
            a = TAU * i / 8
            beam('p_galv', (cx, cy, z0), (cx + 0.75 * math.cos(a), cy + 0.75 * math.sin(a), z0 + 0.35), 0.035, show=120, ends=False)
            a2 = TAU * (i + 1) / 8
            beam('p_galv', (cx + 0.75 * math.cos(a), cy + 0.75 * math.sin(a), z0 + 0.35), (cx + 0.75 * math.cos(a2), cy + 0.75 * math.sin(a2), z0 + 0.35), 0.025, show=120, ends=False)
            beam('p_galv', (cx + 0.45 * math.cos(a), cy + 0.45 * math.sin(a), z0 + 0.21), (cx + 0.45 * math.cos(a2), cy + 0.45 * math.sin(a2), z0 + 0.21), 0.025, show=120, ends=False)
    # step bolts up one leg; the number plate and the danger plate on the face toward -Y
    for i in range(int((waist_z - 4.0) / 0.4)):
        z = 4.0 + i * 0.4; w = hw(z)
        beam('p_galv', (w, w, z), (w + 0.16 * (1 if i % 2 else 0), w + 0.16 * (0 if i % 2 else 1), z), 0.022, show=60, ends=False)
    w = hw(2.3)
    quad('p_paint_y', (-0.45, -w - 0.06, 1.9), (0.45, -w - 0.06, 1.9), (0.45, -w - 0.06, 2.7), (-0.45, -w - 0.06, 2.7), None, 200)
    quad('p_paint_y', (0.45, -w - 0.03, 1.9), (-0.45, -w - 0.03, 1.9), (-0.45, -w - 0.03, 2.7), (0.45, -w - 0.03, 2.7), None, 200)
    text('p_paint_k', 'DANGER', (0.0, -w - 0.07, 2.42), (1, 0, 0), (0, 0, 1), 0.13, show=60, weight=0.17, out=(0, -1, 0))
    text('p_paint_k', '400000 V', (0.0, -w - 0.07, 2.17), (1, 0, 0), (0, 0, 1), 0.1, show=60, weight=0.17, out=(0, -1, 0))
    quad('p_paint_w', (-0.3, -w - 0.06, 2.85), (0.3, -w - 0.06, 2.85), (0.3, -w - 0.06, 3.2), (-0.3, -w - 0.06, 3.2), None, 200)
    text('p_paint_k', {'sus': 'CV 4', 'tall': 'CV 4T', 'ang': 'CV 4A'}.get(kind, 'CV'), (0.0, -w - 0.07, 2.93), (1, 0, 0), (0, 0, 1), 0.16, show=60, weight=0.17, out=(0, -1, 0))
    beam('p_galv', (-w, -w, 2.3), (w, -w, 2.3), 0.06, show=200, ends=False)
    # an aviation light on the peak of the tall ones
    if ext > 0.0:
        ball('p_lamp_r', (0.0, 0.0, H + 0.25), 0.28, 8, 5)
    cyl('p_galv', (0.0, 0.0, H), (0.0, 0.0, H + 0.1), 0.1, 6, show=300)
    # THE SILHOUETTE: the same outline as a few flat shapes (what is drawn from far)
    zs = [0.0, waist_z, H - 4.0, H]
    for (za, zb) in zip(zs[:-1], zs[1:]):
        wa, wb = hw(za) * 0.55 if za < 1.0 else hw(za) * 0.9, max(hw(zb) * 0.9, 0.08)
        for e in range(4):
            (ax, ay), (bx, by) = c4[e], c4[(e + 1) % 4]
            quad('p_sil', (ax * wa, ay * wa, za), (bx * wa, by * wa, za), (bx * wb, by * wb, zb), (ax * wb, ay * wb, zb))
    for (az, al) in arms:       # the cross-arms: bars with some body (seen from any side), the strings as posts under their tips
        box('p_sil', (-al, -0.45, az + 0.1), (al, 0.45, az + 0.75), bottom=True)
        for side in (-1, 1):
            quad2('p_sil', (side * 0.6, 0.0, az + 0.7), (side * al, 0.0, az + 0.7), (side * al, 0.0, az + 0.75), (side * 0.6, 0.0, az + 2.3))
            if not tension: box('p_sil', (side * al - 0.14, -0.14, az - 3.8), (side * al + 0.14, 0.14, az + 0.1), bottom=True)
    # what the engine has to know
    DEF.append('kind %s %.2f %.2f' % (kind, H, b0 + 1.0))
    for (x, z, dz) in atts: DEF.append('att %.3f %.3f %.3f' % (x, z, dz))
    DEF.append('earth 0.000 %.3f 0.000' % (H + 0.1))
    for (fx, fy, r) in feet: DEF.append('foot %.3f %.3f %.3f' % (fx, -fy, r))
    for (sx, sy) in c4: DEF.append('box %.3f %.3f %.3f %.3f %.3f %.3f' % (sx * b0 - 0.9, -0.5, -sy * b0 - 0.9, sx * b0 + 0.9, 3.0, -sy * b0 + 0.9))
    zb = [3.0, 9.0, 15.0, waist_z, H - 4.0]
    for (za, zc) in zip(zb[:-1], zb[1:]):
        w = max(hw(za), hw(zc)) * 0.92
        DEF.append('box %.3f %.3f %.3f %.3f %.3f %.3f' % (-w, za, -w, w, zc, w))
    for (az, al) in arms: DEF.append('box %.3f %.3f %.3f %.3f %.3f %.3f' % (-al, az - 0.3, -0.6, al, az + 2.4, 0.6))
    DEF.append('box -0.4 %.3f -0.4 0.4 %.3f 0.4' % (H - 4.0, H))


def marker(kind, g):
    zone(kind)
    ball(g, (0.0, 0.0, 0.0), 0.4, 12, 8)
    DEF.append('kind %s 0.8 0.4' % kind)


def sub_fence(a, b, H=2.6):
    (xa, ya), (xb, yb) = a, b
    L = math.hypot(xb - xa, yb - ya); ux, uy = (xb - xa) / L, (yb - ya) / L
    m = max(1, int(round(L / 3.0)))
    P = lambda s, z: (xa + ux * s, ya + uy * s, z)
    for i in range(m + 1):
        x, y, _ = P(L * i / m, 0)
        box('p_galv', (x - 0.04, y - 0.04, 0.0), (x + 0.04, y + 0.04, H + 0.35))
    for h in (0.1, H * 0.5, H): beam('p_galv', P(0, h), P(L, h), 0.04, show=400, ends=False)
    for i in range(int(L / 0.3) + 1):
        s = min(i * 0.3, L)
        quad2('p_wire', P(s - 0.006, 0.1), P(s + 0.006, 0.1), P(s + 0.006, H), P(s - 0.006, H), 120)
    for k in range(int(H / 0.35)):
        h = 0.3 + k * 0.35
        quad2('p_wire', P(0, h), P(L, h), P(L, h + 0.012), P(0, h + 0.012), 160)
    for k in range(3): beam('p_wire', P(0, H + 0.1 + k * 0.1), P(L, H + 0.1 + k * 0.1), 0.014, show=120, ends=False)
    lo = (min(xa, xb) - 0.08, min(ya, yb) - 0.08, 0.0); hi = (max(xa, xb) + 0.08, max(ya, yb) + 0.08, H + 0.4)
    SUBCOL.append((lo, hi))


SUBCOL = []


def sub_post(x, y, h_steel=2.2, h_ins=2.4):
    box('p_galv', (x - 0.12, y - 0.12, 0.0), (x + 0.12, y + 0.12, h_steel)); box('p_conc', (x - 0.4, y - 0.4, 0.0), (x + 0.4, y + 0.4, 0.25))
    prof = []
    for i in range(5):
        prof += [(0.08, h_steel + h_ins * i / 5), (0.19, h_steel + h_ins * (i + 0.55) / 5)]
    prof.append((0.08, h_steel + h_ins))
    lathe('p_insul', x, y, prof, 6, show=300)
    return h_steel + h_ins


def sub_wire(a, b, sag=0.2):
    a, b = Vector(a), Vector(b); prev = a
    for i in range(1, 5):
        t = i / 4
        p = a + (b - a) * t - Vector((0, 0, sag * 4.0 * t * (1.0 - t)))
        beam('p_alu', prev, p, 0.04, show=300, ends=False); prev = p


def sub_gantry(y, h=10.0, half=10.0):
    for sx in (-half, 0.0, half):
        for (ox, oy) in ((-0.5, -0.3), (0.5, -0.3), (0.5, 0.3), (-0.5, 0.3)):
            beam('p_galv', (sx + ox, y + oy, 0.0), (sx + ox * 0.5, y + oy, h + 0.8), 0.09, ends=False)
        for k in range(5):
            za, zb = h * k / 5, h * (k + 1) / 5
            s = 1 if k % 2 else -1
            for oy in (-0.3, 0.3): beam('p_galv', (sx - 0.5 * s * (1 - 0.5 * k / 5), y + oy, za), (sx + 0.5 * s * (1 - 0.5 * (k + 1) / 5), y + oy, zb), 0.05, ends=False, show=500)
        box('p_conc', (sx - 0.8, y - 0.6, 0.0), (sx + 0.8, y + 0.6, 0.3))
        cyl('p_galv', (sx, y, h + 0.8), (sx, y, h + 3.6), 0.04, 6, show=400)
        SUBCOL.append(((sx - 0.6, y - 0.4, 0.0), (sx + 0.6, y + 0.4, h + 0.8)))
    for (ox, oz) in ((-0.3, 0.0), (0.3, 0.0), (-0.3, 0.8), (0.3, 0.8)):
        beam('p_galv', (-half, y + ox, h + oz), (half, y + ox, h + oz), 0.08, ends=False)
    n = int(2 * half / 1.2)
    for i in range(n):
        xa, xb = -half + 2 * half * i / n, -half + 2 * half * (i + 1) / n
        for ox in (-0.3, 0.3): beam('p_galv', (xa, y + ox, h + (0.0 if i % 2 else 0.8)), (xb, y + ox, h + (0.8 if i % 2 else 0.0)), 0.045, ends=False, show=400)


def substation():
    """A line's end: a fenced gravel yard 34 m (X) by 30 m (Y) on a concrete raft, a gantry at each end (a: +Y,
    b: -Y), the busbar between, breakers, two transformers that step down to the local cables, a control kiosk."""
    zone('sub')
    X, Y = 17.0, 15.0
    box('p_conc', (-X - 0.6, -Y - 0.6, -6.0), (X + 0.6, Y + 0.6, 0.0))
    quad('p_gravel_d', (-X, -Y, 0.02), (X, -Y, 0.02), (X, Y, 0.02), (-X, Y, 0.02))
    for (a, b) in (((-X, -Y), (X, -Y)), ((X, -Y), (X, Y)), ((X, Y), (-X + 5.0, Y)), ((-X, Y), (-X, -Y))): sub_fence(a, b)
    # the gate (shut), a sign
    for xx in (-X, -X + 5.0): box('p_steel', (xx - 0.08, Y - 0.08, 0.0), (xx + 0.08, Y + 0.08, 2.9))
    for i in range(18): beam('p_paint_k', (-X + 0.15 + i * 0.28, Y, 0.15), (-X + 0.15 + i * 0.28, Y, 2.5), 0.03, show=120, ends=False)
    for h in (0.15, 1.3, 2.5): beam('p_paint_k', (-X + 0.1, Y, h), (-X + 4.9, Y, h), 0.06, show=300)
    SUBCOL.append(((-X, Y - 0.08, 0.0), (-X + 5.0, Y + 0.08, 2.6)))
    quad('p_paint_y', (-X + 6.0, Y + 0.06, 1.2), (-X + 7.0, Y + 0.06, 1.2), (-X + 7.0, Y + 0.06, 2.4), (-X + 6.0, Y + 0.06, 2.4), None, 200) if False else None
    for (sx_, sy_, fc) in ((-X + 8.5, Y, (0, 1)), (0.0, -Y, (0, -1)), (X, 0.0, (1, 0)), (-X, 0.0, (-1, 0))):
        r = (-fc[1], fc[0], 0.0); o = Vector((sx_ + fc[0] * 0.07, sy_ + fc[1] * 0.07, 1.7)); R, U = Vector(r), Vector((0, 0, 1))
        quad('p_paint_y', o - R * 0.4 - U * 0.5, o + R * 0.4 - U * 0.5, o + R * 0.4 + U * 0.5, o - R * 0.4 + U * 0.5, None, 160)
        text('p_paint_k', 'DANGER', o + U * 0.22 + Vector((fc[0], fc[1], 0)) * 0.004, r, (0, 0, 1), 0.12, show=60, weight=0.17, out=(fc[0], fc[1], 0))
        text('p_paint_k', 'HIGH', o - U * 0.02 + Vector((fc[0], fc[1], 0)) * 0.004, r, (0, 0, 1), 0.12, show=60, weight=0.17, out=(fc[0], fc[1], 0))
        text('p_paint_k', 'VOLTAGE', o - U * 0.26 + Vector((fc[0], fc[1], 0)) * 0.004, r, (0, 0, 1), 0.1, show=60, weight=0.17, out=(fc[0], fc[1], 0))
    for gy in (9.0, -9.0): sub_gantry(gy)
    # phases: three a circuit, the two circuits either side of the middle
    xs = (-7.5, -5.0, -2.5, 2.5, 5.0, 7.5)
    for gy, sgn in ((9.0, -1), (-9.0, 1)):
        for x in xs:
            disc_string((x, gy, 10.0), (x, gy, 7.9), 9, 0.12)
            t = sub_post(x, gy + sgn * 3.5)
            sub_wire((x, gy, 7.9), (x, gy + sgn * 3.5, t), 0.3)
            # a breaker between the gantry and the busbar
            tb = sub_post(x, gy + sgn * 6.0, 2.0, 2.2)
            box('p_paint_g', (x - 0.28, gy + sgn * 6.0 - 0.28, tb), (x + 0.28, gy + sgn * 6.0 + 0.28, tb + 0.5), bottom=True)
            sub_wire((x, gy + sgn * 3.5, t), (x, gy + sgn * 6.0, tb + 0.5), 0.1)
            sub_wire((x, gy + sgn * 6.0, tb + 0.5), (x, 0.0 + (-sgn) * 0.0, 5.3), 0.15)
    for k, zz in enumerate((5.3,)):
        for x in xs:
            pass
    for sgn in (-1, 1):                                        # the busbar: three tubes across, on posts
        for k in range(3):
            y = (k - 1) * 1.1
            if sgn < 0: continue
            cyl('p_alu', (-9.5, y, 5.3 - 0.0), (9.5, y, 5.3), 0.07, 8)
            for x in (-9.3, 0.0, 9.3): sub_post(x, y, 2.6, 2.6)
    # two transformers at the east side with their radiators; cable boxes; a control kiosk at the west; a light mast
    for ty in (-5.5, 5.5):
        x = 13.0
        box('p_paint_g', (x - 1.4, ty - 2.2, 0.45), (x + 1.4, ty + 2.2, 3.4), bottom=True); box('p_conc', (x - 2.2, ty - 3.2, 0.0), (x + 2.2, ty + 3.2, 0.45))
        for k in range(9):
            for s in (-1, 1): box('p_paint_g', (x - 1.2 + k * 0.3 - 0.03, ty + s * 2.25 - 0.55 * (s < 0), 0.8), (x - 1.2 + k * 0.3 + 0.03, ty + s * 2.25 + 0.55 * (s > 0), 3.1), bottom=True, show=500)
        cyl('p_paint_g', (x + 0.3, ty - 1.9, 4.1), (x + 0.3, ty + 1.9, 4.1), 0.4, 10)
        for k in (-1, 0, 1):
            b0v = Vector((x - 0.8, ty + k * 1.2, 3.4)); b1v = b0v + Vector((-0.5, 0, 1.6))
            d = b1v - b0v
            for i in range(5):
                pa, pb, pc = b0v + d * (i / 5), b0v + d * ((i + 0.5) / 5), b0v + d * ((i + 1) / 5)
                cyl('p_insul', pa, pb, 0.08, 6, caps=False, r1=0.18, show=300); cyl('p_insul', pb, pc, 0.18, 6, caps=False, r1=0.08, show=300)
            sub_wire(tuple(b1v), (9.3, (k) * 1.1, 5.3), 0.25)
        SUBCOL.append(((x - 2.2, ty - 3.2, 0.0), (x + 2.2, ty + 3.2, 4.5)))
    box('p_cabin', (-15.0, -4.0, 0.3), (-11.0, 2.0, 3.0)); box('p_roof', (-15.2, -4.2, 3.0), (-10.8, 2.2, 3.15), bottom=True); box('p_conc', (-15.2, -4.2, 0.0), (-10.8, 2.2, 0.3))
    quad('p_paint_g', (-10.98, -1.6, 0.3), (-10.98, -0.6, 0.3), (-10.98, -0.6, 2.4), (-10.98, -1.6, 2.4))
    SUBCOL.append(((-15.0, -4.0, 0.0), (-11.0, 2.0, 3.0)))
    cyl('p_galv', (-14.0, 11.0, 0.0), (-14.0, 11.0, 9.0), 0.12, 8, r1=0.07); box('p_lamp_w', (-14.2, 10.5, 8.9), (-13.8, 10.9, 9.0), bottom=True)
    SUBCOL.append(((-14.15, 10.85, 0.0), (-13.85, 11.15, 9.0)))
    # the silhouette for the far view: the gantries and the yard as boxes
    quad('p_sil', (-X, -Y, 0.3), (X, -Y, 0.3), (X, Y, 0.3), (-X, Y, 0.3))
    for gy in (9.0, -9.0): quad2('p_sil', (-10.0, gy, 0.0), (10.0, gy, 0.0), (10.0, gy, 10.8), (-10.0, gy, 10.8))
    DEF.append('kind sub 13.0 %.2f' % X)
    for (lo, hi) in SUBCOL: DEF.append('box %.3f %.3f %.3f %.3f %.3f %.3f' % (lo[0], lo[2], -hi[1], hi[0], hi[2], -lo[1]))
    DEF.append('box %.3f -6.0 %.3f %.3f 0.02 %.3f' % (-X - 0.6, -Y - 0.6, X + 0.6, Y + 0.6))
    DEF.append('light -14.0 9.0 -10.7')
    for (nm, gy) in (('sub_a', 9.0), ('sub_b', -9.0)):
        DEF.append('kind %s 13.0 %.2f' % (nm, X))
        DEF.append('at %.3f' % (-gy))
        for x in xs: DEF.append('att %.3f 10.000 0.000' % x)
        DEF.append('earth 0.000 13.600 0.000')


tower('sus')
tower('tall', 12.0)
tower('ang', 0.0, True)
marker('ball_r', 'p_ball_r'); marker('ball_w', 'p_ball_w')
substation()
tris = write_mesh(os.path.join(OUT, 'pylons.mesh'))
with open(os.path.join(OUT, 'pylons.def'), 'w') as f:
    f.write('# the power lines\' kinds (tools/power/make_pylons.py): heights, where the conductors are fixed, feet, solid boxes - game space, from the kind\'s origin\n')
    f.write('\n'.join(DEF) + '\n')
kinds = {}
for g, v in G.items(): kinds[g.split('.')[0]] = kinds.get(g.split('.')[0], 0) + len(v) // 3
print('PYLONS', tris, 'triangles', kinds, {g: len(v) // 3 for g, v in G.items() if 'p_sil' in g})

PREVIEW = {'p_galv': (0.62, 0.63, 0.64), 'p_conc': (0.62, 0.61, 0.58), 'p_steel': (0.38, 0.39, 0.41), 'p_insul_g': (0.45, 0.55, 0.55), 'p_insul': (0.36, 0.2, 0.14), 'p_alu': (0.78, 0.79, 0.8),
           'p_paint_y': (0.9, 0.7, 0.05), 'p_paint_k': (0.03, 0.03, 0.03), 'p_paint_w': (0.86, 0.86, 0.84), 'p_paint_g': (0.36, 0.42, 0.4), 'p_lamp_r': (1, 0.1, 0.05), 'p_lamp_w': (1, 1, 0.9),
           'p_ball_r': (0.9, 0.2, 0.05), 'p_ball_w': (0.9, 0.9, 0.9), 'p_wire': (0.5, 0.5, 0.5), 'p_gravel_d': (0.44, 0.43, 0.41), 'p_cabin': (0.84, 0.84, 0.8), 'p_roof': (0.18, 0.19, 0.21)}
if PREVIEWS:
    try:
        only = lambda k, sil=False: {g: v for g, v in G.items() if g.startswith(k + '.') and (('p_sil' in g) == sil)}
        preview(os.path.join(OUT, 'preview_pylon_'), [('sus', (38.0, -52.0, 20.0), (0.0, 0.0, 25.0), 26.0), ('arm', (16.0, -10.0, 33.0), (7.0, 0.0, 30.0), 30.0), ('foot', (9.0, -11.0, 2.2), (2.0, -3.0, 2.2), 24.0)], PREVIEW, only('sus'))
        for o in list(bpy.data.objects):
            if o.type == 'MESH': bpy.data.objects.remove(o)
        preview(os.path.join(OUT, 'preview_pylon_'), [('ang', (38.0, -52.0, 20.0), (0.0, 0.0, 25.0), 26.0)], PREVIEW, only('ang'))
        for o in list(bpy.data.objects):
            if o.type == 'MESH': bpy.data.objects.remove(o)
        preview(os.path.join(OUT, 'preview_pylon_'), [('sub', (30.0, 34.0, 16.0), (0.0, 0.0, 3.0), 26.0)], PREVIEW, only('sub'))
    except Exception as e:
        import traceback; traceback.print_exc()
