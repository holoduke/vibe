# The launch site's INSTRUMENTS AND FITTINGS (2026-12-04): gauges, valves, flanges with their studs,
# pipe supports, weld beads - and the one baked ATLAS they share. Not run on its own:
# tools/rocket/make_rocket.py exec()s it after pad_kit.py and shares the helpers of both (tri, quad,
# box, obox, lathe, disc, xf, T, RZ, cyl, pipe, sweep, torus, frame_z, zn, label, text_tris, FACE).
# pad_kit.py's flange() and valve() call into this file, so every flange and valve of the site is one
# of these.
#
# THREE LEVELS OF EVERYTHING, by zone (pad_kit.py: a zone d<metres>_<name> is drawn within that
# distance; each zone has the mesh LOD chain of any part besides):
#   the base zone           always: bodies, flange discs with the bolt circle BAKED into the atlas
#   d70_<name>  (mid)       plain hex prisms for nuts, handwheels, dial faces, weld beads, needles
#   d16_<name>  (fine)      what is seen from an arm's length: washers, chamfered nuts, threaded stud
#                           ends, bezel screws, gland studs, buckles, tags on chains, cable glands
# A fine piece always covers the mid piece it stands for (the mid one is a little smaller), so there is
# no step where one replaces the other.
#
# THE ATLAS (assets/rocket/kit_c.png colour, kit_n.png normal x, y + occlusion in b, kit_m.png
# roughness r, metal g; 2048 x 1024): painted here with numpy, lettering from Blender's font filled
# into pixels. The game binds it by itself (vk_engine/kit_atlas.cpp, texture index -26, material
# `gse_kit`); a part's uv is its place in the atlas (AT below: pixels).
AW, AH = 2048, 1024
AT = {'dial_p': (0, 0, 384, 384), 'dial_hp': (384, 0, 384, 384), 'dial_t': (768, 0, 384, 384), 'dial_l': (1152, 0, 384, 384),
      'dial_dp': (1536, 0, 384, 384),
      'ring8': (0, 640, 256, 256), 'ring12': (256, 640, 256, 256), 'ring16': (512, 640, 256, 256),
      'weld': (1024, 640, 512, 64), 'thread': (1024, 704, 512, 64), 'band': (1024, 768, 512, 64),
      'lcd': (1536, 640, 256, 128), 'scale': (1792, 640, 128, 384), 'tags': (1536, 768, 256, 256)}
PLATES = [('PI', 'PRESSURE', 'w'), ('TI', 'TEMPERATURE', 'w'), ('LI', 'LEVEL', 'w'), ('PDI', 'DIFF PRESSURE', 'w'),
          ('GLOBE VALVE DN300 PN40', 'BODY CF8M  TRIM 316|MIN -196 C  SER 24-1187|VIBE GROUND SYSTEMS', 'a'),
          ('PNEUMATIC ACTUATOR', 'AIR SUPPLY 4-6 BAR|SPRING 0.8-2.4 BAR|FAIL CLOSED', 'a'),
          ('POSITIONER 4-20 mA', 'IP66  Ex ia IIC T4|SUPPLY MAX 7 BAR|SER 25-0412', 'a'),
          ('CRYOGENIC', 'MINUS 196 C|WEAR FACE SHIELD', 'y'), ('DRAIN', 'KEEP PLUGGED', 'w'), ('VENT', 'TO SAFE AREA', 'w'),
          ('FLOW', '>>>>', 'w'), ('LEVEL %', '', 'b'), ('PRESS BAR', '', 'b'), ('CAL 03-2026', 'DUE 03-2027|TECH 114', 'g'),
          ('LOCKED OPEN', 'DO NOT OPERATE', 'r'), ('GATE VALVE DN150', 'PN40  BODY WCB|SER 23-0931', 'a')]
for _k in range(16): AT['plate%d' % _k] = (256 * (_k % 8), 384 + 128 * (_k // 8), 256, 128)


def auv(reg, fx, fy):
    """The uv of a place in a region of the atlas (fx, fy: 0..1 across it, fy down the picture)."""
    x, y, w, h = AT[reg]
    return ((x + 1.5 + fx * (w - 3.0)) / AW, (y + 1.5 + fy * (h - 3.0)) / AH)


# ================================================================== the atlas
def paint_atlas():
    rng = np.random.default_rng(7)
    C = np.zeros((AH, AW, 3), np.float32) + 0.5        # colour, as shown (sRGB values)
    R = np.zeros((AH, AW), np.float32) + 0.5           # roughness
    M = np.zeros((AH, AW), np.float32)                 # metal
    O = np.ones((AH, AW), np.float32)                  # occlusion
    H = np.zeros((AH, AW), np.float32)                 # height (the normal map comes from it)

    def grid(reg):
        x, y, w, h = AT[reg]
        yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
        return (slice(y, y + h), slice(x, x + w)), xx, yy, w, h

    def noise(h, w, cell):
        g = rng.random((h // cell + 2, w // cell + 2)).astype(np.float32)
        yy, xx = np.mgrid[0:h, 0:w].astype(np.float32) / cell
        i, j = yy.astype(int), xx.astype(int); fy, fx = yy - i, xx - j
        fy = fy * fy * (3 - 2 * fy); fx = fx * fx * (3 - 2 * fx)
        return g[i, j] * (1 - fx) * (1 - fy) + g[i, j + 1] * fx * (1 - fy) + g[i + 1, j] * (1 - fx) * fy + g[i + 1, j + 1] * fx * fy

    def text_mask(reg, s, cx, cy, hpx, align='CENTER'):
        """Coverage 0..1 of the string in the region: its middle (or left end) at cx, baseline at cy, capital height hpx."""
        x0, y0, w, h = AT[reg]
        m = np.zeros((h, w), np.float32)
        sc = hpx / 0.70                                  # (the font's capital is about 0.7 of its size)
        for t in text_tris(s, 1.0, align):
            px = [cx + p[0] * sc for p in t]; py = [cy - p[1] * sc for p in t]
            ax, bx = int(math.floor(min(px))), int(math.ceil(max(px))) + 1
            ay, by = int(math.floor(min(py))), int(math.ceil(max(py))) + 1
            ax, ay, bx, by = max(ax, 0), max(ay, 0), min(bx, w), min(by, h)
            if bx <= ax or by <= ay: continue
            d = (py[1] - py[2]) * (px[0] - px[2]) + (px[2] - px[1]) * (py[0] - py[2])
            if abs(d) < 1e-9: continue
            acc = np.zeros((by - ay, bx - ax), np.float32)
            for (ox, oy) in ((0.25, 0.25), (0.75, 0.25), (0.25, 0.75), (0.75, 0.75)):
                gy, gx = np.mgrid[ay:by, ax:bx].astype(np.float32); gx += ox; gy += oy
                l0 = ((py[1] - py[2]) * (gx - px[2]) + (px[2] - px[1]) * (gy - py[2])) / d
                l1 = ((py[2] - py[0]) * (gx - px[2]) + (px[0] - px[2]) * (gy - py[2])) / d
                acc += ((l0 >= 0) & (l1 >= 0) & (l0 + l1 <= 1)).astype(np.float32) * 0.25
            m[ay:by, ax:bx] = np.maximum(m[ay:by, ax:bx], acc)
        return m

    def put(sl, mask, col=None, rough=None, metal=None, height=None, occ=None):
        mask = np.clip(np.asarray(mask, np.float32), 0, 1)
        if col is not None: C[sl] = C[sl] * (1 - mask[:, :, None]) + np.array(col, np.float32)[None, None, :] * mask[:, :, None]
        if rough is not None: R[sl] = R[sl] * (1 - mask) + rough * mask
        if metal is not None: M[sl] = M[sl] * (1 - mask) + metal * mask
        if height is not None: H[sl] = H[sl] + height * mask
        if occ is not None: O[sl] = O[sl] * (1 - mask * (1 - occ))

    # ---- the dials: an enamelled face, the scale's arc over 270 degrees, figures, the unit, a red line
    def dial(reg, vmax, majors, unit, small, red_from=None, green=None, vmin=0.0, fmt='%g'):
        sl, xx, yy, w, h = grid(reg)
        x = (xx + 0.5) / w * 2 - 1; y = 1 - (yy + 0.5) / h * 2
        r = np.hypot(x, y); ang = np.degrees(np.arctan2(y, x))
        t = ((225.0 - ang) % 360.0) / 270.0
        on = (t >= -0.004) & (t <= 1.004)
        face = np.array([0.93, 0.92, 0.88], np.float32) * (1.0 - 0.05 * noise(h, w, 48))[:, :, None]
        C[sl] = face; R[sl] = 0.42; M[sl] = 0.0
        O[sl] = 1.0 - 0.55 * np.clip((r - 0.86) / 0.14, 0, 1)             # (the bezel's shade round the rim)
        px = 2.0 / w

        def aa(d, wd): return np.clip((wd - d) / px + 0.5, 0, 1)
        arc = 270.0 * math.pi / 180.0
        nmin = majors * 5
        dmaj = np.abs(t - np.round(t * majors) / majors) * arc * r
        dmin = np.abs(t - np.round(t * nmin) / nmin) * arc * r
        put(sl, aa(dmaj, 0.011) * on * (r > 0.69) * (r < 0.86), (0.03, 0.03, 0.03))
        put(sl, aa(dmin, 0.005) * on * (r > 0.77) * (r < 0.86), (0.03, 0.03, 0.03))
        put(sl, aa(np.abs(r - 0.865), 0.006) * on, (0.03, 0.03, 0.03))
        if green: put(sl, on * (t >= green[0]) * (t <= green[1]) * (r > 0.875) * (r < 0.915), (0.10, 0.50, 0.16))
        if red_from is not None: put(sl, on * (t >= red_from) * (r > 0.875) * (r < 0.915), (0.78, 0.06, 0.04))
        for k in range(majors + 1):
            a = math.radians(225.0 - 270.0 * k / majors)
            v = vmin + (vmax - vmin) * k / majors
            cx = (0.555 * math.cos(a) + 1) / 2 * w; cy = (1 - 0.555 * math.sin(a)) / 2 * h
            put(sl, text_mask(reg, fmt % v, cx, cy + 0.03 * h, 0.058 * h), (0.03, 0.03, 0.03))
        put(sl, text_mask(reg, unit, 0.5 * w, 0.705 * h, 0.075 * h), (0.03, 0.03, 0.03))
        put(sl, text_mask(reg, small, 0.5 * w, 0.775 * h, 0.034 * h), (0.10, 0.10, 0.10))
        put(sl, text_mask(reg, 'VGS', 0.5 * w, 0.41 * h, 0.04 * h), (0.10, 0.10, 0.10))
        put(sl, text_mask(reg, 'CL 1.0   EN 837', 0.5 * w, 0.83 * h, 0.026 * h), (0.25, 0.25, 0.25))
        # (outside the face: the case's dark - a far level draws the whole square)
        out = np.clip((r - 0.97) / 0.02, 0, 1)
        put(sl, out, (0.04, 0.04, 0.045), rough=0.5)

    dial('dial_p', 16.0, 8, 'bar', 'kPa x 100', red_from=0.80, green=(0.30, 0.62))
    dial('dial_hp', 400.0, 8, 'bar', 'NITROGEN', red_from=0.78, green=(0.40, 0.70))
    dial('dial_t', 50.0, 5, '°C', 'Pt100', red_from=0.92, vmin=-200.0)
    dial('dial_l', 100.0, 10, '%', 'LEVEL', red_from=0.95, green=(0.20, 0.90))
    dial('dial_dp', 600.0, 6, 'mbar', 'DIFF', red_from=0.85)

    # ---- plates: 'a' engraved aluminium, 'w' white laminate with black letters, 'y' yellow warning,
    #      'b' black with white letters, 'g' a green calibration label, 'r' a red lock-out tag
    for k, (big, rest, style) in enumerate(PLATES):
        reg = 'plate%d' % k
        sl, xx, yy, w, h = grid(reg)
        bg = {'a': (0.70, 0.71, 0.72), 'w': (0.90, 0.90, 0.87), 'y': (0.92, 0.72, 0.06), 'b': (0.03, 0.03, 0.035), 'g': (0.16, 0.55, 0.22), 'r': (0.75, 0.07, 0.05)}[style]
        ink = (0.92, 0.92, 0.90) if style in 'bgr' else (0.03, 0.03, 0.03)
        C[sl] = np.array(bg, np.float32)[None, None, :] * (1.0 - 0.06 * noise(h, w, 24))[:, :, None]
        if style == 'a':
            C[sl] *= (1.0 + 0.05 * (np.repeat(rng.random((h, 1)).astype(np.float32), w, axis=1) - 0.5))[:, :, None]      # the brush
            M[sl] = 1.0; R[sl] = 0.38
        else:
            M[sl] = 0.0; R[sl] = 0.34
        edge = np.minimum(np.minimum(xx, w - 1 - xx), np.minimum(yy, h - 1 - yy))
        put(sl, ((edge > 5) & (edge < 7.5)).astype(np.float32), ink, height=-0.3 if style == 'a' else 0.0)
        lines = [s for s in rest.split('|') if s]
        one = not lines
        fit = lambda s, want: min(want * h, 0.86 * w / (max(len(s), 1) * 0.80))        # (a line never wider than the plate)
        m = text_mask(reg, big, 0.5 * w, (0.62 if one else 0.34) * h, fit(big, 0.30 if one else 0.19))
        put(sl, m, ink, rough=0.6, metal=0.0, height=-0.5 if style == 'a' else 0.0)
        for i, s in enumerate(lines):
            m = text_mask(reg, s, 0.5 * w, (0.34 + 0.52 * (i + 1) / len(lines)) * h + 0.02 * h, fit(s, 0.105 if len(lines) > 2 else 0.14))
            put(sl, m, ink, rough=0.6, metal=0.0, height=-0.5 if style == 'a' else 0.0)
        for (cx, cy) in ((11, 11), (w - 12, 11), (11, h - 12), (w - 12, h - 12)):                        # rivets
            d = np.hypot(xx - cx, yy - cy)
            put(sl, np.clip(4.5 - d, 0, 1), (0.62, 0.63, 0.65), rough=0.35, metal=1.0)
            H[sl] += np.clip(1.0 - (d / 4.5) ** 2, 0, 1) * 0.9
            put(sl, np.clip(7.5 - d, 0, 1) * np.clip(d - 4.0, 0, 1), occ=0.6)

    # ---- a flange's face with its bolt circle: paint, a ring of nuts on washers, each with its shade
    for reg, nb in (('ring8', 8), ('ring12', 12), ('ring16', 16)):
        sl, xx, yy, w, h = grid(reg)
        x = (xx + 0.5) / w * 2 - 1; y = 1 - (yy + 0.5) / h * 2
        r = np.hypot(x, y)
        C[sl] = np.array([0.63, 0.66, 0.68], np.float32)[None, None, :] * (0.93 + 0.10 * noise(h, w, 16))[:, :, None]
        R[sl] = 0.40 + 0.2 * noise(h, w, 8); M[sl] = 0.0
        O[sl] = 1.0 - 0.35 * np.clip((0.66 - r) / 0.08, 0, 1)                                           # (the hub's foot)
        rb, s = 0.835, 0.070 if nb < 16 else 0.055
        for k in range(nb):
            a = TAU * (k + 0.5) / nb
            dx, dy = x - rb * math.cos(a), y - rb * math.sin(a)
            # (a flat of the nut faces outward)
            ux, uy = dx * math.cos(a) + dy * math.sin(a), -dx * math.sin(a) + dy * math.cos(a)
            hexd = np.maximum(np.abs(ux), np.abs(ux) * 0.5 + np.abs(uy) * 0.8660254)
            d = np.hypot(dx, dy)
            px = 2.0 / w
            put(sl, np.clip((s * 1.9 - d) / (6 * px), 0, 1) * np.clip((d - s * 1.0) / px, 0, 1), (0.42, 0.44, 0.45), occ=0.35)    # the shade round it
            put(sl, np.clip((s * 1.32 - d) / px, 0, 1), (0.60, 0.61, 0.64), rough=0.36, metal=1.0)      # the washer
            nut = np.clip((s - hexd) / px, 0, 1)
            put(sl, nut, (0.50, 0.51, 0.54), rough=0.32, metal=1.0)
            put(sl, np.clip((s - hexd) / px, 0, 1) * np.clip((hexd - s * 0.82) / px, 0, 1), (0.74, 0.75, 0.78))      # the chamfer's light
            H[sl] += np.clip((s * 1.32 - d) / px, 0, 1) * 0.25 + nut * 0.8 + np.clip((s * 0.52 - d) / px, 0, 1) * 0.5
            put(sl, np.clip((s * 0.52 - d) / px, 0, 1) * np.clip((d - s * 0.40) / px, 0, 1), (0.25, 0.25, 0.27))
        rust = np.clip(noise(h, w, 14) * noise(h, w, 44) * 3.2 - 1.35, 0, 1) * 0.7
        put(sl, rust, (0.36, 0.17, 0.07), rough=0.85, metal=0.0)

    # ---- strips, once round a pipe (their ends meet): a weld bead, a thread, a jacket's band with rivets
    sl, xx, yy, w, h = grid('weld')
    v = (yy + 0.5) / h * 2 - 1
    bead = np.clip(1.0 - (v / 0.55) ** 2, 0, 1)
    rip = 0.5 + 0.5 * np.sin(TAU * xx / w * 46.0 + 2.2 * np.abs(v))                                     # the ripples, bowed
    wob = np.sin(TAU * xx / w * 3.0) * 0.5 + np.sin(TAU * xx / w * 7.0 + 1.0) * 0.5
    H[sl] = bead * (1.6 + 0.5 * rip + 0.25 * wob)
    heat = np.clip(1.0 - np.abs(np.abs(v) - 0.72) / 0.25, 0, 1)                                         # the heat's tint beside it
    C[sl] = np.array([0.46, 0.46, 0.48], np.float32)[None, None, :] * (0.85 + 0.25 * rip * bead)[:, :, None]
    put(sl, heat * 0.6, (0.36, 0.30, 0.42)); put(sl, np.clip(1.0 - np.abs(np.abs(v) - 0.9) / 0.1, 0, 1) * 0.45, (0.50, 0.38, 0.22))
    M[sl] = 1.0; R[sl] = 0.45 + 0.2 * bead
    sl, xx, yy, w, h = grid('thread')
    saw = ((yy + 0.5) / h * 8.0 + xx / w) % 1.0                                                           # eight turns, one start
    H[sl] = 1.4 * (1.0 - np.abs(saw * 2 - 1))
    C[sl] = np.array([0.56, 0.57, 0.60], np.float32)[None, None, :] * (0.62 + 0.38 * (1.0 - np.abs(saw * 2 - 1)))[:, :, None]
    M[sl] = 1.0; R[sl] = 0.36
    sl, xx, yy, w, h = grid('band')
    v = (yy + 0.5) / h
    C[sl] = np.array([0.66, 0.67, 0.69], np.float32)[None, None, :] * (1.0 + 0.06 * (np.repeat(rng.random((h, 1)).astype(np.float32), w, axis=1) - 0.5))[:, :, None]
    M[sl] = 1.0; R[sl] = 0.30
    H[sl] = 0.5 * ((v > 0.12) & (v < 0.88))
    for k in range(8):
        d = np.hypot(xx - (k + 0.5) * w / 8, yy - h / 2)
        H[sl] += np.clip(1.0 - (d / 6.0) ** 2, 0, 1) * 0.8
        put(sl, np.clip(9.0 - d, 0, 1) * np.clip(d - 5.5, 0, 1), occ=0.6)

    # ---- a display's window, a level gauge's scale, four round brass tags
    sl, xx, yy, w, h = grid('lcd')
    edge = np.minimum(np.minimum(xx, w - 1 - xx), np.minimum(yy, h - 1 - yy))
    C[sl] = np.array([0.020, 0.030, 0.026], np.float32); R[sl] = 0.12; M[sl] = 0.0
    put(sl, np.clip(9.0 - edge, 0, 1), (0.05, 0.05, 0.055), rough=0.5); H[sl] += np.clip(9.0 - edge, 0, 1) * 1.2
    sl, xx, yy, w, h = grid('scale')
    C[sl] = np.array([0.92, 0.92, 0.88], np.float32)[None, None, :] * (1.0 - 0.05 * noise(h, w, 32))[:, :, None]; R[sl] = 0.35; M[sl] = 0.0
    for k in range(51):
        ty = (0.04 + 0.92 * (1.0 - k / 50.0)) * h
        ln = 0.55 if k % 5 == 0 else 0.30
        put(sl, np.clip(1.4 - np.abs(yy - ty), 0, 1) * (xx < ln * w) * (xx > 0.06 * w), (0.03, 0.03, 0.03))
        if k % 5 == 0: put(sl, text_mask('scale', '%d' % (k * 2), 0.60 * w, ty + 0.014 * h, 0.03 * h, 'LEFT'), (0.03, 0.03, 0.03))
    sl, xx, yy, w, h = grid('tags')
    C[sl] = np.array([0.05, 0.05, 0.05], np.float32); R[sl] = 0.6; M[sl] = 0.0
    for k, s in enumerate(('V-101', 'V-102', 'D-7', 'HV-3')):
        cx, cy = (k % 2 + 0.5) * w / 2, (k // 2 + 0.5) * h / 2
        d = np.hypot(xx - cx, yy - cy)
        dsc = np.clip(60.0 - d, 0, 1)
        put(sl, dsc, (0.80, 0.62, 0.26), rough=0.38, metal=1.0)
        C[sl] *= (1.0 - 0.10 * noise(h, w, 10) * dsc)[:, :, None]
        put(sl, np.clip(7.0 - np.hypot(xx - cx, yy - (cy - 46.0)), 0, 1), (0.03, 0.03, 0.03), rough=0.8, metal=0.0)      # the chain's hole
        m = text_mask('tags', s, cx, cy + 12.0, 22.0)
        put(sl, m, (0.30, 0.21, 0.08), rough=0.6, height=-0.8)

    # ---- written out: colour; the normal from the height (x, y) with the occlusion in b; roughness, metal
    gy, gx = np.gradient(H)
    k = 0.9
    nx = np.clip(0.5 - 0.5 * gx * k, 0, 1); ny = np.clip(0.5 - 0.5 * gy * k, 0, 1)
    save_png_rect('kit_c', C)
    save_png_rect('kit_n', np.stack([nx, ny, O], axis=2))
    save_png_rect('kit_m', np.stack([R, M, np.zeros_like(R)], axis=2))
    print('KIT ATLAS', AW, AH)


def save_png_rect(name, rgb):
    import struct, zlib
    h, w = rgb.shape[0], rgb.shape[1]
    b = (np.clip(rgb, 0, 1) * 255.0 + 0.5).astype(np.uint8)
    raw = b''.join(b'\x00' + b[y].tobytes() for y in range(h))

    def chunk(tag, data):
        return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff)
    with open(os.path.join(OUT, name + '.png'), 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))


# ================================================================== pieces (in the local frame; z is "out" or "along")
def fine_of(dz):
    """The fine zone that goes with a mid zone: d70_tank0 -> d16_tank0."""
    return None if not dz else 'd16' + dz[dz.index('_'):]


def adisc(reg, z, r, seg=20, r0=0.0, flip=False):
    """A disc (or ring from r0) in the local xy plane at z, facing +z, with a region of the atlas laid over its square."""
    for k in range(seg):
        a0, a1 = TAU * k / seg, TAU * (k + 1) / seg
        P = [(r0 * math.cos(a0), r0 * math.sin(a0)), (r * math.cos(a0), r * math.sin(a0)), (r * math.cos(a1), r * math.sin(a1)), (r0 * math.cos(a1), r0 * math.sin(a1))]
        uv = [auv(reg, 0.5 + 0.5 * (-x if flip else x) / r, 0.5 - 0.5 * y / r) for (x, y) in P]
        pts = [(x, y, z) for (x, y) in P]
        n = (0, 0, -1.0 if flip else 1.0)
        if flip: pts = pts[::-1]; uv = uv[::-1]
        if r0 > 1e-6: quad('gse_kit', pts[0], pts[1], pts[2], pts[3], [n] * 4, uv)
        else: tri('gse_kit', pts[1:4] if not flip else pts[0:3], [n] * 3, uv[1:4] if not flip else uv[0:3])


def aplate(reg, w, h, z=0.0, back='gse_zinc', t=0.002):
    """A flat plate w x h in the local xy plane with a region of the atlas on its face."""
    P = [(-w / 2, -h / 2, z), (w / 2, -h / 2, z), (w / 2, h / 2, z), (-w / 2, h / 2, z)]
    quad('gse_kit', P[0], P[1], P[2], P[3], [(0, 0, 1)] * 4, [auv(reg, 0, 1), auv(reg, 1, 1), auv(reg, 1, 0), auv(reg, 0, 0)])
    if back: box(back, (-w / 2, -h / 2, z - t), (w / 2, h / 2, z - 0.0004), skip='+z')


def aband(reg, r, z0, z1, seg=16, bulge=0.0):
    """A band round the local z axis with a strip of the atlas laid once round it (weld beads, threads, jacket bands)."""
    zm, rm = 0.5 * (z0 + z1), r + bulge
    rows = [(r, z0, 0.0), (rm, zm, 0.5), (r, z1, 1.0)] if bulge > 0.0 else [(r, z0, 0.0), (r, z1, 1.0)]
    for (ra, za, va), (rb, zb, vb) in zip(rows, rows[1:]):
        for k in range(seg):
            a0, a1 = TAU * k / seg, TAU * (k + 1) / seg
            c0, s0, c1, s1 = math.cos(a0), math.sin(a0), math.cos(a1), math.sin(a1)
            quad('gse_kit', (ra * c0, ra * s0, za), (ra * c1, ra * s1, za), (rb * c1, rb * s1, zb), (rb * c0, rb * s0, zb),
                 [(c0, s0, 0), (c1, s1, 0), (c1, s1, 0), (c0, s0, 0)],
                 [auv(reg, k / seg, va), auv(reg, (k + 1) / seg, va), auv(reg, (k + 1) / seg, vb), auv(reg, k / seg, vb)])


def hexprism(g, af, z0, z1, ch=0.0, a0=0.0):
    """A hexagon bar along local z, `af` across its flats, the top's corners broken by `ch`."""
    R = af / 2 / math.cos(math.pi / 6)
    P = [(R * math.cos(a0 + TAU * k / 6), R * math.sin(a0 + TAU * k / 6)) for k in range(6)]
    zt = z1 - ch
    for k in range(6):
        (xa, ya), (xb, yb) = P[k], P[(k + 1) % 6]
        am = a0 + TAU * (k + 0.5) / 6; n = (math.cos(am), math.sin(am), 0.0)
        quad(g, (xa, ya, z0), (xb, yb, z0), (xb, yb, zt), (xa, ya, zt), [n] * 4)
        if ch > 0.0:
            f = (R - ch * 1.2) / R; nc = (0.6 * math.cos(am), 0.6 * math.sin(am), 0.8)
            quad(g, (xa, ya, zt), (xb, yb, zt), (xb * f, yb * f, z1), (xa * f, ya * f, z1), [nc] * 4)
    f = (R - ch * 1.2) / R if ch > 0.0 else 1.0
    for k in range(1, 5): tri(g, [(P[0][0] * f, P[0][1] * f, z1), (P[k][0] * f, P[k][1] * f, z1), (P[k + 1][0] * f, P[k + 1][1] * f, z1)], [(0, 0, 1)] * 3)


def stud_end(d, fine, out=1.0, nut_a=0.0):
    """A stud's end standing out of the local z = 0 face (+z): fine - a washer, a chamfered nut, the threaded
    end with its turns; else the plain hex that stands for it (a little smaller: the fine one covers it)."""
    if not fine:
        hexprism('gse_zinc', 1.5 * d, 0.0, 0.92 * d, a0=nut_a)
        return
    lathe('gse_zinc', [(1.08 * d, 0.0), (1.08 * d, 0.13 * d), (0.62 * d, 0.13 * d)], 8)                                   # the washer
    hexprism('gse_zinc', 1.62 * d, 0.13 * d, 1.0 * d, ch=0.09 * d, a0=nut_a)
    prof, z = [(0.5 * d, 1.0 * d)], 1.0 * d
    # (the turns of the thread: two grooves that are there to catch the light; a stud 30 mm across at arm's length)
    for k in range(2):
        prof += [(0.41 * d, z + 0.10 * d), (0.5 * d, z + 0.20 * d)]; z += 0.20 * d
    prof += [(0.38 * d, z + 0.10 * d * out), (0.0, z + 0.10 * d * out)]
    lathe('gse_zinc', prof, 6, sharp=2.0)


def screw_head(d, slot=True):
    """A pan-head screw on the local z = 0 face: a low dome with a slot."""
    lathe('gse_zinc', [(0.0, 0.42 * d), (0.45 * d, 0.36 * d), (0.82 * d, 0.2 * d), (0.95 * d, 0.0)][::-1], 10, sharp=-2.0)
    if slot: box('dark', (-0.85 * d, -0.09 * d, 0.30 * d), (0.85 * d, 0.09 * d, 0.432 * d), skip='-z')


def chain(g, p0, p1, sag=0.05, r=0.0022, n=9):
    """A light chain from p0 to p1, hanging: a thin rod through beads (its links, from where it is seen)."""
    p0, p1 = Vector(p0), Vector(p1)
    pts = [p0.lerp(p1, k / n) - Vector((0, 0, sag * 4.0 * (k / n) * (1 - k / n))) for k in range(n + 1)]
    sweep(g, pts, r, 4)
    for q in pts[1:-1]: box(g, (q.x - 2.2 * r, q.y - 2.2 * r, q.z - 1.4 * r), (q.x + 2.2 * r, q.y + 2.2 * r, q.z + 1.4 * r))


def cable_gland(d=0.022):
    """A cable gland on the local z = 0 face: its body's hex, the dome nut, the cable's first centimetres."""
    hexprism('gse_zinc', 1.25 * d, 0.0, 0.35 * d)
    lathe('gse_zinc', [(0.56 * d, 0.35 * d), (0.56 * d, 0.75 * d), (0.40 * d, 1.0 * d), (0.30 * d, 1.0 * d)], 10)
    lathe('gse_rubber', [(0.28 * d, 1.0 * d), (0.28 * d, 1.5 * d)], 8)


def gauge(M, dial, val, D=0.16, dz=None, stem=0.11, cock=True):
    """A dial gauge. Frame M: the origin at the middle of the dial's back, x right, y up, z out of the dial.
    Below it (-y) its socket, a hex and - `cock` - a gauge cock with its lever; `stem` metres to the line."""
    fz = fine_of(dz); Rc = 0.5 * D
    with xf(M):
        # the case (a cup), the bezel ring rolled over the window's edge
        lathe('fin', [(0.0, -0.31 * D), (0.44 * D, -0.31 * D), (Rc, -0.27 * D), (Rc, 0.0)], 20, sharp=0.5)
        lathe('fin', [(Rc, 0.0), (0.535 * D, 0.012 * D), (0.535 * D, 0.050 * D), (0.50 * D, 0.072 * D), (0.462 * D, 0.072 * D), (0.455 * D, 0.045 * D)], 24, sharp=0.5)
        with xf(T(0, 0, 0)):                                                                         # the socket below
            with xf(T(0, -Rc, -0.14 * D) @ RX(math.pi / 2)):
                lathe('gse_brass', [(0.07 * D, -0.02 * D), (0.07 * D, 0.10 * D)], 8)
                hexprism('gse_brass', 0.17 * D, 0.10 * D, 0.21 * D, ch=0.012 * D)
                lathe('gse_brass', [(0.055 * D, 0.21 * D), (0.055 * D, 0.21 * D + stem)], 8)
                if cock:
                    zc = 0.21 * D + 0.45 * stem
                    lathe('gse_brass', [(0.055 * D, zc - 0.11 * D), (0.12 * D, zc - 0.09 * D), (0.12 * D, zc + 0.09 * D), (0.055 * D, zc + 0.11 * D)], 10)
                    box('gse_p_black', (-0.03 * D, 0.115 * D, zc - 0.03 * D), (0.36 * D, 0.2 * D, zc + 0.03 * D))        # the lever, in front
                    with xf(T(0, 0.115 * D, zc) @ RX(-math.pi / 2)): hexprism('gse_brass', 0.09 * D, 0.0, 0.07 * D)
    with zn(dz), xf(M):
        adisc(dial, 0.030 * D, 0.458 * D, 24)                                                        # the face
        a = math.radians(225.0 - 270.0 * val)
        with xf(T(0, 0, 0.046 * D) @ RZ(a)):                                                         # the needle: a blade, its tail, the hub
            tri('dark', [(-0.02 * D, -0.012 * D, 0), (0.40 * D, 0.0, 0), (-0.02 * D, 0.012 * D, 0)], [(0, 0, 1)] * 3)
            box('dark', (-0.13 * D, -0.016 * D, -0.002 * D), (0.0, 0.016 * D, 0.0))
            lathe('gse_brass', [(0.035 * D, -0.004 * D), (0.035 * D, 0.012 * D), (0.0, 0.016 * D)], 10)
        # the window, a little domed
        lathe('g_glass', [(0.458 * D, 0.060 * D), (0.36 * D, 0.074 * D), (0.20 * D, 0.083 * D), (0.0, 0.086 * D)], 20, sharp=-2.0)
    if fz:
        with zn(fz), xf(M):
            for k in range(3):                                                                       # the bezel's screws
                b = math.radians(90.0 + 120.0 * k)
                with xf(T(0.497 * D * math.cos(b), 0.497 * D * math.sin(b), 0.068 * D) @ RZ(b)): screw_head(0.022 * D * 2.2)
            with xf(T(0.26 * D, -0.28 * D, 0.031 * D)): box('g_p_red', (-0.012 * D, -0.012 * D, 0.0), (0.012 * D, 0.012 * D, 0.004 * D))      # the stop pin
            with xf(T(0, 0, -0.31 * D) @ RX(math.pi)):                                               # the blow-out plug at the back
                lathe('gse_rubber', [(0.09 * D, 0.0), (0.09 * D, 0.02 * D), (0.0, 0.03 * D)], 10)


def tag_plate(M, k, w=0.11, dz=None):
    """A small plate of the atlas (PLATES[k]) on two screws. Frame M: x right, y up, z out."""
    h = w / 2
    with zn(dz), xf(M): aplate('plate%d' % k, w, h)
    fz = fine_of(dz)
    if fz:
        with zn(fz), xf(M):
            for sx in (-1, 1):
                with xf(T(sx * (w / 2 - 0.006), 0.0, 0.0)): screw_head(0.0045)


def readout(M, text, unit_plate, dz=None):
    """A digital indicator in a housing with a hood: lit figures, a unit plate, a cable gland and its conduit
    down. Frame M: the middle of its back, x right, y up, z out."""
    fz = fine_of(dz)
    with xf(M):
        box('gse_p_grey', (-0.10, -0.075, 0.0), (0.10, 0.075, 0.085))
        box('gse_p_grey', (-0.115, 0.075, 0.0), (0.115, 0.083, 0.14))                                # the hood
        for sx in (-1, 1): box('gse_p_grey', (sx * 0.115 - 0.004, -0.02, 0.085), (sx * 0.115 + 0.004, 0.083, 0.14))
        with xf(T(0.0, -0.075, 0.045) @ RX(math.pi / 2)):
            cable_gland(0.024)
            pipe('gse_rubber', [(0, 0, 0.03), (0, 0, 0.16), (0, -0.375, 0.20), (0, -0.375, 1.52)], 0.009, 6, bend=0.06)      # the cable: back to the shell, down it
    with zn(dz), xf(M):
        with xf(T(0.0, 0.012, 0.0855)): aplate('lcd', 0.15, 0.075, back=None)
        label('gse_lcd', text, 0.05, T(0.0, -0.006, 0.0864))
        with xf(T(0.0, -0.052, 0.0855)): aplate('plate%d' % unit_plate, 0.07, 0.035, back=None)
    if fz:
        with zn(fz), xf(M):
            for (sx, sy) in ((-1, -1), (1, -1), (-1, 1), (1, 1)):
                with xf(T(sx * 0.088, sy * 0.063, 0.085)): screw_head(0.006)
            with xf(T(0.06, -0.052, 0.085)): lathe('g_p_red', [(0.007, 0.0), (0.007, 0.006), (0.0, 0.008)], 8)      # a lamp's cap


def level_glass(M, h=0.62, level=0.6, dz=None):
    """A sight glass beside a scale: a glass tube between two gauge valves, four guard rods, a red float.
    Frame M: the tube's foot, x right, y up (the tube runs up y), z out."""
    fz = fine_of(dz)
    with xf(M @ RX(-math.pi / 2)):                                                                   # (local z = up the tube)
        for z in (0.0, h):                                                                           # the two gauge valves' bodies
            with xf(T(0, 0, z)):
                box('gse_brass', (-0.022, -0.022, -0.03), (0.022, 0.022, 0.03))
                cyl('gse_brass', (0, 0.0, 0.0), (0, 0.24, 0.0), 0.011, 8)                            # to the vessel (behind)
                cyl('gse_brass', (0.022, 0, 0), (0.06, 0, 0), 0.007, 6)
    with zn(dz), xf(M @ RX(-math.pi / 2)):
        lathe('g_glass', [(0.016, 0.03), (0.016, h - 0.03)], 10)
        cyl('g_p_red', (0, 0, 0.03), (0, 0, 0.03 + (h - 0.06) * level), 0.011, 8)                    # the liquid's column, red behind the glass
        for z in (0.0, h):
            with xf(T(0.06, 0, z) @ RY(math.pi / 2)): lathe('gse_p_red', [(0.022, 0.0), (0.022, 0.006), (0.004, 0.008)], 10)      # the valves' small wheels
        with xf(T(-0.062, 0.0, h / 2) @ RX(math.pi / 2)):                                           # the scale, to the left of the tube
            P = [(-0.03, -h / 2 + 0.02, 0), (0.03, -h / 2 + 0.02, 0), (0.03, h / 2 - 0.02, 0), (-0.03, h / 2 - 0.02, 0)]
            quad('gse_kit', P[0], P[1], P[2], P[3], [(0, 0, 1)] * 4, [auv('scale', 0, 1), auv('scale', 1, 1), auv('scale', 1, 0), auv('scale', 0, 0)])
            box('gse_zinc', (-0.03, -h / 2 + 0.02, -0.003), (0.03, h / 2 - 0.02, -0.0004), skip='+z')
    if fz:
        with zn(fz), xf(M @ RX(-math.pi / 2)):
            for (sx, sy) in ((-1, -1), (1, -1), (-1, 1), (1, 1)): cyl('gse_zinc', (sx * 0.02, sy * 0.02, 0.03), (sx * 0.02, sy * 0.02, h - 0.03), 0.0028, 5, caps=False)
            for z in (0.03, h - 0.03):
                with xf(T(0, 0, z)): hexprism('gse_brass', 0.042, -0.012, 0.012)


def weld(r, dz, w=0.022):
    """A weld bead round the local z axis at z = 0."""
    if dz:
        with zn(dz): aband('weld', r + 0.0005, -w / 2, w / 2, 16, bulge=0.004)


def flange_pair(g, p, axis, r, t=0.045, dz=None):
    """Two flanges bolted together round a gasket, the pipe through them along `axis`."""
    p = Vector(p); ax = Vector(axis).normalized(); Rf = r * 1.7; gp = 0.004
    nb = 12 if r >= 0.18 else 8
    reg = 'ring12' if nb == 12 else 'ring8'
    paint = 'gse_p_grey'
    m, _ = frame_z(p - ax * t, p + ax)
    fz = fine_of(dz)
    with xf(m):
        lathe(paint, [(r + 0.003, -0.42 * r), (r * 1.20, -0.02 * r), (r * 1.20, 0.0)], 16)                      # the hubs
        lathe(paint, [(r * 1.20, 2 * t), (r * 1.20, 2 * t + 0.02 * r), (r + 0.003, 2 * t + 0.42 * r)], 16)
        lathe(paint, [(0.002, -0.42 * r), (r + 0.003, -0.42 * r)], 16)                                       # closed where no pipe of the same bore goes on (an elbow of a thinner line)
        lathe(paint, [(r + 0.003, 2 * t + 0.42 * r), (0.002, 2 * t + 0.42 * r)], 16)
        lathe(paint, [(Rf, 0.0), (Rf, t - gp)], 20); lathe(paint, [(Rf, t + gp), (Rf, 2 * t)], 20)             # the rims
        lathe('gse_rubber', [(Rf, t - gp), (Rf - 0.010, t - gp), (Rf - 0.010, t + gp), (Rf, t + gp)], 20, sharp=2.0)      # the gasket's edge, set back
        adisc(reg, 2 * t, Rf, 20, r0=r * 1.20)                                                                 # the faces: the bolt circle baked
        adisc(reg, 0.0, Rf, 20, r0=r * 1.20, flip=True)
        weld(r, dz);
        with xf(T(0, 0, -0.42 * r)): weld(r, dz)
        with xf(T(0, 0, 2 * t + 0.42 * r)): weld(r, dz)
    d = Rf * 0.070 / 0.81                    # (the stud's diameter: the baked nut's flats are 0.07 of the face's radius from its middle, the fine nut is 1.62 d across)
    for zone, fine in ((dz, False), (fz, True)):
        if not zone: continue
        with zn(zone), xf(m):
            for k in range(nb):
                a = TAU * (k + 0.5) / nb; x, y = Rf * 0.835 * math.cos(a), Rf * 0.835 * math.sin(a)
                with xf(T(x, y, 2 * t) @ RZ(a)): stud_end(d, fine)
                with xf(T(x, y, 0.0) @ RX(math.pi) @ RZ(-a)): stud_end(d, fine)
                if fine: cyl('gse_zinc', (x, y, t - gp - 0.001), (x, y, t + gp + 0.001), 0.5 * d, 6, caps=False)      # the stud across the gap


def valve_body(g, p, axis, r, act=None, dz=None, up=(0, 0, 1)):
    """A globe valve in a line along `axis`: flanged ends, a bolted bonnet, yoke, stem and gland; a handwheel,
    or - `act` - a diaphragm actuator with its positioner."""
    p = Vector(p); ax = Vector(axis).normalized(); u = Vector(up).normalized()
    side = ax.cross(u).normalized()
    fz = fine_of(dz)
    flange_pair(g, p - ax * (1.7 * r + 0.045), ax, r * 1.05, dz=dz); flange_pair(g, p + ax * (1.7 * r + 0.045), ax, r * 1.05, dz=dz)
    mb, _ = frame_z(p - ax * (1.7 * r), p + ax)
    with xf(mb):                                                                                               # the body, a casting
        lathe('gse_cast', [(r * 1.06, 0.0), (r * 1.18, 0.45 * r), (r * 1.72, 1.15 * r), (r * 1.86, 1.7 * r), (r * 1.72, 2.25 * r), (r * 1.18, 2.95 * r), (r * 1.06, 3.4 * r)], 16)
    mu = Matrix((side, ax, u)).transposed().to_4x4(); mu.translation = p                                      # (local: x across, y along the line, z up the stem)
    hb = r * 2.05                                                                                              # the bonnet's flange
    wheel_R = max(0.15, r * 1.45)
    hy = hb + 0.03 + max(0.20, r * 1.5)                                                                        # the yoke's top
    rs = max(0.010, r * 0.11)                                                                                  # the stem
    with xf(mu):
        lathe('gse_cast', [(r * 1.20, r * 1.2), (r * 1.20, hb - 0.03), (r * 1.62, hb - 0.03), (r * 1.62, hb), (r * 1.62, hb + 0.03), (r * 0.75, hb + 0.03), (r * 0.55, hb + 0.03 + 0.5 * r)], 16, sharp=0.9)
        for s in (-1, 1):                                                                                      # the yoke's two arms
            obox('gse_cast', (s * r * 0.62, 0, hb + 0.03), (s * r * 0.62, 0, hy), max(0.022, r * 0.22), max(0.02, r * 0.16), up=(0, 1, 0))
        box('gse_cast', (-r * 0.78, -max(0.03, r * 0.2), hy), (r * 0.78, max(0.03, r * 0.2), hy + max(0.03, r * 0.22)))
        ztop = hy + max(0.03, r * 0.22)
        cyl('fin', (0, 0, hb + 0.03 + 0.5 * r), (0, 0, ztop + (0.10 if not act else 0.04)), rs, 8)            # the stem
        zg = hb + 0.03 + 0.5 * r                                                                               # the packing gland's follower
        box('gse_cast', (-r * 0.5, -rs * 1.6, zg + 0.02), (r * 0.5, rs * 1.6, zg + 0.045))
    with zn(dz), xf(mu):
        for k in range(8):                                                                                     # the bonnet's studs
            a = TAU * (k + 0.5) / 8
            with xf(T(r * 1.42 * math.cos(a), r * 1.42 * math.sin(a), hb + 0.03) @ RZ(a)): stud_end(max(0.012, r * 0.085), False)
        with xf(T(0, 0, zg + 0.06)): aband('thread', rs + 0.0006, 0.0, hy - zg - 0.08, 8)                      # the stem's thread, between gland and yoke
    if fz:
        with zn(fz), xf(mu):
            for k in range(8):
                a = TAU * (k + 0.5) / 8
                with xf(T(r * 1.42 * math.cos(a), r * 1.42 * math.sin(a), hb + 0.03) @ RZ(a)): stud_end(max(0.012, r * 0.085), True)
                with xf(T(r * 1.42 * math.cos(a), r * 1.42 * math.sin(a), hb - 0.03) @ RX(math.pi) @ RZ(-a)): stud_end(max(0.012, r * 0.085), True)
            for s in (-1, 1):                                                                                  # the gland's two studs
                with xf(T(s * r * 0.36, 0, zg + 0.045)): stud_end(max(0.008, r * 0.05), True, out=3.0)
                cyl('gse_zinc', (s * r * 0.36, 0, zg - 0.01), (s * r * 0.36, 0, zg + 0.045), max(0.004, r * 0.025), 6, caps=False)
            with xf(T(0, 0, zg + 0.045)): lathe('gse_brass', [(rs * 1.9, 0.0), (rs * 1.9, 0.012), (rs * 1.15, 0.02)], 10)      # the gland nut round the stem
            with xf(T(0.0, -max(0.03, r * 0.2) - 0.001, hy - 0.5 * max(0.20, r * 1.5)) @ RX(math.pi / 2)):   # the maker's plate on the yoke's arm side
                with xf(T(0, 0, 0)): aplate('plate4' if act else 'plate15', min(0.14, r * 1.1), min(0.07, r * 0.55))
            # a brass tag on a chain from the yoke
            c0 = Vector((r * 0.62, 0.02, hy - 0.02)); c1 = Vector((r * 0.62 + 0.10, 0.03, hy - 0.16))
            chain('gse_zinc', c0, c1, 0.02)
            with xf(T(c1.x, c1.y, c1.z - 0.028) @ RX(math.pi / 2)): adisc_tag(0 if act else 3)
    if act:
        Ra = max(0.20, r * 1.35)
        with xf(mu):
            z0 = ztop + 0.02
            # the diaphragm case: two dished halves bolted at the rim, the spring barrel over it
            lathe('gse_p_blue', [(rs * 2.2, z0), (Ra * 0.55, z0), (Ra * 0.95, z0 + 0.07), (Ra, z0 + 0.085), (Ra + 0.02, z0 + 0.085), (Ra + 0.02, z0 + 0.105), (Ra, z0 + 0.105),
                                 (Ra * 0.95, z0 + 0.12), (Ra * 0.55, z0 + 0.19), (Ra * 0.34, z0 + 0.19), (Ra * 0.34, z0 + 0.19 + 1.1 * Ra), (Ra * 0.26, z0 + 0.22 + 1.1 * Ra), (0.0, z0 + 0.22 + 1.1 * Ra)], 20, sharp=0.9)
            # the positioner on the yoke, its air line up to the case
            box('gse_p_grey', (r * 0.62 + 0.02, -0.06, hy - 0.20), (r * 0.62 + 0.11, 0.06, hy - 0.02))
            pipe('copper', [(r * 0.62 + 0.065, 0.0, hy - 0.02), (r * 0.62 + 0.065, 0.0, z0 - 0.03), (Ra * 0.75, 0.0, z0 - 0.03), (Ra * 0.75, 0.0, z0 + 0.03)], 0.005, 5, bend=0.03)
            with xf(T(r * 0.62 + 0.065, 0.0, hy - 0.20) @ RX(math.pi)):
                cable_gland(0.022)
                pipe('gse_rubber', [(0, 0, 0.03), (0, 0, 0.16), (0.0, 0.10, 0.22)], 0.008, 6, bend=0.05)
        with zn(dz), xf(mu):
            for k in range(16):
                a = TAU * (k + 0.5) / 16
                with xf(T((Ra + 0.008) * math.cos(a), (Ra + 0.008) * math.sin(a), z0 + 0.105) @ RZ(a)): stud_end(0.011, False)
            with xf(T(r * 0.62 + 0.1101, 0.0, hy - 0.11) @ RY(math.pi / 2) @ RZ(math.pi / 2)): aplate('plate6', 0.10, 0.05, back=None)
            with xf(T(0.0, -Ra * 0.34 - 0.0015, z0 + 0.19 + 0.55 * Ra) @ RX(math.pi / 2)): aplate('plate5', min(0.16, Ra * 0.6), min(0.08, Ra * 0.3))
            # the travel indicator on the yoke: a scale and its pointer on the stem
            with xf(T(-r * 0.62 - 0.012, -0.0, hy - 0.11) @ RY(-math.pi / 2) @ RZ(-math.pi / 2)): box('white', (-0.012, -0.05, 0.0), (0.012, 0.05, 0.002))
            box('g_p_red', (-r * 0.62, -0.004, hy - 0.125), (0.0, 0.004, hy - 0.117))
        if fz:
            with zn(fz), xf(mu):
                for k in range(16):
                    a = TAU * (k + 0.5) / 16
                    with xf(T((Ra + 0.008) * math.cos(a), (Ra + 0.008) * math.sin(a), z0 + 0.105) @ RZ(a)): stud_end(0.011, True)
                    with xf(T((Ra + 0.008) * math.cos(a), (Ra + 0.008) * math.sin(a), z0 + 0.085) @ RX(math.pi) @ RZ(-a)): stud_end(0.011, True)
                with xf(T(0, 0, z0 + 0.22 + 1.1 * Ra)): hexprism('gse_zinc', 0.03, 0.0, 0.022, ch=0.003)       # the spring's adjusting screw
                with xf(T(Ra * 0.75, 0.0, z0 + 0.03)): hexprism('gse_brass', 0.014, -0.012, 0.004)             # the air line's fitting
                for (sy, sz) in ((-1, -1), (1, -1), (-1, 1), (1, 1)):                                         # the positioner's cover screws
                    with xf(T(r * 0.62 + 0.11, sy * 0.05, hy - 0.11 + sz * 0.08) @ RY(math.pi / 2)): screw_head(0.005)
    else:
        with xf(mu):                                                                                           # the wheel's hub
            lathe('gse_p_red', [(rs * 2.4, ztop + 0.065), (rs * 2.4, ztop + 0.10), (rs * 1.6, ztop + 0.108)], 10)
        with zn(dz), xf(mu):
            zw = ztop + 0.085
            torus('gse_p_red', (0, 0, zw + 0.02), (0, 0, 1), wheel_R, max(0.011, wheel_R * 0.075), 20, 6)
            for k in range(5):                                                                                 # five spokes, dished up to the rim
                a = TAU * k / 5
                cyl('gse_p_red', (rs * 2.2 * math.cos(a), rs * 2.2 * math.sin(a), zw), (wheel_R * math.cos(a), wheel_R * math.sin(a), zw + 0.02), max(0.008, wheel_R * 0.055), 6, caps=False, r1=max(0.006, wheel_R * 0.04))
        if fz:
            with zn(fz), xf(mu):
                with xf(T(0, 0, ztop + 0.108)): stud_end(rs * 1.5, True)                                       # the wheel's nut on the stem's end
                with xf(T(0, 0, ztop)): hexprism('gse_brass', rs * 3.6, 0.0, 0.06, ch=0.004)                   # the yoke's stem nut


def adisc_tag(k):
    """A round brass tag (atlas `tags`, one of four) 4 cm across, both faces."""
    x, y, w, h = AT['tags']
    AT['_tag'] = (x + (k % 2) * w // 2, y + (k // 2) * h // 2, w // 2, h // 2)
    adisc('_tag', 0.0008, 0.02, 12); adisc('_tag', -0.0008, 0.02, 12, flip=True)


def u_bolt(M, r, dz, drop=0.16):
    """A U-bolt over a pipe of radius r that lies along the local x axis with its middle at the origin;
    the legs go down -z through the support `drop` under the middle, nuts underneath."""
    fz = fine_of(dz); d = 0.016
    for zone, fine in ((dz, False), (fz, True)):
        if not zone: continue
        with zn(zone), xf(M):
            if not fine:
                pts = [Vector((0, (r + d / 2) * math.cos(a), (r + d / 2) * math.sin(a))) for a in [math.pi * k / 8 for k in range(9)]]
                sweep('gse_zinc', [Vector((0, r + d / 2, -drop - 0.03))] + pts + [Vector((0, -r - d / 2, -drop - 0.03))], d / 2, 6)
            else:
                for s in (-1, 1):
                    with xf(T(0, s * (r + d / 2), -drop - 0.012) @ RX(math.pi)): stud_end(d, True)
                    with xf(T(0, s * (r + d / 2), -drop + 0.012)): stud_end(d, True, out=0.2)


def instrument_rail(M, tag, dz, hp=False, vals=(0.45, 0.62, 0.55)):
    """A vessel's instruments at eye height: a tapping out of the shell (the local x axis, the shell at
    x = 0), a rail across, three gauges on their cocks - pressure, differential pressure, temperature -, a
    digital level indicator on a bracket, a drain with its plug on a chain, tags. Frame M: x out of the shell, y
    to the left seen from outside, z up; the origin on the shell at the rail's height."""
    fz = fine_of(dz); xr = 0.30; rr = 0.017
    with xf(M):
        cyl('fin', (-0.05, 0, 0), (xr, 0, 0), rr, 8)
        with xf(T(0.012, 0, 0) @ RY(math.pi / 2)): lathe('gse_p_grey', [(0.05, -0.012), (0.05, 0.0), (rr, 0.02)], 12)      # the boss on the shell
        cyl('fin', (xr, -0.36, 0), (xr, 0.36, 0), rr, 8)
        for s in (-1, 1):
            with xf(T(xr, s * 0.36, 0) @ RX(-s * math.pi / 2)): hexprism('fin', 0.04, 0.0, 0.022, ch=0.003)                # the rail's end caps
        # a root valve between shell and rail
        with xf(T(0.15, 0, 0) @ RY(math.pi / 2)): lathe('gse_brass', [(rr, -0.04), (0.03, -0.03), (0.03, 0.03), (rr, 0.04)], 10)
        cyl('gse_brass', (0.15, 0, 0.03), (0.15, 0, 0.075), 0.006, 6)
        box('gse_p_red', (0.15 - 0.045, -0.008, 0.075), (0.15 + 0.045, 0.008, 0.083))
        # the drain under the rail's end
        cyl('fin', (xr, -0.30, 0), (xr, -0.30, -0.10), 0.009, 6)
        with xf(T(xr, -0.30, -0.10) @ RX(math.pi)): hexprism('gse_brass', 0.022, 0.0, 0.02)
        # the indicator's bracket off the shell
        obox('gse_p_grey', (0.0, 0.62, 0.20), (xr - 0.02, 0.62, 0.20), 0.04, 0.006)
        obox('gse_p_grey', (0.0, 0.62, 0.06), (xr - 0.02, 0.62, 0.20), 0.03, 0.006)
    D = 0.16; zc = 0.19 + 0.5 * D
    for k, (y, dial, plate) in enumerate(((-0.24, 'dial_hp' if hp else 'dial_p', 0), (0.0, 'dial_dp', 3), (0.24, 'dial_t', 1))):
        Mg = M @ T(xr, y, zc) @ FACE @ T(0, 0, 0.14 * D)
        gauge(Mg, dial, vals[k], D, dz, stem=zc - 0.5 * D - 0.21 * D - rr * 0.5)
        tag_plate(M @ T(xr + 0.001 + rr, y, -0.045) @ FACE, plate, 0.09, dz)
    readout(M @ T(xr - 0.02, 0.62, 0.20) @ FACE, tag, 11, dz)
    tag_plate(M @ T(xr + 0.066, 0.62, 0.095) @ FACE, 13, 0.07, dz)                                             # the calibration label under it
    if fz:
        with zn(fz), xf(M):
            chain('gse_zinc', (xr, -0.30, -0.02), (xr + 0.02, -0.30, -0.135), 0.015)
            with xf(T(xr, -0.30, -0.12) @ RX(math.pi)): lathe('gse_brass', [(0.008, 0.0), (0.008, 0.012), (0.0, 0.014)], 8)       # the plug
            for y in (-0.24, 0.0, 0.24):                                                                       # the cocks' unions on the rail
                with xf(T(xr, y, rr)): hexprism('gse_brass', 0.03, 0.0, 0.016, ch=0.002)
            for (yy, zz) in ((0.62, 0.20),):
                for sx in (-1, 1):
                    with xf(T(0.0, yy + sx * 0.012, zz) @ RY(math.pi / 2)): stud_end(0.008, True)             # the bracket's bolts into its pad
