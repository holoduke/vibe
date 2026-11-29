# The interior surfaces of the airfield's buildings (and any other room): five tiling 2K textures
# with their height maps, made here from band-limited noise and drawn patterns.
#   blender -b --python tools/airfield/make_interior_tex.py
# -> assets/airfield/tex/<name>.png (colour) and <name>_h.png (height, white = high)
#
#   plaster    painted wall: roller stipple, faint vertical roller lanes, a little soiling      2.0 m
#   ceiling    suspended ceiling: 60 cm mineral-fibre tiles (fissures, pin holes) in a T-bar grid 1.2 m
#   leather    pebbled upholstery leather with creases (pale: the material's tint colours it)   0.5 m
#   metal      painted sheet steel: orange peel, fine scratches, worn patches (pale, tinted)      1.0 m
#   laminate   pale wood veneer for desks and counters: straight grain, rays, a few darker boards 1.6 m
# The game reads the colour as it is and the relief from <name>_h.png (world_textures.cpp, the
# loop over `ot`); every surface is neutral enough to be tinted by its material row (kAfMats).
import bpy, os, struct, zlib
import numpy as np

N = 2048
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), 'assets', 'airfield', 'tex')
os.makedirs(OUT, exist_ok=True)
rng = np.random.default_rng(20261129)
fy = np.fft.fftfreq(N)[:, None] * N
fx = np.fft.fftfreq(N)[None, :] * N


def noise(lo, hi, ax=1.0, ay=1.0, power=1.0):
    """Tiling noise with features between `lo` and `hi` cycles per tile (stretched by ax, ay), 0..1."""
    f = np.sqrt((fx / ax) ** 2 + (fy / ay) ** 2)
    band = ((f >= lo) & (f <= hi)).astype(np.float32) / np.maximum(f, 1.0) ** power
    spec = np.fft.fft2(rng.standard_normal((N, N)).astype(np.float32)) * band
    a = np.real(np.fft.ifft2(spec)).astype(np.float32)
    a -= a.min(); a /= max(a.max(), 1e-6)
    return a


def norm(a):
    lo, hi = np.percentile(a, 1.0), np.percentile(a, 99.0)
    return np.clip((a - lo) / max(hi - lo, 1e-6), 0.0, 1.0)


def png(name, a):
    a = (np.clip(a, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)
    if a.ndim == 2: ctype, row = 0, lambda y: a[y].tobytes()
    else: ctype, row = 2, lambda y: a[y].tobytes()
    h, w = a.shape[:2]
    raw = b''.join(bytes([0]) + row(y) for y in range(h))
    def chunk(tag, data): return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data) & 0xffffffff)
    with open(os.path.join(OUT, name + '.png'), 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, ctype, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))
    print('[tex]', name, w, h)


def rgb(lum, col): return lum[..., None] * np.array(col, np.float32)[None, None, :]


Y, X = np.mgrid[0:N, 0:N].astype(np.float32) / N

# ---- plaster ----
stip = norm(noise(180, 700, power=0.6))
lanes = norm(noise(6, 24, ax=1.0, ay=0.04))
soil = norm(noise(1, 5, power=1.6))
h = 0.75 * stip + 0.07 * lanes + 0.18 * soil
png('plaster_h', norm(h))
lum = 0.87 + 0.05 * (stip - 0.5) + 0.010 * (lanes - 0.5) - 0.05 * np.clip(soil - 0.55, 0, 1)
png('plaster', rgb(lum, (1.0, 0.985, 0.955)))

# ---- ceiling: 2 x 2 tiles of 60 cm ----
u = (X * 2.0) % 1.0; v = (Y * 2.0) % 1.0
edge = np.minimum(np.minimum(u, 1.0 - u), np.minimum(v, 1.0 - v))            # 0 at a tile's edge
bar = (edge < 0.020).astype(np.float32)                                       # the T-bar (24 mm)
bevel = np.clip((edge - 0.020) / 0.012, 0.0, 1.0)
fiss = norm(noise(40, 260, ax=3.0, ay=0.8, power=0.4))
fiss = np.clip((fiss - 0.70) / 0.12, 0.0, 1.0)                                 # worm fissures
pin = norm(noise(300, 900, power=0.0)); pin = np.clip((pin - 0.80) / 0.06, 0.0, 1.0)
grain = norm(noise(200, 800, power=0.5))
tile_h = 0.80 + 0.06 * (grain - 0.5) - 0.45 * fiss - 0.30 * pin
hgt = np.where(bar > 0.5, 0.62, tile_h * bevel + 0.35 * (1.0 - bevel))
png('ceiling_h', np.clip(hgt, 0, 1))
lum = np.where(bar > 0.5, 0.80, (0.90 + 0.03 * (grain - 0.5) - 0.30 * fiss - 0.20 * pin) * (0.80 + 0.20 * bevel))
png('ceiling', rgb(lum, (1.0, 0.995, 0.975)))

# ---- leather ----
cells = norm(noise(120, 420, power=0.3))
peb = np.clip((cells - 0.35) / 0.45, 0.0, 1.0) ** 0.6
crease = norm(noise(30, 220, ax=3.0, ay=0.35, power=0.6)); crease = np.clip((0.16 - crease) / 0.08, 0.0, 1.0)      # fine creases, few
wear = norm(noise(1, 6, power=1.5))
h = 0.25 + 0.65 * peb - 0.35 * crease
png('leather_h', norm(h))
lum = 0.66 + 0.16 * peb - 0.12 * crease + 0.06 * (wear - 0.5)
png('leather', rgb(lum, (1.0, 0.93, 0.86)))

# ---- painted metal ----
peel = norm(noise(90, 320, power=0.7))
scr = norm(noise(60, 900, ax=30.0, ay=0.5, power=0.2)); scr = np.clip((scr - 0.86) / 0.05, 0.0, 1.0)
scr2 = norm(noise(60, 900, ax=0.6, ay=18.0, power=0.2)); scr2 = np.clip((scr2 - 0.90) / 0.04, 0.0, 1.0)
worn = norm(noise(2, 9, power=1.4)); worn = np.clip((worn - 0.72) / 0.2, 0.0, 1.0)
h = 0.6 + 0.25 * (peel - 0.5) - 0.35 * np.maximum(scr, scr2)
png('metal_h', norm(h))
lum = 0.80 + 0.04 * (peel - 0.5) + 0.12 * np.maximum(scr, scr2) - 0.025 * worn
png('metal', rgb(lum, (1.0, 1.0, 1.0)))

# ---- laminate / veneer: 8 boards across, grain along Y ----
board = np.floor(X * 8.0)
bt = np.take(rng.random(8).astype(np.float32), board.astype(int) % 8)[...]
g1 = norm(noise(20, 400, ax=1.0, ay=0.012, power=0.9))
g2 = norm(noise(4, 40, ax=1.0, ay=0.05, power=1.0))
ray = norm(noise(200, 900, ax=0.25, ay=1.0, power=0.3)); ray = np.clip((ray - 0.80) / 0.1, 0.0, 1.0)
bu = (X * 8.0) % 1.0
gap = (np.minimum(bu, 1.0 - bu) < 0.006).astype(np.float32)
g = 0.55 * g1 + 0.45 * g2
h = 0.6 + 0.3 * (g - 0.5) - 0.5 * gap
png('laminate_h', norm(h))
tone = 0.80 + 0.14 * (bt - 0.5)
base = np.stack([0.78 * tone + 0.10 * (g - 0.5), 0.63 * tone + 0.12 * (g - 0.5), 0.44 * tone + 0.12 * (g - 0.5)], axis=-1)
base *= (1.0 - 0.10 * ray - 0.45 * gap)[..., None]
png('laminate', base)
print('[tex] done ->', OUT)
