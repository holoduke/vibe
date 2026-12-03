# Flat lettering and flat shapes for signs (2026-12-03). Not run by itself: exec'd by
# tools/signs/make_signs.py (the road sign kit) and tools/bus/make_stop.py (the bus stop's flag
# and timetable).
#
# LETTERS ARE GEOMETRY: a glyph is the font's outline filled with triangles (Blender's text
# object, evaluated). So a sign's text is as sharp as the frame's pixels at any distance, needs no
# texture slot, and the game can set any text from the same few hundred glyph meshes.
# The font: Inter (SIL Open Font Licence), shipped with Blender; thickened a little - a sign's
# letters are a medium weight. Blender's built-in font when Inter is not there.
# Units: 1 = the capital letters' height. A glyph's origin is its pen position on the base line.
import bpy, math, os
from mathutils import Vector
from mathutils.geometry import tessellate_polygon

_font = None
_font_tried = False
_cap = None
_cache = {}
RES = 3               # the curves' resolution (set it lower for small print)
BOLD = 0.012          # the outline moved out by this (of the font's size)


def _the_font():
    global _font, _font_tried
    if not _font_tried:
        _font_tried = True
        for base in (bpy.utils.resource_path('LOCAL'), bpy.utils.resource_path('SYSTEM')):
            p = os.path.join(base, 'datafiles', 'fonts', 'Inter.woff2')
            if os.path.exists(p):
                try:
                    _font = bpy.data.fonts.load(p)
                    print('sign_lib: font', p)
                    break
                except Exception as e:
                    print('sign_lib: Inter not loaded (%s): the built-in font' % e)
    return _font


def _text_tris(s):
    """The triangles (three (x, y) each) of the text `s` at size 1, as Blender lays it out."""
    cu = bpy.data.curves.new('sg_t', 'FONT')
    cu.body = s; cu.size = 1.0; cu.resolution_u = RES; cu.offset = BOLD
    try: cu.fill_mode = 'FRONT'
    except Exception: pass
    f = _the_font()
    if f is not None: cu.font = f
    ob = bpy.data.objects.new('sg_t', cu); bpy.context.scene.collection.objects.link(ob)
    ev = ob.evaluated_get(bpy.context.evaluated_depsgraph_get()); me = ev.to_mesh()
    out, seen = [], set()
    if me is not None:
        me.calc_loop_triangles()
        V = me.vertices
        for t in me.loop_triangles:
            p = [(V[i].co.x, V[i].co.y) for i in t.vertices]
            key = tuple(sorted((round(x, 5), round(y, 5)) for x, y in p))
            if key in seen: continue
            seen.add(key)
            a = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[1][1] - p[0][1]) * (p[2][0] - p[0][0])
            if abs(a) < 1e-9: continue
            out.append(p if a > 0 else [p[0], p[2], p[1]])
        ev.to_mesh_clear()
    bpy.data.objects.remove(ob); bpy.data.curves.remove(cu)
    return out


def _xmax(tris): return max((p[0] for t in tris for p in t), default=0.0)


def cap_height():
    global _cap
    if _cap is None:
        t = _text_tris('H')
        _cap = max(p[1] for tr in t for p in tr) - min(p[1] for tr in t for p in tr)
    return _cap


def glyph(ch):
    """(triangles, advance) of one character; capital height 1."""
    key = (ch, RES)
    if key not in _cache:
        k = 1.0 / cap_height()
        tris = [] if ch == ' ' else [[(x * k, y * k) for x, y in t] for t in _text_tris(ch)]
        adv = (_xmax(_text_tris('H' + ch + 'H')) - _xmax(_text_tris('HH'))) * k
        _cache[key] = (tris, adv)
    return _cache[key]


def text_width(s): return sum(glyph(c)[1] for c in s)


def text(s, x, y, h, align=0.0):
    """Triangles of `s`, capital height h, its base line's start at (x, y); align 0 left, 0.5 centred, 1 right."""
    out = []
    pen = x - align * text_width(s) * h
    for c in s:
        tris, adv = glyph(c)
        out += [[(pen + px * h, y + py * h) for px, py in t] for t in tris]
        pen += adv * h
    return out


# ---------------------------------------------------------------- flat shapes: lists of triangles
def poly(pts):
    """A simple polygon (concave allowed), any winding."""
    idx = tessellate_polygon([[Vector((x, y, 0.0)) for x, y in pts]])
    out = []
    for i, j, k in idx:
        p = [pts[i], pts[j], pts[k]]
        a = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[1][1] - p[0][1]) * (p[2][0] - p[0][0])
        if abs(a) < 1e-10: continue
        out.append(p if a > 0 else [p[0], p[2], p[1]])
    return out


def disc(cx, cy, r, n=28, a0=0.0, a1=2.0 * math.pi):
    pts = [(cx + r * math.cos(a0 + (a1 - a0) * i / n), cy + r * math.sin(a0 + (a1 - a0) * i / n)) for i in range(n + (0 if abs(a1 - a0 - 2 * math.pi) < 1e-6 else 1))]
    return poly(pts)


def rect(x0, y0, x1, y1): return poly([(x0, y0), (x1, y0), (x1, y1), (x0, y1)])


def rrect(x0, y0, x1, y1, r, n=5):
    r = min(r, 0.5 * (x1 - x0), 0.5 * (y1 - y0))
    pts = []
    for (cx, cy, a) in ((x1 - r, y0 + r, -0.5), (x1 - r, y1 - r, 0.0), (x0 + r, y1 - r, 0.5), (x0 + r, y0 + r, 1.0)):
        for i in range(n + 1):
            t = (a + 0.5 * i / n) * math.pi
            pts.append((cx + r * math.cos(t), cy + r * math.sin(t)))
    return poly(pts)


def ngon(cx, cy, r, n, rot=0.0, round_r=0.0, seg=4):
    """A regular polygon, corner radius r from the middle; its corners rounded by round_r."""
    c = [(cx + r * math.cos(rot + 2 * math.pi * i / n), cy + r * math.sin(rot + 2 * math.pi * i / n)) for i in range(n)]
    if round_r <= 0.0: return poly(c)
    half = math.pi / n                       # half the turn at a corner
    back = round_r / math.tan(0.5 * math.pi - half)      # from the corner to where the arc begins
    pts = []
    for i in range(n):
        ang = rot + 2 * math.pi * i / n
        m = r - round_r / math.cos(half)                  # the arc's middle, from the polygon's
        mx, my = cx + m * math.cos(ang), cy + m * math.sin(ang)
        for k in range(seg + 1):
            t = ang - half + 2 * half * k / seg
            pts.append((mx + round_r * math.cos(t), my + round_r * math.sin(t)))
    return poly(pts)


def stroke(pts, w, round_ends=True):
    """A line of width w through the points, round joins."""
    out = []
    for (ax, ay), (bx, by) in zip(pts[:-1], pts[1:]):
        dx, dy = bx - ax, by - ay
        l = math.hypot(dx, dy)
        if l < 1e-9: continue
        nx, ny = -dy / l * 0.5 * w, dx / l * 0.5 * w
        out += poly([(ax - nx, ay - ny), (bx - nx, by - ny), (bx + nx, by + ny), (ax + nx, ay + ny)])
    for i, (x, y) in enumerate(pts):
        if (0 < i < len(pts) - 1) or round_ends: out += disc(x, y, 0.5 * w, 14)
    return out


def arc(cx, cy, r, a0, a1, n=12):
    return [(cx + r * math.cos(math.radians(a0 + (a1 - a0) * i / n)), cy + r * math.sin(math.radians(a0 + (a1 - a0) * i / n))) for i in range(n + 1)]


def xf(tris, sx=1.0, sy=None, dx=0.0, dy=0.0, rot=0.0):
    """Scaled, turned (degrees, anticlockwise), then moved."""
    if sy is None: sy = sx
    c, s = math.cos(math.radians(rot)), math.sin(math.radians(rot))
    out = []
    for t in tris:
        p = [((x * sx) * c - (y * sy) * s + dx, (x * sx) * s + (y * sy) * c + dy) for x, y in t]
        a = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[1][1] - p[0][1]) * (p[2][0] - p[0][0])
        out.append(p if a > 0 else [p[0], p[2], p[1]])
    return out


# ---------------------------------------------------------------- the pictograms (about 1 across, the middle at 0)
def pic_arrow():
    """An arrow pointing up."""
    return poly([(-0.09, -0.5), (0.09, -0.5), (0.09, 0.12), (0.30, 0.12), (0.0, 0.5), (-0.30, 0.12), (-0.09, 0.12)])


def pic_bend():
    """The road bends to the right."""
    line = [(-0.16, -0.42), (-0.16, -0.10)] + arc(0.06, -0.10, 0.22, 180.0, 90.0, 8) + [(0.14, 0.12)]
    return stroke(line, 0.13, False) + poly([(0.12, 0.33), (0.42, 0.12), (0.12, -0.09)])


def pic_rocks():
    """Falling rocks: a cliff on the left, stones coming down."""
    t = poly([(-0.46, -0.36), (-0.46, 0.44), (-0.30, 0.44), (-0.22, 0.20), (-0.12, 0.02), (0.0, -0.20), (0.12, -0.36)])
    for (x, y, r, a) in ((0.02, 0.22, 0.085, 0.3), (0.20, 0.02, 0.07, 1.0), (0.14, -0.16, 0.05, 0.1), (0.36, -0.22, 0.10, 0.6), (0.24, -0.31, 0.05, 0.9), (-0.04, 0.40, 0.045, 0.2)):
        t += ngon(x, y, r, 6, a)
    return t


def pic_plane():
    """An aircraft from above, flying up."""
    half = [(0.0, 0.48), (0.05, 0.40), (0.06, 0.14), (0.46, -0.10), (0.46, -0.20), (0.06, -0.08), (0.05, -0.30), (0.19, -0.41), (0.19, -0.48), (0.0, -0.43)]
    return poly(half + [(-x, y) for x, y in reversed(half[1:-1])])


def pic_excl():
    return poly([(-0.075, 0.42), (0.075, 0.42), (0.045, -0.14), (-0.045, -0.14)]) + disc(0.0, -0.32, 0.075, 18)


def pic_barrier():
    """A boom across the road: its post, the boom, the road's line."""
    return rect(-0.36, -0.36, -0.24, 0.16) + rect(-0.42, 0.04, 0.44, 0.18) + rect(-0.44, -0.42, 0.44, -0.36) + rect(0.36, -0.36, 0.40, 0.04)


def pic_barrier_stripes():
    return [t for k in range(3) for t in rect(-0.14 + 0.2 * k, 0.04, -0.04 + 0.2 * k, 0.18)]


def pic_fuel():
    """A petrol pump."""
    t = rrect(-0.30, -0.42, 0.10, 0.42, 0.04) + rect(-0.36, -0.46, 0.16, -0.38)
    t += stroke([(0.10, 0.02), (0.24, 0.02), (0.24, -0.26), (0.34, -0.26), (0.34, 0.20), (0.22, 0.34)], 0.055)
    return t


def pic_fuel_window(): return rrect(-0.23, 0.08, 0.03, 0.34, 0.02)


def pic_food():
    """A fork and a knife."""
    t = rrect(-0.27, -0.44, -0.19, 0.02, 0.03)
    for x in (-0.35, -0.23, -0.11): t += rrect(x - 0.025, 0.06, x + 0.025, 0.44, 0.02)
    t += rrect(-0.375, 0.0, -0.085, 0.12, 0.04)
    t += rrect(0.17, -0.44, 0.25, 0.0, 0.03)
    t += poly([(0.17, -0.04), (0.25, -0.04), (0.25, 0.44), (0.20, 0.44)] + [(0.06 + 0.11 * math.cos(math.radians(a)), 0.20 + 0.24 * math.sin(math.radians(a))) for a in (100, 130, 160, 190, 220, 250)])
    return t


def pic_bus():
    """A bus from the side."""
    return rrect(-0.46, -0.20, 0.46, 0.30, 0.07) + disc(-0.26, -0.22, 0.10, 16) + disc(0.26, -0.22, 0.10, 16)


def pic_bus_windows():
    t = []
    for k in range(4): t += rrect(-0.40 + 0.20 * k, 0.04, -0.24 + 0.20 * k, 0.22, 0.02)
    return t + disc(-0.26, -0.22, 0.045, 12) + disc(0.26, -0.22, 0.045, 12)


def pic_deadend_stem(): return rect(-0.09, -0.42, 0.09, 0.20)
def pic_deadend_bar(): return rect(-0.30, 0.20, 0.30, 0.40)
