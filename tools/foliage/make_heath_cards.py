# The heath's cut-out cards (the heather's sprig, the plume grass's seed head), drawn here:
#   blender -b --python tools/foliage/make_heath_cards.py     -> assets/foliage/heath_cards.png
#   (... -- <folder>: also a coloured preview, heath_cards_preview.png, into that folder)
# 1024 x 512 RGBA, four cards of 256 x 512 side by side, each growing from the bottom middle to the top:
#   0, 1  HEATHER   a woody stem with erect side shoots; scale leaves low down, the upper half of every shoot
#                   strung with small bells, paler buds at the tips
#   2, 3  PLUME     a grass's seed head: a fine axis, hair-thin branches that nod outward, spikelets and awns
# The picture holds no colour of its own (a clump has its own shade - shaders/heath_region.glsl):
#   R = how much of the pixel is FLOWER (the clump's colour), G = how much is LEAF (green), the rest is wood / straw;
#   B = its brightness (0..1, shade and light worked into the spray); A = cover.
# R, G, B are written sRGB-encoded (the texture slot is an sRGB one: the shader reads the numbers back as they are
# here). world_textures.cpp packs this under the small plants' atlas (slot 18); scatter.frag parts 11 / 12 draw it.
import os, sys, struct, zlib, math
import numpy as np

W, H, SS = 256, 512, 3
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'assets', 'foliage', 'heath_cards.png')


class Card:
    def __init__(self):
        self.p = np.zeros((H * SS, W * SS, 3), np.float32)       # premultiplied R G B
        self.a = np.zeros((H * SS, W * SS), np.float32)

    def _box(self, x0, y0, x1, y1, pad):
        c0 = max(int((min(x0, x1) - pad) * SS), 0); c1 = min(int((max(x0, x1) + pad) * SS) + 2, W * SS)
        r0 = max(int((H - max(y0, y1) - pad) * SS), 0); r1 = min(int((H - min(y0, y1) + pad) * SS) + 2, H * SS)
        if c1 <= c0 or r1 <= r0: return None
        yy, xx = np.mgrid[r0:r1, c0:c1].astype(np.float32)
        return r0, r1, c0, c1, (xx + 0.5) / SS, H - (yy + 0.5) / SS

    def _over(self, r0, r1, c0, c1, m, col):
        m = np.clip(m, 0.0, 1.0)
        self.p[r0:r1, c0:c1] = self.p[r0:r1, c0:c1] * (1.0 - m[..., None]) + np.asarray(col, np.float32)[None, None, :] * m[..., None]
        self.a[r0:r1, c0:c1] = self.a[r0:r1, c0:c1] * (1.0 - m) + m

    # a line with round ends, radius r0 -> r1 (px), x right / y UP from the card's bottom left
    def line(self, x0, y0, x1, y1, ra, rb, col, alpha=1.0):
        b = self._box(x0, y0, x1, y1, max(ra, rb) + 1.0)
        if b is None: return
        r0, r1, c0, c1, X, Y = b
        dx, dy = x1 - x0, y1 - y0
        t = np.clip(((X - x0) * dx + (Y - y0) * dy) / (dx * dx + dy * dy + 1e-9), 0.0, 1.0)
        d = np.hypot(X - (x0 + t * dx), Y - (y0 + t * dy))
        self._over(r0, r1, c0, c1, (ra + (rb - ra) * t - d) * SS * alpha + 0.5 * alpha, col)

    # an ellipse, half axes rx (across) / ry (along `ang`, radians from straight up, + = to the right)
    def blob(self, cx, cy, rx, ry, ang, col, alpha=1.0):
        R = max(rx, ry)
        b = self._box(cx, cy, cx, cy, R + 1.0)
        if b is None: return
        r0, r1, c0, c1, X, Y = b
        sx, sy = math.sin(ang), math.cos(ang)
        u = (X - cx) * sy - (Y - cy) * sx
        v = (X - cx) * sx + (Y - cy) * sy
        q = np.sqrt((u / rx) ** 2 + (v / ry) ** 2)
        self._over(r0, r1, c0, c1, (1.0 - q) * min(rx, ry) * SS * alpha + 0.5 * alpha, col)

    def done(self):
        p = self.p.reshape(H, SS, W, SS, 3).mean(axis=(1, 3))
        a = self.a.reshape(H, SS, W, SS).mean(axis=(1, 3))
        rgb = p / np.maximum(a, 1e-4)[..., None]
        # the colour carried out into the empty picture (a filtered sample at an edge then mixes like with like)
        have = (a > 0.02).astype(np.float32)
        acc = rgb * have[..., None]
        for _ in range(24):
            s = np.zeros_like(acc); n = np.zeros_like(have)
            for dy in (-1, 0, 1):
                for dx in (-1, 0, 1):
                    s += np.roll(acc, (dy, dx), (0, 1)); n += np.roll(have, (dy, dx), (0, 1))
            new = (have < 0.5) & (n > 0.0)
            acc[new] = (s / np.maximum(n, 1e-6)[..., None])[new]
            have[new] = 1.0
        mean = (rgb * a[..., None]).sum(axis=(0, 1)) / max(a.sum(), 1e-6)
        acc[have < 0.5] = mean
        return np.dstack([acc, a])


# One shoot: from (x, y), heading `ang` (radians from straight up), `length` px, turning upright as it goes.
# Returns its points (x, y, heading, share along it).
def shoot_path(x, y, ang, length, rng, erect=0.90, step=3.0, wob=0.05):
    pts = []
    n = max(int(length / step), 2)
    for i in range(n + 1):
        pts.append((x, y, ang, i / n))
        x += math.sin(ang) * step; y += math.cos(ang) * step
        ang = ang * (1.0 - (1.0 - erect) * step / 10.0) + (rng.random() - 0.5) * wob
    return pts


# HOW BIG THINGS ARE DRAWN. A real heather bell is 3 mm and a plume's branch a hair: at a metre and more they are
# finer than a pixel and a card of them is a blur. Both are drawn about twice life size and with fewer, bolder parts,
# so a spray reads as spikes of bells from a few metres and a plume as a feather.
def heather(seed):
    rng = np.random.default_rng(seed)
    c = Card()
    paths = []      # (points, base radius, bells from this height on)
    main = shoot_path(128.0 + rng.uniform(-6, 6), -2.0, rng.uniform(-0.06, 0.06), 498.0, rng, erect=0.97, wob=0.03)
    paths.append((main, 3.4, H * 0.42))
    side = 1 if rng.random() < 0.5 else -1
    for k in range(7):
        s0 = 0.10 + 0.56 * (k + rng.uniform(-0.25, 0.25)) / 6.0
        px, py, pa, _ = main[int(s0 * (len(main) - 1))]
        tip = H * rng.uniform(0.78, 0.965) - 30.0 * abs(k - 3) / 4.0
        L = max((tip - py) * 1.10, 50.0)
        a0 = pa + side * rng.uniform(0.46, 0.70)
        sp = shoot_path(px, py, a0, L, rng, erect=0.900 + 0.02 * rng.random())
        paths.append((sp, 2.3, H * rng.uniform(0.40, 0.50)))
        if L > 150:
            q = sp[int(rng.uniform(0.25, 0.6) * (len(sp) - 1))]
            ss = shoot_path(q[0], q[1], q[2] + (side if rng.random() < 0.65 else -side) * rng.uniform(0.4, 0.62), rng.uniform(60.0, 120.0), rng, erect=0.88)
            paths.append((ss, 1.6, H * rng.uniform(0.40, 0.50)))
        side = -side
    # leafy shoots without flowers low on the stem: the green-brown foot of the cushion
    for k in range(7):
        px, py, pa, _ = main[int(rng.uniform(0.03, 0.30) * (len(main) - 1))]
        sp = shoot_path(px, py, pa + (1 if k % 2 else -1) * rng.uniform(0.55, 1.05), rng.uniform(60.0, 135.0), rng, erect=0.93)
        paths.append((sp, 1.6, 1e9))

    # 1. the wood
    for pts, r, _ in paths:
        for i in range(len(pts) - 1):
            a, b = pts[i], pts[i + 1]
            k0 = 1.0 - 0.55 * a[3]; k1 = 1.0 - 0.55 * b[3]
            c.line(a[0], a[1], b[0], b[1], r * k0, r * k1, (0.0, 0.10 + 0.30 * a[3], 0.30 + 0.16 * a[3]))
    # 2. leaves and bells, drawn in a shuffled order (each a depth of its own: the ones behind are darker)
    items = []
    for pts, r, bell_y in paths:
        n = len(pts)
        for i in range(1, n):
            x, y, ang, s = pts[i]
            if x < 12 or x > W - 12: continue
            flower = y > bell_y and s > 0.10
            # the scale leaves: all along a shoot below its flowers, a few among them
            nl = (2 if i % 2 else 1) if not flower else (1 if rng.random() < 0.55 else 0)
            for _ in range(nl):
                sd = 1 if rng.random() < 0.5 else -1
                la = ang + sd * rng.uniform(0.5, 1.0)
                ll = rng.uniform(7.0, 12.0) * (1.0 - 0.35 * s)
                brown = rng.random() < (0.45 if y < H * 0.22 else 0.12)          # old leaves at the foot
                items.append((rng.random(), 'leaf', x, y, la, ll, 0.55 if brown else 1.0, rng.uniform(0.30, 0.72) * (0.7 if brown else 1.0)))
            if flower and i % 2 == 0:
                tipk = (s - 0.90) / 0.10
                for _ in range(2 if s < 0.9 else 1):
                    sd = 1 if rng.random() < 0.5 else -1
                    off = rng.uniform(1.5, 6.0) * (1.0 - 0.5 * max(tipk, 0.0))
                    bx = x + math.cos(ang) * sd * off + rng.uniform(-1.5, 1.5)
                    by = y - math.sin(ang) * sd * off + rng.uniform(-2.5, 2.5)
                    ba = ang + sd * rng.uniform(0.9, 1.9)                         # bells hang out and down
                    bud = tipk > 0.0 and rng.random() < 0.3 + 0.7 * tipk
                    items.append((rng.random(), 'bud' if bud else 'bell', bx, by, ba, rng.uniform(0.85, 1.2), 0.0, rng.uniform(0.0, 1.0)))
    items.sort(key=lambda t: t[0])
    for depth, kind, x, y, ang, sz, gk, v in items:
        lit = 0.38 + 0.62 * depth                 # (later = in front = lighter)
        if kind == 'leaf':
            c.line(x, y, x + math.sin(ang) * sz, y + math.cos(ang) * sz, 1.7, 0.8, (0.0, gk, v * lit))
        elif kind == 'bell':
            sh = (0.30 + 0.70 * v) * lit
            c.blob(x, y, 3.3 * sz, 4.6 * sz, ang, (1.0, 0.0, sh))
            # the mouth's rim lighter, the calyx a dark point
            c.blob(x + math.sin(ang) * 3.4 * sz, y + math.cos(ang) * 3.4 * sz, 2.8 * sz, 1.9 * sz, ang, (1.0, 0.0, min(sh * 1.35 + 0.08, 1.0)), 0.85)
            c.blob(x - math.sin(ang) * 4.5 * sz, y - math.cos(ang) * 4.5 * sz, 1.7, 1.7, 0.0, (0.35, 0.45, 0.30 * lit))
        else:
            c.blob(x, y, 2.8 * sz, 4.2 * sz, ang, (0.72, 0.28, min((0.80 + 0.20 * v) * lit + 0.1, 1.0)))
    return c.done()


# (the plume's card is drawn out to nearly twice its height on the stalk - scatter_plant_meshes.inl: a head 42 cm
#  long and 11 cm wide -, so what is round here is long there and the branches stand steeper)
def plume(seed):
    rng = np.random.default_rng(seed)
    c = Card()
    bend = rng.uniform(-1.0, 1.0)
    axis = []
    n = 100
    for i in range(n + 1):
        s = i / n
        axis.append((128.0 + bend * 30.0 * s * s, -2.0 + 500.0 * s - 12.0 * abs(bend) * s * s, s))
    for i in range(n):
        a, b = axis[i], axis[i + 1]
        c.line(a[0], a[1], b[0], b[1], 2.6 * (1.0 - 0.7 * a[2]), 2.6 * (1.0 - 0.7 * b[2]), (0.35, 0.10, 0.50))
    items = []
    side = 1
    for i in range(3, n - 1, 2):
        x, y, s = axis[i]
        env = 1.0 - 0.12 * s          # (the head's outline - a spindle - is the card's own shape: scatter_plant_meshes.inl build_plume_grass)
        L = 116.0 * env * rng.uniform(0.74, 1.04)
        ax_ang = math.atan2(axis[i + 1][0] - x, axis[i + 1][1] - y)
        ang = ax_ang + side * rng.uniform(0.60, 1.00) * (1.0 - 0.30 * s)
        bx, by = x, y
        step = 5.0
        m = max(int(L / step), 2)
        for j in range(m):
            t = j / m
            # rising at first, then nodding out and down under its own weight
            ang2 = ang + side * (0.07 * max(t - 0.30, 0.0) * 6.0) + rng.uniform(-0.05, 0.05)
            nx, ny = bx + math.sin(ang2) * step, by + math.cos(ang2) * step * 0.6
            if nx < 10 or nx > W - 10: break
            items.append((rng.random(), 'hair', bx, by, nx, ny, 1.05 - 0.40 * t, 0.95))
            ang = ang2
            if j > 0 and rng.random() < 0.6:
                # a branchlet, a spikelet at its end, an awn beyond it
                sd = side if rng.random() < 0.6 else -side
                la = ang + sd * rng.uniform(0.3, 0.9)
                ll = rng.uniform(5.0, 12.0)
                ex, ey = nx + math.sin(la) * ll, ny + math.cos(la) * ll * 0.6
                items.append((rng.random(), 'hair', nx, ny, ex, ey, 0.7, 0.9))
                items.append((rng.random(), 'spike', ex, ey, la, rng.uniform(0.8, 1.25), rng.uniform(0.0, 1.0), 0.0))
            bx, by = nx, ny
        # the branch's own end
        items.append((rng.random(), 'spike', bx, by, ang, rng.uniform(0.9, 1.3), rng.uniform(0.0, 1.0), 0.0))
        side = -side
    items.sort(key=lambda t: t[0])
    for it in items:
        depth = it[0]
        lit = 0.45 + 0.55 * depth
        if it[1] == 'hair':
            _, _, x0, y0, x1, y1, r, al = it
            c.line(x0, y0, x1, y1, r, r, (0.80, 0.0, 0.58 * lit), al)
        else:
            _, _, x, y, la, sz, v, _ = it
            for da in (-0.28, 0.22):                     # two awns: the head's silk
                c.line(x, y, x + math.sin(la + da) * 21.0 * sz, y + math.cos(la + da) * 12.0 * sz, 0.7, 0.45, (1.0, 0.0, 0.95 * lit), 0.8)
            c.blob(x + math.sin(la) * 2.0, y + math.cos(la) * 1.2, 3.0 * sz, 2.5 * sz, la, (1.0, 0.0, (0.66 + 0.34 * v) * lit), 0.97)
    return c.done()


# THE CUT THAT KEEPS ITS COVER. The game cuts a card at half cover; a mip's texel is the mean of what it stands for,
# so cut at one half a far card thins away (fine parts fall under it) or closes up. For every mip of a card the cut
# is found that leaves the SAME share of the card standing as the cut at one half leaves of the full picture - written
# into shaders/heath_cards_cut.glsl, which scatter.frag reads by the mip it samples.
def cut_levels(pair):
    a0 = np.concatenate([cd[..., 3] for cd in pair], axis=1)
    want = float((a0 > 0.5).mean())
    out = [0.5]
    a = a0
    for lv in range(1, 8):
        a = a.reshape(a.shape[0] // 2, 2, a.shape[1] // 2, 2).mean(axis=(1, 3))
        out.append(float(np.clip(np.quantile(a, 1.0 - want), 0.04, 0.5)))
    return want, out


def srgb(x):
    x = np.clip(x, 0.0, 1.0)
    return np.where(x <= 0.0031308, x * 12.92, 1.055 * np.power(x, 1.0 / 2.4) - 0.055)


def png(path, a):
    h, w, _ = a.shape
    raw = b''.join(b'\x00' + a[y].tobytes() for y in range(h))
    def chunk(tag, data): return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))


cards = [heather(11), heather(29), plume(5), plume(17)]
cov_h, cut_h = cut_levels(cards[0:2])
cov_p, cut_p = cut_levels(cards[2:4])
with open(os.path.join(ROOT, 'shaders', 'heath_cards_cut.glsl'), 'w', newline='\n') as f:
    f.write('// WRITTEN BY tools/foliage/make_heath_cards.py - do not edit. The cut (cover) at which a mip of the heath\'s cards\n'
            '// (assets/foliage/heath_cards.png) leaves as much of the card standing as the full picture cut at one half:\n'
            '// heather %.3f of the card, the plume %.3f. Index = the mip (0 .. 7); scatter.frag parts 11 / 12.\n' % (cov_h, cov_p))
    f.write('const float kHeathCutHeather[8] = float[8](' + ', '.join('%.3f' % v for v in cut_h) + ');\n')
    f.write('const float kHeathCutPlume[8]   = float[8](' + ', '.join('%.3f' % v for v in cut_p) + ');\n')
print('cuts heather', cut_h, 'plume', cut_p)
atlas = np.concatenate(cards, axis=1)
out = np.dstack([srgb(atlas[..., :3]), atlas[..., 3]])
png(OUT, (out * 255.0 + 0.5).astype(np.uint8))
print('heath cards ->', OUT, ' cover:', ' '.join('%.3f' % float(cd[..., 3].mean()) for cd in cards))

if '--' in sys.argv and len(sys.argv) > sys.argv.index('--') + 1:
    # A preview as the shader shows it: heather in a magenta-violet, the plume in a pale pink, on a dark and a light ground.
    def shade(card, flower, leaf, wood, bg):
        r, g, b, a = [card[..., k] for k in range(4)]
        col = flower[None, None, :] * r[..., None] + leaf[None, None, :] * g[..., None] + wood[None, None, :] * np.clip(1.0 - r - g, 0.0, 1.0)[..., None]
        col = col * (0.45 + 0.85 * b)[..., None]
        al = np.clip((a - 0.5) * 4.0 + 0.5, 0.0, 1.0)[..., None]
        return col * al + bg[None, None, :] * (1.0 - al)
    f = np.array
    rows = []
    for bg in (f([0.05, 0.045, 0.04]), f([0.30, 0.36, 0.42])):
        row = [shade(cards[0], f([0.42, 0.10, 0.30]), f([0.07, 0.11, 0.045]), f([0.10, 0.07, 0.045]), bg),
               shade(cards[1], f([0.30, 0.10, 0.36]), f([0.07, 0.11, 0.045]), f([0.10, 0.07, 0.045]), bg),
               shade(cards[2], f([0.62, 0.22, 0.38]), f([0.1, 0.14, 0.05]), f([0.34, 0.27, 0.15]), bg),
               shade(cards[3], f([0.55, 0.20, 0.42]), f([0.1, 0.14, 0.05]), f([0.34, 0.27, 0.15]), bg)]
        rows.append(np.concatenate(row, axis=1))
    prev = np.concatenate(rows, axis=0)
    prev = np.dstack([srgb(prev), np.ones(prev.shape[:2], np.float32)])
    png(os.path.join(sys.argv[sys.argv.index('--') + 1], 'heath_cards_preview.png'), (prev * 255.0 + 0.5).astype(np.uint8))
