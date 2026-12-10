# The shopping centre's two textures (Kestrel Court; texture slots kTexMall + 0 and + 1, world_textures.cpp):
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/mall/make_mall_tex.py
# Output (assets/places/mall/tex/ - inside the package's folder, so a release ships them with it):
#   granite.png + granite_h.png   2048 x 2048: polished BLACK GRANITE (linear ~0.02), four 1.2 m tiles (2 x 2) with their 2 mm joints, so
#                                 the floor's uv (material tile 2.4) repeats every 2.4 m and neighbouring tiles differ;
#                                 painted from periodic noise (seamless by construction): a near-black ground, grey
#                                 feldspar specks, a few white quartz grains, faint pale veins, a little tone per tile.
#                                 Its height: flat polish, the joints sunk.
#   atlas.png + atlas_h.png       4096 x 4096: every printed thing of the centre (layout: tools/mall/mall_atlas.py) - the
#                                 menu boards, posters and screen pictures (made with an image model, tools/mall/src_img/,
#                                 all names invented, no real brand), and painted here in numpy: garment cloth, book
#                                 spines and covers, shoe and toy boxes, medicine packs, signs, small device screens.
# The letters are make_goods.py's stroke glyphs (its painting helpers are read from that file, not copied).
import bpy, math, os, sys
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, '..', '..'))
sys.path.insert(0, HERE)
import mall_atlas as M
OUT = os.path.join(ROOT, 'assets', 'places', 'mall', 'tex')
os.makedirs(OUT, exist_ok=True)

# the goods' painting helpers (rect, grad, ellipse, stripes, text, greek_line, barcode, ...) on a 4096 canvas C / HM
_src = open(os.path.join(ROOT, 'tools', 'shop', 'make_goods.py'), encoding='utf-8').read()
_src = _src[:_src.index('# ------------------------------------------------------------------ meshes')]
G = {'__file__': os.path.join(ROOT, 'tools', 'shop', 'make_goods.py')}
exec(compile(_src, 'make_goods_helpers', 'exec'), G)
C, HM, rect, grad, ellipse, stripes, text, greek_line, barcode, star, wave, diag = (G[k] for k in ('C', 'HM', 'rect', 'grad', 'ellipse', 'stripes', 'text', 'greek_line', 'barcode', 'star', 'wave', 'diag'))
PAL, NAMES, dark, light, ink_on = G['PAL'], G['NAMES'], G['dark'], G['light'], G['ink_on']
WHITE, BLACK = G['WHITE'], G['BLACK']
A = M.A
G['L']['&'] = [[(0.95, 1), (0.25, 0.42), (0.2, 0.15), (0.38, 0), (0.6, 0.1), (0.6, 0.3), (0.05, 0.7), (0.15, 0.95), (0.45, 1), (0.95, 0.5)]]
assert C.shape[0] == A


def log(*a): print('[malltex]', *a, flush=True)


def save(name, rgb, h=None):
    """rgb: (H, W, 3) 0..1, row 0 the top; h: (H, W) or None."""
    H, W = rgb.shape[:2]
    for nm, data in ((name, rgb), (name + '_h', h)):
        if data is None: continue
        img = bpy.data.images.new(nm, W, H, alpha=True)
        px = np.ones((H, W, 4), np.float32)
        if data.ndim == 2: px[:, :, 0] = px[:, :, 1] = px[:, :, 2] = data
        else: px[:, :, :3] = data
        img.pixels.foreach_set(np.ascontiguousarray(np.clip(px[::-1], 0, 1)).ravel())
        img.filepath_raw = os.path.join(OUT, nm + '.png'); img.file_format = 'PNG'
        img.save()
        bpy.data.images.remove(img)
        log('wrote', nm + '.png', W, 'x', H)


# ------------------------------------------------------------------ the granite
def periodic_noise(n, scale_px, seed):
    """Band-limited noise of about `scale_px` features, periodic over n (an FFT of white noise)."""
    r = np.random.RandomState(seed)
    f = np.fft.fftfreq(n)
    fx, fy = np.meshgrid(f, f)
    k = np.sqrt(fx * fx + fy * fy) * scale_px
    filt = np.exp(-k * k * 2.0)
    x = np.real(np.fft.ifft2(np.fft.fft2(r.randn(n, n)) * filt))
    x -= x.mean(); x /= x.std() + 1e-9
    return x.astype(np.float32)


def granite():
    n = 2048
    # DEEP CHARCOAL, NOT BLACK (2026-12-10, agent "mallnight"): the ground was sRGB 0.085 (linear 0.008) - so dark that it
    # took no lamp's light: at night the floor was pure black, a mirror and nothing else. Now sRGB ~0.15 (linear ~0.02,
    # with the specks; 0.045 read as grey stone by day - round 2): pools of the spot lamps read on it and it still reads as black granite (a
    # polished "absolute black" measures about that), its fine light speckle a little stronger so it reads as stone.
    base = np.full((n, n), 0.14, np.float32)                            # sRGB: black with a charcoal depth
    cloud = periodic_noise(n, 90.0, 1) * 0.5 + periodic_noise(n, 30.0, 2) * 0.3
    base += 0.018 * cloud
    fine = periodic_noise(n, 2.2, 3)
    mid = periodic_noise(n, 5.0, 4)
    felds = np.clip((fine * 0.6 + mid * 0.6 - 1.05) * 0.6, 0, 1)        # grey feldspar specks
    quartz = np.clip((periodic_noise(n, 1.6, 5) - 3.1) * 1.2, 0, 1)    # a few white grains
    mica = np.clip((periodic_noise(n, 1.3, 6) - 3.4) * 2.0, 0, 1)      # glints
    # faint veins: thin lines where a warped noise crosses zero
    w = periodic_noise(n, 520.0, 7) + 0.10 * periodic_noise(n, 60.0, 8)
    vein = np.exp(-(w / 0.012) ** 2) * np.clip(periodic_noise(n, 300.0, 9) * 0.9 + 0.1, 0, 1)
    g = base + 0.20 * felds + 0.50 * quartz + 0.30 * mica + 0.04 * vein
    # a little tone per tile (four 1.2 m tiles), the joints between them (2 mm: 3 px)
    yy, xx = np.mgrid[0:n, 0:n]
    tile = (xx >= n // 2).astype(np.int32) + 2 * (yy >= n // 2).astype(np.int32)
    tone = np.array([1.00, 0.95, 1.04, 0.97], np.float32)[tile]
    g *= tone
    rgb = np.stack([g * 1.00, g * 1.005, g * 1.025], -1)                  # a breath of blue in the black
    rgb[..., :] += (quartz * 0.04)[..., None] * np.array([1.0, 0.95, 0.85], np.float32)
    h = np.full((n, n), 0.75, np.float32) + 0.015 * felds - 0.01 * vein
    for c in (0, n // 2):
        for d in (-1, 0, 1):
            for arr in (rgb, ):
                arr[(c + d) % n, :, :] = 0.06; arr[:, (c + d) % n, :] = 0.06
            h[(c + d) % n, :] = 0.2; h[:, (c + d) % n] = 0.2
        for d in (-2, 2):                                                # the tile's eased edge
            h[(c + d) % n, :] = np.minimum(h[(c + d) % n, :], 0.55); h[:, (c + d) % n] = np.minimum(h[:, (c + d) % n], 0.55)
    save('granite', np.clip(rgb, 0, 1), np.clip(h, 0, 1))


# ------------------------------------------------------------------ the atlas
def load_png(path, w, h):
    """An image from disk scaled to w x h; row 0 the top, 0..1 RGB."""
    img = bpy.data.images.load(path)
    img.scale(w, h)
    px = np.array(img.pixels[:], np.float32).reshape(h, w, 4)[::-1, :, :3]
    bpy.data.images.remove(img)
    return px


def put(rect_, px):
    x, y, w, h = rect_
    C[y:y + h, x:x + w] = px[:h, :w]


def src(i): return os.path.join(HERE, 'src_img', 'm%02d.png' % i)


def cloth(k, r):
    x, y, w, h = M.PRINT[k]
    rng = np.random.RandomState(100 + k)
    cols = [(0.08, 0.10, 0.20), (0.85, 0.83, 0.78), (0.55, 0.12, 0.12), (0.20, 0.32, 0.22), (0.62, 0.48, 0.30), (0.12, 0.12, 0.13),
            (0.30, 0.45, 0.65), (0.80, 0.62, 0.55), (0.40, 0.40, 0.42), (0.70, 0.60, 0.20), (0.90, 0.90, 0.92), (0.22, 0.18, 0.30)]
    c0 = cols[k % len(cols)]
    rect(x, y, x + w, y + h, c0)
    kind = k % 8
    if kind == 1:                                       # stripes
        stripes(x, y, x + w, y + h, cols[(k + 3) % len(cols)], 32, 10)
    elif kind == 2:                                     # a check
        for t in range(0, w, 64): rect(x + t, y, x + t + 20, y + h, dark(c0, 0.6), 0.6); rect(x, y + t, x + w, y + t + 20, dark(c0, 0.6), 0.6)
        for t in range(0, w, 64): rect(x + t + 40, y, x + t + 43, y + h, cols[(k + 5) % len(cols)], 0.8); rect(x, y + t + 40, x + w, y + t + 43, cols[(k + 5) % len(cols)], 0.8)
    elif kind == 3:                                     # denim: a twill
        rect(x, y, x + w, y + h, (0.16, 0.24, 0.40))
        stripes(x, y, x + w, y + h, (0.30, 0.38, 0.55), 6, 2, k=1.0)
    elif kind == 4:                                     # a knit: rows of loops
        for yy in range(y, y + h, 12):
            for xx in range(x, x + w, 10): ellipse(xx + 5, yy + 6, 4.2, 6.5, light(c0, 0.12), 0.8, shade=0.6)
    elif kind == 5:                                     # a floral print
        for _ in range(26):
            cx, cy = x + rng.uniform(10, w - 10), y + rng.uniform(10, h - 10)
            pc = cols[rng.randint(len(cols))]
            for a in range(5): ellipse(cx + 9 * math.cos(a * 1.257), cy + 9 * math.sin(a * 1.257), 7, 7, pc)
            ellipse(cx, cy, 4, 4, (0.95, 0.85, 0.30))
    elif kind == 6:                                     # a graphic tee: a shape on the chest
        ellipse(x + w / 2, y + h * 0.4, w * 0.22, w * 0.22, cols[(k + 4) % len(cols)])
        text(x + w / 2, y + h * 0.68, 18, NAMES[k], ink_on(c0), align='c', maxw=w * 0.8)
    elif kind == 7:                                     # a fine herringbone
        for t in range(0, h, 16): stripes(x, y + t, x + w, y + t + 8, dark(c0, 0.75), 8, 3, k=1.0 if (t // 16) % 2 else -1.0)
    # weave in the height
    G['HM'][y:y + h, x:x + w] += 0.04 * (np.random.RandomState(k).rand(h, w).astype(np.float32) - 0.5)


def spines():
    rng = np.random.RandomState(7)
    for k in range(M.SPINES):
        x, y, w, h = M.spine(k)
        c = PAL[rng.randint(len(PAL))]
        if rng.rand() < 0.3: c = (rng.uniform(0.75, 0.95), rng.uniform(0.70, 0.9), rng.uniform(0.6, 0.85))
        rect(x, y, x + w, y + h, c)
        ink = ink_on(c)
        for b in range(rng.randint(0, 3)):                                         # bands
            by = y + rng.uniform(10, h - 30)
            rect(x, by, x + w, by + rng.uniform(3, 10), dark(c, 0.6) if rng.rand() < 0.5 else (0.85, 0.7, 0.3))
        # the title running down the spine (grey bars at this size) and the publisher's mark at the foot
        for t in range(rng.randint(1, 3)):
            greek_line(x + 6 + t * 9, y + 30, 6, h - 80, ink, rng) if False else rect(x + 9 + t * 8, y + 28 + rng.uniform(0, 20), x + 14 + t * 8, y + h - 50 - rng.uniform(0, 60), ink, 0.85)
        ellipse(x + w / 2, y + h - 22, 7, 7, ink, 0.9)
        G['HM'][y:y + h, x:x + 1] -= 0.08; G['HM'][y:y + h, x + w - 1:x + w] -= 0.08


def boxes():
    rng = np.random.RandomState(11)
    for k, (x, y, w, h) in enumerate(M.SHOEBOX):
        c = [(0.90, 0.88, 0.84), (0.10, 0.10, 0.11), (0.75, 0.25, 0.15), (0.15, 0.30, 0.55), (0.85, 0.72, 0.45), (0.25, 0.45, 0.30), (0.95, 0.55, 0.65), (0.45, 0.45, 0.48)][k]
        rect(x, y, x + w, y + h, c)
        rect(x, y + h * 0.72, x + w, y + h, dark(c, 0.7))                         # the lid's edge
        text(x + w / 2, y + h * 0.25, 34, ['PELLO', 'STRIDA', 'NOVO', 'KESTA', 'TREDO', 'AVRA', 'LUMI', 'OKTA'][k], ink_on(c), wt=0.18, align='c', maxw=w * 0.85)
        rect(x + w * 0.62, y + h * 0.48, x + w * 0.95, y + h * 0.68, (0.97, 0.97, 0.96))
        barcode(x + w * 0.64, y + h * 0.5, w * 0.29, h * 0.16, rng)
        text(x + w * 0.1, y + h * 0.52, 22, 'EU %d' % (38 + k), ink_on(c), align='l')
    for k, (x, y, w, h) in enumerate(M.TOYBOX):
        c = PAL[(k * 3 + 1) % len(PAL)]
        grad(x, y, x + w, y + h, light(c, 0.3), c)
        rect(x + 22, y + 48, x + w - 22, y + h - 40, (0.75, 0.85, 0.95))           # the window
        # what is in it: a toy of shapes
        cx, cy = x + w / 2, y + h * 0.58
        kind = k % 4
        if kind == 0:
            for j in range(3): rect(cx - 50 + j * 34, cy - 10 - j * 16, cx - 20 + j * 34, cy + 40, PAL[(k + j) % len(PAL)])
        elif kind == 1:
            ellipse(cx, cy, 46, 46, (0.55, 0.35, 0.20), shade=0.5); ellipse(cx - 32, cy - 38, 16, 16, (0.55, 0.35, 0.20), shade=0.5); ellipse(cx + 32, cy - 38, 16, 16, (0.55, 0.35, 0.20), shade=0.5)
        elif kind == 2:
            rect(cx - 60, cy, cx + 50, cy + 30, (0.8, 0.1, 0.1)); ellipse(cx - 35, cy + 34, 14, 14, BLACK); ellipse(cx + 25, cy + 34, 14, 14, BLACK); rect(cx - 10, cy - 28, cx + 30, cy, (0.8, 0.1, 0.1))
        else:
            star(cx, cy, 44, 5, (0.98, 0.8, 0.1))
        rect(x, y, x + w, y + 44, dark(c, 0.6))
        text(x + w / 2, y + 9, 26, ['BRIXO', 'TEDDO', 'ZOOMA', 'STELLA', 'KUBIK', 'PIPPO', 'RACER', 'NOVA'][k], WHITE, wt=0.2, align='c', maxw=w * 0.9)
        G['HM'][y + 48:y + h - 40, x + 22:x + w - 22] += 0.05


def packs():
    rng = np.random.RandomState(13)
    names = ['DOLORA', 'CALMEX', 'SINUVA', 'DERMOLA', 'VITAREX', 'NASOFIN', 'ALVESA', 'KURAMIL']
    for k, (x, y, w, h) in enumerate(M.PACK):
        c = [(0.96, 0.96, 0.95), (0.92, 0.95, 0.98), (0.96, 0.94, 0.90), (0.95, 0.97, 0.94)][k % 4]
        acc = PAL[(k * 5 + 2) % len(PAL)]
        rect(x, y, x + w, y + h, c)
        rect(x, y + h * 0.62, x + w, y + h * 0.78, acc)
        wave(x, y + h * 0.55, x + w, y + h * 0.66, light(acc, 0.4), 6, 60, k)
        text(x + 18, y + 26, 34, names[k], dark(acc, 0.6), wt=0.18, maxw=w - 36)
        greek_line(x + 18, y + 80, w * 0.6, 12, (0.3, 0.3, 0.3), rng)
        text(x + 18, y + 104, 22, '%d MG' % (100 * (k + 2)), (0.25, 0.25, 0.25))
        text(x + w - 20, y + h * 0.85, 22, '%d TABS' % (12 + 4 * k), (0.2, 0.2, 0.2), align='r')


def signs():
    for k, (x, y, w, h) in enumerate(M.SIGN):
        bg = (0.06, 0.07, 0.08) if k not in (4, 5, 6) else [(0.75, 0.06, 0.08), (0.05, 0.05, 0.06), (0.10, 0.48, 0.28)][k - 4]
        rect(x, y, x + w, y + h, bg)
        rect(x + 6, y + 6, x + w - 6, y + 10, (0.85, 0.66, 0.36))                  # a brass rule
        ink = (0.96, 0.95, 0.92)
        if k == 6:                                                                  # the pharmacy's cross
            rect(x + 40, y + 98, x + 120, y + 128, ink); rect(x + 65, y + 73, x + 95, y + 153, ink)
            text(x + 140, y + 92, 64, M.SIGNS[k], ink, wt=0.16, maxw=w - 160)
        else:
            text(x + w / 2, y + 88, 72 if len(M.SIGNS[k]) < 9 else 56, M.SIGNS[k], ink, wt=0.15, align='c', maxw=w - 60)
        if k in (0, 1, 2, 3):                                                       # an arrow
            ax, ay = x + w - 70, y + 200
            rect(ax - 40, ay - 5, ax + 20, ay + 5, (0.85, 0.66, 0.36))
            G['_blend'](int(ax + 10), int(ay - 20), np.tril(np.ones((40, 30), np.float32))[:40, :30] * np.flipud(np.tril(np.ones((40, 30), np.float32))), (0.85, 0.66, 0.36))


def screens_and_devices():
    put(M.SCREEN[0], load_png(src(8), 1024, 576))
    put(M.SCREEN[1], load_png(src(11), 1024, 576))
    x, y, w, h = M.SCREEN[2]                                                        # a sale
    grad(x, y, x + w, y + h, (0.80, 0.05, 0.10), (0.35, 0.02, 0.15))
    text(x + w / 2, y + 120, 170, 'SALE', WHITE, wt=0.2, align='c')
    text(x + w / 2, y + 340, 70, 'UP TO 50% OFF', (1.0, 0.85, 0.3), wt=0.16, align='c')
    text(x + w / 2, y + 450, 34, 'SELECTED LINES IN STORE', WHITE, align='c')
    x, y, w, h = M.SCREEN[3]                                                        # the directory
    rect(x, y, x + w, y + h, (0.05, 0.06, 0.08))
    text(x + 40, y + 30, 56, 'KESTREL COURT', (0.85, 0.66, 0.36), wt=0.16)
    names = ['BIGBARN FOODS', 'PELLO SHOES', 'MIRU BOOKS', 'TANDEM SPORT', 'COPPER KETTLE', 'LUMO OPTIC', 'DAPPLE KIDS', 'QUILL & INK',
             'NOOKERY HOME', 'VOLTWORKS', 'SALTLINE SURF', 'SORREL PHARMACY', 'FOOD COURT', 'FERNLEY & ROOK']
    for i, nm in enumerate(names):
        cx, cy = x + 40 + (i // 7) * 480, y + 130 + (i % 7) * 60
        rect(cx, cy + 4, cx + 30, cy + 34, PAL[i % len(PAL)])
        text(cx + 44, cy + 6, 26, nm, (0.92, 0.92, 0.9), maxw=400)
    # small device screens: crops of the pictures, a phone's home screen, a laptop's desktop
    pics = [load_png(src(i), 256, 256) for i in (8, 11, 4, 6)]
    for k, (x, y, w, h) in enumerate(M.DEVICE):
        if k < 4: put(M.DEVICE[k], pics[k])
        else:
            grad(x, y, x + w, y + h, PAL[(k * 3) % len(PAL)], dark(PAL[(k * 7) % len(PAL)], 0.4))
            for j in range(12):
                ellipse(x + 40 + (j % 4) * 58, y + 50 + (j // 4) * 64, 20, 20, light(PAL[(j + k) % len(PAL)], 0.2))
    G['HM'][M.SCREEN[0][1]:M.SCREEN[0][1] + 1152, :] = 0.5


def covers():
    rng = np.random.RandomState(17)
    titles = ['THE TIDE', 'NORTH', 'EMBER', 'GLASS', 'ORCHARD', 'SALT', 'ATLAS', 'HOLLOW', 'RIVERS', 'QUIET', 'IRON SKY', 'BLOOM', 'THE GATE', 'DRIFT', 'COPPER', 'WILD']
    for k, (x, y, w, h) in enumerate(M.COVER):
        c = PAL[(k * 7 + 3) % len(PAL)]
        grad(x, y, x + w, y + h, c, dark(c, 0.5))
        kind = k % 3
        if kind == 0: ellipse(x + w / 2, y + h * 0.55, w * 0.25, w * 0.25, light(c, 0.6))
        elif kind == 1: wave(x, y + h * 0.5, x + w, y + h, dark(c, 0.3), 14, 80, k)
        else: diag(x, y + h * 0.4, x + w, y + h, light(c, 0.3), 0.5, 0)
        text(x + w / 2, y + 26, 30, titles[k], ink_on(c), wt=0.16, align='c', maxw=w * 0.9)
        text(x + w / 2, y + h - 44, 18, NAMES[(k * 5) % len(NAMES)], ink_on(c), align='c', maxw=w * 0.8)


def lens():
    x, y, w, h = M.LENS[0]                                                          # an eye chart
    rect(x, y, x + w, y + h, (0.97, 0.97, 0.95))
    rows = ['E', 'FP', 'TOZ', 'LPED', 'PECFD', 'EDFCZP']
    for i, s in enumerate(rows): text(x + w / 2, y + 12 + sum(60 - 9 * j for j in range(i)) * 0.62, max(8, 46 - 7 * i), s, BLACK, wt=0.17, align='c')
    for k in range(1, 4):
        x, y, w, h = M.LENS[k]
        rect(x, y, x + w, y + h, [(0.93, 0.91, 0.87), (0.20, 0.22, 0.25), (0.75, 0.82, 0.85)][k - 1])
        text(x + w / 2, y + 30, 30, ['LUMO', 'NEW FRAMES', 'EYE TEST'][k - 1], BLACK if k != 2 else WHITE, wt=0.16, align='c', maxw=w * 0.9)
        for j in range(2):
            ellipse(x + w / 2 - 40 + j * 80, y + h * 0.6, 32, 24, (0.15, 0.1, 0.08), ring=5)


def slats():
    """The oak slat walls' picture (mall_atlas.SLATS): slats of the game's own oak (assets/office/tex/oak.png, slot 26 -
    what the near slats are made of, so the two agree), a strip of another board each, its grain upright, over a gap in
    the backing's shaded walnut. The height: the slats' fronts proud of the gap, their edges eased - the normal map
    world_textures.cpp makes of it gives every slat its two lit / shaded edges."""
    oak = load_png(os.path.join(ROOT, 'assets', 'office', 'tex', 'oak.png'), 2160, 2160)
    lin = lambda c: np.where(c <= 0.04045, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
    srgb = lambda c: np.where(c <= 0.0031308, c * 12.92, 1.055 * np.maximum(c, 1e-6) ** (1 / 2.4) - 0.055)
    mean = lin(oak.reshape(-1, 3)).mean(0)
    # the gap: the walnut backing (place.pkg: walnut's tint over oak_l's, which the panel's material carries) in the
    # slats' shade
    gap = srgb(mean * np.array([0.46 / 1.10, 0.33 / 1.02, 0.23 / 0.88]) * 0.60).astype(np.float32)      # (0.45 until 2026-12-10)
    r = np.random.RandomState(11)
    X0, Y0 = 2048, 3712
    # (2026-12-10, agent "mall3": the slat 28 -> 40 of 64 pixels. Face-on the gap was 56 % of the picture and the walls read
    #  darker and browner than the slats they replaced - real slats hide their gaps at any angle but square on. The slat's
    #  28 pixels of board are stretched to 40; the atrium's near slats are as wide: mall_inside.py atrium.)
    P, SW, VP = 64, 40, 128                             # a slat and its gap, the slat, the grain's period up the wall (1.2 m)
    C[Y0:A, X0:A] = gap
    HM[Y0:A, X0:A] = 0.34
    strips = []
    for k in range(M.SLAT_N):
        top = int(250 + 248.4 * (k // 2 - 1)) + (32 if k % 2 == 0 else 132)       # (inside one board of the picture: none of its joints in a slat)
        band = oak[np.arange(top, top + 84) % 2160]                                # 84 rows = 4.7 cm of board, its grain along x
        band = band.reshape(28, 3, 2160, 3).mean(1).reshape(28, 135, 16, 3).mean(2)      # -> 28 x 135
        xs = np.arange(VP, dtype=np.float32) * 135.0 / VP
        i0 = np.floor(xs).astype(int) % 135; i1 = (i0 + 1) % 135; t = (xs - np.floor(xs))[None, :, None]
        band = band[:, i0] * (1 - t) + band[:, i1] * t                              # -> 28 x 128, periodic
        st = np.transpose(band, (1, 0, 2)) * (0.93 + 0.14 * r.rand())               # upright: 128 x 28; a tone per slat
        st = st[:, (np.arange(SW) * 28 // SW)]                                      # ... x SW
        st[:, 0] *= 0.72; st[:, -1] *= 0.72; st[:, 1] *= 0.9; st[:, -2] *= 0.9      # the eased edges
        strips.append(st.astype(np.float32))
    hp = np.full(SW, 0.66, np.float32); hp[0] = hp[-1] = 0.45; hp[1] = hp[-2] = 0.58
    rows = (np.arange(Y0, A) - M.SLATS[1]) % VP
    for x in range(X0, A, P):
        k = ((x - M.SLATS[0]) // P) % M.SLAT_N
        C[Y0:A, x + 12:x + 12 + SW] = strips[k][rows]
        HM[Y0:A, x + 12:x + 12 + SW] = hp[None, :]


def brand_word(slug, w, h):
    """A light-on-dark wordmark of the centre's brand artwork (tools/mall/brand_src) scaled to w x h: RGB and alpha."""
    img = bpy.data.images.load(os.path.join(HERE, 'brand_src', slug + '_word_dark.png'))
    img.alpha_mode = 'STRAIGHT'
    img.scale(w, h)
    px = np.array(img.pixels[:], np.float32).reshape(h, w, 4)[::-1]
    bpy.data.images.remove(img)
    return px[..., :3], px[..., 3:4]


def menu_header(rect, slug, band):
    """THE COUNTERS' NAMES ON THEIR MENU BOARDS (2026-12-10, agent "brand"): the food court's counters are Lantern Noodles,
    Ember & Bun and Hearth & Crumb - the boards' pictures (an image model's, tools/mall/src_img) carried the old names in
    their headers; a charcoal band with the counter's wordmark over them now."""
    x, y, w, h = rect
    C[y:y + band, x:x + w] = (0x1E / 255.0, 0x1E / 255.0, 0x20 / 255.0)
    C[y + band - 3:y + band, x:x + w] = (0.85, 0.66, 0.36)                  # a brass rule under it
    ww = int((band - 10) * 4)
    rgb, a = brand_word(slug, ww, band - 10)
    x0, y0 = x + (w - ww) // 2, y + 4
    C[y0:y0 + band - 10, x0:x0 + ww] = rgb * a + C[y0:y0 + band - 10, x0:x0 + ww] * (1 - a)


def bakery_menu(r_):
    """Hearth & Crumb's board (the third counter is a bakery since 2026-12-10; it was a gelato parlour's picture): painted
    here - a warm dark board, its wordmark, three columns of breads, pastries and drinks with their prices."""
    x, y, w, h = r_
    rect(x, y, x + w, y + h, (0.13, 0.085, 0.06))
    menu_header((x, y, w, h), 'hearth_crumb', 112)
    cols = (('BREADS', [('SOURDOUGH', '4.20'), ('DARK RYE', '3.80'), ('SEEDED LOAF', '4.00'), ('BAGUETTE', '2.50'), ('FOCACCIA', '3.60')]),
            ('PASTRIES', [('CROISSANT', '2.20'), ('PAIN AU CHOC', '2.50'), ('CINNAMON BUN', '2.80'), ('ALMOND TWIST', '2.90'), ('FRUIT TART', '3.40')]),
            ('DRINKS', [('ESPRESSO', '2.20'), ('FLAT WHITE', '3.10'), ('CAPPUCCINO', '3.20'), ('TEA', '2.40'), ('HOT CHOCOLATE', '3.30')]))
    cw = w // 3
    for i, (head, items) in enumerate(cols):
        cx = x + i * cw
        rect(cx + 18, y + 138, cx + cw - 18, y + 184, (0.55, 0.33, 0.17))
        text(cx + cw / 2, y + 146, 30, head, (0.98, 0.94, 0.86), wt=0.17, align='c', maxw=cw - 60)
        for j, (nm, pr) in enumerate(items):
            yy = y + 212 + j * 70
            text(cx + 26, yy, 24, nm, (0.95, 0.91, 0.84), wt=0.15, maxw=cw - 120)
            text(cx + cw - 26, yy, 24, pr, (0.90, 0.70, 0.40), wt=0.15, align='r')
        if i: rect(cx - 1, y + 140, cx + 1, y + h - 24, (0.45, 0.30, 0.18))


def atlas():
    C[:] = 0.5
    HM[:] = 0.5
    for i in range(4): put(M.MENU[i], load_png(src(i), 1024, 576))
    menu_header(M.MENU[0], 'lantern_noodles', 84); menu_header(M.MENU[1], 'ember_bun', 104); bakery_menu(M.MENU[2])
    for i, s in enumerate((4, 5, 6, 7, 9, 10)): put(M.POSTER[i], load_png(src(s), 682, 1024))
    G['HM'][0:2176, :] = 0.5
    screens_and_devices()
    for k in range(16): cloth(k, None)
    spines(); boxes(); packs(); signs(); covers(); lens()
    slats()
    for k, (x, y, w, h) in M.SWATCH.items(): rect(x, y, x + w, y + h, M.SWATCH_COLS[k])
    save('atlas', np.clip(C, 0, 1), np.clip(HM, 0, 1))


# `-- --only granite`: the granite alone (the atlas is left as it is)
_only = sys.argv[sys.argv.index('--only') + 1] if '--only' in sys.argv else ''
if _only in ('', 'granite'): granite()
if _only in ('', 'atlas'): atlas()
log('done')
