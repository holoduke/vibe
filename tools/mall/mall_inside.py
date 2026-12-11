# KESTREL COURT INSIDE (2026-12-10, agent mall2) - read by make_mall.py into its own namespace (exec), so it uses that
# script's frame (X, Y, Z up; the front toward -Y), its levels, sets and writers (tri, box, collide, light_in, rec ...).
#
# THE PUBLIC SPACE, designed: a skylit GALLERIA (the concourse, 88 m) under a glass barrel vault on white steel ribs, a
# double-height ATRIUM (the entrance hall) under a glass lantern and a coffered ceiling, with a water feature and a
# steel sculpture in the middle; the floor polished BLACK GRANITE in 1.2 m tiles (texture slot kTexMall: a mirror of
# the shop fronts and the lamps); bronze-clad piers with a slot of light between the shops, oak slats over the shop
# fronts, linear cove light along the vault's springing, downlights in rhythm, accent light on every fascia; benches,
# planters, a directory, hanging signs.
# THE SHOPS, real rooms you walk into, each with its own floor, ceiling lights, fixtures, a cash desk with a till and
# a clerk's place, goods on shelves (the products are instanced by the game from pkg:mall/mall.shelf - see
# shop_goods.cpp - the fixtures are modelled here): shoes, books, sport, optician, toys, stationery, home, electronics,
# surf fashion, a pharmacy; the anchors: a SUPERMARKET (aisles of gondolas, wall fridges, produce, checkouts,
# trolleys) and a DEPARTMENT STORE (rails, mannequins, folded tables, fitting rooms, a beauty hall); the FOOD COURT
# (three counters with menu boards, display cases, kitchens behind, tables and chairs) and the CAFE in the atrium.
# Props are templates of tools/mall/mall_geo.py (bevelled boxes, lathes, tubes) placed many times.
import sys as _sys, os as _os
_sys.path.insert(0, _os.path.dirname(_os.path.abspath(__file__)) if '__file__' in globals() else _os.path.join(ROOT, 'tools', 'mall'))
import mall_geo as GE
import mall_atlas as MA
import mall_brand as MB
from mall_geo import Mesh, rbox, lathe, tube, ellip, torus, placed

SHELF = []                                  # mall.shelf lines (the game's frame)
VX = 42.0                                   # the vault runs from -VX to VX ...
VY0, VY1 = 31.0, 39.0                       # ... between these; it springs at VZ
VZ = 8.3
LX0, LX1, LY0, LY1 = -5.0, 5.0, 13.0, 28.0  # the atrium's lantern
HALL_C = 7.6                                # the atrium's ceiling
SLAT_RUN, SLAT_NEAR = 2.2, 2.0              # the atrium's oak slats as geometry: stretches of this many metres of ONE wall, drawn within this (atrium(); beyond: slat_panel)
SH_C = SHOP_H                               # a shop's ceiling (its front's head)
FEAT = (0.0, 23.0)                          # the water feature in the atrium


# ------------------------------------------------------------------ writers
def put(g, m):
    """A mall_geo mesh into group g of the current set (its uv as made: metres, or the atlas' 0..1)."""
    if skip(): return
    for i in range(0, len(m.c), 3):
        (a, na, ta), (b, nb, tb), (c, nc, tc) = m.c[i], m.c[i + 1], m.c[i + 2]
        tri(g, a, b, c, (na, nb, nc), (ta, tb, tc))


def put_at(g, m, x, y, z=0.0, yaw=0.0, s=1.0):
    put(g, placed(m, (x, y, z), yaw, s))


def gpt(x, y, z): return (x, z, -y)                       # the script's frame -> the game's (make_mall.py gp: unturned since 2026-12-11)
def gdir(dx, dy): return (dx, -dy)


def shelf(kind, a, b, face, depth, height):
    """A shelf's front edge a -> b (script frame, z = its top), facing (dx, dy) (script)."""
    if LOD: return
    A, B = gpt(*a), gpt(*b); o = gdir(*face)
    l = math.hypot(o[0], o[1]); o = (o[0] / l, o[1] / l)
    SHELF.append('shelf %s %.3f %.3f %.3f %.3f %.3f %.3f %.4f %.4f %.3f %.3f' % (kind, A[0], A[1], A[2], B[0], B[1], B[2], o[0], o[1], depth, height))


def node(nm, x, y): rec(NAV, 'node %s %.3f %.3f %.3f' % (nm, x, FL, -y))
def link(a, b): rec(NAV, 'link %s %s' % (a, b))
def spot(kind, x, y, ax, ay, az=1.2):
    """A place to stand at (x, y), looking at (ax, ay, az)."""
    rec(NAV, 'spot %s %.3f %.3f %.3f %.4f %.3f %.3f %.3f' % (kind, x, FL, -y, gyaw(ax - x, ay - y), ax, az, -ay))


def atlas_quad(g, a, b, c, d, rect):
    """A picture: a b c d counter-clockwise seen from its front, a its lower left."""
    if skip(): return
    uv = [MA.uv(rect, 0, 1), MA.uv(rect, 1, 1), MA.uv(rect, 1, 0), MA.uv(rect, 0, 0)]
    tri(g, a, b, c, None, (uv[0], uv[1], uv[2])); tri(g, a, c, d, None, (uv[0], uv[2], uv[3]))


def picture_face(g, cx, cy, z0, w, h, face, rect, out=0.0):
    """A picture w x h, its lower middle at (cx, cy, z0), looking `face` ('S' -y, 'N' +y, 'E' +x, 'W' -x)."""
    if face == 'S': atlas_quad(g, (cx - w / 2, cy - out, z0), (cx + w / 2, cy - out, z0), (cx + w / 2, cy - out, z0 + h), (cx - w / 2, cy - out, z0 + h), rect)
    elif face == 'N': atlas_quad(g, (cx + w / 2, cy + out, z0), (cx - w / 2, cy + out, z0), (cx - w / 2, cy + out, z0 + h), (cx + w / 2, cy + out, z0 + h), rect)
    elif face == 'E': atlas_quad(g, (cx + out, cy - w / 2, z0), (cx + out, cy + w / 2, z0), (cx + out, cy + w / 2, z0 + h), (cx + out, cy - w / 2, z0 + h), rect)
    else: atlas_quad(g, (cx - out, cy + w / 2, z0), (cx - out, cy - w / 2, z0), (cx - out, cy - w / 2, z0 + h), (cx - out, cy + w / 2, z0 + h), rect)


FACE_N = {'S': (0.0, -1.0), 'N': (0.0, 1.0), 'E': (1.0, 0.0), 'W': (-1.0, 0.0)}


def brand_quad(g, c, n, w, h, rect):
    """A picture of the BRAND ATLAS (tools/mall/mall_brand.py; material `brand` / `brand_d`, texture slot kTexMall + 2):
    w x h, its lower middle at c, looking along the horizontal unit n (the script's x, y). Seen from its front, its right is
    (-ny, nx) - the picture is never mirrored, whichever way it looks (2026-12-10, agent "brand")."""
    if skip(): return
    nx, ny = n
    rx, ry = -ny, nx
    cx, cy, cz = c
    a = (cx - rx * w / 2, cy - ry * w / 2, cz); b = (cx + rx * w / 2, cy + ry * w / 2, cz)
    d = (a[0], a[1], cz + h); e = (b[0], b[1], cz + h)
    uv = [MB.uv(rect, 0, 1), MB.uv(rect, 1, 1), MB.uv(rect, 1, 0), MB.uv(rect, 0, 0)]
    tri(g, a, b, e, None, (uv[0], uv[1], uv[2])); tri(g, a, e, d, None, (uv[0], uv[2], uv[3]))


def brand_face(g, cx, cy, z0, h, face, rect, out=0.0, w=None):
    """A brand picture h tall (w: its own aspect if not given), its lower middle at (cx, cy, z0), looking `face`."""
    nx, ny = FACE_N[face]
    brand_quad(g, (cx + nx * out, cy + ny * out, z0), (nx, ny), h * MB.aspect(rect) if w is None else w, h, rect)


FACE_YAW = {'S': -math.pi / 2, 'N': math.pi / 2, 'E': 0.0, 'W': math.pi}   # a template made facing +x, turned to look that way
FACE_D = {'S': (0, -1), 'N': (0, 1), 'E': (1, 0), 'W': (-1, 0)}


# ------------------------------------------------------------------ templates (made once, placed many times)
def T(fn):
    cache = {}
    def get(*a):
        if a not in cache: cache[a] = fn(*a)
        return cache[a]
    return get


@T
def t_chair_frame():
    """A cafe chair's frame (black steel tube): four legs, a seat ring, two back posts. Faces +x."""
    m = Mesh()
    for (x, y) in ((-0.2, -0.2), (0.2, -0.2), (-0.2, 0.2), (0.2, 0.2)):
        tube(m, [(x * 1.08, y * 1.08, 0.0), (x, y, 0.44)], 0.011, 6, caps=True)
    tube(m, [(-0.2, -0.2, 0.44), (0.2, -0.2, 0.44), (0.2, 0.2, 0.44), (-0.2, 0.2, 0.44)], 0.01, 6, closed=True)
    for y in (-0.17, 0.17): tube(m, [(-0.2, y, 0.44), (-0.23, y, 0.62), (-0.25, y, 0.86)], 0.01, 6, caps=True)
    return m


@T
def t_chair_wood():
    m = Mesh()
    rbox(m, (-0.22, -0.22, 0.44), (0.22, 0.22, 0.475), 0.012, 2)
    back = Mesh(); rbox(back, (-0.015, -0.2, 0.0), (0.015, 0.2, 0.22), 0.01, 2)
    for (p, n, t) in back.c:     # (curved: bent round a 0.5 m radius, leaned back)
        a = p[1] / 0.5
        x, y = -0.5 + (0.5 + p[0]) * math.cos(a), (0.5 + p[0]) * math.sin(a)
        x -= -0.5 + 0.5
        m.c.append(((x - 0.255 - 0.06 * p[2] / 0.22, y, 0.64 + p[2]), n, t))
    return m


@T
def t_table_round(r=0.42, h=0.74):
    base, top = Mesh(), Mesh()
    lathe(base, [(0.0, 0.0), (0.24, 0.0), (0.25, 0.012), (0.2, 0.03), (0.05, 0.05), (0.035, 0.07), (0.035, h - 0.05), (0.07, h - 0.03), (0.0, h - 0.03)], 20)
    lathe(top, [(0.0, h - 0.03), (r - 0.01, h - 0.03), (r, h - 0.02), (r, h - 0.005), (r - 0.008, h), (0.0, h)], 32)
    return base, top


@T
def t_bench(length=2.4):
    """A concourse bench: oak slats on two bronze frames. Along x."""
    top, legs = Mesh(), Mesh()
    for k in range(5):
        y = -0.21 + k * 0.105
        rbox(top, (-length / 2, y - 0.045, 0.40), (length / 2, y + 0.045, 0.445), 0.01, 2)
    for sx in (-length / 2 + 0.25, length / 2 - 0.25):
        rbox(legs, (sx - 0.03, -0.25, 0.0), (sx + 0.03, 0.25, 0.04), 0.01, 1)
        rbox(legs, (sx - 0.03, -0.22, 0.04), (sx + 0.03, -0.16, 0.40), 0.008, 1); rbox(legs, (sx - 0.03, 0.16, 0.04), (sx + 0.03, 0.22, 0.40), 0.008, 1)
        rbox(legs, (sx - 0.03, -0.25, 0.36), (sx + 0.03, 0.25, 0.40), 0.008, 1)
    return top, legs


@T
def t_rail(length=1.8, h=1.62):
    """A clothes rail (chrome): two uprights on flat feet, the bar."""
    m = Mesh()
    for sx in (-length / 2, length / 2):
        tube(m, [(sx, 0, 0.02), (sx, 0, h)], 0.016, 8, caps=True)
        rbox(m, (sx - 0.03, -0.28, 0.0), (sx + 0.03, 0.28, 0.025), 0.008, 1)
    tube(m, [(-length / 2 - 0.05, 0, h), (length / 2 + 0.05, 0, h)], 0.013, 8, caps=True)
    return m


@T
def t_mannequin(pose=0):
    """A display figure (matte white): a turned torso, hips, thighs to the knee... Facing +x (its front)."""
    body, cloth, stand = Mesh(), Mesh(), Mesh()
    # the torso, squashed front to back (sy) - its section an oval; turned to face +x after
    prof = [(0.155, 0.95), (0.17, 1.02), (0.145, 1.12), (0.15, 1.22), (0.175, 1.32), (0.18, 1.40), (0.16, 1.46), (0.07, 1.50), (0.055, 1.56), (0.05, 1.62)]
    lathe(body, prof, 18, sy=0.62)
    ellip(body, (0, 0, 1.73), 0.085, 0.095, 0.115, 16, 10)
    for sx in (-1, 1):                                  # arms, slightly away from the body
        a0 = (0.0, sx * 0.205, 1.44)
        el = (0.02, sx * 0.25, 1.17) if pose == 0 else (0.08, sx * 0.24, 1.2)
        wr = (0.06, sx * 0.26, 0.92) if pose == 0 else (0.16, sx * 0.17, 1.02)
        tube(body, [a0, el], 0.04, 10, caps=True); tube(body, [el, wr], 0.032, 10, caps=True)
        ellip(body, (wr[0] + 0.02, wr[1], wr[2] - 0.06), 0.025, 0.015, 0.06, 8, 5)
        tube(body, [(0.0, sx * 0.09, 0.95), (0.01, sx * 0.1, 0.52), (0.0, sx * 0.1, 0.08)], 0.058, 12, caps=True)
        ellip(body, (0.05, sx * 0.1, 0.04), 0.1, 0.04, 0.035, 10, 5)
    # what it wears: a top and trousers, a little outside the body
    lathe(cloth, [(0.0, 0.92), (0.172, 0.93), (0.182, 1.02), (0.158, 1.12), (0.162, 1.22), (0.186, 1.32), (0.19, 1.41), (0.17, 1.46), (0.09, 1.49), (0.0, 1.5)], 18, sy=0.64)
    for sx in (-1, 1):
        tube(cloth, [(0.0, sx * 0.09, 0.97), (0.01, sx * 0.1, 0.52), (0.0, sx * 0.1, 0.14)], 0.068, 12, caps=True)
        tube(cloth, [(0.0, sx * 0.205, 1.44), ((0.02 if pose == 0 else 0.08), sx * 0.25, 1.2)], 0.048, 10, caps=True)
    # the stand: a glass-like disc and a rod to the calf
    lathe(stand, [(0.0, 0.0), (0.2, 0.0), (0.2, 0.015), (0.0, 0.015)], 24)
    tube(stand, [(0.0, 0.0, 0.015), (0.0, 0.0, 0.3)], 0.008, 6)
    return body, cloth, stand


@T
def t_gondola(length, h=1.8, double=True, levels=5):
    """A shop's shelving run along x: plinth, back panel, shelves (white steel). Returns (steel, shelf lines' tops)."""
    m = Mesh()
    d = 0.5
    ys = (-1, 1) if double else (-1,)
    rbox(m, (-length / 2, -0.03, 0.0), (length / 2, 0.03, h), 0.01, 1)
    tops = []
    for sy in ys:
        rbox(m, (-length / 2, sy * 0.03, 0.0), (length / 2, sy * (d - 0.02), 0.12), 0.01, 1)
        for k in range(1, levels):
            z = 0.12 + k * (h - 0.25) / levels
            rbox(m, (-length / 2, sy * 0.03, z - 0.025), (length / 2, sy * (d - 0.03), z), 0.006, 1)
            rbox(m, (-length / 2, sy * (d - 0.035), z - 0.045), (length / 2, sy * (d - 0.015), z + 0.01), 0.004, 1)        # (the ticket strip)
        for k in range(int(length / 1.0) + 1):
            x = -length / 2 + k * length / int(length / 1.0)
            rbox(m, (x - 0.02, sy * 0.03, 0.12), (x + 0.02, sy * 0.06, h), 0.006, 1)
    for k in range(0, levels):
        z = 0.12 + k * (h - 0.25) / levels
        tops.append(z)
    return m, tops, d


@T
def t_fridge_bay():
    """A wall fridge, one bay 1.25 m along x, its doors facing -y: frame, five glass shelves, a lit canopy."""
    frame, glass, lit, shelves = Mesh(), Mesh(), Mesh(), Mesh()
    rbox(frame, (-0.625, 0.0, 0.0), (0.625, 0.75, 0.15), 0.01, 1)
    rbox(frame, (-0.625, 0.0, 2.05), (0.625, 0.75, 2.3), 0.02, 2)
    for sx in (-0.625, 0.625): rbox(frame, (sx - 0.025, 0.0, 0.15), (sx + 0.025, 0.75, 2.05), 0.006, 1)
    rbox(frame, (-0.6, 0.72, 0.15), (0.6, 0.75, 2.05), 0.004, 1)
    rbox(frame, (-0.02, -0.01, 0.15), (0.02, 0.03, 2.05), 0.006, 1)
    for sx in (-0.31, 0.31):                    # door handles
        tube(frame, [(sx + 0.24 * (1 if sx < 0 else -1), -0.04, 0.8), (sx + 0.24 * (1 if sx < 0 else -1), -0.04, 1.5)], 0.012, 6, caps=True)
    GE.picture(glass, (-0.6, -0.005, 0.15), (0.6, -0.005, 0.15), (0.6, -0.005, 2.05), (-0.6, -0.005, 2.05), [None] * 4)
    rbox(lit, (-0.6, 0.05, 2.0), (0.6, 0.12, 2.04), 0.005, 1)
    for k in range(5):
        z = 0.3 + k * 0.36
        rbox(shelves, (-0.6, 0.05, z - 0.012), (0.6, 0.7, z), 0.003, 1)
    return frame, glass, lit, shelves


@T
def t_checkout():
    """A supermarket checkout along x (the customer walks +x): the belt, the till's desk, the bagging well."""
    body, belt, top, kit = Mesh(), Mesh(), Mesh(), Mesh()
    rbox(body, (-1.6, -0.45, 0.0), (1.4, 0.0, 0.86), 0.02, 2)              # the counter, its belt side
    rbox(body, (0.4, 0.0, 0.0), (1.4, 0.75, 0.78), 0.02, 2)                 # the cashier's desk
    rbox(belt, (-1.55, -0.42, 0.86), (0.35, -0.03, 0.9), 0.015, 2)
    rbox(top, (0.35, -0.45, 0.86), (1.4, 0.0, 0.9), 0.008, 1)
    rbox(top, (1.4, -0.5, 0.0), (2.3, 0.0, 0.8), 0.02, 2)                   # the bagging shelf
    rbox(kit, (0.55, 0.15, 0.78), (0.95, 0.45, 0.82), 0.008, 1)             # the scanner plate
    tube(kit, [(1.05, 0.3, 0.78), (1.05, 0.3, 1.12)], 0.02, 8, caps=True)
    rbox(kit, (0.88, 0.1, 1.08), (1.22, 0.14, 1.33), 0.01, 2)               # the screen's back
    rbox(kit, (-0.3, -0.48, 0.92), (-0.28, -0.03, 0.98), 0.004, 1)
    tube(kit, [(0.2, -0.25, 0.9), (0.2, -0.25, 1.2)], 0.012, 6, caps=True); rbox(kit, (0.12, -0.32, 1.2), (0.28, -0.18, 1.32), 0.008, 1)   # card reader on a post
    for k in range(2): tube(kit, [(-1.6 + k * 0.01, -0.5, 1.05), (-1.6 + k * 0.01, -0.5, 1.9)], 0.02, 8, caps=True)
    return body, belt, top, kit


@T
def t_trolley():
    """A wire trolley (chrome), its handle toward -x."""
    m = Mesh()
    L, W0, W1, z0, z1 = 0.85, 0.27, 0.22, 0.42, 0.95
    for sy in (-1, 1):
        tube(m, [(-0.45, sy * 0.25, 0.05), (0.45, sy * 0.2, 0.05)], 0.012, 5, caps=True)
        tube(m, [(-0.42, sy * 0.25, 0.05), (-0.45, sy * 0.27, z1 + 0.1)], 0.012, 5, caps=True)
        tube(m, [(0.42, sy * 0.2, 0.05), (0.42, sy * W1, z0)], 0.01, 5, caps=True)
    tube(m, [(-0.47, -0.28, z1 + 0.1), (-0.47, 0.28, z1 + 0.1)], 0.016, 8, caps=True)
    for k in range(9):                        # the basket's sides: wires
        t = k / 8.0
        x = -0.4 + t * L
        w = W0 + (W1 - W0) * t
        tube(m, [(x, -w, z0), (x, -w, z1), (x, w, z1), (x, w, z0)], 0.004, 4)
    for z in (z0, (z0 + z1) / 2, z1):
        tube(m, [(-0.4, -W0, z), (0.45, -W1, z), (0.45, W1, z), (-0.4, W0, z)], 0.005, 4, closed=True)
    for k in range(5): tube(m, [(-0.4, -W0 + k * 2 * W0 / 4, z0), (0.45, -W1 + k * 2 * W1 / 4, z0)], 0.004, 4)
    for (x, y) in ((-0.42, -0.25), (-0.42, 0.25), (0.42, -0.2), (0.42, 0.2)):
        GE.torus(m, (x, y, 0.05), 0.04, 0.012, 10, 5, 'xz')
    return m


@T
def t_counter(w=2.2, d=0.7):
    """A shop's cash desk (oak top over a veneer body, a bronze kick), along x, the customer side -y."""
    body, top, kick = Mesh(), Mesh(), Mesh()
    rbox(body, (-w / 2, -d / 2, 0.08), (w / 2, d / 2, 0.98), 0.02, 2)
    rbox(top, (-w / 2 - 0.03, -d / 2 - 0.04, 0.98), (w / 2 + 0.03, d / 2 + 0.02, 1.03), 0.012, 2)
    rbox(kick, (-w / 2 + 0.04, -d / 2 + 0.04, 0.0), (w / 2 - 0.04, d / 2 - 0.04, 0.08), 0.005, 1)
    return body, top, kick


@T
def t_till():
    """A till: a screen on a stand, a card reader, a receipt printer. The screen looks -y (the clerk's side +y)."""
    dark, screen = Mesh(), Mesh()
    rbox(dark, (-0.1, -0.08, 0.0), (0.1, 0.08, 0.02), 0.006, 1)
    tube(dark, [(0.0, 0.0, 0.02), (0.0, 0.02, 0.22)], 0.015, 8, caps=True)
    rbox(dark, (-0.19, 0.0, 0.2), (0.19, 0.03, 0.46), 0.01, 2)
    rbox(dark, (0.25, -0.1, 0.0), (0.33, -0.02, 0.05), 0.008, 1); rbox(dark, (0.26, -0.09, 0.05), (0.32, -0.03, 0.15), 0.008, 2)
    rbox(dark, (-0.38, -0.08, 0.0), (-0.24, 0.08, 0.12), 0.012, 2)
    GE.picture(screen, (0.175, 0.032, 0.215), (-0.175, 0.032, 0.215), (-0.175, 0.032, 0.445), (0.175, 0.032, 0.445), [MA.uv(MA.DEVICE[5], 0, 1), MA.uv(MA.DEVICE[5], 1, 1), MA.uv(MA.DEVICE[5], 1, 0), MA.uv(MA.DEVICE[5], 0, 0)])
    return dark, screen


@T
def t_downlight(r=0.09):
    rim, lit = Mesh(), Mesh()
    lathe(rim, [(r + 0.025, 0.0), (r + 0.025, -0.008), (r, -0.008), (r, 0.0)], 16)
    lathe(lit, [(0.0, -0.002), (r, -0.002)], 16)
    for c in lit.c: pass
    lit.c = [(p, (0.0, 0.0, -1.0), t) for (p, n, t) in lit.c]
    # (the disc made facing up: turned over)
    flip = Mesh()
    for i in range(0, len(lit.c), 3): flip.c += [lit.c[i], lit.c[i + 2], lit.c[i + 1]]
    return rim, flip


@T
def t_pendant(r=0.22, drop=1.2):
    """A pendant lamp: cable, a bronze dome shade, a glowing diffuser under it. Hangs from z = 0."""
    shade, lit, cable = Mesh(), Mesh(), Mesh()
    tube(cable, [(0, 0, 0), (0, 0, -drop)], 0.004, 4)
    lathe(shade, [(r, -drop - 0.22), (r * 0.98, -drop - 0.17), (r * 0.82, -drop - 0.08), (r * 0.45, -drop - 0.01), (0.03, -drop)], 24)
    inside = Mesh(); lathe(inside, [(0.03, -drop - 0.005), (r * 0.44, -drop - 0.015), (r * 0.8, -drop - 0.085), (r * 0.96, -drop - 0.21)], 24)
    for i in range(0, len(inside.c), 3): lit.c += [inside.c[i], inside.c[i + 2], inside.c[i + 1]]       # (seen from below: its inside)
    return shade, lit, cable


@T
def t_track_spot():
    """A track spot: a can on a yoke, aimed down and out (-y)."""
    can, lit = Mesh(), Mesh()
    tube(can, [(0, 0, 0), (0, 0, -0.08)], 0.008, 6)
    lathe(can, [(0.0, -0.08), (0.04, -0.08), (0.045, -0.1), (0.045, -0.2), (0.0, -0.2)], 12)
    lathe(lit, [(0.0, -0.201), (0.04, -0.201)], 12)
    lit.c = [((p[0], p[1] - 0.02 * (p[2] + 0.2), p[2]), (0, -0.2, -0.98), t) for (p, n, t) in lit.c]
    flip = Mesh()
    for i in range(0, len(lit.c), 3): flip.c += [lit.c[i], lit.c[i + 2], lit.c[i + 1]]
    return can, flip


@T
def t_planter(w=1.6, d=1.0, h=0.55):
    """A concourse planter: a black granite box with a bronze rim, earth in it (the garden rule plants it)."""
    box_, rim, soil = Mesh(), Mesh(), Mesh()
    rbox(box_, (-w / 2, -d / 2, 0.0), (w / 2, d / 2, h - 0.03), 0.02, 2)
    rbox(rim, (-w / 2 - 0.01, -d / 2 - 0.01, h - 0.04), (w / 2 + 0.01, d / 2 + 0.01, h), 0.008, 1, faces='z')
    GE.picture(soil, (-w / 2 + 0.05, -d / 2 + 0.05, h - 0.06), (w / 2 - 0.05, -d / 2 + 0.05, h - 0.06), (w / 2 - 0.05, d / 2 - 0.05, h - 0.06), (-w / 2 + 0.05, d / 2 - 0.05, h - 0.06), [None] * 4)
    return box_, rim, soil


@T
def t_bookcase(w=1.0, h=2.2, d=0.38, n=6):
    """A bookcase bay along x, its open side -y: oak sides, top, back, shelves. Returns (oak, back, shelf tops)."""
    oak, back = Mesh(), Mesh()
    for sx in (-w / 2, w / 2 - 0.025): rbox(oak, (sx, -d, 0.0), (sx + 0.025, 0.0, h), 0.004, 1)
    rbox(oak, (-w / 2, -d, h - 0.03), (w / 2, 0.0, h), 0.004, 1); rbox(oak, (-w / 2, -d, 0.0), (w / 2, 0.0, 0.1), 0.004, 1)
    rbox(back, (-w / 2, -0.012, 0.1), (w / 2, 0.0, h - 0.03), 0.002, 1)
    tops = []
    for k in range(n):
        z = 0.1 + k * (h - 0.13) / n
        if k > 0: rbox(oak, (-w / 2 + 0.025, -d, z - 0.022), (w / 2 - 0.025, -0.012, z), 0.003, 1)
        tops.append(z)
    return oak, back, tops


@T
def t_table_rect(w=1.6, d=0.9, h=0.75, legs=0.06):
    top, leg = Mesh(), Mesh()
    rbox(top, (-w / 2, -d / 2, h - 0.04), (w / 2, d / 2, h), 0.01, 2)
    for sx in (-1, 1):
        for sy in (-1, 1):
            rbox(leg, (sx * (w / 2 - 0.08) - legs / 2, sy * (d / 2 - 0.08) - legs / 2, 0.0), (sx * (w / 2 - 0.08) + legs / 2, sy * (d / 2 - 0.08) + legs / 2, h - 0.04), 0.01, 1)
    return top, leg


@T
def t_espresso():
    """An espresso machine (two groups) and a grinder, facing -y (the customer). On a counter at z = 0."""
    steel, black, lit = Mesh(), Mesh(), Mesh()
    rbox(steel, (-0.4, -0.3, 0.0), (0.4, 0.25, 0.45), 0.03, 3)
    rbox(steel, (-0.42, -0.32, 0.45), (0.42, 0.27, 0.48), 0.01, 2)
    tube(steel, [(-0.38, -0.3, 0.5), (0.38, -0.3, 0.5)], 0.008, 6); tube(steel, [(-0.38, 0.22, 0.5), (0.38, 0.22, 0.5)], 0.008, 6)
    rbox(steel, (-0.38, -0.36, 0.03), (0.38, -0.2, 0.06), 0.008, 1)                      # the drip tray
    for sx in (-0.18, 0.18):
        GE.cyl(steel, (sx, -0.31, 0.3), (sx, -0.31, 0.22), 0.045, 16)
        GE.cyl(steel, (sx, -0.31, 0.22), (sx, -0.31, 0.19), 0.04, 16)
        tube(black, [(sx, -0.31, 0.205), (sx, -0.52, 0.215)], 0.013, 8, caps=True)        # the portafilter's handle
    for sx in (-0.34, 0.34): tube(steel, [(sx, -0.25, 0.38), (sx * 1.05, -0.36, 0.36), (sx * 1.05, -0.36, 0.12)], 0.006, 6, caps=True)
    for k in range(4): GE.picture(lit, (-0.12 + k * 0.07, -0.302, 0.4), (-0.07 + k * 0.07, -0.302, 0.4), (-0.07 + k * 0.07, -0.302, 0.43), (-0.12 + k * 0.07, -0.302, 0.43), [None] * 4)
    # the grinder beside it
    lathe(black, [(0.0, 0.0), (0.1, 0.0), (0.1, 0.3), (0.06, 0.34), (0.06, 0.36), (0.0, 0.36)], 16, c=(0.62, 0.0, 0.0))
    lathe(steel, [(0.04, 0.36), (0.1, 0.48), (0.11, 0.56), (0.0, 0.56)], 16, c=(0.62, 0.0, 0.0))
    return steel, black, lit


@T
def t_case_curved(w=1.6):
    """A food display case: a veneer base, a curved glass front, two glass shelves, lit inside. Along x, customer -y."""
    base, glass, shelf_, lit = Mesh(), Mesh(), Mesh(), Mesh()
    rbox(base, (-w / 2, -0.35, 0.0), (w / 2, 0.35, 0.9), 0.015, 2)
    rbox(base, (-w / 2, -0.35, 0.9), (w / 2, 0.35, 0.93), 0.008, 1)
    for sx in (-w / 2, w / 2 - 0.02): rbox(base, (sx, -0.35, 0.93), (sx + 0.02, 0.35, 1.32), 0.004, 1)
    pts = [(-0.33 + 0.28 * (1 - math.cos(a)), 0.93 + 0.39 * math.sin(a)) for a in [k * math.pi / 2 / 6 for k in range(7)]]
    for i in range(6):
        (y0, z0), (y1, z1) = pts[i], pts[i + 1]
        quad2_m(glass, (-w / 2 + 0.02, y0, z0), (w / 2 - 0.02, y0, z0), (w / 2 - 0.02, y1, z1), (-w / 2 + 0.02, y1, z1))
    quad2_m(glass, (-w / 2 + 0.02, -0.05, 1.32), (w / 2 - 0.02, -0.05, 1.32), (w / 2 - 0.02, 0.33, 1.32), (-w / 2 + 0.02, 0.33, 1.32))
    rbox(shelf_, (-w / 2 + 0.03, -0.2, 1.1), (w / 2 - 0.03, 0.3, 1.11), 0.003, 1)
    rbox(lit, (-w / 2 + 0.03, 0.0, 1.305), (w / 2 - 0.03, 0.06, 1.315), 0.003, 1)
    return base, glass, shelf_, lit


def quad2_m(m, a, b, c, d):
    m.quad(a, b, c, d); m.quad(d, c, b, a)


@T
def t_pastry(kind):
    m = Mesh()
    if kind == 0: ellip(m, (0, 0, 0.025), 0.06, 0.035, 0.03, 12, 6)                               # a croissant-ish roll
    elif kind == 1: lathe(m, [(0.0, 0.0), (0.09, 0.0), (0.09, 0.07), (0.085, 0.08), (0.0, 0.082)], 20)    # a round cake
    elif kind == 2: torus(m, (0, 0, 0.02), 0.04, 0.02, 14, 7)                                     # a ring
    else: lathe(m, [(0.0, 0.0), (0.035, 0.0), (0.04, 0.04), (0.03, 0.06), (0.0, 0.07)], 12)       # a muffin
    return m


@T
def t_sofa(w=2.0):
    """A sofa facing -y: base, seat cushions, back cushions, arms (fabric), little legs (walnut)."""
    fab, legs = Mesh(), Mesh()
    rbox(fab, (-w / 2, -0.45, 0.12), (w / 2, 0.45, 0.4), 0.05, 3)
    for k in range(2):
        x0 = -w / 2 + 0.16 + k * (w - 0.32) / 2
        rbox(fab, (x0 + 0.01, -0.44, 0.4), (x0 + (w - 0.32) / 2 - 0.01, 0.25, 0.53), 0.06, 3)
        rbox(fab, (x0 + 0.01, 0.15, 0.4), (x0 + (w - 0.32) / 2 - 0.01, 0.43, 0.9), 0.07, 3)
    for sx in (-1, 1): rbox(fab, (sx * w / 2 - (0.16 if sx > 0 else 0), -0.45, 0.12), (sx * w / 2 + (0.16 if sx < 0 else 0), 0.45, 0.68), 0.06, 3)
    for sx in (-1, 1):
        for sy in (-1, 1): GE.cyl(legs, (sx * (w / 2 - 0.08), sy * 0.38, 0.0), (sx * (w / 2 - 0.08), sy * 0.38, 0.12), 0.022, 8, True, 0.03)
    return fab, legs


@T
def t_armchair():
    fab, legs = Mesh(), Mesh()
    rbox(fab, (-0.42, -0.42, 0.18), (0.42, 0.42, 0.42), 0.05, 3)
    rbox(fab, (-0.3, -0.4, 0.42), (0.3, 0.2, 0.53), 0.06, 3)
    rbox(fab, (-0.42, 0.18, 0.18), (0.42, 0.42, 0.95), 0.07, 3)
    for sx in (-1, 1): rbox(fab, (sx * 0.42 - (0.12 if sx > 0 else 0), -0.42, 0.18), (sx * 0.42 + (0.12 if sx < 0 else 0), 0.42, 0.66), 0.05, 3)
    for sx in (-1, 1):
        for sy in (-1, 1): GE.cyl(legs, (sx * 0.35, sy * 0.35, 0.0), (sx * 0.36, sy * 0.36, 0.18), 0.02, 8, True, 0.026)
    return fab, legs


@T
def t_vase(k):
    m = Mesh()
    profs = [[(0.0, 0.0), (0.06, 0.0), (0.09, 0.08), (0.08, 0.2), (0.04, 0.28), (0.045, 0.32), (0.0, 0.32)],
             [(0.0, 0.0), (0.08, 0.0), (0.1, 0.03), (0.1, 0.12), (0.07, 0.14), (0.0, 0.14)],
             [(0.0, 0.0), (0.04, 0.0), (0.05, 0.1), (0.03, 0.35), (0.035, 0.38), (0.0, 0.38)]]
    lathe(m, profs[k % 3], 20)
    return m


@T
def t_floor_lamp():
    pole, shade = Mesh(), Mesh()
    lathe(pole, [(0.0, 0.0), (0.16, 0.0), (0.16, 0.02), (0.02, 0.03), (0.012, 0.03), (0.012, 1.45), (0.0, 1.45)], 16)
    lathe(shade, [(0.2, 1.35), (0.15, 1.6), (0.0, 1.6)], 20)
    inside = Mesh(); lathe(inside, [(0.15, 1.6), (0.2, 1.35)], 20)
    return pole, shade, inside


@T
def t_tv(w=1.4):
    frame, screen = Mesh(), Mesh()
    h = w * 9 / 16
    rbox(frame, (-w / 2 - 0.015, 0.0, 0.0), (w / 2 + 0.015, 0.05, h + 0.03), 0.008, 2)
    return frame, h


@T
def t_surfboard(L, W):
    m = Mesh()
    ellip(m, (0, 0, 0), L / 2, W / 2, 0.035, 24, 6)
    return m


@T
def t_curtain(w, h):
    """A fitting room's curtain: a gathered drape along x (folds in y), hanging from z = h."""
    m = Mesh()
    n = int(w / 0.06)
    pts = [(-w / 2 + w * i / n, 0.04 * math.sin(i * math.pi / 1.5)) for i in range(n + 1)]
    for i in range(n):
        (x0, y0), (x1, y1) = pts[i], pts[i + 1]
        m.quad((x0, y0, 0.12), (x1, y1, 0.12), (x1, y1, h), (x0, y0, h))
        m.quad((x0, y0, h), (x1, y1, h), (x1, y1, 0.12), (x0, y0, 0.12))
    return m


@T
def t_teddy_big():
    m = Mesh()
    for (c, r) in (((0, 0, 0.35), (0.3, 0.26, 0.35)), ((0, 0, 0.85), (0.22, 0.2, 0.2)), ((-0.16, 0, 1.03), (0.07, 0.04, 0.07)), ((0.16, 0, 1.03), (0.07, 0.04, 0.07)),
                   ((-0.3, -0.06, 0.45), (0.09, 0.09, 0.2)), ((0.3, -0.06, 0.45), (0.09, 0.09, 0.2)), ((-0.16, -0.2, 0.1), (0.11, 0.17, 0.1)), ((0.16, -0.2, 0.1), (0.11, 0.17, 0.1)),
                   ((0, -0.2, 0.8), (0.08, 0.06, 0.06))):
        ellip(m, c, r[0], r[1], r[2], 18, 9)
    return m


@T
def t_basin():
    """The atrium's pool: a black granite ring wall with a bronze lip, a dark floor, the water's face."""
    wall, lip, floor_, water = Mesh(), Mesh(), Mesh(), Mesh()
    R = 2.4
    lathe(wall, [(R, 0.0), (R, 0.42)], 64)
    inner = Mesh(); lathe(inner, [(R - 0.2, 0.1), (R - 0.2, 0.42)], 64)
    for i in range(0, len(inner.c), 3): wall.c += [inner.c[i], inner.c[i + 2], inner.c[i + 1]]
    lathe(lip, [(R - 0.22, 0.42), (R - 0.2, 0.45), (R + 0.02, 0.45), (R + 0.03, 0.43)], 64)
    lathe(floor_, [(0.0, 0.1), (R - 0.2, 0.1)], 64)
    floor_.c = [(p, (0.0, 0.0, 1.0), t) for (p, n, t) in floor_.c]
    fl = Mesh()
    for i in range(0, len(floor_.c), 3): fl.c += [floor_.c[i], floor_.c[i + 2], floor_.c[i + 1]]
    lathe(water, [(0.0, 0.36), (R - 0.2, 0.36)], 64)
    wt = Mesh()
    for i in range(0, len(water.c), 3): wt.c += [water.c[i], water.c[i + 2], water.c[i + 1]]
    return wall, lip, fl, wt


@T
def t_sculpture():
    """'Updraft': two brushed steel ribbons climbing round each other - a kestrel's rise - and a polished sphere."""
    steel, chrome = Mesh(), Mesh()
    for ph in (0.0, math.pi):
        pts = []
        for i in range(121):
            t = i / 120.0
            a = ph + t * 3.2 * math.pi
            r = 0.55 * (1 - t) + 0.12
            pts.append((r * math.cos(a), r * math.sin(a), 0.4 + t * 4.3))
        tube(steel, pts, 0.055, 10, caps=True)
    lathe(steel, [(0.0, 0.36), (0.22, 0.36), (0.2, 0.5), (0.08, 0.55), (0.0, 0.55)], 24)
    ellip(chrome, (0.0, 0.0, 4.95), 0.24, 0.24, 0.24, 28, 14)
    return steel, chrome


@T
def t_ring_bench():
    """A ring of oak benches round the pool on bronze feet: four arcs."""
    oak, feet = Mesh(), Mesh()
    for q in range(4):
        a0, a1 = q * math.pi / 2 + 0.18, (q + 1) * math.pi / 2 - 0.18
        n = 14
        for i in range(n):
            b0, b1 = a0 + (a1 - a0) * i / n, a0 + (a1 - a0) * (i + 1) / n
            for (r0, r1) in ((2.62, 3.12),):
                for (z, up) in ((0.45, True), (0.40, False)):
                    p = [(r0 * math.cos(b0), r0 * math.sin(b0), z), (r1 * math.cos(b0), r1 * math.sin(b0), z), (r1 * math.cos(b1), r1 * math.sin(b1), z), (r0 * math.cos(b1), r0 * math.sin(b1), z)]
                    if up: oak.quad(p[0], p[1], p[2], p[3])
                    else: oak.quad(p[3], p[2], p[1], p[0])
                for (r, sg) in ((r1, 1), (r0, -1)):
                    p = [(r * math.cos(b0), r * math.sin(b0), 0.40), (r * math.cos(b1), r * math.sin(b1), 0.40), (r * math.cos(b1), r * math.sin(b1), 0.45), (r * math.cos(b0), r * math.sin(b0), 0.45)]
                    if sg > 0: oak.quad(p[0], p[1], p[2], p[3])
                    else: oak.quad(p[3], p[2], p[1], p[0])
        for b in (a0 + 0.12, (a0 + a1) / 2, a1 - 0.12):
            c, s = math.cos(b), math.sin(b)
            rbox(feet, (2.75 * c - 0.05, 2.75 * s - 0.05, 0.0), (2.75 * c + 0.05, 2.75 * s + 0.05, 0.4), 0.01, 1)
    return oak, feet


# ------------------------------------------------------------------ placing templates
def chair_at(z, x, y, face_dx, face_dy, seat=True):
    yaw = math.atan2(face_dy, face_dx)
    # (the template faces +x already: turned by yaw it faces the way its sitter does - until 2026-12-10 it was turned half round
    #  more, every chair's back toward its table and the sitter's legs through it: "legs merge with the chair", agent "guns3")
    put_at('steel_b@60', t_chair_frame(), x, y, FL, yaw)
    put_at('oak@60', t_chair_wood(), x, y, FL, yaw)
    collide((x - 0.24, y - 0.24, 0), (x + 0.24, y + 0.24, FL + 0.48))
    if seat: rec(NAV, 'seat chair %.3f %.3f %.3f %.4f' % (x, FL + 0.475, -y, gyaw(face_dx, face_dy)))


def table_round_at(x, y, top='marble@70', r=0.42):
    b, t = t_table_round(r)
    put_at('steel_b@70', b, x, y, FL); put_at(top, t, x, y, FL)
    collide((x - 0.3, y - 0.3, 0), (x + 0.3, y + 0.3, FL + 0.74))


def downlight(x, y, z, r=0.09):
    rim, lit = t_downlight(r)
    put_at('steel_w@60', rim, x, y, z); put_at('lamp_in@90', lit, x, y, z)


def pendant(x, y, z, r=0.22, drop=1.2):
    shade, lit, cable = t_pendant(r, drop)
    put_at('bronze@70', shade, x, y, z); put_at('lamp_in@90', lit, x, y, z); put_at('black@30', cable, x, y, z)


def track(x0, x1, y, z, n, aim=1):
    """A ceiling track along x with n spots aimed toward `aim` (+1: +y, -1: -y)."""
    box('lampcan@60', (x0, y - 0.02, z - 0.04), (x1, y + 0.02, z), bottom=True)
    can, lit = t_track_spot()
    for k in range(n):
        x = x0 + (x1 - x0) * (k + 0.5) / n
        put_at('lampcan@40', can, x, y, z - 0.04, 0.0 if aim < 0 else math.pi)
        put_at('lamp_spot@60', lit, x, y, z - 0.04, 0.0 if aim < 0 else math.pi)


def counter_at(zone, x, y, face, w=2.2, d=0.7, till=True):
    """A cash desk at (x, y): the customer on side `face`; a till on it; the clerk's place behind it."""
    body, top, kick = t_counter(w, d)
    yaw = FACE_YAW[face] + math.pi / 2
    put_at('veneer@70', body, x, y, FL, yaw); put_at('oak@70', top, x, y, FL, yaw); put_at('bronze@60', kick, x, y, FL, yaw)
    hw = w / 2 + 0.05
    fd = FACE_D[face]
    if abs(fd[0]) > 0: collide((x - d / 2, y - hw, 0), (x + d / 2, y + hw, FL + 1.03))
    else: collide((x - hw, y - d / 2, 0), (x + hw, y + d / 2, FL + 1.03))
    if till:
        dark, screen = t_till()
        put_at('black@40', dark, x + fd[1] * 0.4 * 0, y, FL + 1.03, yaw)
        put_at('screen_lit@40', screen, x, y, FL + 1.03, yaw)
    # the clerk behind it, the customer's place before it
    bx, by = x - fd[0] * (d / 2 + 0.45), y - fd[1] * (d / 2 + 0.45)
    spot('clerk', bx, by, x, y, 1.05)
    qx, qy = x + fd[0] * (d / 2 + 0.55), y + fd[1] * (d / 2 + 0.55)
    spot('queue', qx + fd[1] * 0.3, qy + fd[0] * 0.3, x, y, 1.1)


def poster_at(g, cx, cy, z0, w, face, k, frame=True):
    rect = MA.POSTER[k]
    h = w * 1.5
    picture_face(g, cx, cy, z0, w, h, face, rect, 0.012)
    if frame:
        fd = FACE_D[face]
        if abs(fd[0]) > 0: box('black@40', (cx - 0.01 * fd[0] - 0.005, cy - w / 2 - 0.02, z0 - 0.02), (cx + 0.01 * fd[0] + 0.005, cy + w / 2 + 0.02, z0 + h + 0.02))
        else: box('black@40', (cx - w / 2 - 0.02, cy - 0.01, z0 - 0.02), (cx + w / 2 + 0.02, cy + 0.01, z0 + h + 0.02))


def mannequin_at(x, y, face_yaw, cloth='fab_a', pose=0, plinth=0.0):
    body, cl, stand = t_mannequin(pose)
    z = FL + plinth
    put_at('manq@50', body, x, y, z, face_yaw); put_at(cloth + '@50', cl, x, y, z, face_yaw); put_at('chrome@40', stand, x, y, z, face_yaw)
    collide((x - 0.25, y - 0.25, 0), (x + 0.25, y + 0.25, z + 1.8))


def rail_at(x, y, yaw, length=1.8, kind='rail', h=1.62):
    put_at('chrome@50', t_rail(length, h), x, y, FL, yaw)
    c, s = math.cos(yaw), math.sin(yaw)
    a = (x - c * (length / 2 - 0.05), y - s * (length / 2 - 0.05), FL + h)
    b = (x + c * (length / 2 - 0.05), y + s * (length / 2 - 0.05), FL + h)
    shelf(kind, a, b, (-s, c), 0.5, h - 0.05)
    hx, hy = abs(c) * length / 2 + abs(s) * 0.3, abs(s) * length / 2 + abs(c) * 0.3
    collide((x - hx, y - hy, 0), (x + hx, y + hy, FL + h))


def bookcase_run(x0, x1, y, face, kind='books', h=2.2, d=0.38, n=6, wood='oak'):
    """Bays of bookcase along x at the wall y, open toward `face` ('N' +y or 'S' -y)."""
    bays = max(1, int(round((x1 - x0) / 1.0)))
    w = (x1 - x0) / bays
    oak, back, tops = t_bookcase(w, h, d, n)
    yaw = 0.0 if face == 'S' else math.pi
    sg = 1 if face == 'N' else -1
    for k in range(bays):
        cx = x0 + (k + 0.5) * w
        put_at(wood + '@60', oak, cx, y, FL, yaw); put_at('wall_w@60', back, cx, y, FL, yaw)
        for zt in tops:
            shelf(kind, (cx - w / 2 + 0.04, y + sg * (d - 0.01), FL + zt), (cx + w / 2 - 0.04, y + sg * (d - 0.01), FL + zt), (0, sg), d - 0.04, (h - 0.13) / n - 0.03)
    collide((x0, min(y, y + sg * d), 0), (x1, max(y, y + sg * d), FL + h))


def bookcase_run_y(y0, y1, x, face, kind='books', h=2.2, d=0.38, n=6, wood='oak'):
    """The same along y at the wall x, open toward `face` ('E' +x or 'W' -x)."""
    bays = max(1, int(round((y1 - y0) / 1.0)))
    w = (y1 - y0) / bays
    oak, back, tops = t_bookcase(w, h, d, n)
    yaw = math.pi / 2 if face == 'W' else -math.pi / 2
    sg = 1 if face == 'E' else -1
    for k in range(bays):
        cy = y0 + (k + 0.5) * w
        put_at(wood + '@60', oak, x, cy, FL, yaw); put_at('wall_w@60', back, x, cy, FL, yaw)
        for zt in tops:
            shelf(kind, (x + sg * (d - 0.01), cy - w / 2 + 0.04, FL + zt), (x + sg * (d - 0.01), cy + w / 2 - 0.04, FL + zt), (sg, 0), d - 0.04, (h - 0.13) / n - 0.03)
    collide((min(x, x + sg * d), y0, 0), (max(x, x + sg * d), y1, FL + h))


def gondola_at(x, y, length, kind_a, kind_b=None, h=1.8, levels=5, yaw_x=True):
    """A double gondola along x (yaw_x) or y centred at (x, y); side a faces -y (or -x), side b +y (+x)."""
    m, tops, d = t_gondola(length, h, kind_b is not None, levels)
    put_at('steel_w@60', m, x, y, FL, 0.0 if yaw_x else math.pi / 2)
    for (kind, sg) in ((kind_a, -1), (kind_b, 1)):
        if kind is None: continue
        for k, zt in enumerate(tops):
            clear = (tops[k + 1] - zt - 0.03) if k + 1 < len(tops) else 0.45
            if yaw_x: shelf(kind, (x - length / 2 + 0.03, y + sg * (d - 0.03), FL + zt + 0.0), (x + length / 2 - 0.03, y + sg * (d - 0.03), FL + zt), (0, sg), d - 0.06, clear)
            else: shelf(kind, (x + sg * (d - 0.03), y - length / 2 + 0.03, FL + zt), (x + sg * (d - 0.03), y + length / 2 - 0.03, FL + zt), (sg, 0), d - 0.06, clear)
    if yaw_x: collide((x - length / 2, y - d, 0), (x + length / 2, y + d, FL + h))
    else: collide((x - d, y - length / 2, 0), (x + d, y + length / 2, FL + h))


def table_display(x, y, w, d, kind, h=0.8, top='oak', legs='steel_b', rows=None):
    tp, lg = t_table_rect(w, d, h)
    put_at(top + '@60', tp, x, y, FL); put_at(legs + '@60', lg, x, y, FL)
    collide((x - w / 2, y - d / 2, 0), (x + w / 2, y + d / 2, FL + h))
    if kind:
        for sy in (-1, 1):
            shelf(kind, (x - w / 2 + 0.05, y + sy * (d / 2 - 0.02), FL + h), (x + w / 2 - 0.05, y + sy * (d / 2 - 0.02), FL + h), (0, sy), d / 2 - 0.04, 0.5)


def tv_wall(cx, y, face, cols=3, rows=2, w=1.3, z0=1.3):
    frame, h = t_tv(w)
    for i in range(cols):
        for j in range(rows):
            x = cx + (i - (cols - 1) / 2) * (w + 0.12)
            z = z0 + j * (h + 0.14)
            put_at('black@50', frame, x, y, FL + z, math.pi if face == 'N' else 0.0)
            sg = 1 if face == 'N' else -1
            picture_face('atlas_lit@60', x, y + sg * 0.052 if face == 'N' else y - 0.002, FL + z + 0.015, w, h, face, MA.SCREEN[(i + j * 2) % 4], 0.0)


def light_grid(x0, y0, x1, y1, z, dx=2.4, dy=2.4, r=0.08):
    nx, ny = max(1, int((x1 - x0) / dx)), max(1, int((y1 - y0) / dy))
    for i in range(nx):
        for j in range(ny):
            downlight(x0 + (i + 0.5) * (x1 - x0) / nx, y0 + (j + 0.5) * (y1 - y0) / ny, z, r)


def panel_light(x0, y0, x1, y1, z):
    box('steel_w@60', (x0 - 0.03, y0 - 0.03, z - 0.02), (x1 + 0.03, y1 + 0.03, z), bottom=True, top=False)
    fD('lamp_in@90', x0, y0, x1, y1, z - 0.021)


# ------------------------------------------------------------------ the shell inside: floors, ceilings, the galleria, the atrium
def granite_floor():
    fU('granite', -CX, CY0, CX, CY1, FL); fU('granite', -HALL, BY0, HALL, CY0, FL); fU('granite', -9, BY0 - 6.0, 9, BY0, FL + 0.004)
    rec(PAD, BX0, BY0 - 6.0, BX1, BY1, FL)


def skylights_outside():
    """The barrel vault over the galleria and the atrium's hipped lantern: glass on white steel (near), lit glass (mid)."""
    n = 12
    arc = [(35.0 - 4.0 * math.cos(math.pi * k / n), VZ + 2.0 * math.sin(math.pi * k / n)) for k in range(n + 1)]
    with upto(1):
        # the curbs the vault springs from (their outer faces over the roof)
        fS('clad', -VX, VX, H, VZ, VY0 - 0.25); fN('clad', -VX, VX, H, VZ, VY1 + 0.25)
        fU('coping', -VX - 0.25, VY0 - 0.25, VX + 0.25, VY0, VZ); fU('coping', -VX - 0.25, VY1, VX + 0.25, VY1 + 0.25, VZ)
        fW('clad', VY0 - 0.25, VY1 + 0.25, H, VZ, -VX - 0.25); fE('clad', VY0 - 0.25, VY1 + 0.25, H, VZ, VX + 0.25)
        fU('coping', -VX - 0.25, VY0, -VX, VY1, VZ); fU('coping', VX, VY0, VX + 0.25, VY1, VZ)
        fS('clad', LX0 - 0.25, LX1 + 0.25, H, 8.5, LY0 - 0.25); fN('clad', LX0 - 0.25, LX1 + 0.25, H, 8.5, LY1 + 0.25)
        fW('clad', LY0 - 0.25, LY1 + 0.25, H, 8.5, LX0 - 0.25); fE('clad', LY0 - 0.25, LY1 + 0.25, H, 8.5, LX1 + 0.25)
    for k in range(n):
        (y0, z0), (y1, z1) = arc[k], arc[k + 1]
        with upto(0): quad2('glass_r', (-VX, y0, z0), (VX, y0, z0), (VX, y1, z1), (-VX, y1, z1))
    with only(1):
        for k in range(0, n, 3):
            (y0, z0), (y1, z1) = arc[k], arc[k + 3]
            quad('win_lit', (-VX, y0, z0), (VX, y0, z0), (VX, y1, z1), (-VX, y1, z1))
        quad('win_lit', (LX0, LY0, 8.5), (LX1, LY0, 8.5), (LX1, LY1, 8.5), (LX0, LY1, 8.5))
    # the vault's end lunettes (glass) and its ribs, purlins
    for (x, f) in ((-VX, 'W'), (VX, 'E')):
        for k in range(n):
            (y0, z0), (y1, z1) = arc[k], arc[k + 1]
            with upto(0): tri('glass_r', (x, 35.0, VZ), (x, y0, z0), (x, y1, z1)) if f == 'E' else tri('glass_r', (x, 35.0, VZ), (x, y1, z1), (x, y0, z0))
            with upto(0): tri('glass_r', (x, 35.0, VZ), (x, y1, z1), (x, y0, z0)) if f == 'E' else tri('glass_r', (x, 35.0, VZ), (x, y0, z0), (x, y1, z1))
    if LOD == 0:
        rib = Mesh(); tube(rib, [(0.0, y, z) for (y, z) in arc], 0.075, 8, caps=True)
        rib_x = [-VX + k * 4.0 for k in range(int(2 * VX / 4.0) + 1)]
        for x in rib_x: put_at('steel_w@200', rib, x, 0.0, 0.0)
        for k in range(1, n, 2):
            y, z = arc[k]
            pl = Mesh(); tube(pl, [(-VX, y, z - 0.03), (VX, y, z - 0.03)], 0.028, 6)
            put('steel_w@120', pl)
        # tie rods across the vault's springing, every other rib: the arch's thrust taken - and a line in the light
        for x in rib_x[::2]:
            t = Mesh(); tube(t, [(x, VY0, VZ + 0.05), (x, VY1, VZ + 0.05)], 0.012, 6)
            put('steel_w@80', t)
    # THE LANTERN over the atrium: a hipped glass roof from the curb at 8.5 to a ridge at 11.0
    ridge = (18.0, 23.0); RZ = 11.0
    faces = [((LX0, LY0, 8.5), (LX1, LY0, 8.5), (0.0, ridge[0], RZ)),
             ((LX1, LY1, 8.5), (LX0, LY1, 8.5), (0.0, ridge[1], RZ))]
    with upto(0):
        for f in faces: tri('glass_r', *f); tri('glass_r', f[0], f[2], f[1])
        for (a, b, c, d) in (((LX1, LY0, 8.5), (LX1, LY1, 8.5), (0.0, ridge[1], RZ), (0.0, ridge[0], RZ)),
                             ((LX0, LY1, 8.5), (LX0, LY0, 8.5), (0.0, ridge[0], RZ), (0.0, ridge[1], RZ))):
            quad2('glass_r', a, b, c, d)
    if LOD == 0:
        fr = Mesh()
        for (a, b) in (((LX0, LY0, 8.5), (0.0, ridge[0], RZ)), ((LX1, LY0, 8.5), (0.0, ridge[0], RZ)), ((LX0, LY1, 8.5), (0.0, ridge[1], RZ)), ((LX1, LY1, 8.5), (0.0, ridge[1], RZ)), ((0.0, ridge[0], RZ), (0.0, ridge[1], RZ))):
            tube(fr, [a, b], 0.07, 8, caps=True)
        for k in range(1, 6):
            y = LY0 + k * (LY1 - LY0) / 6
            for sx in (-1, 1):
                t = (y - LY0) / (LY1 - LY0)
                yr = ridge[0] + (ridge[1] - ridge[0]) * min(max((y - ridge[0]) / (ridge[1] - ridge[0]), 0), 1)
                zr = RZ if ridge[0] <= y <= ridge[1] else 8.5 + (RZ - 8.5) * (1 - abs(y - (ridge[0] if y < ridge[0] else ridge[1])) / (ridge[0] - LY0))
                tube(fr, [(sx * LX1, y, 8.5), (0.0, y, zr)], 0.035, 6, caps=True)
        put('steel_w@200', fr)
    rec(SH, -VX, VY0, VX, VY1, VZ + 2.0); rec(SH, LX0, LY0, LX1, LY1, RZ)


def slat_panel(g, face, w, c0, pitch, n, z0, z1):
    """OAK SLATS AS A PICTURE (2026-12-10, agent "mallfix"): a flat panel showing n slats whose middles stand at
    c0 + i * pitch along the wall (x for a wall facing 'N' / 'S', y for 'E' / 'W'), from z0 to z1, on the plane w.
    The picture is the atlas' SLATS cell (make_mall_tex.py slats(): 16 slats across, 2.4 m up, both ways periodic and
    painted on beyond the cell), so a quad of up to 16 slats and 2.4 m takes a piece of it and the next one goes on
    where it ended - no seam. Mip-mapped as any texture: far off or at a grazing angle the wall goes to the slats'
    mean tone instead of beating with the pixel grid as 5 cm geometry does."""
    if skip(): return
    X, Y, W, Hh = MA.SLATS
    def uv(u, v): return ((X + u * W) / MA.A, (Y + v * Hh) / MA.A)
    i = 0
    while i < n:
        m = min(MA.SLAT_N, n - i)
        a, b = c0 + (i - 0.5) * pitch, c0 + (i - 0.5 + m) * pitch
        z = z0
        while z < z1 - 1e-4:
            zt = min(z + MA.SLAT_M, z1)
            ua, ub, vb, vt = 0.0, m / float(MA.SLAT_N), (zt - z) / MA.SLAT_M, 0.0
            if face == 'S':   P = [((a, w, z), (ua, vb)), ((b, w, z), (ub, vb)), ((b, w, zt), (ub, vt)), ((a, w, zt), (ua, vt))]
            elif face == 'N': P = [((b, w, z), (ub, vb)), ((a, w, z), (ua, vb)), ((a, w, zt), (ua, vt)), ((b, w, zt), (ub, vt))]
            elif face == 'E': P = [((w, a, z), (ua, vb)), ((w, b, z), (ub, vb)), ((w, b, zt), (ub, vt)), ((w, a, zt), (ua, vt))]
            else:             P = [((w, b, z), (ub, vb)), ((w, a, z), (ua, vb)), ((w, a, zt), (ua, vt)), ((w, b, zt), (ub, vt))]
            T = [uv(*q[1]) for q in P]
            tri(g, P[0][0], P[1][0], P[2][0], None, (T[0], T[1], T[2])); tri(g, P[0][0], P[2][0], P[3][0], None, (T[0], T[2], T[3]))
            z = zt
        i += m


def galleria():
    """The concourse: its ceiling strips with downlights and the cove, the curb walls up to the vault, the piers, the
    oak slats over the shop fronts, the fascias' accent light."""
    # the flat soffits either side of the vault, their downlights; the curbs from the ceiling to the vault's springing
    fD('ceil_w', -CX, CY0, CX, VY0, CEIL); fD('ceil_w', -CX, VY1, CX, CY1, CEIL)
    fD('ceil_w', -CX, VY0, -VX, VY1, CEIL); fD('ceil_w', VX, VY0, CX, VY1, CEIL)
    fN('wall_w', -VX, VX, CEIL, VZ, VY0); fS('wall_w', -VX, VX, CEIL, VZ, VY1)
    fE('wall_w', VY0, VY1, CEIL, VZ, -VX); fW('wall_w', VY0, VY1, CEIL, VZ, VX)
    with part('ic'):
        for k in range(36):
            x = -CX + 1.22 + k * 2.44
            for yy in ((CY0 + VY0) / 2, (VY1 + CY1) / 2): downlight(x, yy, CEIL - 0.001, 0.07)
        # SPOTS THAT POOL LIGHT ON THE GRANITE (2026-12-10, agent "mallnight"; the owner: "well thought interior
        # lighting" - at night the floor was a black mirror, the all-round lamps lit it evenly or not at all). Every
        # other downlight of the soffits is a spot, the two rows staggered (the south row's even ones, the north row's
        # odd ones): a pool every 4.9 m along each side, zig-zag down the walk, each tipped 8 degrees off the shop front
        # so its pool lies on the walk. Full within 6 degrees, gone at 14 (round 2: 12 / 24 overlapped into an even carpet): a pool ~3.5 m
        # across, apart from the next one (12 m reach: state/lights.h kRoomSpotReach).
        for k in range(36):
            x = -CX + 1.22 + k * 2.44
            if k % 2 == 0: light_in(x, (CY0 + VY0) / 2, CEIL - 0.05, 2.4, (0.0, 0.14, -1.0, 6, 14))
            else:          light_in(x, (VY1 + CY1) / 2, CEIL - 0.05, 2.4, (0.0, -0.14, -1.0, 6, 14))
        # ... and down the walk's middle a spot under the crown of every other rib (x = +-2, 10, 18, 26, 34), between
        # the soffits' pools: a third line of light on the floor
        for x in (-34.0, -26.0, -18.0, -10.0, -2.0, 2.0, 10.0, 18.0, 26.0, 34.0):
            downlight(x, 35.0, VZ + 1.92, 0.06)
            light_in(x, 35.0, VZ + 1.88, 8.0, (0.0, 0.0, -1.0, 6, 12))
        # ACCENT on every shop's fascia and the head of its window: a narrow spot on the vault's curb ACROSS the walk
        # (hidden in the cove's ledge), aimed at the middle of the name - the fronts are lit as a gallery's walls are.
        # (2026-12-10, agent "mallfix": cone 6 / 12 -> 4 / 8 degrees and aimed 25 cm higher - at 9.4 m the old cone was 4 m
        #  across and its lower half lay on the brushed bronze of the door jambs and mullions under the fascia: seen from the
        #  walk they flared white, top to bottom of the cone. Now the light stays on the fascia, over the glass' head.)
        for (a, b) in UNITS_S:
            xm = (a + b) / 2
            light_in(xm, VY1 + 0.15, CEIL + 0.15, 2.0, (0.0, (CY0 + 0.17) - (VY1 + 0.15), 5.05 - (CEIL + 0.15), 4, 8))
        for (a, b) in UNITS_N:
            xm = (a + b) / 2
            light_in(xm, VY0 - 0.15, CEIL + 0.15, 2.0, (0.0, (CY1 - 0.17) - (VY0 - 0.15), 5.05 - (CEIL + 0.15), 4, 8))
        # THE COVE: a ledge along each curb, a strip of light on it washing up the vault
        for (y, sg) in ((VY0, 1), (VY1, -1)):
            box('wall_w@120', (-VX, min(y, y + sg * 0.3), CEIL - 0.12), (VX, max(y, y + sg * 0.3), CEIL), bottom=True)
            fU('lamp_cove@150', -VX + 0.1, min(y + sg * 0.05, y + sg * 0.25), VX - 0.1, max(y + sg * 0.05, y + sg * 0.25), CEIL + 0.005)
        # hanging signs from the tie rods (the atlas' signs, both faces)
        for (x, k) in ((-30.0, 2), (-14.0, 0), (14.0, 3), (30.0, 1), (-38.0, 6), (38.0, 7)):
            for (f, yy) in (('W', 35.0), ('E', 35.0)):
                picture_face('atlas_lit@90', x, yy, CEIL - 0.55, 1.4, 0.7, f, MA.SIGN[k], 0.022)
            box('black@90', (x - 0.02, 34.28, CEIL - 0.57), (x + 0.02, 35.72, CEIL - 0.13))
            for sy in (-0.6, 0.6): tube_put('steel_w@60', [(x, 35.0 + sy, CEIL - 0.15), (x, 35.0 + sy, VZ + 0.05)], 0.004)
    # the oak slats over the shop fronts (5.4 .. the ceiling), on a dark backing
    # SLATS AS A PICTURE (2026-12-10, agent "mallfix"; the owner: the slat walls still shimmered within 14 m at a grazing
    # angle). 4.4 cm slats every 12 cm are thinner than a pixel there whatever the distance cut ("polish": geometry
    # within 14 m, a flat panel in their mean tone beyond) - the moire is by ANGLE. These slats start 3.7 m over the
    # eye, so nobody ever stands near them: they are the mip-mapped picture with its normal map at every distance
    # (slat_panel, material oak_slat), one mesh part for both walls, no geometry and no far shape.
    for (y, f, sg) in ((CY0, 'N', 1), (CY1, 'S', -1)):
        (fN if f == 'N' else fS)('walnut', -CX, CX, 5.4, CEIL, y + sg * 0.1)
        n_all = int((2 * CX - 0.12) / 0.12) + 1
        runs = [(0, n_all)] if f == 'S' else []
        if f == 'N':                                     # (not across the atrium's mouth)
            ks = [k for k in range(n_all) if abs(-CX + 0.06 + k * 0.12) >= HALL + 0.05]
            lo = [k for k in ks if -CX + 0.06 + k * 0.12 < 0]; hi = [k for k in ks if -CX + 0.06 + k * 0.12 > 0]
            runs = [(lo[0], len(lo)), (hi[0], len(hi))]
        with part('ic'):
            for (k0, n) in runs: slat_panel('oak_slat', f, y + sg * 0.157, -CX + 0.06 + k0 * 0.12, 0.12, n, 5.42, CEIL - 0.02)
    # the piers between the shops: bronze, a slot of light up the middle
    # (2026-12-10, agent "brand": each side's piers at ITS OWN shops' party walls. One list for both sides stood the south
    #  side's walls - x -32, -20, 20, 32 - in the middle of the north shops' fronts: before the middle of their names and in
    #  their doorways.)
    xs_s = sorted(set([a for (a, b) in UNITS_S] + [b for (a, b) in UNITS_S] + [-HALL, HALL]))
    xs_n = sorted(set([a for (a, b) in UNITS_N] + [b for (a, b) in UNITS_N]))
    for (y, f, sg) in ((CY0, 'N', 1), (CY1, 'S', -1)):
        for x in (xs_s if f == 'N' else xs_n):
            with part('ic'):
                pier = Mesh(); rbox(pier, (x - 0.32, -0.28, 0.0), (x + 0.32, 0.28, CEIL - 0.02), 0.03, 2)
                put_at('bronze@200', pier, 0.0, y, FL - 0.2 + 0.2)
                slot_y = y + sg * 0.285
                (fN if f == 'N' else fS)('lamp_cove@120', x - 0.03, x + 0.03, 0.35, CEIL - 0.35, slot_y)
            collide((x - 0.32, y - 0.28, 0), (x + 0.32, y + 0.28, CEIL))
    # the concourse's ends: the anchors' fronts take them (shop_front_y)


def tube_put(g, pts, r, seg=4):
    m = Mesh(); tube(m, pts, r, seg); put(g, m)


def atrium():
    """The entrance hall as a double-height atrium: oak slat walls, the coffered ceiling round the lantern, the pool."""
    # walls: oak slats on a dark backing, a cove of light at their foot
    for (x, f, sg) in ((-HALL, 'E', 1), (HALL, 'W', -1)):
        (fE if f == 'E' else fW)('walnut', BY0, CY0 - 0.3, FL, HALL_C, x)
        collide((x - 0.3 if sg > 0 else x, BY0, 0), (x if sg > 0 else x + 0.3, CY0 - 0.3, HALL_C))
        # THE SLATS (2026-12-10, agent "mallfix"): the picture of them (slat_panel) on a flat panel 3 mm behind their
        # fronts, and the true slats only very near - stretches of SLAT_RUN m of ONE wall (a part's distance is to its
        # box: with both walls in a part the eye was always "near"), geometry within SLAT_NEAR m (`@2`), the picture
        # beyond (`@-2`, part_lod.h part_far_cut). 4.8 cm slats every 11 cm: the picture's 28 of 64 pixels.
        n_all = int((CY0 - 0.6 - (BY0 + 0.6)) / 0.11) + 1
        per = max(1, int(round(SLAT_RUN / 0.11)))
        for k0 in range(0, n_all, per):
            n = min(per, n_all - k0)
            with part('ias%s%d' % (f, k0 // per)):
                for i in range(k0, k0 + n):
                    y = BY0 + 0.6 + i * 0.11
                    box('oak_l@%g' % SLAT_NEAR, (min(x + sg * 0.02, x + sg * 0.08), y - 0.034, FL + 0.25), (max(x + sg * 0.02, x + sg * 0.08), y + 0.034, HALL_C - 0.05))      # (6.8 of 11 cm: the picture's 40 of 64)
                slat_panel('oak_slat@-%g' % SLAT_NEAR, f, x + sg * 0.077, BY0 + 0.6 + k0 * 0.11, 0.11, n, FL + 0.25, HALL_C - 0.05)
        with part('ia'):
            (fE if f == 'E' else fW)('lamp_cove@120', BY0 + 0.6, CY0 - 0.6, FL + 0.08, FL + 0.16, x + sg * 0.03)
    # the ceiling: flat round the lantern's opening, deep coffers under it; the lantern's well
    fD('ceil_w', -HALL, BY0, HALL, LY0, HALL_C); fD('ceil_w', -HALL, LY1, HALL, CY0, HALL_C)
    fD('ceil_w', -HALL, LY0, LX0, LY1, HALL_C); fD('ceil_w', LX1, LY0, HALL, LY1, HALL_C)
    fN('wall_w', LX0, LX1, HALL_C, 8.5, LY0); fS('wall_w', LX0, LX1, HALL_C, 8.5, LY1); fE('wall_w', LY0, LY1, HALL_C, 8.5, LX0); fW('wall_w', LY0, LY1, HALL_C, 8.5, LX1)
    fS('wall_w', -HALL, HALL, CEIL, HALL_C, CY0)
    with part('ia'):
        for x in [-HALL + k * 2.0 for k in range(1, 8)]:
            for (ya, yb) in ((BY0, LY0), (LY1, CY0)):
                box('wall_w@90', (x - 0.12, ya, HALL_C - 0.35), (x + 0.12, yb, HALL_C), bottom=True, top=False)
        for y in [BY0 + k * 2.0 for k in range(1, 12)]:
            if LY0 < y < LY1:
                for (xa, xb) in ((-HALL, LX0), (LX1, HALL)): box('wall_w@90', (xa, y - 0.12, HALL_C - 0.35), (xb, y + 0.12, HALL_C), bottom=True, top=False)
            elif y < LY0 or y > LY1: box('wall_w@90', (-HALL, y - 0.12, HALL_C - 0.35), (HALL, y + 0.12, HALL_C), bottom=True, top=False)
        for x in [-HALL + 1.0 + k * 2.0 for k in range(8)]:
            for y in [BY0 + 1.0 + k * 2.0 for k in range(11)]:
                if LX0 - 0.5 < x < LX1 + 0.5 and LY0 - 0.5 < y < LY1 + 0.5: continue
                downlight(x, y, HALL_C - 0.001, 0.08)
        # the lantern's well: a cove of light round its foot
        for (a, b) in (((LX0, LY0), (LX1, LY0)), ((LX0, LY1), (LX1, LY1))):
            fU('lamp_cove@150', a[0], a[1] - 0.2 if a[1] == LY0 else a[1], b[0], (a[1] if a[1] == LY0 else a[1] + 0.2), HALL_C + 0.01)
    # THE POOL AND 'UPDRAFT'
    fx, fy = FEAT
    with part('ia'):
        wall, lip, fl, wt = t_basin()
        put_at('granite_k@200', wall, fx, fy, FL); put_at('bronze@120', lip, fx, fy, FL); put_at('pool@120', fl, fx, fy, FL); put_at('water@120', wt, fx, fy, FL)
        steel, chrome = t_sculpture()
        put_at('brushed@200', steel, fx, fy, FL); put_at('chrome@200', chrome, fx, fy, FL)
        oak, feet = t_ring_bench()
        put_at('oak@90', oak, fx, fy, FL); put_at('bronze@60', feet, fx, fy, FL)
        for k in range(8):                                  # uplights in the pool's floor
            a = k * math.pi / 4 + 0.2
            dl = Mesh(); GE.lathe(dl, [(0.0, 0.0), (0.07, 0.0)], 12)
            put_at('lamp_spot@80', dl, fx + 0.9 * math.cos(a), fy + 0.9 * math.sin(a), FL + 0.105)
    collide((fx - 2.45, fy - 2.45, 0), (fx + 2.45, fy + 2.45, FL + 0.45))
    for q in range(4):
        b = q * math.pi / 2 + math.pi / 4
        for r in (2.87,):
            sx, sy = fx + r * math.cos(b), fy + r * math.sin(b)
            rec(NAV, 'seat bench %.3f %.3f %.3f %.4f' % (sx, FL + 0.45, -sy, gyaw(math.cos(b), math.sin(b))))
    # THE ATRIUM'S LAMPS (2026-12-10, agent "mallfix"; the owner: the floor's pools were faint and the hall cost more
    # than the galleria). It had 18 lamps: two fills (one of them 35 cm over 'Updraft''s sphere, which shadowed the
    # sculpture and the pool from its own fill), four spots on the sculpture and twelve floor spots 1 m from the slat
    # walls, 4 m apart with 3.7 m pools - a band of light half on the oak, hardly brighter than the fills' floor.
    # Now 10: ONE fill up in the lantern (its glint in the polished floor is small and lies in the lantern's mirror image,
    # not a white disc on the walk before one's feet; clear of the sculpture), THREE spots on 'Updraft' (two from the
    # front corners, one from behind: lit from every side one walks round it) and SIX floor spots, each 2.7 x a floor
    # spot of before, cone 6 / 12 degrees (a pool 3.1 m across): two inside the doors, and two a side of the pool at
    # y = 17 and 23 tipped off the wall so the pool lies on the walk and not on the oak - 6 m apart, dark between.
    light_in(fx, fy - 2.5, 9.6, 0.9)
    for (sx, sy, k) in ((-6.2, fy - 3.5, 2.0), (6.2, fy - 3.5, 2.0), (0.0, fy + 5.8, 1.6)):
        light_in(sx, sy, HALL_C - 0.05, k, (fx - sx, fy - sy, FL + 2.4 - (HALL_C - 0.05), 8, 14))
    # THE POOLS OF LIGHT ARE DRAWN IN THE FLOOR (2026-12-10, agent "mall3"; twice found: the granite, linear 0.02, is too
    # dark for a pool to show at the night exposure). Under each floor spot a round INLAY of a lighter honed granite,
    # 2.6 m across, in a ring of bronze - the stone that takes the light lies where the light falls, as a designer
    # would set it - and the spots narrower and stronger (5 / 10 degrees, 9.0): the pool fills its inlay and ends with it.
    # The two by the doors moved 1.4 m toward them, off the cafe's first table.
    for (sx, sy, tip) in ((-2.6, 9.6, 0.0), (2.6, 9.6, 0.0), (-7.0, 17.0, 0.16), (7.0, 17.0, -0.16), (-7.0, 23.0, 0.16), (7.0, 23.0, -0.16)):
        light_in(sx, sy, HALL_C - 0.05, 9.0, (tip, 0.0, -1.0, 5, 10))
        px, r, n = sx + tip * (HALL_C - 0.05 - FL), 1.3, 40
        for k in range(n):
            a0, a1 = TAU * k / n, TAU * (k + 1) / n
            c0, s0, c1, s1 = math.cos(a0), math.sin(a0), math.cos(a1), math.sin(a1)
            tri('granite_l', (px, sy, FL + 0.005), (px + r * c0, sy + r * s0, FL + 0.005), (px + r * c1, sy + r * s1, FL + 0.005))
            quad('bronze_p', (px + r * c0, sy + r * s0, FL + 0.006), (px + (r + 0.05) * c0, sy + (r + 0.05) * s0, FL + 0.006), (px + (r + 0.05) * c1, sy + (r + 0.05) * s1, FL + 0.006), (px + r * c1, sy + r * s1, FL + 0.006))


def concourse_furniture():
    with part('ic'):
        top, legs = t_bench(2.4)
        for cx in (-36.0, -24.0, 24.0, 36.0):
            # a planter with a bench either side: the garden rule plants it
            bx_, rim, soil = t_planter(2.2, 1.1, 0.6)
            put_at('granite_k@120', bx_, cx, 35.0, FL); put_at('bronze@90', rim, cx, 35.0, FL); put_at('soil@90', soil, cx, 35.0, FL)
            planter(cx - 1.0, 34.55, cx + 1.0, 35.45, FL + 0.54, 'in')
            collide((cx - 1.1, 34.45, 0), (cx + 1.1, 35.55, FL + 0.6))
            for (sy, dy) in ((33.4, -1), (36.6, 1)):
                put_at('oak@80', top, cx, sy, FL); put_at('bronze@60', legs, cx, sy, FL)
                collide((cx - 1.2, sy - 0.25, 0), (cx + 1.2, sy + 0.25, FL + 0.45))
                for sx in (-0.7, 0.7): rec(NAV, 'seat bench %.3f %.3f %.3f %.4f' % (cx + sx, FL + 0.445, -sy, gyaw(0, dy)))
        for cx in (-17.0, 17.0):                    # tall planted urns
            u = Mesh(); lathe(u, [(0.0, 0.0), (0.3, 0.0), (0.42, 0.5), (0.45, 0.9), (0.4, 0.92), (0.0, 0.92)], 24)
            for yy in (32.2, 37.8):
                put_at('granite_k@90', u, cx, yy, FL)
                pot('any', -cx, yy, FL + 0.88, 0.38) if False else rec(TXT, 'pot %s %.3f %.3f %.3f %.3f %s' % ('any', -cx, FL + 0.88, yy, 0.38, 'in'))
                collide((cx - 0.45, yy - 0.45, 0), (cx + 0.45, yy + 0.45, FL + 0.92))
        # the directory: a bronze totem with the centre's plan on a screen, both faces
        for cx in (-6.0, 6.0):
            tot = Mesh(); rbox(tot, (-0.45, -0.12, 0.0), (0.45, 0.12, 2.2), 0.03, 2)
            put_at('bronze@120', tot, cx, 31.6, FL)
            for f in ('N', 'S'):
                picture_face('atlas_lit@60', cx, 31.6 + (0.121 if f == 'N' else -0.121), FL + 0.9, 0.8, 0.45, f, MA.SCREEN[3], 0.0)
            collide((cx - 0.45, 31.48, 0), (cx + 0.45, 31.72, FL + 2.2))
            spot('group', cx + 0.6, 30.9, cx, 31.6)
        # bins
        for cx in (-30.0, 30.0, -10.0, 10.0):
            b = Mesh(); lathe(b, [(0.0, 0.0), (0.2, 0.0), (0.21, 0.85), (0.19, 0.9), (0.0, 0.9)], 18)
            put_at('bronze@60', b, cx, 38.9 if cx < 0 else 31.1, FL)
            collide((cx - 0.21, (38.9 if cx < 0 else 31.1) - 0.21, 0), (cx + 0.21, (38.9 if cx < 0 else 31.1) + 0.21, FL + 0.9))
    for k in range(12):
        light_in(-38.5 + k * 7.0 + 3.5, 35.0, 6.6, 0.3)      # (every 7 m: the galleria at night was dark between them; 2026-12-10: 0.3 - a low fill between the spots' pools, galleria())


# ------------------------------------------------------------------ shop fronts
def shop_front(x0, x1, y, face, name, pc, sg, zone, slug):
    """A shop's front on the concourse: bronze-framed glass either side of an open doorway 3.2 m wide, the fascia
    with its lit name and a line of light under it."""
    f = fS if face == 'S' else fN
    sgn = -1 if face == 'S' else 1
    xm = (x0 + x1) / 2
    for (a, b) in ((x0 + 0.32, xm - 1.6), (xm + 1.6, x1 - 0.32)):
        quad2('glass_i', (a, y, FL), (b, y, FL), (b, y, SHOP_H), (a, y, SHOP_H))
        collide((a, y - 0.06, 0), (b, y + 0.06, SHOP_H))
        n = max(1, int(round((b - a) / 2.4)))
        for k in range(n + 1):
            xx = a + (b - a) * k / n
            box('bronze_p@150', (xx - 0.03, y - 0.05, FL), (xx + 0.03, y + 0.05, SHOP_H))
        box('bronze_p@150', (a, y - 0.05, FL), (b, y + 0.05, FL + 0.1)); box('bronze_p@150', (a, y - 0.05, SHOP_H - 0.08), (b, y + 0.05, SHOP_H), bottom=True)
    # (`bronze_p`, a satin bronze PAINT - place.pkg: the door jambs and mullions were the brushed metal finish, whose
    #  streak of every spot across the walk made them flare white from top to bottom at night; 2026-12-10, agent "mall3")
    for xx in (xm - 1.6, xm + 1.6): box('bronze_p@150', (xx - 0.05, y - 0.08, FL), (xx + 0.05, y + 0.08, SHOP_H))
    fU('bronze', xm - 1.55, y - 0.08, xm + 1.55, y + 0.08, FL + 0.003)        # the threshold
    # the fascia: a box from the glass' head to 5.4, a lip of light under it - and THE SHOP'S WORDMARK (2026-12-10, agent
    # "brand"): its light-on-dark lockup from the brand atlas, self-lit (`brand_d`: the picture is the light, as bright by
    # day), on a charcoal fascia the colour of the picture's own panel - lit letters on dark, the panel does not glow.
    f('panel_k', x0 + 0.32, x1 - 0.32, SHOP_H, 5.4, y + sgn * 0.16)
    fD('bronze_p', x0 + 0.32, min(y, y + sgn * 0.16), x1 - 0.32, max(y, y + sgn * 0.16), SHOP_H)
    collide((x0, min(y, y + sgn * 0.16), SHOP_H), (x1, max(y, y + sgn * 0.16), CEIL))
    with part(zone):
        brand_face('brand_d@200', xm, y + sgn * 0.165, SHOP_H + 0.08, 1.06, face, MB.WORD[slug])
        # ... and its MARK on a blade sign into the galleria, by the front's left pier (seen from the walk both ways):
        # a charcoal panel 0.8 m square in a bronze frame on a steel arm, 4.35 - 5.15 m up (well over every head)
        bx = x0 + 0.95 if face == 'N' else x1 - 0.95
        out = y + sgn * (0.16 + 0.62)
        box('panel_k@120', (bx - 0.015, out - 0.4, SHOP_H + 0.15), (bx + 0.015, out + 0.4, SHOP_H + 0.95), bottom=True)
        box('bronze_p@120', (bx - 0.02, out - 0.43, SHOP_H + 0.95), (bx + 0.02, out + 0.43, SHOP_H + 0.99), bottom=True)
        box('bronze_p@120', (bx - 0.02, out - 0.43, SHOP_H + 0.11), (bx + 0.02, out + 0.43, SHOP_H + 0.15), bottom=True)
        box('steel_b@90', (bx - 0.015, min(y + sgn * 0.16, out), SHOP_H + 1.0), (bx + 0.015, max(y + sgn * 0.16, out), SHOP_H + 1.03), bottom=True)
        for fc in ('E', 'W'): brand_face('brand_d@120', bx, out, SHOP_H + 0.18, 0.74, fc, MB.MARK[slug], 0.017)
        box('bronze_p@120', (x0 + 0.32, min(y + sgn * 0.16, y + sgn * 0.26), SHOP_H - 0.06), (x1 - 0.32, max(y + sgn * 0.16, y + sgn * 0.26), SHOP_H), bottom=True)
        fD('lamp_cove@120', x0 + 0.4, min(y + sgn * 0.17, y + sgn * 0.25), x1 - 0.4, max(y + sgn * 0.17, y + sgn * 0.25), SHOP_H - 0.061)
    # where shoppers look in
    spot('window', xm - 3.2, y + sgn * 1.4, xm - 3.2, y - sgn * 3.0); spot('window', xm + 3.3, y + sgn * 1.5, xm + 3.3, y - sgn * 3.0)


def shop_front_y(x, face, name, pc, sg, zone, slug):
    """An anchor's front across the concourse's end (along y at x, looking `face`)."""
    f = fE if face == 'E' else fW
    sgn = 1 if face == 'E' else -1
    ym = (CY0 + CY1) / 2
    for (a, b) in ((CY0 + 0.3, ym - 2.2), (ym + 2.2, CY1 - 0.3)):
        (quad2)('glass_i', (x, a, FL), (x, b, FL), (x, b, SHOP_H), (x, a, SHOP_H))
        collide((x - 0.06, a, 0), (x + 0.06, b, SHOP_H))
        for yy in (a, (a + b) / 2, b): box('bronze_p@150', (x - 0.05, yy - 0.03, FL), (x + 0.05, yy + 0.03, SHOP_H))
    f('panel_' + pc, CY0, CY1, SHOP_H, 5.6, x + sgn * 0.16)
    collide((x - 0.16, CY0, SHOP_H), (x + 0.16, CY1, CEIL))
    (fW if face == 'E' else fE)('wall_w', CY0, CY1, SHOP_H, 5.0, x - sgn * 0.02)
    f('black', CY0, CY1, 5.6, CEIL, x + sgn * 0.1)
    with part(zone):
        brand_face('brand_d@200', x + sgn * 0.165, ym, SHOP_H + 0.07, 1.26, face, MB.WORD[slug])      # (the anchor's wordmark: 2026-12-10, agent "brand")
        f('lamp_cove@120', CY0 + 0.3, CY1 - 0.3, SHOP_H - 0.08, SHOP_H - 0.02, x + sgn * 0.17)
    for (ya, yb) in ((8.4, CY0), (CY1, 71.6)):
        (fW if face == 'E' else fE)('wall_w', ya, yb, FL, 5.0, x - sgn * 0.3)
        collide((x - 0.3, ya, 0), (x + 0.3, yb, 5.0))


def shop_room(x0, y0, x1, y1, floor, open_side, h=None, walls='wall_w', glass_side=None):
    """A shop's room: floor, ceiling, the walls that are not `open_side` (the front) or `glass_side` (its window on the
    car park)."""
    h = SH_C if h is None else h
    with part('s'): _shop_room(x0, y0, x1, y1, floor, open_side, h, walls, glass_side)


def _shop_room(x0, y0, x1, y1, floor, open_side, h, walls, glass_side):
    fU(floor, x0, y0, x1, y1, FL + 0.005); fD('ceil_w', x0, y0, x1, y1, h)
    for (side, fn, args, col) in (('S', fN, (walls, x0, x1, FL, h, y0), ((x0, y0 - 0.2, 0), (x1, y0, h))),
                                  ('N', fS, (walls, x0, x1, FL, h, y1), ((x0, y1, 0), (x1, y1 + 0.2, h))),
                                  ('W', fE, (walls, y0, y1, FL, h, x0), ((x0 - 0.2, y0, 0), (x0, y1, h))),
                                  ('E', fW, (walls, y0, y1, FL, h, x1), ((x1, y0, 0), (x1 + 0.2, y1, h)))):
        if side == open_side or side == glass_side: continue
        fn(*args); collide(*col)
    # a skirting in bronze along the walls
    for (side, a, b, c) in (('S', x0, x1, y0), ('N', x0, x1, y1)):
        if side in (open_side, glass_side): continue
        box('bronze@40', (a, min(c, c + (0.012 if side == 'S' else -0.012)), FL), (b, max(c, c + (0.012 if side == 'S' else -0.012)), FL + 0.08))
    for (side, a, b, c) in (('W', y0, y1, x0), ('E', y0, y1, x1)):
        if side in (open_side, glass_side): continue
        box('bronze@40', (min(c, c + (0.012 if side == 'W' else -0.012)), a, FL), (max(c, c + (0.012 if side == 'W' else -0.012)), b, FL + 0.08))
