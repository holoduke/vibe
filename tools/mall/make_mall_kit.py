# The shopping centre's own PRODUCTS - a kit in the goods' format (GDK1, as tools/shop/make_goods.py writes), printed
# from the centre's atlas (texture slot kTexMall + 1; tools/mall/mall_atlas.py):
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/mall/make_mall_kit.py
# Output: assets/places/mall/mall.kit. The game fills the shelves of assets/places/mall/mall.shelf with these and with
# the mart's goods (vk_engine/places/shop_goods.cpp): each product one shared mesh at three levels, merged per 3 m bin
# near the eye - the instancing that keeps thousands of garments, books and boxes cheap.
#   garments on hangers (shirt, dress, coat, trousers; 16 cloths each) - category shirt/dress/coat/pants
#   folded tops in stacks - fold;  a pair of shoes - shoe;  shoe boxes - shoebox;  toy boxes, teddies - toy;
#   books spine out - bookspine;  books face up - bookcover;  phones, tablets, laptops, headphones - device;
#   spectacles - glasses;  medicine packs - medpack;  bottles and tubes - cosmetic
# Axes as the goods': x its width, y up (0 = what it stands on, or for a garment its hem), z toward its FRONT.
# Every name, print and package is invented.
import math, os, struct, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import mall_atlas as MA
import mall_geo as GE
from mall_geo import Mesh, rbox, pbox, lathe, tube, ellip, torus, cyl, placed

ROOT = os.path.normpath(os.path.join(HERE, '..', '..'))
OUT = os.path.join(ROOT, 'assets', 'places', 'mall', 'mall.kit')
SKUS = []


def sw(name): return lambda p, n: MA.swatch_uv(name)


def cell_uvf(rect, x0, x1, y0, y1, z0, z1):
    """A box's faces all read one picture: by the two axes of the face."""
    def f(p, n):
        if abs(n[2]) > 0.6: u, v = (p[0] - x0) / (x1 - x0 + 1e-9), (p[1] - y0) / (y1 - y0 + 1e-9)
        elif abs(n[0]) > abs(n[1]): u, v = (p[1] - y0) / (y1 - y0 + 1e-9), 1.0 - (p[2] - z0) / (z1 - z0 + 1e-9)
        else: u, v = (p[0] - x0) / (x1 - x0 + 1e-9), 1.0 - (p[2] - z0) / (z1 - z0 + 1e-9)
        return MA.uv(rect, min(max(u, 0.0), 1.0), min(max(v, 0.0), 1.0))
    return f


def face_uvf(rect, other, lo, hi, face='-y'):
    """One face (the front, -Y in the script's frame) reads the picture, the rest a swatch."""
    ou = MA.swatch_uv(other)
    def f(p, n):
        if face == '-y' and n[1] < -0.7: return MA.uv(rect, (p[0] - lo[0]) / (hi[0] - lo[0]), 1.0 - (p[2] - lo[2]) / (hi[2] - lo[2]))
        if face == '+z' and n[2] > 0.7: return MA.uv(rect, (p[0] - lo[0]) / (hi[0] - lo[0]), 1.0 - (p[1] - lo[1]) / (hi[1] - lo[1]))
        return ou
    return f


def to_kit(m):
    """Script frame (z up, front -y) -> the kit's (y up, front +z); welded."""
    vs, idx, key = [], [], {}
    for (p, n, t) in m.c:
        q = (p[0], p[2], -p[1]); nn = (n[0], n[2], -n[1])
        k = (round(q[0], 4), round(q[1], 4), round(q[2], 4), round(nn[0], 2), round(nn[1], 2), round(nn[2], 2), round(t[0], 5), round(t[1], 5))
        if k not in key: key[k] = len(vs); vs.append((q, nn, t))
        idx.append(key[k])
    return vs, idx


def sku(name, cat, lods):
    lo = [1e9] * 3; hi = [-1e9] * 3
    for (p, n, t) in lods[0].c:
        q = (p[0], p[2], -p[1])
        for i in range(3): lo[i] = min(lo[i], q[i]); hi[i] = max(hi[i], q[i])
    size = (hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2])
    # (the kit's origin: the middle of its foot - x and z centred, y 0 at the bottom)
    cx, cz = (lo[0] + hi[0]) / 2, (lo[2] + hi[2]) / 2
    fixed = []
    for m in lods:
        f = Mesh()
        for (p, n, t) in m.c: f.c.append(((p[0] - cx, p[1] + cz, p[2] - lo[1]), n, t))
        fixed.append(f)
    SKUS.append((name, cat, size, [to_kit(f) for f in fixed]))


# ------------------------------------------------------------------ garments on hangers
def hanger(m, top, w, seg):
    s = sw('silver') if seg > 4 else sw('grey')
    pts = [(-w, 0, top - 0.08), (0, 0, top), (w, 0, top - 0.08)]
    sub = Mesh(); tube(sub, pts, 0.0055, max(seg // 2, 3)); tube(sub, [(0, 0, top), (0, 0, top + 0.05)] + GE.arc_pts((0.018, 0, top + 0.05), 0.018, math.pi, 0.0, 4), 0.0045, max(seg // 2, 3))
    for (p, n, t) in sub.c: m.c.append((p, n, s(p, n)))


def garment(kind, k, seg, sleeves=True, hang=True):
    rect = MA.PRINT[k]
    m = Mesh()
    if kind == 'shirt': h, prof, sy = 0.76, [(0.23, 0.0), (0.235, 0.30), (0.24, 0.55), (0.22, 0.66), (0.14, 0.72), (0.06, 0.74)], 0.16
    elif kind == 'dress': h, prof, sy = 1.02, [(0.33, 0.0), (0.27, 0.35), (0.17, 0.62), (0.19, 0.84), (0.16, 0.96), (0.05, 1.0)], 0.18
    elif kind == 'coat': h, prof, sy = 1.02, [(0.26, 0.0), (0.27, 0.45), (0.27, 0.80), (0.24, 0.93), (0.15, 0.99), (0.07, 1.02)], 0.24
    else: h = 0.62
    if kind == 'pants':
        rbox(m, (-0.19, -0.022, 0.0), (0.19, 0.022, 0.58), 0.012, 2 if seg > 4 else 1, uvf=cell_uvf(rect, -0.19, 0.19, -0.03, 0.03, 0.0, 0.58))
        if seg > 4:
            sub = Mesh(); cyl(sub, (-0.2, 0, 0.6), (0.2, 0, 0.6), 0.008, 6)
            for (p, n, t) in sub.c: m.c.append((p, n, MA.swatch_uv('silver')))
            hanger(m, 0.66, 0.2, seg)
        return m
    n_ang = seg
    def uvf(i, kk): return MA.uv(rect, kk / n_ang, 1.0 - prof[i][1] / h)
    lathe(m, prof, n_ang, (0, 0, 0), cap0=True, cap1=False, uvf=uvf, sy=sy)
    if sleeves:
        top = prof[-3][1]
        for sx in (-1, 1):
            if kind == 'dress': continue
            low = 0.32 if kind == 'shirt' else 0.18
            pts = [(sx * 0.2, 0, top), (sx * 0.265, 0, top - 0.12), (sx * 0.28, 0, low)]
            sub = Mesh(); tube(sub, pts, 0.052 if kind == 'shirt' else 0.06, max(seg // 2, 4), caps=True)
            for (p, n, t) in sub.c: m.c.append(((p[0], p[1] * 0.75, p[2]), n, MA.uv(rect, 0.1 + 0.8 * (p[0] * sx + 0.3) % 1.0, 1.0 - p[2] / h)))
    if hang: hanger(m, h + 0.06, 0.21, seg)
    return m


for kind in ('shirt', 'dress', 'coat', 'pants'):
    for k in range(16):
        sku('%s_%02d' % (kind, k), kind, [garment(kind, k, 12), garment(kind, k, 8), garment(kind, k, 4, sleeves=False, hang=False)])

# ------------------------------------------------------------------ folded tops, stacked on tables
for k in range(16):
    rect = MA.PRINT[k]
    lods = []
    for sg in (2, 1, 1):
        m = Mesh(); rbox(m, (-0.15, -0.13, 0.0), (0.15, 0.13, 0.055), 0.018 if sg > 1 else 0.01, sg, uvf=cell_uvf(rect, -0.15, 0.15, -0.13, 0.13, 0.0, 0.055))
        lods.append(m)
    sku('fold_%02d' % k, 'fold', lods)

# ------------------------------------------------------------------ shoes: a pair side by side, seen from the side
SHOE_COL = ['black', 'tan', 'white', 'navy', 'red', 'grey', 'wood', 'pink']
for k, col in enumerate(SHOE_COL):
    lods = []
    for q in (12, 8, 4):
        m = Mesh()
        for dy in (-0.055, 0.055):
            sole = Mesh(); rbox(sole, (-0.14, dy - 0.045, 0.0), (0.14, dy + 0.045, 0.028), 0.01, 2 if q > 4 else 1, uvf=sw('white' if col in ('black', 'navy', 'red') else 'black'))
            up = Mesh(); ellip(up, (0.01, dy, 0.03), 0.13, 0.043, 0.075 if k % 2 == 0 else 0.11, q, max(q // 2, 3), uvf=sw(col))
            heel = Mesh()
            if k % 2 == 1: cyl(heel, (-0.11, dy, 0.0), (-0.11, dy, 0.045), 0.025, max(q // 2, 4))
            up.c = [((p[0], p[1], p[2] if p[2] >= 0.03 else 0.03 - (0.03 - p[2]) * 0.3), n, t) for (p, n, t) in up.c]      # (its lower half flattened into the sole)
            for p in (sole, up):
                m.c += p.c
            for (p, n, t) in heel.c: m.c.append((p, n, MA.swatch_uv('black')))
        lods.append(m)
    sku('shoes_%d' % k, 'shoe', lods)

# ------------------------------------------------------------------ boxes: shoe boxes, toy boxes, medicine packs
BOX_SIDE = ['white', 'black', 'red', 'navy', 'tan', 'green', 'pink', 'grey']
for k in range(8):
    lo, hi = (-0.17, -0.10, 0.0), (0.17, 0.10, 0.12)
    lods = [rbox(Mesh(), lo, hi, 0.004, s, uvf=face_uvf(MA.SHOEBOX[k], BOX_SIDE[k], lo, hi)) for s in (2, 1)] + [pbox(Mesh(), lo, hi, uvf=face_uvf(MA.SHOEBOX[k], BOX_SIDE[k], lo, hi))]
    sku('shoebox_%d' % k, 'shoebox', lods)
for k in range(8):
    lo, hi = (-0.14, -0.05, 0.0), (0.14, 0.05, 0.34)
    lods = [rbox(Mesh(), lo, hi, 0.004, s, uvf=face_uvf(MA.TOYBOX[k], ['red', 'yellow', 'blue', 'green'][k % 4], lo, hi)) for s in (2, 1)] + [pbox(Mesh(), lo, hi, uvf=face_uvf(MA.TOYBOX[k], ['red', 'yellow', 'blue', 'green'][k % 4], lo, hi))]
    sku('toybox_%d' % k, 'toy', lods)
for k in range(2):                                     # teddies
    lods = []
    for q in (12, 8, 5):
        m = Mesh(); s = 1.0 + 0.5 * k; col = sw('tan' if k else 'wood')
        for (c, r) in (((0, 0, 0.09), (0.075, 0.06, 0.09)), ((0, -0.005, 0.21), (0.06, 0.055, 0.055)), ((-0.045, 0, 0.255), (0.02, 0.012, 0.02)), ((0.045, 0, 0.255), (0.02, 0.012, 0.02)),
                       ((-0.07, -0.02, 0.11), (0.025, 0.025, 0.05)), ((0.07, -0.02, 0.11), (0.025, 0.025, 0.05)), ((-0.04, -0.05, 0.025), (0.03, 0.045, 0.025)), ((0.04, -0.05, 0.025), (0.03, 0.045, 0.025)),
                       ((0, -0.055, 0.2), (0.022, 0.015, 0.018))):
            ellip(m, tuple(x * s for x in c), r[0] * s, r[1] * s, r[2] * s, q, max(q // 2, 3), uvf=col)
        for sx in (-0.02, 0.02): ellip(m, (sx * s, -0.052 * s, 0.225 * s), 0.007 * s, 0.004 * s, 0.007 * s, 6, 3, uvf=sw('black'))
        lods.append(m)
    sku('teddy_%d' % k, 'toy', lods)
PACK_SIZES = [(0.10, 0.03, 0.06), (0.08, 0.025, 0.12), (0.12, 0.04, 0.08), (0.07, 0.07, 0.10)]
for k in range(8):
    w, d, h = PACK_SIZES[k % 4]
    lo, hi = (-w / 2, -d / 2, 0.0), (w / 2, d / 2, h)
    lods = [rbox(Mesh(), lo, hi, 0.002, 1, uvf=face_uvf(MA.PACK[k], 'white', lo, hi))] + [pbox(Mesh(), lo, hi, uvf=face_uvf(MA.PACK[k], 'white', lo, hi)) for _ in range(2)]
    sku('medpack_%d' % k, 'medpack', lods)
for k in range(4):                                     # pump bottles and tubes
    lods = []
    for q in (14, 8, 5):
        m = Mesh()
        if k % 2 == 0:
            lathe(m, [(0.0, 0.0), (0.03, 0.0), (0.032, 0.01), (0.032, 0.13), (0.026, 0.145), (0.012, 0.15)], q, cap1=True, uvf=None)
            m.c = [(p, n, MA.swatch_uv('white')) for (p, n, t) in m.c]
            cap = Mesh(); cyl(cap, (0, 0, 0.15), (0, 0, 0.18), 0.009, max(q // 2, 4)); cyl(cap, (0, 0, 0.18), (0, -0.035, 0.18), 0.005, 4)
            m.c += [(p, n, MA.swatch_uv(['green', 'pink'][k // 2])) for (p, n, t) in cap.c]
        else:
            lathe(m, [(0.0, 0.0), (0.016, 0.0), (0.02, 0.02), (0.022, 0.16), (0.004, 0.175)], q, cap1=True, sy=0.45)
            m.c = [(p, n, MA.swatch_uv('white')) for (p, n, t) in m.c]
            cap = Mesh(); cyl(cap, (0, 0, -0.025), (0, 0, 0.0), 0.012, max(q // 2, 4))
            m.c += [(p, n, MA.swatch_uv(['green', 'blue'][k // 2])) for (p, n, t) in cap.c]
        lods.append(m)
    sku('cosmetic_%d' % k, 'cosmetic', lods)

# ------------------------------------------------------------------ books
for k in range(40):
    t = 0.018 + 0.012 * (k * 7 % 5); H = 0.18 + 0.012 * (k * 3 % 6); D = 0.13 + 0.01 * (k % 4)
    lo, hi = (-t / 2, -D / 2, 0.0), (t / 2, D / 2, H)
    spine = MA.spine(k * 3 % MA.SPINES)
    side = ['navy', 'red', 'green', 'black', 'tan', 'blue'][k % 6]
    def bu(p, n, lo=lo, hi=hi, spine=spine, side=side):
        if n[1] < -0.7: return MA.uv(spine, (p[0] - lo[0]) / (hi[0] - lo[0]), 1.0 - (p[2] - lo[2]) / (hi[2] - lo[2]))
        if abs(n[0]) > 0.7: return MA.swatch_uv(side)
        return MA.swatch_uv('cream')
    lods = [rbox(Mesh(), lo, hi, 0.0015, 1, uvf=bu)] + [pbox(Mesh(), lo, hi, uvf=bu) for _ in range(2)]      # (a book is a box beyond a few metres)
    sku('book_%02d' % k, 'bookspine', lods)
for k in range(16):
    lo, hi = (-0.08, -0.12, 0.0), (0.08, 0.12, 0.022 + 0.006 * (k % 3))
    lods = [rbox(Mesh(), lo, hi, 0.0015, 1, uvf=face_uvf(MA.COVER[k], 'cream', lo, hi, '+z'))] + [pbox(Mesh(), lo, hi, uvf=face_uvf(MA.COVER[k], 'cream', lo, hi, '+z')) for _ in range(2)]
    sku('cover_%02d' % k, 'bookcover', lods)

# ------------------------------------------------------------------ devices on display
def slab_with_screen(m, w, d, h, k, lean, base=True, q=2):
    """A phone or tablet leaned back on a small clear stand; its screen the picture DEVICE[k]."""
    sl = Mesh(); rbox(sl, (-w / 2, -d / 2, 0.0), (w / 2, d / 2, h), min(0.008, w * 0.1), q, uvf=sw('black'))
    scr = Mesh(); GE.picture(scr, (-w / 2 + 0.004, -d / 2 - 0.0008, 0.006), (w / 2 - 0.004, -d / 2 - 0.0008, 0.006), (w / 2 - 0.004, -d / 2 - 0.0008, h - 0.006), (-w / 2 + 0.004, -d / 2 - 0.0008, h - 0.006),
                             [MA.uv(MA.DEVICE[k], 0, 1), MA.uv(MA.DEVICE[k], 1, 1), MA.uv(MA.DEVICE[k], 1, 0), MA.uv(MA.DEVICE[k], 0, 0)])
    c, s = math.cos(lean), math.sin(lean)
    for (p, n, t) in sl.c + scr.c:      # leaned back about x, its foot 2 cm up on the stand
        y, z = p[1] * c + p[2] * s, -p[1] * s + p[2] * c
        ny, nz = n[1] * c + n[2] * s, -n[1] * s + n[2] * c
        m.c.append(((p[0], y, z + (0.02 if base else 0.0)), (n[0], ny, nz), t))
    if base: rbox(m, (-w * 0.35, -0.03, 0.0), (w * 0.35, 0.05, 0.02), 0.004, 1, uvf=sw('glass'))
    return m
for k in range(8):
    tab = k >= 5
    lods = [slab_with_screen(Mesh(), 0.17 if tab else 0.075, 0.007, 0.245 if tab else 0.155, k, 0.26, True, q) for q in (2, 1, 1)]
    sku('device_%d' % k, 'device', lods)
for k in range(2):                                     # laptops, open
    lods = []
    for q in (2, 1, 1):
        m = Mesh(); rbox(m, (-0.155, -0.11, 0.0), (0.155, 0.11, 0.015), 0.006, q, uvf=sw('silver'))
        GE.picture(m, (-0.13, -0.08, 0.0152), (0.13, -0.08, 0.0152), (0.13, 0.03, 0.0152), (-0.13, 0.03, 0.0152), [MA.swatch_uv('grey')] * 4)
        lid = Mesh(); slab_with_screen(lid, 0.31, 0.008, 0.21, 2 + k, 0.30, False, q)
        for (p, n, t) in lid.c: m.c.append(((p[0], p[1] + 0.11, p[2] + 0.012), n, t if t != MA.swatch_uv('black') else MA.swatch_uv('silver')))
        lods.append(m)
    sku('laptop_%d' % k, 'device', lods)
for k in range(2):                                     # headphones on a stand
    lods = []
    for q in (12, 8, 5):
        m = Mesh(); col = sw(['black', 'white'][k])
        band = GE.arc_pts((0, 0, 0.17), 0.085, 0.15, math.pi - 0.15, q)
        sub = Mesh(); tube(sub, band, 0.012, max(q // 2, 4))
        for sx in (-1, 1): ellip(sub, (sx * 0.085, 0, 0.17), 0.022, 0.045, 0.05, q, max(q // 2, 3))
        m.c += [(p, n, col(p, n)) for (p, n, t) in sub.c]
        st = Mesh(); cyl(st, (0, 0, 0.0), (0, 0, 0.25), 0.008, 6); cyl(st, (0, 0, 0), (0, 0, 0.012), 0.05, max(q, 6))
        m.c += [(p, n, MA.swatch_uv('silver')) for (p, n, t) in st.c]
        lods.append(m)
    sku('headphones_%d' % k, 'device', lods)

# ------------------------------------------------------------------ spectacles
for k, col in enumerate(['black', 'tortoise', 'gold', 'silver', 'navy', 'red']):
    lods = []
    for q in (16, 10, 6):
        m = Mesh(); sub = Mesh()
        for sx in (-1, 1): torus(sub, (sx * 0.034, 0, 0.026), 0.025 if k % 2 else 0.022, 0.0028, q, max(q // 3, 3), 'xz')
        tube(sub, GE.arc_pts((0, 0, 0.03), 0.01, 0.2, math.pi - 0.2, 4), 0.0022, 4)
        for sx in (-1, 1): tube(sub, [(sx * 0.059, 0, 0.032), (sx * 0.064, 0.02, 0.032), (sx * 0.064, 0.12, 0.03), (sx * 0.06, 0.135, 0.018)], 0.0022, 4)
        m.c += [(p, n, MA.swatch_uv(col)) for (p, n, t) in sub.c]
        for sx in (-1, 1):                              # the lenses: a faint disc
            lens = Mesh(); lathe(lens, [(0.0, -0.001), (0.022, 0.0), (0.0, 0.001)], max(q, 6), (0, 0, 0))
            for (p, n, t) in lens.c: m.c.append(((sx * 0.034 + p[0], p[2], 0.026 + p[1]), (n[0], n[2], n[1]), MA.swatch_uv('glass')))
        lods.append(m)
    sku('glasses_%d' % k, 'glasses', lods)


# ------------------------------------------------------------------ write
with open(OUT, 'wb') as f:
    f.write(b'GDK1'); f.write(struct.pack('<II', len(SKUS), MA.A))
    tri0 = tri1 = tri2 = 0
    for (name, cat, size, levels) in SKUS:
        f.write(name.encode()[:24].ljust(24, b'\0')); f.write(cat.encode()[:16].ljust(16, b'\0'))
        f.write(struct.pack('<fffI', size[0], size[1], size[2], 3))
        for li, (vs, idx) in enumerate(levels):
            f.write(struct.pack('<II', len(vs), len(idx)))
            for (p, n, t) in vs: f.write(struct.pack('<8f', p[0], p[1], p[2], n[0], n[1], n[2], t[0], t[1]))
            f.write(struct.pack('<%dI' % len(idx), *idx))
            if li == 0: tri0 += len(idx) // 3
            elif li == 1: tri1 += len(idx) // 3
            else: tri2 += len(idx) // 3
print('[mallkit] %d products, triangles per level %d / %d / %d -> %s' % (len(SKUS), tri0, tri1, tri2, OUT), flush=True)
