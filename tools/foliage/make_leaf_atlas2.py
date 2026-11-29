# The second sheet of leaf sprays (cells 4..7 of the foliage atlas), drawn here:
#   blender -b --python tools/foliage/make_leaf_atlas2.py     -> assets/foliage/leaf_atlas2.png
# 2048 x 2048 RGBA, four sprays of 1024 px, each a twig that grows from the bottom middle to the
# top (as the first sheet's): top left 4 MAPLE (lobed leaves on long stalks), top right 5 LARCH
# (tufts of soft needles), bottom left 6 WILLOW (long narrow leaves that hang), bottom right 7 a
# second larch spray. Odd cells are conifers (the shaders' rule).
import os, struct, zlib, math
import numpy as np

N = 1024
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), 'assets', 'foliage', 'leaf_atlas2.png')
rng = np.random.default_rng(4711)
YY, XX = np.mgrid[0:N, 0:N].astype(np.float32)
XX = (XX + 0.5) / N; YY = (YY + 0.5) / N            # x right, y DOWN (0 = the tip's end)


MOTTLE = rng.random((N // 4, N // 4)).astype(np.float32).repeat(4, axis=0).repeat(4, axis=1)
MOTTLE = (MOTTLE + np.roll(MOTTLE, 2, 0) + np.roll(MOTTLE, 2, 1) + np.roll(MOTTLE, (2, 2), (0, 1))) * 0.25


def blank():
    return np.zeros((N, N, 4), np.float32), np.full((N, N), -1.0, np.float32)


def put(img, depth, mask, rgb, z):
    m = mask & (z > depth)
    for c in range(3): img[..., c][m] = rgb[c][m] if isinstance(rgb[c], np.ndarray) else rgb[c]
    img[..., 3][m] = 1.0
    depth[m] = z


def stroke(img, depth, x0, y0, x1, y1, w, col, z):
    dx, dy = x1 - x0, y1 - y0
    L2 = dx * dx + dy * dy + 1e-12
    t = np.clip(((XX - x0) * dx + (YY - y0) * dy) / L2, 0.0, 1.0)
    d = np.hypot(XX - (x0 + t * dx), YY - (y0 + t * dy))
    put(img, depth, d < w, col, z)


def leaf(img, depth, bx, by, ang, L, W, kind, tone, z):
    """A leaf from its base (bx, by) along the direction ang (0 = up the picture, + = to the right)."""
    ux, uy = math.sin(ang), -math.cos(ang)
    a = ((XX - bx) * ux + (YY - by) * uy) / L           # 0 base .. 1 tip
    b = ((XX - bx) * (-uy) + (YY - by) * ux) / L
    if kind == 'lance':
        prof = W / L * np.sin(np.pi * np.clip(a, 0.0, 1.0) ** 0.75) ** 0.9
        inside = (a > 0.0) & (a < 1.0) & (np.abs(b) < prof)
        vein = np.abs(b) < 0.012
        side = np.clip(b / np.maximum(prof, 1e-4), -1.0, 1.0)
        edge = np.abs(side)
        fine = np.abs(np.sin((a * 26.0 - np.abs(b) * 60.0) * np.pi)) < 0.10      # side veins, slanting to the tip
        along = np.clip(a, 0.0, 1.0)
    else:                                               # maple: five lobes round a centre 0.45 up the leaf
        ca, cb = a - 0.42, b
        r = np.hypot(ca, cb); th = np.arctan2(cb, ca)
        lobes = 0.30 + 0.28 * np.maximum(np.cos(2.5 * th), 0.0) ** 0.7 + 0.06 * np.cos(10.0 * th)
        lobes = np.where(np.abs(th) > 2.5, 0.20, lobes)                     # the notch at the stalk
        inside = r < lobes * (W / L) * 2.2
        vein = (np.abs(np.sin(2.5 * th)) < 0.035 * 0.3 / np.maximum(r, 0.03)) & (np.abs(th) < 2.4)
        side = np.clip(cb * 4.0, -1.0, 1.0)
        edge = np.clip(r / np.maximum(lobes * (W / L) * 2.2, 1e-4), 0.0, 1.0)
        fine = (np.abs(np.sin(7.5 * th + r * 30.0)) < 0.07) & (r > 0.05)
        along = np.clip(r * 2.5, 0.0, 1.0)
    # (2026-11-29: a flat green leaf made a crown of smooth blobs - a haze. A leaf has a dark rim,
    #  side veins, a base darker than its tip, and no two leaves the same tone.)
    g = tone * (0.74 + 0.26 * side) * (0.78 + 0.44 * MOTTLE) * (1.0 - 0.45 * np.clip((edge - 0.78) / 0.22, 0.0, 1.0)) * (0.80 + 0.30 * along)
    g = np.where(fine, g * 1.28, g)   # one half a little lighter (the blade is folded), a fine mottle
    base = (np.float32(0.070) * g, np.float32(0.215) * g, np.float32(0.016) * g) if kind == 'maple' else (np.float32(0.105) * g, np.float32(0.26) * g, np.float32(0.035) * g)
    rgb = [np.where(vein, c * 1.7 + 0.03, c) for c in base]
    put(img, depth, inside, rgb, z)


def twig(img, depth, pts, w0, w1):
    for k in range(len(pts) - 1):
        w = w0 + (w1 - w0) * k / max(len(pts) - 2, 1)
        stroke(img, depth, pts[k][0], pts[k][1], pts[k + 1][0], pts[k + 1][1], w, (0.060, 0.036, 0.016), 0.0)


def maple():
    img, dp = blank()
    pts = [(0.5 + 0.015 * math.sin(k * 0.9), 0.99 - k * 0.135) for k in range(7)]
    twig(img, dp, pts, 0.007, 0.003)
    z = 1.0
    for k in range(1, 7):
        for side in (-1.0, 1.0):
            if k == 6 and side < 0: continue
            x, y = pts[k]
            ang = side * rng.uniform(0.95, 1.30) if k < 6 else rng.uniform(-0.15, 0.15)
            stalk = rng.uniform(0.10, 0.15) if k < 6 else 0.04
            sx, sy = x + math.sin(ang) * stalk, y - math.cos(ang) * stalk
            stroke(img, dp, x, y, sx, sy, 0.0028, (0.10, 0.13, 0.03), 0.5)
            L = rng.uniform(0.30, 0.37) * (1.0 - 0.04 * k)
            leaf(img, dp, sx - math.sin(ang) * 0.03, sy + math.cos(ang) * 0.03, ang + rng.uniform(-0.25, 0.25), L, L * 0.40, 'maple', rng.uniform(0.6, 1.35), z)
            z += 1.0
    return img


def willow():
    img, dp = blank()
    pts = [(0.5 + 0.03 * math.sin(k * 0.7 + 1.0), 0.99 - k * 0.085) for k in range(11)]
    twig(img, dp, pts, 0.005, 0.002)
    z = 1.0
    for k in range(1, 11):
        for side in (-1.0, 1.0):
            x, y = pts[k]
            ang = side * rng.uniform(0.85, 1.35)                    # out and up from the twig, long and narrow
            leaf(img, dp, x, y, ang, rng.uniform(0.36, 0.46) * (1.0 - 0.03 * k), rng.uniform(0.026, 0.034), 'lance', rng.uniform(0.6, 1.4), z)
            z += 1.0
    leaf(img, dp, pts[-1][0], pts[-1][1], 0.1, 0.13, 0.018, 'lance', 1.0, z)
    return img


def larch(seed):
    r = np.random.default_rng(seed)
    img, dp = blank()
    pts = [(0.5 + 0.02 * math.sin(k * 1.3 + seed), 1.0 - k * 0.09) for k in range(11)]
    twig(img, dp, pts, 0.006, 0.0025)
    side_pts = []
    for k in range(2, 10, 2):                            # short side shoots
        x, y = pts[k]
        for s in (-1.0, 1.0):
            L = r.uniform(0.30, 0.42) * (1.0 - 0.05 * k)
            a = s * r.uniform(0.9, 1.25)
            ex, ey = x + math.sin(a) * L, y - math.cos(a) * L
            stroke(img, dp, x, y, ex, ey, 0.003, (0.065, 0.04, 0.018), 0.1)
            for q in range(1, 7): side_pts.append((x + (ex - x) * q / 6.0, y + (ey - y) * q / 6.0))
    z = 1.0
    for (x, y) in pts[1:] + side_pts:
        n = 22
        for q in range(n):                               # a tuft: needles all round a short spur
            a = r.uniform(0.0, 2.0 * math.pi); L = r.uniform(0.045, 0.085)
            t = r.uniform(0.5, 1.4)
            stroke(img, dp, x, y, x + math.cos(a) * L, y + math.sin(a) * L, 0.0024, (0.085 * t, 0.24 * t, 0.045 * t), z)
        z += 1.0
    return img


def png(path, a):
    a = (np.clip(a, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)
    h, w = a.shape[:2]
    raw = b''.join(bytes([0]) + a[y].tobytes() for y in range(h))
    def chunk(tag, data): return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))


def srgb(a):
    c = a.copy()
    c[..., :3] = np.where(c[..., :3] <= 0.0031308, c[..., :3] * 12.92, 1.055 * np.power(np.maximum(c[..., :3], 1e-6), 1.0 / 2.4) - 0.055)
    c[..., :3][c[..., 3] < 0.5] = 0.5
    return c


sheet = np.zeros((2 * N, 2 * N, 4), np.float32)
sheet[0:N, 0:N] = srgb(maple()); sheet[0:N, N:] = srgb(larch(3))
sheet[N:, 0:N] = srgb(willow()); sheet[N:, N:] = srgb(larch(8))
png(OUT, sheet)
print('[leaf] wrote', OUT)
