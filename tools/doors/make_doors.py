# The door kit (2026-12-04): run in Blender -
#   blender -b --python tools/doors/make_doors.py
# Writes assets/doors/kit.mesh (every door leaf of the world, each design once, with the frame it hangs in),
# assets/doors/kit.txt (the designs' sizes) and assets/doors/kit.blend.
#
# The owner: "all doors in the game should be open or closed. and with 'e' we can open doors." A door is ONE
# kind of thing everywhere (src/npc/door.h, vk_engine/doors.cpp): the building's script says where a door hangs
# (tools/doors/door_lib.py -> assets/<site>/<x>.doors) and names a design of this kit; the engine hangs the
# design's leaf on the hinge and moves it.
#
# A design's frame: origin = the foot of the hinge edge, in the leaf's middle plane. +X along the shut leaf,
# Z up, Y through its thickness (+Y = the side the game calls -z of the leaf: door.h face() is -Y here).
# Game coordinates: x = X, y = Z, z = -Y (as every model here).
# Groups: "<design>.leaf.<material>" moves with the door, "<design>.frame.<material>" stays (the frame, the
# track, the lintel box). Materials (doors.cpp kDoorLooks): paint (the leaf's colour - each door gives its own),
# trim (the frame's paint), steel, chrome, black, glass, sign_w / sign_b (a sign's white and blue), wood, iron,
# rubber.
# A door of another size than its design is the design scaled along X and Z (the engine does it: up to a
# fifth either way reads right; the garage door is made to be stretched in X).
import bpy, bmesh, math, os

_here = os.path.dirname(os.path.abspath(__file__))
_src = open(os.path.join(os.path.dirname(_here), 'signal', 'make_signal.py')).read()
exec(_src[:_src.index('\n# The heads:')])       # (the helpers: tri, quad, quad2, box, rbox, cyl, write, to_blend, G)
OUT = os.path.join(os.path.dirname(os.path.dirname(_here)), 'assets', 'doors')
os.makedirs(OUT, exist_ok=True)

SIZES = {}          # design -> (w, h, thick)
T = 0.045           # a leaf's thickness


def grp(design, part, mat): return '%s.%s.%s' % (design, part, mat)


def frame(d, w, h, depth=0.14, fw=0.055, stop=True):
    """The frame a hinged leaf hangs in: two jambs and a head, a stop the leaf shuts against."""
    g = grp(d, 'frame', 'trim')
    box(g, (-fw, -depth / 2, 0.0), (-0.004, depth / 2, h + fw))
    box(g, (w + 0.004, -depth / 2, 0.0), (w + fw, depth / 2, h + fw))
    box(g, (-fw, -depth / 2, h + 0.004), (w + fw, depth / 2, h + fw))
    if stop:        # (the rebate: on the side the leaf does not swing to, +Y)
        box(g, (-0.004, T / 2 + 0.002, 0.0), (0.012, T / 2 + 0.02, h + 0.004))
        box(g, (w - 0.012, T / 2 + 0.002, 0.0), (w + 0.004, T / 2 + 0.02, h + 0.004))
        box(g, (-0.004, T / 2 + 0.002, h - 0.012), (w + 0.004, T / 2 + 0.02, h + 0.004))
    # the threshold: a strip of metal across the floor
    box(grp(d, 'frame', 'steel'), (0.0, -depth / 2 + 0.01, 0.0), (w, depth / 2 - 0.01, 0.008))


def hinges(d, h, n=3, mat='chrome'):
    """Butt hinges: their knuckles stand out on the -Y side (the side the leaf swings to)."""
    g = grp(d, 'leaf', mat)
    zs = [0.22, h - 0.22] if n == 2 else [0.22, 0.5 * h, h - 0.22]
    for z in zs:
        cyl(g, (-0.004, -T / 2 - 0.008, z - 0.05), (-0.004, -T / 2 - 0.008, z + 0.05), 0.009, 8)
        box(g, (0.0, -T / 2 - 0.004, z - 0.05), (0.035, -T / 2, z + 0.05))


def lever(d, w, z=1.03, mat='chrome', plate=True):
    """A lever handle on both faces, a long back plate with a keyhole."""
    g = grp(d, 'leaf', mat)
    x = w - 0.065
    for s in (1.0, -1.0):
        y0 = s * T / 2
        if plate:
            y_lo, y_hi = sorted((y0, y0 + s * 0.008))
            rbox(g, (x - 0.022, y_lo, z - 0.11), (x + 0.022, y_hi, z + 0.06), 0.004, 2)
            cyl(grp(d, 'leaf', 'black'), (x, y0 + s * 0.008, z - 0.07), (x, y0 + s * 0.010, z - 0.07), 0.006, 8)
        cyl(g, (x, y0, z), (x, y0 + s * 0.055, z), 0.010, 10)
        cyl(g, (x, y0 + s * 0.048, z), (x - 0.125, y0 + s * 0.048, z), 0.009, 10)
        cyl(g, (x - 0.125, y0 + s * 0.048, z), (x - 0.125, y0 + s * 0.030, z), 0.009, 8)


def pull(d, w, z0=0.85, z1=1.25, mat='chrome', x=None):
    """A bar handle on both faces (a shop's door)."""
    g = grp(d, 'leaf', mat)
    x = w - 0.09 if x is None else x
    for s in (1.0, -1.0):
        y = s * (T / 2 + 0.05)
        cyl(g, (x, y, z0), (x, y, z1), 0.013, 10)
        for z in (z0 + 0.06, z1 - 0.06):
            cyl(g, (x, s * T / 2, z), (x, y, z), 0.008, 8)


def closer(d, w, h):
    """An overhead closer: its body on the leaf's -Y face, its arm to the head of the frame."""
    box(grp(d, 'leaf', 'steel'), (0.06, -T / 2 - 0.05, h - 0.13), (0.30, -T / 2, h - 0.07))
    box(grp(d, 'leaf', 'steel'), (0.26, -T / 2 - 0.035, h - 0.065), (0.30, -T / 2 - 0.015, h - 0.03))
    box(grp(d, 'frame', 'steel'), (0.26, -T / 2 - 0.045, h - 0.03), (0.52, -T / 2 - 0.01, h - 0.012))     # (the arm, folded along the head)


def panel_leaf(d, w, h, mat='paint', panels=((0.14, 0.62), (0.76, 0.48)), glass=None, cols=2):
    """A panelled leaf: a slab with raised fields (or lights of glass) in rows; `panels`: rows as (z0 share,
    height share) of the leaf; glass: the rows that are glazed."""
    glass = glass or ()
    g = grp(d, 'leaf', mat)
    st = 0.11                                             # the stiles' width
    solid_rows = [i for i in range(len(panels)) if i not in glass]
    if not glass:
        rbox(g, (0.0, -T / 2, 0.0), (w, T / 2, h), 0.004, 2)
    else:
        # stiles and rails round the lights
        rbox(g, (0.0, -T / 2, 0.0), (st, T / 2, h), 0.004, 2)
        rbox(g, (w - st, -T / 2, 0.0), (w, T / 2, h), 0.004, 2)
        edges = [0.0]
        for (z0, zh) in panels: edges += [z0 * h, (z0 + zh) * h]
        edges.append(h)
        for i in range(0, len(edges), 2):
            if edges[i + 1] - edges[i] > 0.01: box(g, (st, -T / 2, edges[i]), (w - st, T / 2, edges[i + 1]))
    for i, (z0, zh) in enumerate(panels):
        a, b = z0 * h, (z0 + zh) * h
        cw = (w - 2 * st - (cols - 1) * 0.07) / cols
        for c in range(cols):
            x0 = st + c * (cw + 0.07)
            if i in glass:
                if c < cols - 1: box(g, (x0 + cw, -T / 2, a), (x0 + cw + 0.07, T / 2, b))       # (the bar between two lights)
                quad2(grp(d, 'leaf', 'glass'), (x0, 0.0, a), (x0 + cw, 0.0, a), (x0 + cw, 0.0, b), (x0, 0.0, b))
                for s in (1.0, -1.0):                      # (the beads)
                    y0, y1 = sorted((s * 0.006, s * T / 2))
                    box(g, (x0, y0, a), (x0 + 0.012, y1, b)); box(g, (x0 + cw - 0.012, y0, a), (x0 + cw, y1, b))
                    box(g, (x0, y0, a), (x0 + cw, y1, a + 0.012)); box(g, (x0, y0, b - 0.012), (x0 + cw, y1, b))
            else:
                for s in (1.0, -1.0):                      # (a raised field on each face, a groove round it)
                    y0, y1 = sorted((s * T / 2, s * (T / 2 + 0.006)))
                    rbox(g, (x0 + 0.03, y0, a + 0.03), (x0 + cw - 0.03, y1, b - 0.03), 0.004, 2)


def flush_leaf(d, w, h, mat='paint', vision=None, kick=True):
    """A flush leaf (steel, laminate); vision: (x0, x1, z0, z1) a wired-glass panel; a kick plate at its foot."""
    g = grp(d, 'leaf', mat)
    if vision is None:
        rbox(g, (0.0, -T / 2, 0.0), (w, T / 2, h), 0.003, 2)
    else:
        x0, x1, z0, z1 = vision
        box(g, (0.0, -T / 2, 0.0), (x0, T / 2, h)); box(g, (x1, -T / 2, 0.0), (w, T / 2, h))
        box(g, (x0, -T / 2, 0.0), (x1, T / 2, z0)); box(g, (x0, -T / 2, z1), (x1, T / 2, h))
        quad2(grp(d, 'leaf', 'glass'), (x0, 0.0, z0), (x1, 0.0, z0), (x1, 0.0, z1), (x0, 0.0, z1))
        for s in (1.0, -1.0):
            y0, y1 = sorted((s * T / 2, s * (T / 2 + 0.005)))
            for (a, b) in (((x0 - 0.02, z0 - 0.02), (x1 + 0.02, z0)), ((x0 - 0.02, z1), (x1 + 0.02, z1 + 0.02)),
                           ((x0 - 0.02, z0), (x0, z1)), ((x1, z0), (x1 + 0.02, z1))):
                box(grp(d, 'leaf', 'steel'), (a[0], y0, a[1]), (b[0], y1, b[1]))
    if kick:
        for s in (1.0, -1.0):
            y0, y1 = sorted((s * T / 2, s * (T / 2 + 0.002)))
            box(grp(d, 'leaf', 'steel'), (0.02, y0, 0.02), (w - 0.02, y1, 0.24))


def sign(d, w, z, what, mat_bg='sign_b'):
    """A small square sign on the +Y face... on both faces: 'w' a woman, 'm' a man, 'bolt' danger, 'bar' no entry,
    'staff' a plain plate with a line of text as bars."""
    for s in (1.0, -1.0):
        f = lambda x, zz, dy=0.0: (w / 2 + s * x, s * (T / 2 + 0.004 + dy), zz)
        y0, y1 = sorted((s * (T / 2), s * (T / 2 + 0.004)))
        rbox(grp(d, 'leaf', mat_bg), (w / 2 - 0.085, y0, z - 0.085), (w / 2 + 0.085, y1, z + 0.085), 0.002, 1)
        gw = grp(d, 'leaf', 'sign_w')
        def flat(pts):
            ps = [f(x, zz, 0.0008) for (x, zz) in pts]
            for i in range(1, len(ps) - 1):
                if s > 0: tri(gw, ps[0], ps[i + 1], ps[i])
                else: tri(gw, ps[0], ps[i], ps[i + 1])
        def disc(cx, cz, r, n=12):
            flat([(cx + r * math.cos(TAU * i / n), cz + r * math.sin(TAU * i / n)) for i in range(n)])
        if what in ('w', 'm'):
            disc(0.0, z + 0.052, 0.016)
            if what == 'w': flat([(-0.012, z + 0.03), (0.012, z + 0.03), (0.04, z - 0.03), (-0.04, z - 0.03)])       # a dress
            else: flat([(-0.026, z + 0.03), (0.026, z + 0.03), (0.022, z - 0.025), (-0.022, z - 0.025)])
            flat([(-0.02, z - 0.03), (-0.004, z - 0.03), (-0.004, z - 0.07), (-0.02, z - 0.07)])
            flat([(0.004, z - 0.03), (0.02, z - 0.03), (0.02, z - 0.07), (0.004, z - 0.07)])
        elif what == 'bolt':
            flat([(0.012, z + 0.06), (-0.03, z - 0.005), (-0.004, z - 0.005)]); flat([(0.004, z + 0.005), (0.03, z + 0.005), (-0.012, z - 0.06)])
        elif what == 'bar':
            flat([(-0.055, z - 0.014), (0.055, z - 0.014), (0.055, z + 0.014), (-0.055, z + 0.014)])
        else:
            for k, ln in enumerate((0.10, 0.07, 0.085)):
                zz = z + 0.035 - 0.035 * k
                flat([(-0.05, zz - 0.007), (-0.05 + ln, zz - 0.007), (-0.05 + ln, zz + 0.007), (-0.05, zz + 0.007)])


# ---------------------------------------------------------------- the designs
def d_steel(name='steel', w=1.0, h=2.1, what='staff', bg='sign_w'):
    """A steel service door: flush, a kick plate, a closer, a lever, a sign."""
    SIZES[name] = (w, h, T)
    frame(name, w, h)
    flush_leaf(name, w, h)
    hinges(name, h); lever(name, w); closer(name, w, h)
    if what: sign(name, w, 1.60, what, bg)


def d_office(name='office', w=1.1, h=2.2):
    """An office's door: flush, a narrow vision panel beside the lever, a closer."""
    SIZES[name] = (w, h, T)
    frame(name, w, h)
    flush_leaf(name, w, h, vision=(w - 0.34, w - 0.16, 1.05, 1.80), kick=False)
    hinges(name, h); lever(name, w); closer(name, w, h)


def d_wc(name, what):
    SIZES[name] = (1.0, 1.95, T)
    frame(name, 1.0, 1.95)
    flush_leaf(name, 1.0, 1.95)
    hinges(name, 1.95); lever(name, 1.0); closer(name, 1.0, 1.95)
    sign(name, 1.0, 1.55, what)
    # (the bolt's indicator under the lever)
    for s in (1.0, -1.0):
        cyl(grp(name, 'leaf', 'chrome'), (1.0 - 0.065, s * T / 2, 0.90), (1.0 - 0.065, s * (T / 2 + 0.006), 0.90), 0.02, 12)


def d_room(name='room', w=0.92, h=2.05):
    """A house's interior door: four fields, a lever."""
    SIZES[name] = (w, h, 0.04)
    frame(name, w, h, depth=0.12, fw=0.06)
    panel_leaf(name, w, h, panels=((0.10, 0.36), (0.52, 0.40)))
    hinges(name, h, 2); lever(name, w, plate=False)
    for s in (1.0, -1.0):                                   # (a round rose instead of the plate)
        cyl(grp(name, 'leaf', 'chrome'), (w - 0.065, s * T / 2, 1.03), (w - 0.065, s * (T / 2 + 0.006), 1.03), 0.026, 12)


def d_front(name='front', w=1.0, h=2.1, glazed=False):
    """A house's front door: fields below, two small lights (or one tall light) above; a pull, a letter plate."""
    SIZES[name] = (w, h, T)
    frame(name, w, h, depth=0.16, fw=0.07)
    if glazed: panel_leaf(name, w, h, panels=((0.08, 0.26), (0.40, 0.52)), glass=(1,), cols=1)
    else: panel_leaf(name, w, h, panels=((0.08, 0.30), (0.44, 0.24), (0.74, 0.18)), glass=(2,))
    hinges(name, h); lever(name, w)
    for s in (1.0, -1.0):                                   # (the letter plate, a cylinder lock over the lever)
        y0, y1 = sorted((s * T / 2, s * (T / 2 + 0.006)))
        rbox(grp(name, 'leaf', 'chrome'), (w / 2 - 0.13, y0, 0.36 * h + 0.012), (w / 2 + 0.13, y1, 0.36 * h + 0.062), 0.003, 1)
        cyl(grp(name, 'leaf', 'chrome'), (w - 0.065, s * T / 2, 1.22), (w - 0.065, s * (T / 2 + 0.012), 1.22), 0.016, 10)
    box(grp(name, 'leaf', 'rubber'), (0.0, -T / 2 - 0.004, 0.0), (w, -T / 2, 0.03))       # (the weather strip)


def d_plank(name='plank', w=1.0, h=2.08):
    """A ledged plank door (a stone house, a guard hut): boards, three ledges and a brace on the inside, a latch."""
    SIZES[name] = (w, h, T)
    frame(name, w, h, depth=0.16, fw=0.07)
    n = 6
    for i in range(n):
        rbox(grp(name, 'leaf', 'paint'), (i * w / n + 0.002, -T / 2 + 0.01, 0.0), ((i + 1) * w / n - 0.002, T / 2, h), 0.004, 1)
    for z in (0.22, 0.5 * h, h - 0.22):
        box(grp(name, 'leaf', 'paint'), (0.03, -T / 2 - 0.012, z - 0.06), (w - 0.03, -T / 2 + 0.01, z + 0.06))
    for z in (0.22, h - 0.22):                              # (strap hinges on the face)
        box(grp(name, 'leaf', 'iron'), (-0.01, T / 2, z - 0.02), (0.55 * w, T / 2 + 0.006, z + 0.02))
        cyl(grp(name, 'leaf', 'iron'), (-0.006, T / 2 + 0.004, z - 0.04), (-0.006, T / 2 + 0.004, z + 0.04), 0.011, 8)
    lever(name, w, mat='iron')


def d_chapel(name='chapel', w=1.31, h=2.5):
    """The chapel's door: oak boards under a round arch, iron straps, a ring."""
    SIZES[name] = (w, h, 0.07)
    t = 0.07
    r = w / 2
    spring = h - r
    n = 7
    g = grp(name, 'leaf', 'wood')
    for i in range(n):
        x0, x1 = i * w / n + 0.003, (i + 1) * w / n - 0.003
        top = lambda x: spring + math.sqrt(max(r * r - (x - r) ** 2, 0.0))
        z0, z1 = top(x0), top(x1)
        for (ya, yb) in ((-t / 2, t / 2),):
            quad(g, (x0, ya, 0.0), (x1, ya, 0.0), (x1, ya, z1), (x0, ya, z0))
            quad(g, (x1, yb, 0.0), (x0, yb, 0.0), (x0, yb, z0), (x1, yb, z1))
            quad(g, (x0, yb, 0.0), (x0, ya, 0.0), (x0, ya, z0), (x0, yb, z0))
            quad(g, (x1, ya, 0.0), (x1, yb, 0.0), (x1, yb, z1), (x1, ya, z1))
            quad(g, (x0, ya, z0), (x1, ya, z1), (x1, yb, z1), (x0, yb, z0))
            quad(g, (x0, yb, 0.0), (x1, yb, 0.0), (x1, ya, 0.0), (x0, ya, 0.0))
    gi = grp(name, 'leaf', 'iron')
    for z in (0.35, 1.15, 1.85):
        for s in (1.0, -1.0):
            y0, y1 = sorted((s * t / 2, s * (t / 2 + 0.008)))
            box(gi, (-0.01, y0, z - 0.03), (0.78 * w, y1, z + 0.03))
            for k in range(5):
                cyl(gi, (0.08 + k * 0.2, s * (t / 2 + 0.008), z), (0.08 + k * 0.2, s * (t / 2 + 0.016), z), 0.012, 6)
        cyl(gi, (-0.008, -t / 2 - 0.012, z - 0.06), (-0.008, -t / 2 - 0.012, z + 0.06), 0.014, 8)
    for s in (1.0, -1.0):                                   # the ring
        y = s * (t / 2 + 0.02)
        cyl(gi, (w - 0.16, s * t / 2, 1.12), (w - 0.16, y, 1.12), 0.02, 8)
        for k in range(12):
            a0, a1 = TAU * k / 12, TAU * (k + 1) / 12
            cyl(gi, (w - 0.16 + 0.06 * math.cos(a0), y, 1.06 + 0.06 * math.sin(a0)), (w - 0.16 + 0.06 * math.cos(a1), y, 1.06 + 0.06 * math.sin(a1)), 0.006, 5, False)


def d_glass_swing(name='shop', w=1.05, h=2.4):
    """A shop's or a diner's door: glass in a slim steel frame, a push bar across, a closer."""
    SIZES[name] = (w, h, T)
    frame(name, w, h, depth=0.10, fw=0.05, stop=False)
    g = grp(name, 'leaf', 'steel')
    st = 0.06
    box(g, (0.0, -T / 2, 0.0), (st, T / 2, h)); box(g, (w - st, -T / 2, 0.0), (w, T / 2, h))
    box(g, (st, -T / 2, 0.0), (w - st, T / 2, 0.16)); box(g, (st, -T / 2, h - st), (w - st, T / 2, h))
    quad2(grp(name, 'leaf', 'glass'), (st, 0.0, 0.16), (w - st, 0.0, 0.16), (w - st, 0.0, h - st), (st, 0.0, h - st))
    for s in (1.0, -1.0):                                   # (the push bar, and a pull on it)
        y = s * (T / 2 + 0.045)
        cyl(grp(name, 'leaf', 'chrome'), (0.05, y, 1.05), (w - 0.05, y, 1.05), 0.014, 10)
        for x in (0.06, w - 0.06):
            cyl(grp(name, 'leaf', 'chrome'), (x, s * T / 2, 1.05), (x, y, 1.05), 0.009, 8)
        # (a sticker: opening hours - a white plate with lines)
        y0, y1 = sorted((s * 0.002, s * 0.004))
        box(grp(name, 'leaf', 'sign_w'), (w / 2 - 0.12, y0, 1.42), (w / 2 + 0.12, y1, 1.60))
    hinges(name, h, 3, 'steel'); closer(name, w, h)


def d_glass_slide(name='slide', w=1.1, h=2.25):
    """An automatic sliding leaf: glass with slim rails, a stripe at hand height; its track and sensor above."""
    SIZES[name] = (w, h, 0.03)
    t = 0.03
    g = grp(name, 'leaf', 'chrome')
    box(g, (0.0, -t / 2, 0.0), (w, t / 2, 0.09)); box(g, (0.0, -t / 2, h - 0.07), (w, t / 2, h))
    box(g, (0.0, -t / 2, 0.09), (0.035, t / 2, h - 0.07)); box(g, (w - 0.035, -t / 2, 0.09), (w, t / 2, h - 0.07))
    quad2(grp(name, 'leaf', 'glass'), (0.035, 0.0, 0.09), (w - 0.035, 0.0, 0.09), (w - 0.035, 0.0, h - 0.07), (0.035, 0.0, h - 0.07))
    for s in (1.0, -1.0):
        y0, y1 = sorted((s * 0.002, s * 0.0035))
        box(grp(name, 'leaf', 'sign_w'), (0.035, y0, 1.02), (w - 0.035, y1, 1.07))
        box(grp(name, 'leaf', 'sign_w'), (0.035, y0, 1.50), (w - 0.035, y1, 1.52))
    box(grp(name, 'leaf', 'rubber'), (w - 0.006, -t / 2, 0.09), (w + 0.004, t / 2, h - 0.07))


def d_garage(name='garage', w=2.8, h=2.2):
    """A sectional garage door: four ribbed sections, a handle; it rolls up under the lintel."""
    SIZES[name] = (w, h, 0.045)
    g = grp(name, 'leaf', 'paint')
    n = 4
    for i in range(n):
        z0, z1 = i * h / n, (i + 1) * h / n
        rbox(g, (0.0, -0.02, z0 + 0.004), (w, 0.02, z1 - 0.004), 0.006, 1)
        for k in range(1, 4):                               # (pressed ribs along each section)
            zz = z0 + k * (z1 - z0) / 4
            box(g, (0.03, 0.02, zz - 0.012), (w - 0.03, 0.026, zz + 0.012))
            box(g, (0.03, -0.026, zz - 0.012), (w - 0.03, -0.02, zz + 0.012))
    box(grp(name, 'leaf', 'rubber'), (0.0, -0.02, 0.0), (w, 0.02, 0.012))
    for s in (1.0, -1.0):
        y0 = s * 0.026
        cyl(grp(name, 'leaf', 'chrome'), (w / 2 - 0.09, y0, 0.52), (w / 2 - 0.09, y0 + s * 0.035, 0.52), 0.008, 8)
        cyl(grp(name, 'leaf', 'chrome'), (w / 2 + 0.09, y0, 0.52), (w / 2 + 0.09, y0 + s * 0.035, 0.52), 0.008, 8)
        cyl(grp(name, 'leaf', 'chrome'), (w / 2 - 0.09, y0 + s * 0.035, 0.52), (w / 2 + 0.09, y0 + s * 0.035, 0.52), 0.009, 8)
        cyl(grp(name, 'leaf', 'chrome'), (w / 2, y0, 0.74), (w / 2, y0 + s * 0.01, 0.74), 0.02, 10)       # (the lock)
    # the guides at both sides stay
    gf = grp(name, 'frame', 'steel')
    box(gf, (-0.03, -0.03, 0.0), (0.0, 0.03, h)); box(gf, (w, -0.03, 0.0), (w + 0.03, 0.03, h))


def d_ward(name='ward', w=0.95, h=2.1):
    """One leaf of a hospital's double doors: flush laminate, a tall vision panel, a push plate and a pull, a
    steel kick plate and a bumper rail for the trolleys."""
    SIZES[name] = (w, h, T)
    frame(name, w, h, depth=0.16, fw=0.06, stop=False)
    flush_leaf(name, w, h, vision=(w - 0.36, w - 0.14, 1.0, 1.75))
    hinges(name, h, 3, 'steel')
    for s in (1.0, -1.0):
        y0, y1 = sorted((s * T / 2, s * (T / 2 + 0.003)))
        rbox(grp(name, 'leaf', 'steel'), (w - 0.52, y0, 0.98), (w - 0.40, y1, 1.34), 0.004, 1)        # (the push plate)
        y0, y1 = sorted((s * T / 2, s * (T / 2 + 0.018)))
        box(grp(name, 'leaf', 'rubber'), (0.02, y0, 0.80), (w - 0.02, y1, 0.90))                       # (the bumper rail)
    pull(name, w, 1.0, 1.32, 'steel', x=w - 0.08)


def d_hangar(name='hangar', w=13.333, h=10.8, t=0.30):
    """A hangar's sliding leaf: a steel frame clad in ribbed sheet, a band of windows, wheels on a floor rail,
    a hazard stripe at its foot."""
    SIZES[name] = (w, h, t)
    g = grp(name, 'leaf', 'paint')
    box(g, (0.0, -t / 2 + 0.04, 0.28), (w, t / 2 - 0.04, h))
    n = 20
    for i in range(n):                                       # (the sheet's ribs on both faces)
        x = (i + 0.5) * w / n
        for s in (1.0, -1.0):
            y0, y1 = sorted((s * (t / 2 - 0.04), s * (t / 2 - 0.005)))
            box(g, (x - 0.06, y0, 0.30), (x + 0.06, y1, h - 0.30))
    gs = grp(name, 'leaf', 'steel')
    for (a, b) in (((0.0, 0.10), (w, 0.30)), ((0.0, h - 0.30), (w, h)), ((0.0, 0.30), (0.20, h - 0.30)), ((w - 0.20, 0.30), (w, h - 0.30))):
        box(gs, (a[0], -t / 2, a[1]), (b[0], t / 2, b[1]))
    for k in range(1, 4):                                    # (rails across)
        box(gs, (0.20, -t / 2, k * h / 4 - 0.08), (w - 0.20, t / 2, k * h / 4 + 0.08))
    for i in range(6):                                       # (a band of windows at eye height and above)
        x0 = 0.9 + i * (w - 1.8) / 6 + 0.35
        x1 = x0 + (w - 1.8) / 6 - 0.7
        for s in (1.0, -1.0):
            y0, y1 = sorted((s * (t / 2 - 0.004), s * (t / 2 + 0.012)))
            box(grp(name, 'leaf', 'black'), (x0 - 0.05, y0, 3.05), (x1 + 0.05, y1, 4.25))
            y0, y1 = sorted((s * (t / 2 + 0.012), s * (t / 2 + 0.016)))
            box(grp(name, 'leaf', 'glass'), (x0, y0, 3.10), (x1, y1, 4.20))
    for s in (1.0, -1.0):                                    # (the hazard stripe: black blocks on the painted foot)
        y0, y1 = sorted((s * t / 2, s * (t / 2 + 0.004)))
        for i in range(0, 26, 2):
            box(grp(name, 'leaf', 'black'), (i * w / 26, y0, 0.30), ((i + 1) * w / 26, y1, 0.75))
        # a grab handle at each end
        for x in (0.45, w - 0.45):
            cyl(grp(name, 'leaf', 'chrome'), (x, s * (t / 2 + 0.07), 1.0), (x, s * (t / 2 + 0.07), 1.5), 0.02, 8)
            for z in (1.05, 1.45): cyl(grp(name, 'leaf', 'chrome'), (x, s * t / 2, z), (x, s * (t / 2 + 0.07), z), 0.012, 6)
    for x in (1.2, w / 2, w - 1.2):                          # (the wheels)
        cyl(grp(name, 'leaf', 'iron'), (x, -0.07, 0.11), (x, 0.07, 0.11), 0.11, 12)


d_steel('steel', what='staff', bg='sign_w')
d_steel('plant', what='bolt', bg='sign_y' if False else 'sign_b')
d_office()
d_wc('wc_w', 'w'); d_wc('wc_m', 'm')
d_room()
d_front('front'); d_front('front_g', glazed=True)
d_plank()
d_chapel()
d_glass_swing()
d_glass_slide()
d_garage()
d_ward()
d_hangar()
d_glass_slide('slide_tall', 1.4, 2.7)
d_glass_swing('lobby', 1.3, 2.93)
d_office('cabin', 0.96, 2.02)
d_plank('keep', 1.4, 2.6)

# THE OTHER HAND: a leaf that swings the other way has its knuckles and its closer on the other face - each design
# once more, mirrored through its middle plane ("<design>~": doors.cpp takes it for a leaf whose yaw grows as it opens).
for g in list(G.keys()):
    d, rest = g.split('.', 1)
    v = G[g]
    out = []
    for i in range(0, len(v), 3):
        for (p, nn, uv) in (v[i], v[i + 2], v[i + 1]):
            out.append((Vector((p.x, -p.y, p.z)), Vector((nn.x, -nn.y, nn.z)), uv))
    G[d + '~.' + rest] = out

n = write('kit.mesh')
with open(os.path.join(OUT, 'kit.txt'), 'w') as f:
    f.write('# the door kit\'s designs: name, width, height, thickness (m) - tools/doors/make_doors.py\n')
    for k, (w, h, t) in SIZES.items(): f.write('design %s %.3f %.3f %.3f\n' % (k, w, h, t))
to_blend('doors')
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(OUT, 'kit.blend'))
print('door kit: %d designs, %d triangles' % (len(SIZES), n))
