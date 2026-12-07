# THE BEACH'S DRESSING, second round (2026-12-07). Not run by itself: exec'd by tools/beach/make_beach.py after
# beach_lib.py and sign_lib.py. The owner's list:
#   "in the evening make some nice lanterns on the road to the beach club"   -> path_lights()
#   "make the name of the beach club in neon"                                 -> neon_sign(), NEON
#   "add an info board at the beach with some fun facts ..."                  -> info_board()
#   "add some more decoration. high quality."                                 -> decoration()
#   "there are some dunes behind the beach bar ... like artificial balls"     -> dune_field()
# Everything here draws from its OWN random stream (RD): the older parts of the model keep theirs.
RD = random.Random(20261207)
NEON = []            # the neon signs' boxes (game space, from the place's origin): beach.col `neon` lines - places/beach.cpp lights them


# ================================================================================================ the lanterns
def lantern_post(x, y, z0, top, arm, light=True):
    """A weathered pole set in the ground with a rope lashing, an arm toward `arm` (a unit (x, y)) and a woven
    rattan lantern hanging from it - a warm bulb inside, lit from dusk (`bulb`: the bar's own lamps' material).
    Returns where a festoon string is hooked (the pole's top)."""
    tube(DARK, (x, y, z0), (x, y, top + 0.08), 0.055, 0.045, 8)
    lathe(DARK, (x, y, top + 0.08), [(0.045, 0.0), (0.05, 0.02), (0.0, 0.07)], 8)
    rope('rope', [(x + 0.06 * math.cos(a), y + 0.06 * math.sin(a), top - 0.32 + 0.011 * a) for a in [k * 0.9 for k in range(16)]], 0.01, 4)
    ax, ay = arm
    ex, ey = x + ax * 0.42, y + ay * 0.42
    beam(DARK, (x + ax * 0.04, y + ay * 0.04, top - 0.22), (ex, ey, top - 0.22), 0.045, 0.06)
    beam(DARK, (x + ax * 0.04, y + ay * 0.04, top - 0.5), (x + ax * 0.3, y + ay * 0.3, top - 0.25), 0.035, 0.035)
    rope('rope', [(ex, ey, top - 0.25), (ex, ey, top - 0.36)], 0.006, 4)
    lz = top - 0.36
    # the lantern: a paper shade (lit from inside at dusk: `paper`) in a cage of six bamboo ribs between two rings,
    # a little dark cap over it
    prof = [(0.07, -0.3), (0.1, -0.27), (0.115, -0.2), (0.11, -0.11), (0.09, -0.05), (0.06, -0.03)]
    lathe('paper', (ex, ey, lz), prof, 10, True, True)
    with zone('d70_lanterns'):
        for i in range(6):
            a = TAU * i / 6
            pts = [(ex + (r + 0.006) * math.cos(a), ey + (r + 0.006) * math.sin(a), lz + z) for (r, z) in prof]
            rope('bamboo', pts, 0.0045, 4)
        for (r, z) in ((0.073, -0.305), (0.063, -0.035)): lathe('bamboo', (ex, ey, lz + z - 0.006), [(r + 0.008, 0.0), (r + 0.008, 0.014)], 10, False, False)
    lathe(DARK, (ex, ey, lz - 0.03), [(0.075, 0.0), (0.05, 0.025), (0.012, 0.03)], 10)
    if light: LIGHT((ex, ey, lz - 0.2), 4)
    BOX((x - 0.06, y - 0.06, z0 + 0.3), (x + 0.06, y + 0.06, top))
    return (x, y, top - 0.05)


def festoon(a, b, pitch=0.48, drop=None):
    """A string of lamps between two hooks: black cable, a socket and a 4 cm warm bulb every half metre."""
    a, b = Vector(a), Vector(b)
    L = (b - a).length
    n = max(3, int(L / pitch))
    pts = sag(a, b, 0.05 * L if drop is None else drop, n)
    with zone('d90_festoon'):
        rope('p_black', pts, 0.0045, 4)
        for p in pts[1:-1]:
            tube('p_black', p, p - Vector((0, 0, 0.035)), 0.009, 0.009, 5)
    for p in pts[1:-1]:
        ball('bulb', p - Vector((0, 0, 0.058)), 0.021, 6, 4, 1.25)


def path_lights(tops):
    """THE WAY DOWN AT DUSK: lantern posts and festoon strings from the car park along the plank path on the bench,
    down the stairway, along the boardwalk and its branch to the bar's north steps. Every post a warm pool of
    light (beach.col `light ... 4`: a cheap light of its own - places/beach.cpp); the strings are lit parts."""
    hooks = []
    with zone('stair'):
        # the plank path on the bench: posts on alternate sides, the strings zig-zag over the walk
        for i, x in enumerate((-65.6, -61.6, -57.6, -53.6, -49.6)):
            s = 1.0 if i % 2 == 0 else -1.0
            g = ground(x)
            hooks.append(lantern_post(x, s * 1.22, g - 0.5, g + 2.75, (0.0, -s)))
        for a, b in zip(hooks[:-1], hooks[1:]): festoon(a, b)
        # down the stairway: posts on its south side every 14 treads, the string along them
        stair = []
        for k in range(2, len(tops) - 2, 14):
            x, top = tops[k]
            stair.append(lantern_post(x + 0.15, -1.07, ground(x + 0.15) - 0.5, top + 2.45, (0.0, 1.0)))
        festoon(hooks[-1], stair[0])
        for a, b in zip(stair[:-1], stair[1:]): festoon(a, b)
        last = stair[-1]
    with zone('walk'):
        # the boardwalk, its north side; the branch to the bar along its east side
        walk = [lantern_post(x, 1.18, ground(x) - 0.5, ground(x) + 2.85, (0.0, -1.0)) for x in (1.6, 7.0, 13.6, 19.6)]
        festoon(last, walk[0])
        for a, b in zip(walk[:-1], walk[1:]): festoon(a, b)
        z12 = ground(12.0)
        branch = [lantern_post(13.25, y, z12 - 0.5, z12 + 2.85, (-1.0, 0.0)) for y in (-5.6, -9.0)]
        festoon(walk[2], branch[0]); festoon(branch[0], branch[1])


# ================================================================================================ neon
# A stroke font for the signs: capitals as the glass is bent - lines and arcs, 1 = the capitals' height.
def _arc(cx, cy, rx, ry, a0, a1, n=10):
    return [(cx + rx * math.cos(math.radians(a0 + (a1 - a0) * i / n)), cy + ry * math.sin(math.radians(a0 + (a1 - a0) * i / n))) for i in range(n + 1)]


NEON_FONT = {
    'T': (0.62, [[(0.0, 1.0), (0.62, 1.0)], [(0.31, 1.0), (0.31, 0.0)]]),
    'H': (0.62, [[(0.0, 0.0), (0.0, 1.0)], [(0.62, 0.0), (0.62, 1.0)], [(0.0, 0.52), (0.62, 0.52)]]),
    'E': (0.5, [[(0.5, 1.0), (0.0, 1.0), (0.0, 0.0), (0.5, 0.0)], [(0.0, 0.52), (0.4, 0.52)]]),
    'I': (0.0, [[(0.0, 0.0), (0.0, 1.0)]]),
    'D': (0.62, [[(0.0, 0.0), (0.0, 1.0), (0.24, 1.0)] + _arc(0.24, 0.5, 0.38, 0.5, 90, -90, 14) + [(0.0, 0.0)]]),
    'L': (0.48, [[(0.0, 1.0), (0.0, 0.0), (0.48, 0.0)]]),
    'N': (0.62, [[(0.0, 0.0), (0.0, 1.0), (0.62, 0.0), (0.62, 1.0)]]),
    'B': (0.56, [[(0.0, 0.0), (0.0, 1.0), (0.3, 1.0)] + _arc(0.3, 0.76, 0.22, 0.24, 90, -90, 8) + [(0.0, 0.52)],
                 [(0.0, 0.52), (0.32, 0.52)] + _arc(0.32, 0.26, 0.24, 0.26, 90, -90, 8) + [(0.0, 0.0)]]),
    'A': (0.64, [[(0.0, 0.0), (0.32, 1.0), (0.64, 0.0)], [(0.12, 0.36), (0.52, 0.36)]]),
    'C': (0.58, [_arc(0.34, 0.5, 0.34, 0.5, 48, 312, 16)]),
    'R': (0.56, [[(0.0, 0.0), (0.0, 1.0), (0.3, 1.0)] + _arc(0.3, 0.75, 0.23, 0.25, 90, -90, 8) + [(0.0, 0.5)], [(0.24, 0.5), (0.56, 0.0)]]),
    ' ': (0.3, []),
}
NEON_GAP = 0.24


def neon_width(s): return sum(NEON_FONT[c][0] for c in s) + NEON_GAP * (len(s) - 1)


def neon_strokes(s, u0, v0, h):
    out, pen = [], u0
    for c in s:
        w, strokes = NEON_FONT[c]
        out += [[(pen + p[0] * h, v0 + p[1] * h) for p in st] for st in strokes]
        pen += (w + NEON_GAP) * h
    return out


def wave_logo(u0, v0, s):
    """The bar's mark: a wave curling over (a spiral into its own crest) and a line of water under it, s metres across."""
    curl = []
    for i in range(29):
        t = i / 28.0
        a = math.radians(200 - 470 * t)                     # (from the trough up over the crest and in)
        r = s * (0.36 - 0.26 * t)
        curl.append((u0 + s * 0.52 + r * math.cos(a), v0 + s * 0.48 + r * math.sin(a)))
    base = [(u0, v0 + s * 0.08)] + [(u0 + s * (0.05 + 0.95 * k / 12.0), v0 + s * (0.08 + 0.05 * math.sin(k * 1.05))) for k in range(13)]
    lead = [(u0, v0 + s * 0.08), (u0 + s * 0.08, v0 + s * 0.3), curl[0]]
    return [lead + curl[1:], base]


def neon_tubes(strokes, P, g, r=0.0085):
    """Glass tubes along the strokes (P(u, v, out) -> a point), held 7 cm off the board on clear standoffs; a dark
    electrode housing at each end of a stroke, where the glass turns back through the board."""
    for st in strokes:
        pts = [P(u, v, 0.07) for (u, v) in st]
        for a, b in zip(pts[:-1], pts[1:]): tube(g, a, b, r, r, 6, caps=False)
        # ITS GLOW ON THE BOARD: two flat bands along the stroke just off the board, the inner brighter (`<g>_h1`, 5 cm),
        # the outer dim (`<g>_h2`, 13 cm) - what a tube's light paints on the board behind it. A 1.7 cm tube is under a
        # pixel from 20 m: from afar the letters are read by these, without a bloom blob.
        for (hw, hg, off) in ((0.065, g + '_h2', 0.016), (0.025, g + '_h1', 0.026)):      # (1.6 and 2.6 cm off the board: closer, they fought the board for the depth from afar)
            for (a, b) in zip(st[:-1], st[1:]):
                du, dv = b[0] - a[0], b[1] - a[1]
                L = math.hypot(du, dv)
                if L < 1e-6: continue
                nu, nv = -dv / L * hw, du / L * hw
                eu, ev = du / L * hw * 0.6, dv / L * hw * 0.6          # (a little past each end: the joints closed)
                quad(hg, P(a[0] - eu - nu, a[1] - ev - nv, off), P(b[0] + eu - nu, b[1] + ev - nv, off), P(b[0] + eu + nu, b[1] + ev + nv, off), P(a[0] - eu + nu, a[1] - ev + nv, off))
        for p in pts[1:-1]: ball(g, p, r, 6, 3)
        for (u, v) in (st[0], st[-1]):
            tube('p_black', P(u, v, 0.0), P(u, v, 0.075), 0.011, 0.011, 6)
        acc = 0.0
        for (a, b) in zip(st[:-1], st[1:]):
            acc += math.hypot(b[0] - a[0], b[1] - a[1])
            if acc > 0.32:
                acc = 0.0
                tube('steel', P(b[0], b[1], 0.0), P(b[0], b[1], 0.066), 0.0035, 0.0035, 4)


def neon_sign(O, U, V, W_, H_, lines, logo, zname, light_kinds):
    """A neon sign on its own backboard: O the board's lower left corner on its face, U along it (the text's way),
    V up it, W_ x H_ metres. lines: (text, cap height, v of the base line, material) centred on the board after
    the logo; logo: its size or 0. Writes a NEON box and a few cheap lights in the tubes' colours."""
    O, U, V = Vector(O), Vector(U).normalized(), Vector(V).normalized()
    N = U.cross(V).normalized()
    P = lambda u, v, o=0.0: O + U * u + V * v + N * o
    # the board: dark painted ply in a timber frame, its back braced
    corners = [P(0, 0, 0.0), P(W_, 0, 0.0), P(W_, H_, 0.0), P(0, H_, 0.0)]
    quad('p_navy', *corners)
    back = [P(0, 0, -0.04), P(0, H_, -0.04), P(W_, H_, -0.04), P(W_, 0, -0.04)]
    quad(DARK, *back)
    for (a, b) in (((0, 0), (W_, 0)), ((W_, 0), (W_, H_)), ((W_, H_), (0, H_)), ((0, H_), (0, 0))):
        beam(DARK, P(a[0], a[1], -0.02), P(b[0], b[1], -0.02), 0.07, 0.07, 0.006)
    # what is written: the logo at the left, the lines centred in what is left
    widest = max(neon_width(t) * h for (t, h, v, g) in lines)
    lw = logo * 1.15 if logo else 0.0
    u0 = 0.5 * (W_ - widest - lw)
    with zone(zname):
        if logo:
            neon_tubes(wave_logo(u0, 0.5 * H_ - 0.5 * logo, logo), P, 'neon_c')
        for (t, h, v, g) in lines:
            w = neon_width(t) * h
            neon_tubes(neon_strokes(t, u0 + lw + 0.5 * (widest - w), v, h), P, g)
    cs = [P(u, v, o) for u in (0, W_) for v in (0, H_) for o in (-0.05, 0.12)]
    lo = Vector((min(c.x for c in cs), min(c.y for c in cs), min(c.z for c in cs))); hi = Vector((max(c.x for c in cs), max(c.y for c in cs), max(c.z for c in cs)))
    a, b = W(lo), W(hi)
    NEON.append((min(a.x, b.x) - 0.1, min(a.z, b.z) - 0.1, min(-a.y, -b.y) - 0.1, max(a.x, b.x) + 0.1, max(a.z, b.z) + 0.1, max(-a.y, -b.y) + 0.1))
    # its glow on what is round it: two cheap lights a little in front of the tubes, in their colours
    for k, kind in enumerate(light_kinds):
        LIGHT(tuple(P(W_ * (0.3 + 0.4 * k), 0.5 * H_, 0.45)), kind)


def neon_roof(Ob):
    """THE BAR'S NAME IN NEON, over the front eave (facing the sea): where the driftwood board was."""
    O = Vector((Ob.x + 0.03, Ob.y - 0.5, Ob.z - 0.1))
    W_, H_ = 5.4, 1.28
    with zone('bar'):
        neon_sign(O, (0, 1, 0), (0, 0, 1), W_, H_, [('THE', 0.24, 0.93, 'neon_a'), ('TIDELINE', 0.5, 0.36, 'neon_p'), ('BEACH BAR', 0.13, 0.12, 'neon_c')], 1.0, 'neon_e', (5, 6))
        for y in (O.y + 0.6, O.y + W_ - 0.6):     # braces back to the roof
            beam(DARK, (O.x - 0.05, y, O.z + 1.1), (O.x - 1.15, y, O.z + 0.35), 0.05, 0.06)
            beam(DARK, (O.x - 0.05, y, O.z + 0.1), (O.x - 0.6, y, O.z + 0.12), 0.05, 0.06)


def neon_gate():
    """A timber gateway over the branch walk to the bar's north steps, its name in neon facing the boardwalk and the
    stairs (what you see coming down from the car park)."""
    z = ground(12.0) + 0.10
    with zone('walk'):
        for x in (10.55, 13.45):
            tube(DARK, (x, -4.2, z - 0.9), (x, -4.2, z + 3.75), 0.1, 0.09, 12)
            rope('rope', [(x + 0.11 * math.cos(a), -4.2 + 0.11 * math.sin(a), z + 1.3 + 0.012 * a) for a in [k * 0.9 for k in range(20)]], 0.011, 5)
            lathe(DARK, (x, -4.2, z + 3.75), [(0.09, 0.0), (0.1, 0.03), (0.0, 0.12)], 10)
            BOX((x - 0.1, -4.3, z), (x + 0.1, -4.1, z + 3.75))
        beam(DARK, (10.2, -4.2, z + 3.55), (13.8, -4.2, z + 3.55), 0.16, 0.18)
        for s in (-1.0, 1.0):
            beam(DARK, (12.0 + s * 1.45, -4.2, z + 2.55), (12.0 + s * 0.95, -4.2, z + 3.47), 0.05, 0.08)       # knee braces
        neon_sign(Vector((13.2, -4.12, z + 2.55)), (-1, 0, 0), (0, 0, 1), 2.4, 0.92, [('THE', 0.17, 0.69, 'neon_a'), ('TIDELINE', 0.34, 0.2, 'neon_p')], 0.62, 'neon_n', (5, 6))
        # its back: the plain board, a small painted arrow to the steps for who comes from the bar
        lay('ink_w', text('BEACH', 0.0, 0.0, 0.11, 0.5), (12.0, -4.19, z + 2.95), (1, 0, 0), (0, 0, 1), 0.0)


# ================================================================================================ the info board
def wrap(s, h, width):
    words, lines, cur = s.split(' '), [], ''
    for w in words:
        t = (cur + ' ' + w).strip()
        if text_width(t) * h > width and cur:
            lines.append(cur); cur = w
        else: cur = t
    if cur: lines.append(cur)
    return lines


INFO = {
    'rules': ('BEACH RULES', 'p_red', [
        'Lifeguards on duty 9:00 - 19:00, May to September.',
        'Swim only between the red and yellow flags.',
        'No glass on the sand: the bar lends you cups.',
        'Dogs on a lead, and off the sand from 10:00 to 18:00.',
        'No fires, no barbecues - the bar\'s fire bowls are lit at dusk.',
        'Keep off the dunes: the marram grass holds them together.',
        'Take your litter home, or use the bins by the walks.',
        'Quiet on the sand after 23:00.']),
    'flags': ('FLAGS', 'p_navy', [
        ('ry', 'Lifeguarded area. Swim between these two flags.'),
        ('r', 'Danger. Do not enter the water.'),
        ('y', 'Caution. Strong waves: weak swimmers stay out.'),
        ('c', 'Surf craft zone. No swimming here.'),
        ('o', 'Offshore wind. No inflatables - they drift out fast.')]),
    'rip': ('RIP CURRENTS', 'p_teal', [
        'A rip is a narrow river of water running out to sea. Look for a calm, dark gap in the breaking waves, with foam drifting out through it.',
        'Caught in one? Do not swim against it. Swim parallel to the shore until you are free, then come back in on the waves.',
        'Too tired? Float on your back, raise one arm and shout.']),
    'sharks': ('SHARKS', 'p_blue', [
        'Sharks are seen off this coast a few times a year, nearly always far out beyond the pier.',
        'Bites are very rare. Swim in groups, keep away from anglers\' lines, and stay out at dawn and dusk when they feed.',
        'Fin sighted? Two long blasts of the siren: leave the water calmly and wait for the lifeguard\'s all clear.']),
    'rocket': ('ROCKET LAUNCHES', 'p_orange', [
        'The launch site lies a few kilometres down the coast. You can see a launch from here - best from the end of the pier.',
        'On launch days a horn sounds ten minutes before lift-off. Boats keep out of the marked zone at sea.',
        'Found a strange piece of metal on the sand? It may be from a rocket stage. Do not touch it - tell the lifeguard.']),
    'facts': ('DID YOU KNOW?', 'p_green', [
        'This sand is ground shell and quartz, rolled by the sea for some ten thousand years.',
        'A gull can drink sea water: glands above its eyes take the salt out.',
        'The swell breaking here may have been raised by a storm thousands of kilometres away.',
        'The tide here rises and falls about 30 cm, twice a day.'])}


def icon_tris(kind):
    """Simple icons in sign_lib's flat shapes, in a 1 x 1 box: (triangles, material) pairs."""
    if kind == 'shark':
        fin = poly([(0.05, 0.25), (0.45, 0.95), (0.55, 0.7), (0.72, 0.25)])
        sea = stroke([(0.0, 0.25 + 0.05 * math.sin(k * 1.4)) for k in range(1)] + [(k / 10.0, 0.25 + 0.05 * math.sin(k * 1.6)) for k in range(11)], 0.06)
        sea2 = stroke([(k / 10.0, 0.08 + 0.04 * math.sin(k * 1.6 + 1.0)) for k in range(11)], 0.05)
        return [(fin, 'p_grey'), (sea + sea2, 'p_blue')]
    if kind == 'rocket':
        body = poly([(0.42, 0.18), (0.58, 0.18), (0.58, 0.72), (0.5, 0.95), (0.42, 0.72)])
        fins = poly([(0.42, 0.18), (0.3, 0.05), (0.3, 0.25), (0.42, 0.4)]) + poly([(0.58, 0.4), (0.7, 0.25), (0.7, 0.05), (0.58, 0.18)])
        flame = poly([(0.44, 0.16), (0.56, 0.16), (0.5, 0.0)])
        win = disc(0.5, 0.6, 0.045, 12)
        return [(body, 'p_grey'), (fins, 'p_red'), (flame, 'p_orange'), (win, 'p_blue')]
    if kind == 'rip':
        shore = rect(0.0, 0.0, 1.0, 0.16)
        waves = []
        for (a, b) in ((0.0, 0.38), (0.62, 1.0)):
            for row in (0.45, 0.62, 0.8):
                waves += stroke([(a + (b - a) * k / 6.0, row + 0.025 * math.sin(k * 2.0)) for k in range(7)], 0.035)
        out = stroke([(0.5, 0.2), (0.5, 0.82)], 0.07) + poly([(0.42, 0.78), (0.58, 0.78), (0.5, 0.95)])
        side = stroke([(0.58, 0.32), (0.9, 0.32)], 0.05) + poly([(0.88, 0.27), (0.88, 0.37), (0.97, 0.32)])
        return [(shore, 'p_cream'), (waves, 'p_blue'), (out, 'p_red'), (side, 'p_green')]
    if kind == 'gull':
        return [(stroke(_arc(0.32, 0.4, 0.2, 0.22, 170, 20, 8), 0.06) + stroke(_arc(0.68, 0.4, 0.2, 0.22, 160, 10, 8), 0.06), 'p_grey'), (disc(0.82, 0.2, 0.1, 16), 'p_yellow')]
    return []


def flag_icon(kind):
    """A small flag on its pole in a 1 x 1 box."""
    out = [(rect(0.08, 0.0, 0.13, 1.0), 'p_grey')]
    f = (0.13, 0.42, 0.95, 0.98)
    if kind == 'ry': out += [(poly([(f[0], f[3]), (f[2], f[3]), (f[0], f[1])]), 'p_red'), (poly([(f[2], f[3]), (f[2], f[1]), (f[0], f[1])]), 'p_yellow')]
    elif kind == 'r': out += [(rect(*f), 'p_red')]
    elif kind == 'y': out += [(rect(*f), 'p_yellow')]
    elif kind == 'o': out += [(poly([(f[0], f[3]), (f[2], 0.78), (f[2], 0.62), (f[0], f[1])]), 'p_orange')]
    elif kind == 'c':
        cw, ch = (f[2] - f[0]) / 4.0, (f[3] - f[1]) / 3.0
        for i in range(4):
            for j in range(3):
                out += [(rect(f[0] + cw * i, f[1] + ch * j, f[0] + cw * (i + 1), f[1] + ch * (j + 1)), 'p_black' if (i + j) % 2 == 0 else 'p_white')]
    return out


def info_board(x, y, turn):
    """THE BEACH'S INFO BOARD at the foot of the stairs: a timber frame under a little shingled roof, three
    printed panels - rules and flags; rip currents and sharks; rocket launches and some fun facts - under a
    header, a footer with the hours. Letters and pictures are geometry (sign_lib: the font's outlines filled with
    triangles), sharp at any distance; the small print is drawn within 25 m. Faces -Y in its own frame."""
    global RES
    res_was, RES = RES, 1                 # (the small print: the curves in fewer steps - a third of the triangles, the same letters at 3 cm)
    with zone('board'):
        with at(x, y, ground(x), turn):
            BW, Z0, Z1 = 3.9, 0.84, 2.72
            for s in (-BW / 2 - 0.08, BW / 2 + 0.08):
                cbox(DARK, (s - 0.065, -0.065, -0.7), (s + 0.065, 0.065, 2.92), 0.012, along=(0, 0, 1))
                BOX((s - 0.07, -0.07, 0.0), (s + 0.07, 0.07, 2.92))
            # the backing board and its frame
            box(WOOD, (-BW / 2, -0.03, Z0), (BW / 2, 0.02, Z1))
            for (a, b) in (((-BW / 2, Z0), (BW / 2, Z0)), ((-BW / 2, Z1), (BW / 2, Z1))):
                cbox(DARK, (a[0] - 0.05, -0.085, a[1] - 0.05), (b[0] + 0.05, 0.03, a[1] + 0.03 if a[1] == Z0 else a[1] + 0.05), 0.008)
            BOX((-BW / 2, -0.09, Z0), (BW / 2, 0.03, Z1))
            # a shingled roof, a ledge with a lip under it
            for k in range(7):
                zz = Z1 + 0.42 - 0.06 * k; yy = -0.36 + 0.07 * k
                cbox(WOOD, (-BW / 2 - 0.3, yy - 0.075, zz - 0.075), (BW / 2 + 0.3, yy + 0.075, zz + 0.012), 0.004)      # (deep enough that each covers the gap to the next)
            for s in (-BW / 2 - 0.08, BW / 2 + 0.08): beam(DARK, (s, 0.05, Z1 + 0.05), (s, -0.4, Z1 + 0.45), 0.05, 0.06)
            ZF = -0.031                                   # (the print's face: just in front of the board)
            Pq = lambda u, v: (u, ZF, v)
            def panel(g, u0, v0, u1, v1, lift=0.0):
                quad(g, (u0, ZF - lift, v0), (u1, ZF - lift, v0), (u1, ZF - lift, v1), (u0, ZF - lift, v1))
            def put(tris, g, u, v, s, lift):
                lay(g, [[(u + p[0] * s, v + p[1] * s) for p in t] for t in tris], (0, ZF, 0), (1, 0, 0), (0, 0, 1), lift)
            # the header and the footer
            panel('p_navy', -BW / 2 + 0.03, Z1 - 0.3, BW / 2 - 0.03, Z1 - 0.03)
            panel('p_navy', -BW / 2 + 0.03, Z0 + 0.03, BW / 2 - 0.03, Z0 + 0.13)
            with zone('d60_board'):
                lay('p_white', text('SHORESIDE BEACH', 0.0, Z1 - 0.2, 0.11, 0.5), (0, ZF, 0), (1, 0, 0), (0, 0, 1), 0.003)
            with zone('d25_board'):
                lay('p_yellow', text('Welcome! Please read this before you swim.', 0.0, Z1 - 0.27, 0.035, 0.5), (0, ZF, 0), (1, 0, 0), (0, 0, 1), 0.003)
                lay('p_white', text('Lifeguard tower: first aid 9:00 - 19:00      Emergency: call 112      The Tideline beach bar: open 9:30 - 23:45', 0.0, Z0 + 0.066, 0.034, 0.5), (0, ZF, 0), (1, 0, 0), (0, 0, 1), 0.003)
            # three panels
            PW = (BW - 0.06 - 0.08) / 3.0
            ptop, pbot = Z1 - 0.34, Z0 + 0.17
            H1, LH, HD = 0.03, 0.045, 0.07           # body cap height, line pitch, heading's cap height
            for col, sections in enumerate((('rules', 'flags'), ('rip', 'sharks'), ('rocket', 'facts'))):
                u0 = -BW / 2 + 0.03 + col * (PW + 0.04); u1 = u0 + PW
                panel('p_white', u0, pbot, u1, ptop)
                v = ptop - 0.02
                for si, key in enumerate(sections):
                    title, colour, body = INFO[key]
                    # the heading: a coloured band, white capitals, an icon at its right
                    panel(colour, u0 + 0.025, v - 0.105, u1 - 0.025, v, 0.001)
                    with zone('d60_board'):
                        lay('p_white', text(title, u0 + 0.05, v - 0.083, HD), (0, ZF, 0), (1, 0, 0), (0, 0, 1), 0.003)
                    v -= 0.13
                    with zone('d25_board'):
                        icon = {'sharks': 'shark', 'rocket': 'rocket', 'rip': 'rip', 'facts': 'gull'}.get(key)
                        tw = PW - 0.1 - (0.3 if icon else 0.0)
                        if key == 'flags':
                            for (fk, line) in body:
                                for (tris, g) in flag_icon(fk): put(tris, g, u0 + 0.05, v - 0.075, 0.085, 0.003)
                                for li, l in enumerate(wrap(line, H1, PW - 0.22)):
                                    lay('p_black', text(l, u0 + 0.17, v - 0.04 - li * LH, H1), (0, ZF, 0), (1, 0, 0), (0, 0, 1), 0.003)
                                    if li: v -= LH
                                v -= 0.088
                        else:
                            icon_bottom = v - 0.31 if icon else 1e9
                            if icon:
                                for (tris, g) in icon_tris(icon): put(tris, g, u1 - 0.33, v - 0.29, 0.27, 0.003)
                            for para in body:
                                cur = ''
                                for wd in (('- ' if key == 'rules' else '') + para).split(' '):
                                    width = tw if v - 0.04 > icon_bottom else PW - 0.1
                                    t = (cur + ' ' + wd).strip()
                                    if text_width(t) * H1 > width and cur:
                                        lay('p_black', text(cur, u0 + 0.05, v - 0.04, H1), (0, ZF, 0), (1, 0, 0), (0, 0, 1), 0.003)
                                        v -= LH; cur = wd
                                    else: cur = t
                                if cur:
                                    lay('p_black', text(cur, u0 + 0.05, v - 0.04, H1), (0, ZF, 0), (1, 0, 0), (0, 0, 1), 0.003)
                                    v -= LH
                                v -= 0.014
                            v = min(v, icon_bottom)
                    v -= 0.03
                if v < pbot: print('INFO BOARD: panel %d runs over by %.3f m' % (col, pbot - v))
            # the way on: an arrow to the bar
            with zone('d60_board'):
                lay('p_white', text('<  The Tideline', 0.0, -0.035, 0.07, 0.5), (0, -0.062, 0.64), (1, 0, 0), (0, 0, 1), 0.0)
            cbox(WOOD, (-0.75, -0.06, 0.52), (0.75, 0.0, 0.76), 0.006)
    RES = res_was


# ================================================================================================ decoration
def driftwood_log(x, y, turn, L, r, seed):
    """A sea-worn trunk lying on the sand: tapering, a slight bend, two snapped branch stubs, a root plate."""
    rr = random.Random(seed)
    with zone('decor'):
        with at(x, y, ground(x), turn):
            n = 7
            pts = [Vector((-L / 2 + L * k / n, 0.12 * math.sin(k * 0.9 + seed), r * 0.75 + 0.05 * math.sin(k * 1.3))) for k in range(n + 1)]
            for k in range(n):
                tube('drift', pts[k], pts[k + 1], r * (1.0 - 0.45 * k / n), r * (1.0 - 0.45 * (k + 1) / n), 10, caps=(k in (0, n - 1)))
                if 0 < k < n: ball('drift', pts[k], r * (1.0 - 0.45 * k / n), 10, 4)
            for k in (2, 5):
                p = pts[k]; a = rr.uniform(-1.0, 1.0)
                tube('drift', p, p + Vector((0.15 * a, 0.45 * (1 if k == 2 else -1), 0.25)), r * 0.3, r * 0.18, 7)
            p0 = pts[0]
            for i in range(6):          # the root plate's stubs
                a = TAU * i / 6 + rr.uniform(-0.3, 0.3)
                tube('drift', p0, p0 + Vector((-0.15, math.cos(a) * r * 1.8, math.sin(a) * r * 1.4)), r * 0.35, r * 0.1, 6)
            BOX((-L / 2, -r, 0.0), (L / 2, r, r * 1.5))


def lifebuoy_post(x, y):
    """A rescue post: a timber post with a little roofed box, a ring and a throw line, a sign."""
    with zone('decor'):
        with at(x, y, ground(x), 0.0):
            cbox(DARK, (-0.06, -0.06, -0.6), (0.06, 0.06, 1.95), 0.01, along=(0, 0, 1))
            cbox('p_red', (-0.06, -0.3, 1.25), (0.08, 0.3, 1.85), 0.012)
            quad2('p_white', (0.1, -0.36, 1.88), (0.1, 0.36, 1.88), (-0.1, 0.36, 1.98), (-0.1, -0.36, 1.98))
            with at(0.13, 0.0, 0.92, 0.0):
                XF.append(XF[-1] @ Matrix.Rotation(math.radians(90), 4, 'Y'))
                for i in range(8):
                    a0, a1 = TAU * i / 8, TAU * (i + 1) / 8
                    g = 'p_orange' if i % 2 == 0 else 'p_white'
                    with at(0, 0, 0, 0):
                        pr = [(0.2, -0.03), (0.24, 0.0), (0.2, 0.03), (0.16, 0.0), (0.2, -0.03)]
                        for (ra, za), (rb, zb) in zip(pr[:-1], pr[1:]):
                            for (s0, s1) in ((a0, a0 + (a1 - a0) / 2), (a0 + (a1 - a0) / 2, a1)):
                                q = [(ra * math.cos(s0), ra * math.sin(s0), za), (ra * math.cos(s1), ra * math.sin(s1), za), (rb * math.cos(s1), rb * math.sin(s1), zb), (rb * math.cos(s0), rb * math.sin(s0), zb)]
                                quad(g, *q)
                XF.pop()
            rope('rope', [(0.14, -0.2, 0.95), (0.16, -0.25, 0.7), (0.13, -0.18, 0.45), (0.1, -0.05, 0.3)], 0.008, 4)
            with zone('d30_decor'):
                lay('p_white', text('RESCUE', 0.0, 0.0, 0.07, 0.5), (0.081, 0.0, 1.62), (0, 1, 0), (0, 0, 1), 0.002)
                lay('p_white', text('112', 0.0, 0.0, 0.08, 0.5), (0.081, 0.0, 1.45), (0, 1, 0), (0, 0, 1), 0.002)
            BOX((-0.08, -0.3, 0.0), (0.1, 0.3, 1.9))


def beach_flag(x, y, kind='ry'):
    """A tall flagpole with a beach flag: red over yellow - the lifeguarded area's ends (the info board says so)."""
    with zone('decor'):
        with at(x, y, ground(x), 0.0):
            tube('p_white', (0, 0, -0.8), (0, 0, 4.2), 0.03, 0.022, 8)
            lathe('p_white', (0, 0, 4.2), [(0.03, 0.0), (0.045, 0.03), (0.0, 0.07)], 8)
            fl = [[(0.025, -1.0 * i / 8, 4.12 - 0.62 * j / 4 - 0.06 * (i / 8) ** 2 + 0.035 * math.sin(i * 0.9 + x)) for i in range(9)] for j in range(5)]
            top = [r[:] for r in fl]
            # (the diagonal: the upper triangle red, the lower yellow - as two cloths of four rows each)
            sheet('sway_p_red', [fl[0], fl[1], fl[2]], sway=lambda j, i: (0.2 * i, 0.3 * j))
            sheet('sway_p_yellow', [fl[2], fl[3], fl[4]], sway=lambda j, i: (0.2 * i, 0.3 * (j + 2)))
            BOX((-0.04, -0.04, 0.0), (0.04, 0.04, 4.2))


def net_cords(rows, g, r, su, sv):
    """A net over a grid of points (rows[j][i]): its cords along both ways, every point subdivided su x sv times -
    thin flat ribbons both ways round, turned to face out of the net."""
    nj, ni = len(rows), len(rows[0])
    P = lambda j, i: Vector(rows[j][i])
    def at_(fj, fi):
        j0, i0 = min(int(fj), nj - 2), min(int(fi), ni - 2); tj, ti = fj - j0, fi - i0
        a = P(j0, i0).lerp(P(j0, i0 + 1), ti); b = P(j0 + 1, i0).lerp(P(j0 + 1, i0 + 1), ti)
        return a.lerp(b, tj)
    def ribbon(p0, p1, n):
        d = p1 - p0
        if d.length < 1e-5: return
        s = d.cross(n)
        if s.length < 1e-6: return
        s = s.normalized() * r
        quad2(g, p0 - s, p1 - s, p1 + s, p0 + s)
    J, I = (nj - 1) * sv, (ni - 1) * su
    for jj in range(J + 1):
        for ii in range(I):
            a, b = at_(jj / sv, ii / su), at_(jj / sv, (ii + 1) / su)
            n = (at_(min(jj / sv + 0.5, nj - 1), ii / su) - a).cross(b - a)
            ribbon(a, b, n if n.length > 1e-9 else Vector((0, 0, 1)))
    for ii in range(I + 1):
        for jj in range(J):
            a, b = at_(jj / sv, ii / su), at_((jj + 1) / sv, ii / su)
            n = (at_(jj / sv, min(ii / su + 0.5, ni - 1)) - a).cross(b - a)
            ribbon(a, b, n if n.length > 1e-9 else Vector((0, 0, 1)))


def net_rack(x, y, turn):
    """A fisherman's drying rack: two posts, a rail, a net hung over it with its cork floats, glass floats in a
    crate, oars leaning, a coil of rope, two lobster pots."""
    with zone('decor'):
        with at(x, y, ground(x), turn):
            for s in (-1.6, 1.6):
                cbox(DARK, (s - 0.05, -0.05, -0.5), (s + 0.05, 0.05, 1.75), 0.01, along=(0, 0, 1))
                BOX((s - 0.06, -0.06, 0.0), (s + 0.06, 0.06, 1.75))
            beam(DARK, (-1.75, 0.0, 1.72), (1.75, 0.0, 1.72), 0.07, 0.07)
            # the net: two hanging curtains from the rail, sagging and gathered
            for side in (-1, 1):
                rows = []
                for j in range(7):
                    t = j / 6.0
                    rows.append([(-1.5 + 3.0 * i / 10, side * (0.04 + 0.22 * t + 0.05 * math.sin(i * 1.3 + j)), 1.7 - 1.35 * t + 0.08 * math.sin(i * 0.8) * t) for i in range(11)])
                net_cords(rows, 'net_g', 0.0035, 3, 2)       # (a mesh of cords, not a sheet: a sheet of the cord's colour read as a black wall)
                for i in range(1, 10, 2):          # the floats along its lower edge
                    p = rows[-1][i]; lathe('cork', (p[0], p[1], p[2] - 0.04), [(0.03, 0.0), (0.045, 0.03), (0.03, 0.07)], 8)
            # a crate of glass floats
            with at(2.3, 0.3, 0.0, 12.0):
                for k in range(5): cbox(WOOD, (-0.3, -0.24 + 0.12 * k, 0.0), (0.3, -0.24 + 0.12 * k + 0.1, 0.03), 0.004)
                for s in (-1, 1):
                    for z in (0.05, 0.17): cbox(WOOD, (-0.3, s * 0.24 - 0.012, z), (0.3, s * 0.24 + 0.012, z + 0.09), 0.004)
                    for z in (0.05, 0.17): cbox(WOOD, (s * 0.3 - 0.012, -0.24, z), (s * 0.3 + 0.012, 0.24, z + 0.09), 0.004)
                for (gx, gy, g) in ((-0.15, -0.1, 'glass_g'), (0.12, -0.08, 'glass_b'), (0.0, 0.12, 'glass_g'), (-0.16, 0.13, 'glass_a')):
                    ball(g, (gx, gy, 0.17), 0.11, 10, 6)
                    for a in range(4): rope('rope', [(gx + 0.11 * math.cos(a * 1.57), gy + 0.11 * math.sin(a * 1.57), 0.17), (gx, gy, 0.29)], 0.004, 3)
                BOX((-0.3, -0.24, 0.0), (0.3, 0.24, 0.3))
            # two oars leaning on the rack, a coil of rope, lobster pots
            for (ox, a) in ((-1.0, 0.0), (-0.7, 0.15)):
                tube(WOOD, (ox, -0.65, 0.0), (ox + a, -0.05, 1.68), 0.022, 0.022, 7)
                p = Vector((ox, -0.65, 0.0)); cbox(WOOD, (ox - 0.07, -0.7, 0.0), (ox + 0.07, -0.62, 0.55), 0.01, along=(0, 0, 1))
            for k in range(6): lathe('rope', (1.0, -0.5, 0.025 * k), [(0.24 - 0.012 * k, 0.0), (0.27 - 0.012 * k, 0.0125), (0.24 - 0.012 * k, 0.025)], 12, False, False)
            for (px, py, pr) in ((-2.3, 0.2, 0.0), (-2.4, -0.55, 30.0)):
                with at(px, py, 0.0, pr):
                    cbox(WOOD, (-0.35, -0.25, 0.0), (0.35, 0.25, 0.03), 0.005)
                    for i in range(6):
                        a = math.pi * i / 5
                        pts = [(-0.35 + 0.7 * t / 6, -0.25 * math.cos(a), 0.03 + 0.3 * math.sin(a)) for t in range(7)]
                        tube('wood_o', pts[0], pts[-1], 0.008, 0.008, 4)
                    rows = [[(-0.35 + 0.7 * i / 6, -0.25 * math.cos(math.pi * j / 5), 0.03 + 0.3 * math.sin(math.pi * j / 5)) for i in range(7)] for j in range(6)]
                    net_cords(rows, 'net_g', 0.003, 2, 2)
                    BOX((-0.35, -0.25, 0.0), (0.35, 0.25, 0.33))


def deck_chair(x, y, turn, cols):
    """A folding deck chair: a timber frame, striped canvas hanging in a curve."""
    with at(x, y, ground(x), turn):
        for s in (-0.27, 0.27):
            beam(WOOD, (-0.45, s, 0.0), (0.25, s, 0.95), 0.035, 0.022)       # the back legs
            beam(WOOD, (0.35, s, 0.0), (-0.25, s, 0.45), 0.035, 0.022)       # the front legs
            beam(WOOD, (0.3, s, 0.4), (-0.25, s, 0.42), 0.03, 0.02)          # the arm
        beam(WOOD, (0.25, -0.29, 0.95), (0.25, 0.29, 0.95), 0.03, 0.03); beam(WOOD, (0.33, -0.29, 0.06), (0.33, 0.29, 0.06), 0.03, 0.03)
        rows = []
        for j in range(9):
            t = j / 8.0
            px = 0.22 - 0.62 * t; pz = 0.93 - 0.6 * t + 0.0 * t
            pz -= 0.16 * math.sin(math.pi * t)
            rows.append([(px, -0.25 + 0.5 * i / 5, pz) for i in range(6)])
        for i in range(5):
            sheet(cols[i % len(cols)], [[r[i], r[i + 1]] for r in rows])
        BOX((-0.45, -0.3, 0.0), (0.35, 0.3, 0.9))


def sup_rack(x, y, turn):
    """A rack of stand-up paddle boards lying flat on three levels, paddles standing in a barrel beside it."""
    with zone('decor'):
        with at(x, y, ground(x), turn):
            for s in (-1.3, 1.3):
                for d in (-0.35, 0.35): cbox(WOOD, (s - 0.045, d - 0.045, -0.4), (s + 0.045, d + 0.045, 1.35), 0.008, along=(0, 0, 1))
                for z in (0.3, 0.72, 1.14): beam(WOOD, (s, -0.42, z), (s, 0.42, z), 0.07, 0.05)
            cols = (('p_white', 'p_coral'), ('p_teal', 'p_white'), ('p_yellow', 'p_navy'))
            for k, z in enumerate((0.35, 0.77, 1.19)):
                L, Wb = 3.1, 0.38
                pts = []
                for j in range(13):
                    t = j / 12.0
                    w = Wb * (math.sin(math.pi * (0.06 + 0.88 * t)) ** 0.5)
                    pts.append([(-L / 2 + L * t, -w + 2 * w * i / 4, z + 0.04 * (2 * t - 1) ** 6 + 0.012 * (1 - abs(2 * i / 4 - 1))) for i in range(5)])
                sheet(cols[k][0], pts, two_sided=False)
                sheet(cols[k][1], [[(p[0], p[1], z - 0.025) for p in reversed(r)] for r in pts], two_sided=False)
                for r in (pts[0], pts[-1]): pass
                quad(cols[k][1], (-0.6, -0.3, z + 0.016), (0.6, -0.3, z + 0.016), (0.6, 0.3, z + 0.016), (-0.6, 0.3, z + 0.016))     # (the grip pad)
            lathe('wood_o', (2.0, 0.0, 0.0), [(0.25, 0.0), (0.28, 0.35), (0.25, 0.7)], 12, True, False)
            for (a, b) in ((0.08, 0.05), (-0.06, 0.08), (0.02, -0.1)):
                tube('p_black', (2.0 + a, b, 0.1), (2.0 + a * 3, b * 3, 2.0), 0.014, 0.014, 6)
                cbox('p_black', (2.0 + a * 3 - 0.1, b * 3 - 0.01, 1.85), (2.0 + a * 3 + 0.1, b * 3 + 0.01, 2.2), 0.006)
            BOX((-1.4, -0.45, 0.0), (1.4, 0.45, 1.35)); BOX((1.72, -0.28, 0.0), (2.28, 0.28, 0.7))


def back_of_house(x, y):
    """Behind the bar's back wall: beer kegs, crates of bottles stacked, a hand truck, a gas bottle in a cage."""
    with zone('decor'):
        with at(x, y, ground(x), 0.0):
            for (kx, ky, kz) in ((0.0, 0.0, 0.0), (0.0, 0.48, 0.0), (0.42, 0.24, 0.0), (0.0, 0.24, 0.6)):
                lathe('steel', (kx, ky, kz), [(0.19, 0.0), (0.2, 0.03), (0.2, 0.55), (0.18, 0.58), (0.04, 0.6)], 12)
                for z in (0.12, 0.45): lathe('steel_d', (kx, ky, kz + z), [(0.205, 0.0), (0.205, 0.02)], 12, False, False)
            for k, (cx, cy, cz, t) in enumerate(((0.9, -0.5, 0.0, 4.0), (0.9, -0.5, 0.3, -3.0), (0.9, -0.5, 0.6, 6.0), (1.5, -0.45, 0.0, -8.0), (1.5, -0.45, 0.3, 2.0))):
                with at(cx, cy, cz, t):
                    g = ('p_yellow', 'p_green', 'p_red', 'p_navy', 'p_yellow')[k]
                    cbox(g, (-0.2, -0.3, 0.0), (0.2, 0.3, 0.29), 0.01)
                    for i in range(4):
                        for j in range(6):
                            lathe(('glass_a', 'glass_g', 'glass_a', 'glass_b', 'glass_g')[k], (-0.15 + 0.1 * i, -0.25 + 0.1 * j, 0.29), [(0.012, 0.0), (0.012, 0.025)], 6, False, True)
                    BOX((-0.2, -0.3, 0.0), (0.2, 0.3, 0.29))
            # the hand truck leaning on the wall
            for s in (-0.18, 0.18): tube('steel_d', (-0.5, s, 0.12), (-0.62, s, 1.2), 0.015, 0.015, 6)
            cbox('steel_d', (-0.42, -0.2, 0.0), (-0.22, 0.2, 0.02), 0.003)
            for s in (-0.22, 0.22):
                with at(-0.5, s, 0.12, 0.0):
                    XF.append(XF[-1] @ Matrix.Rotation(math.radians(90), 4, 'X'))
                    lathe('p_black', (0, 0, -0.03), [(0.1, 0.0), (0.12, 0.015), (0.12, 0.045), (0.1, 0.06)], 10)
                    XF.pop()
            BOX((-0.25, -0.25, 0.0), (1.75, 0.75, 1.2))


def potted_palm(x, y, z=None, r=0.38):
    """A big terracotta pot; the game grows a palm in it (`pot palm`, garden_world.cpp)."""
    zz = ground(x) if z is None else z
    with zone('decor'):
        lathe('cork', (x, y, zz), [(r * 0.7, 0.0), (r * 0.78, 0.04), (r, 0.55), (r * 1.08, 0.6), (r * 1.08, 0.66), (r * 0.98, 0.68)], 14, True, False)
        lathe('soil', (x, y, zz), [(0.0, 0.63), (r * 0.97, 0.63)], 14, False, False)
        BOX((x - r, y - r, zz), (x + r, y + r, zz + 0.66))
    p = W((x, y, zz + 0.63))
    PLANTS.append('pot palm %.3f %.3f %.3f %.2f out' % (p.x, p.z, -p.y, r * 0.95))


def decoration():
    # driftwood logs where the dunes meet the beach (somewhere to sit out of the wind)
    driftwood_log(9.6, 25.0, 8.0, 3.6, 0.17, 1); driftwood_log(10.2, -52.0, -12.0, 4.2, 0.2, 2); driftwood_log(9.4, -104.0, 4.0, 3.2, 0.15, 3)
    # the rescue posts along the top of the wet sand, the flags at the ends of the lifeguarded area
    lifebuoy_post(37.2, 6.4); lifebuoy_post(37.4, -60.0); lifebuoy_post(37.0, -114.0)
    beach_flag(43.0, 3.5); beach_flag(43.0, -54.0)
    # the fisherman's rack by the boats, south of the pier
    net_rack(25.8, -73.4, 8.0)
    # deck chairs at the quiet end
    with zone('decor'):
        for k, (cx, cy, t, cols) in enumerate(((31.0, -82.6, -84.0, ('f_blue', 'f_white')), (31.2, -83.5, -94.0, ('f_red', 'f_white')), (30.9, -84.5, -88.0, ('f_yellow', 'f_white')))):
            deck_chair(cx, cy, t, cols)
    # paddle boards by the surf rack
    sup_rack(20.8, 5.3, 0.0)
    # behind the bar
    back_of_house(1.2, -24.2)
    # pots with palms at the foot of the stairs and at the boardwalk's end
    for (px, py) in ((0.7, 1.75), (0.7, -1.75), (21.6, -1.6), (10.0, -1.65)): potted_palm(px, py)


# ================================================================================================ the dunes
def dune_field():
    """THE DUNES behind the bar (the owner: "they look ugly. like artificial balls"): one heightfield along the bluff's
    foot instead of a row of lumpy balls - long ridges whose crest wanders, a gentle slope to the sea (the wind's side)
    and a steep one to the bluff (the lee), saddles where the wind broke through, small grass-held hummocks in front,
    wind ripples on the windward slopes. Marram grass (`plant grass`) thickest on the crests and the windward tops,
    thin on the lee. Colliders: boxes under the surface, 2 m cells."""
    ridges = [  # (y from, y to, crest x, height, phase)
        (40.0, 16.5, 2.4, 2.0, 0.3),
        (-39.5, -75.0, 2.2, 2.3, 1.1),
        (-66.0, -100.0, 2.9, 1.8, 2.3),
        (-92.0, -124.0, 2.1, 2.4, 3.7)]
    blowouts = [(28.5, 0.55), (-57.0, 0.6), (-108.0, 0.5)]
    hummocks = [(RD.uniform(5.6, 7.2), y, RD.uniform(0.18, 0.38), RD.uniform(0.9, 1.6)) for y in
                [34.0, 27.0, 21.0, -44.0, -51.0, -59.5, -66.0, -73.0, -81.0, -88.5, -96.0, -103.0, -111.0, -118.0]]
    def taper(y, a, b, m=6.0):
        lo, hi = min(a, b), max(a, b)
        t = min((y - lo) / m, (hi - y) / m)
        t = max(0.0, min(1.0, t))
        return t * t * (3.0 - 2.0 * t)
    def ridge_h(x, y):
        h, wind = 0.0, 0.0
        for (a, b, xc0, H0, ph) in ridges:
            k = taper(y, a, b)
            if k <= 0.0: continue
            xc = xc0 + 0.8 * math.sin(y * 0.095 + ph) + 0.45 * math.sin(y * 0.27 + 2.0 * ph) + 0.2 * math.sin(y * 0.71 + ph)
            H = H0 * k * (0.62 + 0.38 * math.sin(y * 0.17 + 3.0 * ph) ** 2) * (0.85 + 0.15 * math.sin(y * 0.53 + ph))
            for (yb, depth) in blowouts:
                H *= 1.0 - depth * math.exp(-((y - yb) / 3.2) ** 2)
            d = x - xc
            if d >= 0.0: Wd = 3.0 * H + 1.0; t = d / Wd; side = 1.0
            else: Wd = 1.75 * H + 0.45; t = -d / Wd; side = 0.0
            if t >= 1.0: continue
            f = 0.5 + 0.5 * math.cos(math.pi * t)
            if side > 0.0: f = f ** 0.85                     # (the windward face a little fuller: a long convex back)
            if H * f > h: h, wind = H * f, side * (1.0 - t) * min(1.0, H / 0.6)
        for (hx, hy, hh, hr) in hummocks:
            dx, dy = (x - hx) / (hr * 1.25), (y - hy) / hr
            if dx < 0.0: dx *= 0.6                          # (a sand tail behind the grass, to the lee)
            q = dx * dx + dy * dy
            if q < 1.0: h = max(h, hh * (1.0 - q) ** 2)
        # wind ripples on the windward slopes: crests across the wind, a little bent
        edge = (lambda t: t * t * (3.0 - 2.0 * t))(max(0.0, min(1.0, (x + 1.6) / 1.8))) * (1.0 - (lambda t: t * t * (3.0 - 2.0 * t))(max(0.0, min(1.0, (x - 6.6) / 1.3))))
        h *= edge; wind *= edge
        rip = 0.016 * math.sin(TAU * (x + 0.22 * math.sin(y * 0.55) + 0.1 * math.sin(y * 1.7)) / 0.85) * wind
        return h + rip, h
    DX, DY = 0.3, 0.45
    xs = [-2.1 + DX * i for i in range(35)]
    for (ya, yb) in ((40.5, 16.0), (-39.0, -124.5)):
        ny = int(round((ya - yb) / DY))
        ys = [ya - DY * j for j in range(ny + 1)]
        Hs = [[ridge_h(x, y) for x in xs] for y in ys]
        Z = lambda i, j: ground(xs[i]) + Hs[j][i][0] - 0.07
        def Nrm(i, j):
            i0, i1, j0, j1 = max(i - 1, 0), min(i + 1, len(xs) - 1), max(j - 1, 0), min(j + 1, len(ys) - 1)
            dzx = (Z(i1, j) - Z(i0, j)) / (xs[i1] - xs[i0]); dzy = (Z(i, j1) - Z(i, j0)) / (ys[j1] - ys[j0])
            return Vector((-dzx, -dzy, 1.0)).normalized()
        for j in range(len(ys) - 1):
            with zone('dunes%d' % int((ys[j] + 200) // 12)):
                for i in range(len(xs) - 1):
                    if max(Hs[j][i][1], Hs[j][i + 1][1], Hs[j + 1][i][1], Hs[j + 1][i + 1][1]) < 0.03: continue
                    q = [(i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1)]
                    P = [Vector((xs[a], ys[b], Z(a, b))) for a, b in q]; Nn = [Nrm(a, b) for a, b in q]
                    # (the rows run toward -Y: wind the quad so its face looks up)
                    tri('sand', P[0], P[2], P[1], (Nn[0], Nn[2], Nn[1]), uv=[(P[0].x, P[0].y), (P[2].x, P[2].y), (P[1].x, P[1].y)])
                    tri('sand', P[0], P[3], P[2], (Nn[0], Nn[3], Nn[2]), uv=[(P[0].x, P[0].y), (P[3].x, P[3].y), (P[2].x, P[2].y)])
        # colliders: 2 m cells, the box's top at the cell's lowest height (nothing to catch a foot)
        for j in range(0, len(ys) - 4, 4):
            for i in range(0, len(xs) - 6, 6):
                lo = min(Hs[jj][ii][1] for jj in range(j, j + 5) for ii in range(i, i + 7))
                if lo > 0.25: BOX((xs[i], ys[j + 4], ground(xs[i + 6]) - 0.5), (xs[i + 6], ys[j], ground(xs[i + 6]) + lo - 0.1))
        # marram grass: clumps, thick on the crests and windward tops, thin on the lee and the low ground
        tries = int((ya - yb) * 5.5)
        for _ in range(tries):
            x = RD.uniform(-0.3, 7.6); y = RD.uniform(yb + 1.0, ya - 1.0)
            h, base = ridge_h(x, y)
            if base < 0.15: continue
            crest = base / 1.5
            if RD.random() > 0.25 + 0.75 * min(1.0, crest * 1.4): continue
            n = RD.randint(1, 3)
            for k in range(n):
                px, py = x + RD.uniform(-0.35, 0.35), y + RD.uniform(-0.35, 0.35)
                hh, _b = ridge_h(px, py)
                p = W((px, py, ground(px) + hh - 0.12))
                PLANTS.append('plant grass %.3f %.3f %.3f %.2f out' % (p.x, p.z, -p.y, RD.uniform(0.45, 0.85)))
