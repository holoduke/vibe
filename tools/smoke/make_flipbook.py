# The tyre smoke's flipbook, baked from a small fluid simulation.
#
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/smoke/make_flipbook.py
#       [-- <out.bin> [<preview.png>]]            (default: assets/smoke/tyre_puff.bin)
#
# (Blender only for its Python with numpy: nothing of the scene is used.)
#
# What it makes: one puff of smoke over its life, 64 frames (8 x 8) of 128 x 128, three layers RGBA8:
#   layer 0   R light from the right, G from above, B from the front (the viewer's side), A coverage
#   layer 1   R light from the left,  G from below, B from behind,                        A 255
#   layer 2   R, G how the smoke moves in the picture from this frame to the next (0.5 = still,
#             +-1/16 of the frame's width at 0 / 1), B the mean depth of the smoke, A 255
# The six light pictures are what a volume renderer sees with the light on that side: the shader
# weighs them by where the sun, the sky and each lamp stand as seen from the particle - so a lump has
# a lit flank and a dark hollow whatever the light, without a volume in the game.
#
# The simulation (64^3 cells, periodic): a lumpy blob with a swirl in it; every step buoyancy,
# vorticity confinement (what keeps the rolls rolling), semi-Lagrangian advection, a pressure
# projection; the blob's own mean motion is taken out so that it stays in the frame (the particle
# moves in the game). The fine lumps: a cell noise carried along by the flow (its coordinates are
# advected with the smoke), which eats the density from the thin end - more as the puff ages.
#
# File: "VSFB", u32 width, height, layers, columns, rows; then the layers' bytes, rows top to bottom.
import sys, os, struct, time
import numpy as np

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
OUT = argv[0] if len(argv) > 0 else "assets/smoke/tyre_puff.bin"
PREVIEW = argv[1] if len(argv) > 1 else ""

N, FR, SUB, CELL_PX = 64, 64, 2, 128
COLS = ROWS = 8
rng = np.random.default_rng(11)
f32 = np.float32


def worley(n, cells):
    """Tiling cell noise, 1 at a cell's point, 0 far from any."""
    pts = rng.random((cells, cells, cells, 3)).astype(f32)
    g = (np.arange(n, dtype=f32) + 0.5) / n * cells
    X, Y, Z = np.meshgrid(g, g, g, indexing="ij")
    ci, cj, ck = np.floor(X).astype(np.int32), np.floor(Y).astype(np.int32), np.floor(Z).astype(np.int32)
    best = np.full((n, n, n), 9.0, f32)
    for dx in (-1, 0, 1):
        for dy in (-1, 0, 1):
            for dz in (-1, 0, 1):
                ii, jj, kk = ci + dx, cj + dy, ck + dz
                p = pts[ii % cells, jj % cells, kk % cells]
                d = (ii + p[..., 0] - X) ** 2 + (jj + p[..., 1] - Y) ** 2 + (kk + p[..., 2] - Z) ** 2
                best = np.minimum(best, d)
    return np.clip(1.0 - np.sqrt(best), 0.0, 1.0).astype(f32)


def blur(a, passes):
    for _ in range(passes):
        for ax in range(3):
            a = (np.roll(a, 1, ax) + 2.0 * a + np.roll(a, -1, ax)) * 0.25
    return a


def grad(a):
    return [(np.roll(a, -1, ax) - np.roll(a, 1, ax)) * 0.5 for ax in range(3)]


def curl(u, v, w):
    du, dv, dw = grad(u), grad(v), grad(w)
    return dw[1] - dv[2], du[2] - dw[0], dv[0] - du[1]


IDX = np.indices((N, N, N)).astype(f32)


def advect(fields, u, v, w, dt):
    px, py, pz = (IDX[0] - u * dt) % N, (IDX[1] - v * dt) % N, (IDX[2] - w * dt) % N
    i0, j0, k0 = np.floor(px).astype(np.int32), np.floor(py).astype(np.int32), np.floor(pz).astype(np.int32)
    fx, fy, fz = px - i0, py - j0, pz - k0
    i0 %= N; j0 %= N; k0 %= N
    i1, j1, k1 = (i0 + 1) % N, (j0 + 1) % N, (k0 + 1) % N
    out = []
    for f in fields:
        c00 = f[i0, j0, k0] * (1 - fx) + f[i1, j0, k0] * fx
        c10 = f[i0, j1, k0] * (1 - fx) + f[i1, j1, k0] * fx
        c01 = f[i0, j0, k1] * (1 - fx) + f[i1, j0, k1] * fx
        c11 = f[i0, j1, k1] * (1 - fx) + f[i1, j1, k1] * fx
        out.append(((c00 * (1 - fy) + c10 * fy) * (1 - fz) + (c01 * (1 - fy) + c11 * fy) * fz).astype(f32))
    return out


def project(u, v, w, iters=30):
    div = (grad(u)[0] + grad(v)[1] + grad(w)[2])
    p = np.zeros_like(u)
    for _ in range(iters):
        p = (np.roll(p, 2, 0) + np.roll(p, -2, 0) + np.roll(p, 2, 1) + np.roll(p, -2, 1) + np.roll(p, 2, 2) + np.roll(p, -2, 2) - 4.0 * div) / 6.0
    gp = grad(p)
    return u - gp[0], v - gp[1], w - gp[2]


def up2(a):
    a = np.repeat(np.repeat(np.repeat(a, 2, 0), 2, 1), 2, 2)
    for ax in range(3):
        a = (np.roll(a, 1, ax) + 2.0 * a + np.roll(a, -1, ax)) * 0.25
    return a


t0 = time.time()
W_lo = worley(N, 3)
W_hi = worley(128, 7)

# ---- the start: a lumpy blob low in the box, a swirl in it, a push upwards
c = np.array([N * 0.5, N * 0.47, N * 0.5], f32)
r = np.sqrt((IDX[0] - c[0]) ** 2 + ((IDX[1] - c[1]) * 1.15) ** 2 + (IDX[2] - c[2]) ** 2) / (N * 0.29)
sm = lambda a, b, x: np.clip((x - a) / (b - a), 0.0, 1.0) ** 2 * (3.0 - 2.0 * np.clip((x - a) / (b - a), 0.0, 1.0))
dens = (1.0 - sm(0.55, 1.15, r + 0.7 * (0.5 - W_lo))).astype(f32)
psi = [blur(rng.standard_normal((N, N, N)).astype(f32), 5) for _ in range(3)]
psi = [p / (np.abs(p).max() + 1e-6) for p in psi]
u, v, w = curl(*psi)
k = 0.75 / max(np.sqrt(u * u + v * v + w * w).max(), 1e-6)
env = blur(dens, 3) + 0.15
u, v, w = u * k * env, v * k * env + 0.35 * dens, w * k * env
u, v, w = project(u, v, w)
co = [IDX[0].copy(), IDX[1].copy(), IDX[2].copy()]       # the noise's coordinates, carried along

layers = np.zeros((3, ROWS * CELL_PX, COLS * CELL_PX, 4), np.uint8)
layers[1:, :, :, 3] = 255


def render(fr, dens, co, u, v):
    D = up2(dens)
    C = [up2(x) for x in co]
    age = fr / float(FR - 1)
    i1 = [np.floor(x * 2.0).astype(np.int32) % 128 for x in C]
    i2 = [np.floor(x * 2.0 * 2.3 + 37.0).astype(np.int32) % 128 for x in C]
    lump = 0.65 * W_hi[i1[0], i1[1], i1[2]] + 0.35 * W_hi[i2[0], i2[1], i2[2]]
    e = 0.34 + 0.42 * age ** 1.4
    d = np.clip((D - e * (1.0 - lump)) / (1.0 - e), 0.0, 1.0)
    d = d * d * (3.0 - 2.0 * d)
    tau = d * (0.16 - 0.07 * age)
    # the view: from +z towards -z
    tr = tau[:, :, ::-1]
    od_v = np.cumsum(tr, axis=2) - tr
    absorb = (np.exp(-od_v) * (1.0 - np.exp(-tr)))[:, :, ::-1]
    alpha = 1.0 - np.exp(-tau.sum(axis=2))
    an = np.maximum(alpha, 1e-3)

    def light(ax, from_high):
        t = tau[::-1] if (ax == 0 and from_high) else tau[:, ::-1] if (ax == 1 and from_high) else tau[:, :, ::-1] if (ax == 2 and from_high) else tau
        od = np.cumsum(t, axis=ax) - t
        if from_high:
            od = od[::-1] if ax == 0 else od[:, ::-1] if ax == 1 else od[:, :, ::-1]
        T = 0.78 * np.exp(-0.9 * od) + 0.22 * np.exp(-0.16 * od)       # (the second term: light scattered many times)
        return (absorb * T).sum(axis=2) / an

    six = [light(0, True), light(1, True), light(2, True), light(0, False), light(1, False), light(2, False)]
    U, V = np.repeat(np.repeat(u, 2, 0), 2, 1), np.repeat(np.repeat(v, 2, 0), 2, 1)
    U, V = np.repeat(U, 2, 2), np.repeat(V, 2, 2)
    wsum = np.maximum(absorb.sum(axis=2), 1e-4)
    mvx, mvy = (absorb * U).sum(axis=2) / wsum * SUB / N, (absorb * V).sum(axis=2) / wsum * SUB / N
    zz = (np.arange(128, dtype=f32) / 127.0)[None, None, :]
    depth = (absorb * zz).sum(axis=2) / wsum

    def img(a):      # [x, y] -> rows top to bottom
        return np.clip(a.T[::-1] * 255.0 + 0.5, 0, 255).astype(np.uint8)

    y0, x0 = (fr // COLS) * CELL_PX, (fr % COLS) * CELL_PX
    # (a soft border: nothing may touch the frame's edge, or the quad shows)
    g = (np.arange(128, dtype=f32) + 0.5) / 64.0 - 1.0
    edge = 1.0 - sm(0.80, 0.98, np.sqrt(g[:, None] ** 2 + g[None, :] ** 2))
    alpha = alpha * edge
    for l, trio in ((0, six[0:3]), (1, six[3:6])):
        for ch in range(3):
            layers[l, y0:y0 + 128, x0:x0 + 128, ch] = img(trio[ch])
    layers[0, y0:y0 + 128, x0:x0 + 128, 3] = img(alpha)
    layers[2, y0:y0 + 128, x0:x0 + 128, 0] = img(0.5 + mvx * 8.0)
    layers[2, y0:y0 + 128, x0:x0 + 128, 1] = img(0.5 + mvy * 8.0)
    layers[2, y0:y0 + 128, x0:x0 + 128, 2] = img(depth)
    return float(alpha.mean()), float(alpha.max())


for fr in range(FR):
    a_mean, a_max = render(fr, dens, co, u, v)
    if fr % 8 == 0:
        print("frame %2d: coverage mean %.2f max %.2f, speed max %.2f cells a step, %.0f s" % (fr, a_mean, a_max, float(np.sqrt(u * u + v * v + w * w).max()), time.time() - t0), flush=True)
    for _ in range(SUB):
        wx, wy, wz = curl(u, v, w)
        mag = np.sqrt(wx * wx + wy * wy + wz * wz)
        gx, gy, gz = grad(mag)
        gl = np.sqrt(gx * gx + gy * gy + gz * gz) + 1e-5
        gx, gy, gz = gx / gl, gy / gl, gz / gl
        eps = 0.30
        u = u + eps * (gy * wz - gz * wy)
        v = v + eps * (gz * wx - gx * wz) + 0.012 * dens
        w = w + eps * (gx * wy - gy * wx)
        sp = np.sqrt(u * u + v * v + w * w)
        lim = np.minimum(1.0, 1.2 / np.maximum(sp, 1e-6))
        u, v, w = u * lim, v * lim, w * lim
        u, v, w, dens = advect([u, v, w, dens], u, v, w, 1.0)
        # (the noise's coordinates are carried as offsets, or the wrap of the box would tear them)
        off = advect([co[0] - IDX[0], co[1] - IDX[1], co[2] - IDX[2]], u, v, w, 1.0)
        co = [off[0] + IDX[0], off[1] + IDX[1], off[2] + IDX[2]]
        u, v, w = project(u, v, w)
        m = dens.sum() + 1e-6
        u, v, w = u - (u * dens).sum() / m, v - (v * dens).sum() / m, w - (w * dens).sum() / m

os.makedirs(os.path.dirname(OUT) or ".", exist_ok=True)
with open(OUT, "wb") as f:
    f.write(b"VSFB" + struct.pack("<5I", COLS * CELL_PX, ROWS * CELL_PX, 3, COLS, ROWS))
    f.write(layers.tobytes())
print("wrote %s (%d bytes) in %.0f s" % (OUT, os.path.getsize(OUT), time.time() - t0))

if PREVIEW:
    import bpy
    # the preview: frames 0, 9, 18 ... lit from the upper right, on mid grey
    pick = [0, 6, 12, 20, 30, 40, 52, 63]
    Wp, Hp = 128 * len(pick), 128
    px = np.zeros((Hp, Wp, 4), f32)
    for i, fr in enumerate(pick):
        y0, x0 = (fr // COLS) * CELL_PX, (fr % COLS) * CELL_PX
        a = layers[0, y0:y0 + 128, x0:x0 + 128, 3].astype(f32) / 255.0
        L0 = layers[0, y0:y0 + 128, x0:x0 + 128, :3].astype(f32) / 255.0
        L1 = layers[1, y0:y0 + 128, x0:x0 + 128, :3].astype(f32) / 255.0
        lit = 0.45 * L0[..., 0] + 0.45 * L0[..., 1] + 0.10 * L0[..., 2] + 0.12 * (L1.sum(axis=2) + L0.sum(axis=2)) / 6.0
        col = lit * a + 0.18 * (1.0 - a)
        px[:, i * 128:(i + 1) * 128, 0] = px[:, i * 128:(i + 1) * 128, 1] = px[:, i * 128:(i + 1) * 128, 2] = col
    px[..., 3] = 1.0
    im = bpy.data.images.new("preview", Wp, Hp)
    im.pixels = px[::-1].ravel()
    im.filepath_raw = os.path.abspath(PREVIEW)
    im.file_format = "PNG"
    im.save()
    print("preview " + PREVIEW)
