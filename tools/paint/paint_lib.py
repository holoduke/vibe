# PAINTED MARKINGS FOR A PLACE'S GENERATOR (2026-12-11; engine/paint.h, docs/ARCHITECTURE.md "Painted markings").
# A generator that used to lay its bay lines, numbers, arrows and hatching as triangles of its model calls these
# instead and writes the package's `vibe-paint 1` file with them, so the paint and the model stay in step.
# Load it as the door kit is loaded:   exec(open(os.path.join(ROOT, 'tools', 'paint', 'paint_lib.py')).read())
# Every point is in the PACKAGE'S frame (game space from its `at`, as its .col marks): (x east, y up, z south).
# A script working in Blender's space (X east, Y north, Z up) turns its points with pnt_b((X, Y, Z)) = (X, Z, -Y).
# yaw: radians, forward = (sin yaw, ., -cos yaw) - 0 north, pi/2 east, pi south, -pi/2 west.
# Two scripts may write one package's file: each writes its own SECTION (paint_write(..., section='taxi')) and keeps
# the other sections of the file as they are.
import math as _pm
import os as _po

PAINT = []          # the items, as lines of the file


def pnt_b(p):
    """Blender (X, Y, Z) -> the package frame (x, y, z)."""
    return (p[0], p[2], -p[1])


def _pt(p):
    return '%.3f %.3f %.3f' % (p[0], p[1], p[2])


def _opts(dash=None, wear=None, order=None, any_surface=False, range=None):
    """range: metres the item is drawn to (engine/paint.h `range R`; None: by its size - 1500 x its finest feature)."""
    s = ''
    if dash: s += ' dash %.2f %.2f' % dash
    if wear is not None: s += ' wear %.2f' % wear
    if order is not None: s += ' order %d' % order
    if any_surface: s += ' surface any'
    if range is not None: s += ' range %.0f' % range
    return s


def p_line(a, b, width, colour, **o):
    PAINT.append('line %s  %s  %.3f %s%s' % (_pt(a), _pt(b), width, colour, _opts(**o)))


def p_polyline(pts, width, colour, **o):
    PAINT.append('polyline %.3f %s%s n %d  %s' % (width, colour, _opts(**o), len(pts), '  '.join(_pt(p) for p in pts)))


def p_fill(pts, colour, **o):
    PAINT.append('fill %s%s n %d  %s' % (colour, _opts(**o), len(pts), '  '.join(_pt(p) for p in pts)))


def p_hatch(pts, width, spacing, angle_deg, colour, **o):
    """Stripes `width` wide, `spacing` apart, at angle_deg from the frame's +x toward +z, inside the polygon."""
    PAINT.append('hatch %.3f %.3f %.2f %s%s n %d  %s' % (width, spacing, angle_deg, colour, _opts(**o), len(pts), '  '.join(_pt(p) for p in pts)))


def p_zebra(c, yaw, length, width, stripe, gap, colour, **o):
    PAINT.append('zebra %s  %.5f %.3f %.3f %.3f %.3f %s%s' % (_pt(c), yaw, length, width, stripe, gap, colour, _opts(**o)))


def p_arrow(c, yaw, kind, length, colour, **o):
    PAINT.append('arrow %s  %.5f %s %.3f %s%s' % (_pt(c), yaw, kind, length, colour, _opts(**o)))


def p_text(c, yaw, height, colour, s, **o):
    PAINT.append('text %s  %.5f %.3f %s%s "%s"' % (_pt(c), yaw, height, colour, _opts(**o), s.upper()))


def p_symbol(c, yaw, size, kind, colour, **o):
    PAINT.append('symbol %s  %.5f %.3f %s %s%s' % (_pt(c), yaw, size, kind, colour, _opts(**o)))


def p_rect(x0, z0, x1, z1, y, colour, yfun=None, seg=40.0, knees=(), **o):
    """An axis-aligned rectangle of paint in the frame's plan (x, z): a stripe along its longer side. y: its height, or
    yfun(x, z) for a surface that slopes (then it is cut every `seg` metres and at every x / z in `knees`)."""
    x0, x1 = min(x0, x1), max(x0, x1); z0, z1 = min(z0, z1), max(z0, z1)
    along_x = (x1 - x0) >= (z1 - z0)
    w = (z1 - z0) if along_x else (x1 - x0)
    a, b = (x0, x1) if along_x else (z0, z1)
    m = 0.5 * (z0 + z1) if along_x else 0.5 * (x0 + x1)
    ts = [a, b]
    if yfun is not None:
        n = max(1, int(_pm.ceil((b - a) / seg)))
        ts += [a + (b - a) * i / n for i in range(1, n)]
        ts += [k for k in knees if a < k < b]
    ts = sorted(set(round(t, 4) for t in ts))
    def P(t):
        x, z = (t, m) if along_x else (m, t)
        return (x, yfun(x, z) if yfun else y, z)
    if len(ts) == 2: p_line(P(ts[0]), P(ts[1]), w, colour, **o)
    else: p_polyline([P(t) for t in ts], w, colour, **o)


def paint_count():
    """(items, fill + hatch polygons) - the engine takes at most 64 polygons a package per atlas layer."""
    return len(PAINT), sum(1 for l in PAINT if l.startswith('fill ') or l.startswith('hatch '))


def paint_write(path, seed, comment, section=None):
    """Writes the package's paint file: the header, then the items. With `section`, only that section of the file is
    written anew; the file's other sections stay as they are (two scripts, one package)."""
    keep = []
    if section and _po.path.exists(path):
        cur, lines = None, open(path).read().splitlines()
        for ln in lines:
            if ln.startswith('# [section ') and ln.endswith(']'): cur = ln[len('# [section '):-1];
            if cur is not None and cur != section: keep.append(ln)
            if ln.startswith('# [end ') and ln.endswith(']'): cur = None
    with open(path, 'w', newline='\n') as f:
        f.write('vibe-paint 1\nwear_seed %d\n' % seed)
        for c in comment.split('\n'): f.write('# %s\n' % c)
        if section:
            for ln in keep: f.write(ln + '\n')
            f.write('# [section %s]\n' % section)
        for ln in PAINT: f.write(ln + '\n')
        if section: f.write('# [end %s]\n' % section)
    n, polys = paint_count()
    print('PAINT %s: %d items, %d polygons%s' % (path, n, polys, (' (section %s)' % section) if section else ''))
