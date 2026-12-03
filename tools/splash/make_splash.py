# The loading screen's art, made from the game's own pictures:
#   blender -b --python tools/splash/make_splash.py
# (Blender only because its Python has numpy and OpenImageIO; nothing of Blender itself is used.)
#
# In:   build/trshot/splashclip/<name>/f.NN.ppm  - 288 consecutive frames of the game for each clip,
#       1280 x 720, taken by tools/splash/capture.sh (no HUD, no arms or weapon; the poses are there)
#       or, when those are gone, tools/splash/src/<name>.png: the picture a panel's still was made of
# Out:  assets/loader/splash_panels.jpg   2560 x 1440: four angled panels on ink, the launch site the large one
#       assets/loader/splash_clips.bin    the same panels moving: for each a few clips that take turns
#                                         (4 s loops of 60 pictures at half the still's size, JPEG)
#       assets/loader/splash_logo.png     the VIBE wordmark on transparent ground (drawn by the loader over
#                                         the panels, so it keeps its place on a screen of any shape)
#       tools/splash/preview.jpg          still and wordmark together with a mock bar, to look at (not
#                                         shipped; VIBE_SPLASH_SHOT=<file>: a copy of it there too)
#
# The look: every picture is smoothed, its brightness cut into a few flat steps, graded to teal shadows
# and warm lights, and outlined in ink where brightness or colour changes fast. The wordmark is built
# from geometry here (no font): heavy slanted letters, the I a rocket.
#
# The loader cuts the panels to the screen's shape from the middle (load_progress.h cover_fit):
# a 21:9 screen sees rows 184 .. 1256, a 4:3 screen columns 320 .. 2240. Nothing that matters is
# outside those; the wordmark and the bar are the loader's own and always inside the screen.
import os
import sys
import numpy as np
import OpenImageIO as oiio

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
# (VIBE_SPLASH_SRC, VIBE_SPLASH_OUT: other folders, for a trial)
SRC = os.environ.get("VIBE_SPLASH_SRC") or os.path.join(HERE, "src")
OUT = os.environ.get("VIBE_SPLASH_OUT") or os.path.join(ROOT, "assets", "loader")
PREVIEW = os.path.join(os.environ.get("VIBE_SPLASH_OUT") or HERE, "preview.jpg")
CLIPS = os.environ.get("VIBE_SPLASH_CLIPS") or os.path.join(ROOT, "build", "trshot", "splashclip")
CLIP_QUALITY = 82

W, H = 2560, 1440
INK = np.array([0.045, 0.050, 0.070], np.float32)
TEAL = np.array([0.03, 0.30, 0.36], np.float32)
WARM = np.array([1.00, 0.72, 0.36], np.float32)


# ---------------------------------------------------------------- files
def read_rgb(path):
    buf = oiio.ImageBuf(path)
    if buf.has_error:
        raise RuntimeError("cannot read " + path + ": " + buf.geterror())
    px = buf.get_pixels(oiio.FLOAT)
    return np.ascontiguousarray(px[:, :, :3], dtype=np.float32)


def write_image(path, px, quality=None):
    px8 = (np.clip(px, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)
    h, w, c = px8.shape
    spec = oiio.ImageSpec(w, h, c, oiio.UINT8)
    if quality is not None:
        spec.attribute("Compression", "jpeg:%d" % quality)
    out = oiio.ImageOutput.create(path)
    if out is None or not out.open(path, spec):
        raise RuntimeError("cannot write " + path)
    out.write_image(px8)
    out.close()
    print("wrote", path, w, "x", h, os.path.getsize(path) // 1024, "KB")


# ---------------------------------------------------------------- image helpers
def resize(img, w, h):
    """Bilinear, to w x h."""
    sh, sw = img.shape[:2]
    ys = (np.arange(h, dtype=np.float32) + 0.5) * sh / h - 0.5
    xs = (np.arange(w, dtype=np.float32) + 0.5) * sw / w - 0.5
    y0 = np.clip(np.floor(ys).astype(np.int32), 0, sh - 1)
    x0 = np.clip(np.floor(xs).astype(np.int32), 0, sw - 1)
    y1 = np.minimum(y0 + 1, sh - 1)
    x1 = np.minimum(x0 + 1, sw - 1)
    fy = np.clip(ys - y0, 0.0, 1.0)[:, None, None]
    fx = np.clip(xs - x0, 0.0, 1.0)[None, :, None]
    a = img[y0][:, x0] * (1.0 - fx) + img[y0][:, x1] * fx
    b = img[y1][:, x0] * (1.0 - fx) + img[y1][:, x1] * fx
    return (a * (1.0 - fy) + b * fy).astype(np.float32)


def cover(img, w, h, cx=0.5, cy=0.5, zoom=1.0):
    """The part of img that fills w x h without stretching (centre cx, cy of the room left over)."""
    sh, sw = img.shape[:2]
    a_dst, a_src = w / h, sw / sh
    if a_dst > a_src:
        cw, ch = sw, sw / a_dst
    else:
        cw, ch = sh * a_dst, sh
    cw, ch = cw / zoom, ch / zoom
    x0 = int(round((sw - cw) * cx))
    y0 = int(round((sh - ch) * cy))
    crop = img[y0:y0 + max(int(ch), 1), x0:x0 + max(int(cw), 1)]
    return resize(crop, w, h)


def box_blur(img, r):
    """Box blur of radius r pixels (twice = close to a Gaussian)."""
    if r <= 0:
        return img
    out = img
    for axis in (0, 1):
        pad = [(0, 0)] * out.ndim
        pad[axis] = (r + 1, r)
        c = np.cumsum(np.pad(out, pad, mode="edge"), axis=axis, dtype=np.float64)
        n = out.shape[axis]
        hi = np.take(c, np.arange(2 * r + 1, 2 * r + 1 + n), axis=axis)
        lo = np.take(c, np.arange(0, n), axis=axis)
        out = ((hi - lo) / (2 * r + 1)).astype(np.float32)
    return out


def luma(img):
    return img[:, :, 0] * 0.299 + img[:, :, 1] * 0.587 + img[:, :, 2] * 0.114


def smooth(x, a, b):
    t = np.clip((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def grow(mask, n):
    """The largest value within n pixels (thickens lines)."""
    out = mask
    for _ in range(n):
        m = out.copy()
        m[1:, :] = np.maximum(m[1:, :], out[:-1, :])
        m[:-1, :] = np.maximum(m[:-1, :], out[1:, :])
        m[:, 1:] = np.maximum(m[:, 1:], out[:, :-1])
        m[:, :-1] = np.maximum(m[:, :-1], out[:, 1:])
        out = m
    return out


def stylise(img, levels=5, line=1.0, lift=0.0, scale=1.0):
    """A game picture as a poster panel: flat steps of brightness, teal / warm grade, ink outlines."""
    # (scale: the picture's size against the still's - a clip's frame is half; the widths follow it)
    r1, r2 = max(int(round(2 * scale)), 1), max(int(round(4 * scale)), 1)
    base = box_blur(box_blur(img, r1), r1)
    # the steps are taken from a smoother copy, so their borders are calm shapes
    calm = box_blur(box_blur(base, r2), r2)
    lum = np.clip(luma(calm) + lift, 0.0, 1.0)
    lum = lum ** 0.85
    q = lum * levels
    step = np.floor(q)
    # (a narrow soft edge between two steps instead of a hard stair: no jagged pixels)
    stepped = (step + smooth(q - step, 0.42, 0.58)) / levels
    l0 = np.maximum(luma(base), 1e-3)
    col = base * (stepped / l0)[:, :, None]
    # more colour, then the grade: teal in the dark, warm in the light
    g = luma(col)[:, :, None]
    col = g + (col - g) * 1.6
    t = smooth(stepped, 0.10, 0.85)[:, :, None]
    tone = TEAL * (1.0 - t) + WARM * t
    col = col * 0.62 + tone * (0.38 * (0.35 + 0.95 * stepped[:, :, None]))
    col = np.clip(col, 0.0, 1.0)
    # ink: where the picture changes fast (brightness and colour), from the lightly smoothed copy
    e = np.zeros(img.shape[:2], np.float32)
    for c in range(3):
        ch = base[:, :, c]
        gx = np.zeros_like(ch)
        gy = np.zeros_like(ch)
        gx[:, 1:-1] = ch[:, 2:] - ch[:, :-2]
        gy[1:-1, :] = ch[2:, :] - ch[:-2, :]
        e += gx * gx + gy * gy
    e = np.sqrt(e) * scale
    ink = smooth(e, 0.045 / line, 0.11 / line)
    ink = box_blur(grow(ink, 1), 1) if scale > 0.75 else box_blur(ink, 1) * 1.15
    ink = np.clip(ink * 1.25, 0.0, 1.0)[:, :, None]
    col = col * (1.0 - ink) + INK * ink
    return col.astype(np.float32)


# ---------------------------------------------------------------- shapes (inside-positive distances)
def grid(w, h):
    ys, xs = np.mgrid[0:h, 0:w].astype(np.float32)
    return xs + 0.5, ys + 0.5


def poly_d(xs, ys, pts):
    """Distance to the nearest edge line of a CONVEX polygon, positive inside (either winding)."""
    pts = np.asarray(pts, np.float32)
    area = 0.0
    n = len(pts)
    for i in range(n):
        x0, y0 = pts[i]
        x1, y1 = pts[(i + 1) % n]
        area += x0 * y1 - x1 * y0
    sgn = 1.0 if area > 0 else -1.0
    d = np.full(xs.shape, 1e9, np.float32)
    for i in range(n):
        x0, y0 = pts[i]
        x1, y1 = pts[(i + 1) % n]
        ex, ey = x1 - x0, y1 - y0
        ln = max(float(np.hypot(ex, ey)), 1e-6)
        d = np.minimum(d, sgn * ((xs - x0) * ey - (ys - y0) * ex) / -ln)
    return d


def cov(d, aa=1.0):
    return np.clip(d / aa + 0.5, 0.0, 1.0)


# ---------------------------------------------------------------- the panels
M_OUT = 30.0        # outer margin
GUT = 13.0          # half the gutter between two panels
CLIP_SCALE = 0.5    # the clips' frames against the still's pixels
CLIP_FPS = 15       # stored frames a second (the loader blends between them)
CLIP_FRAMES = 60    # a loop: 4 s
CLIP_BLEND = 12     # frames over which the loop's end runs into its start
CLIP_MEAN = 4       # captured frames (60 a second) averaged into one stored frame

# Each panel and the clips that take turns in it, the first the one its still is made of:
# (name, where the crop sits x, y, zoom, ink, lift). A name is a folder of captured frames
# (tools/splash/capture.sh); a first clip without frames is read from tools/splash/src/<name>.png
# and the panel then stays still.
PANELS = [
    ("hero", [("pad", 0.40, 0.30, 1.25, 1.00, 0.02), ("fly", 0.47, 0.45, 1.15, 1.00, 0.02), ("plane", 0.50, 0.70, 1.30, 1.00, 0.02)]),
    ("p1", [("forest", 0.90, 0.30, 1.15, 1.00, 0.03), ("drive", 0.60, 0.50, 1.00, 1.00, 0.03), ("hospital", 0.30, 0.40, 1.00, 1.00, 0.02),
            ("castle", 0.50, 0.55, 1.25, 1.00, 0.02)]),
    ("p2", [("river", 0.60, 0.50, 1.10, 1.05, 0.00), ("people", 0.50, 0.35, 1.00, 1.00, 0.03), ("gate", 0.60, 0.45, 1.20, 1.00, 0.05)]),
    ("p3", [("road", 0.50, 0.45, 1.00, 1.00, 0.03), ("night", 0.60, 0.55, 1.15, 1.00, 0.08)]),
]


def panel_fields():
    """For each panel: the distance to its edge over the whole sheet, positive inside."""
    xs, ys = grid(W, H)
    m, gut = M_OUT, GUT
    # Every panel is the part of the sheet between a few straight lines. The hero's right edge
    # leans (top further right than the foot); the right column is cut by two lines that fall
    # to the right.
    xt, xb = 1575.0, 1385.0
    n_div = float(np.hypot(H - 2 * m, xt - xb))
    right_of = ((xs - xt) * (H - 2 * m) + (ys - m) * (xt - xb)) / n_div
    slope = 0.105
    n_row = float(np.hypot(1.0, slope))

    def below(y_at_1400):
        return (ys - (y_at_1400 + (xs - 1400.0) * slope)) / n_row

    frame = np.minimum(np.minimum(xs - m, W - m - xs), np.minimum(ys - m, H - m - ys))
    r1, r2 = below(500.0), below(950.0)
    return {
        "hero": np.minimum(frame, -right_of - gut),
        "p1": np.minimum(np.minimum(frame, right_of - gut), -r1 - gut),
        "p2": np.minimum(np.minimum(frame, right_of - gut), np.minimum(r1 - gut, -r2 - gut)),
        "p3": np.minimum(np.minimum(frame, right_of - gut), r2 - gut),
    }


def crop_rect(sw, sh, w, h, cx, cy, zoom):
    """The part of a sw x sh picture that fills w x h without stretching: x0, y0, cw, ch."""
    a_dst, a_src = w / h, sw / sh
    if a_dst > a_src:
        cw, ch = sw, sw / a_dst
    else:
        cw, ch = sh * a_dst, sh
    cw, ch = max(int(cw / zoom), 2), max(int(ch / zoom), 2)
    return int(round((sw - cw) * cx)), int(round((sh - ch) * cy)), cw, ch


def frame_files(name):
    d = os.path.join(CLIPS, name)
    if not os.path.isdir(d):
        return []
    fs = []
    for f in os.listdir(d):
        parts = f.split(".")
        if len(parts) == 3 and parts[0] == "f" and parts[2] == "ppm" and parts[1].isdigit():
            fs.append((int(parts[1]), os.path.join(d, f)))
    fs.sort()
    return [p for _, p in fs]


def finish(pic, d):
    """A stylised panel picture with its edge: darker toward it, a thin light line inside the border."""
    shade = 0.80 + 0.20 * smooth(d, 0.0, 170.0)
    out = pic * shade[:, :, None]
    rim = cov(d - 7.0) * (1.0 - cov(d - 10.0))
    return np.clip(out + rim[:, :, None] * 0.16, 0.0, 1.0)


def jpeg_bytes(px, quality):
    tmp = os.path.join(OUT, "_frame.tmp.jpg")
    px8 = (np.clip(px, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)
    if px8.ndim == 2:
        px8 = px8[:, :, None]
    h, w, c = px8.shape
    spec = oiio.ImageSpec(w, h, c, oiio.UINT8)
    spec.attribute("Compression", "jpeg:%d" % quality)
    out = oiio.ImageOutput.create(tmp)
    if out is None or not out.open(tmp, spec):
        raise RuntimeError("cannot write " + tmp)
    out.write_image(px8)
    out.close()
    with open(tmp, "rb") as f:
        data = f.read()
    os.remove(tmp)
    return data


def make_panels():
    """The still sheet, and for every clip that moves: its box, mask and frames."""
    fields = panel_fields()
    xs, ys = grid(W, H)
    out = np.empty((H, W, 3), np.float32)
    out[:] = INK
    # a faint paper grain of diagonal hatching on the ink ground, seen in the gutters
    hatch = 0.5 + 0.5 * np.sin((xs + ys) * 0.35)
    out += (hatch * 0.012)[:, :, None]
    clips = []
    for pname, entries in PANELS:
        dq = fields[pname]
        inside = np.argwhere(dq > -1.0)
        y0, x0 = inside.min(axis=0)
        y1, x1 = inside.max(axis=0) + 1
        # (even sizes: the clips are stored at half scale)
        x1 -= (x1 - x0) % 2
        y1 -= (y1 - y0) % 2
        bw, bh = int(x1 - x0), int(y1 - y0)
        d = dq[y0:y1, x0:x1]
        fw, fh = int(bw * CLIP_SCALE), int(bh * CLIP_SCALE)
        d_small = resize(d[:, :, None], fw, fh)[:, :, 0]
        first = True
        for name, cx, cy, zoom, line, lift in entries:
            files = frame_files(name)
            still_png = os.path.join(SRC, name + ".png")
            need = (CLIP_FRAMES + CLIP_BLEND) * CLIP_MEAN
            sty = []
            src0 = None
            if len(files) >= need:
                rect = None
                for j in range(CLIP_FRAMES + CLIP_BLEND):
                    acc = None
                    for i in range(CLIP_MEAN):
                        img = read_rgb(files[j * CLIP_MEAN + i])
                        if rect is None:
                            rect = crop_rect(img.shape[1], img.shape[0], bw, bh, cx, cy, zoom)
                        rx, ry, rw, rh = rect
                        part = img[ry:ry + rh, rx:rx + rw]
                        acc = part.copy() if acc is None else acc + part
                    mean = acc / CLIP_MEAN
                    # (the still: the picture the loop starts from - its first frames come out of its end)
                    if j == CLIP_FRAMES:
                        src0 = mean
                    f = finish(stylise(resize(mean, fw, fh), line=line, lift=lift, scale=CLIP_SCALE), d_small / CLIP_SCALE)
                    sty.append((f * 255.0 + 0.5).astype(np.uint8))      # (bytes: 72 float pictures a clip is much memory)
                if first:
                    # (kept, so the still can be made again without the captured frames)
                    write_image(still_png, src0)
            elif first and os.path.isfile(still_png):
                src0 = read_rgb(still_png)
            else:
                print("no pictures for", name, "- left out")
                continue
            if first:
                pic = finish(stylise(resize(src0, bw, bh), line=line, lift=lift), d)
                a = cov(d)[:, :, None]
                out[y0:y1, x0:x1] = out[y0:y1, x0:x1] * (1.0 - a) + pic * a
            if sty:
                # the loop: its first frames come out of what followed its last
                n, k = CLIP_FRAMES, CLIP_BLEND

                def at(i):
                    i %= n
                    a_ = sty[i].astype(np.float32)
                    if i < k:
                        wgt = (i + 0.5) / k
                        a_ = sty[n + i].astype(np.float32) * (1.0 - wgt) + a_ * wgt
                    return a_ / 255.0

                # a little of each neighbour in time: the steps' borders and the ink do not boil
                frames = [jpeg_bytes(at(i) * 0.56 + (at(i - 1) + at(i + 1)) * 0.22, CLIP_QUALITY) for i in range(n)]
                clips.append({
                    "name": name, "box": (int(x0), int(y0), bw, bh), "fw": fw, "fh": fh,
                    "mask": jpeg_bytes(cov(d_small / CLIP_SCALE), 95),
                    "frames": frames,
                })
                print("clip", name, "in", pname, fw, "x", fh, sum(len(b) for b in frames) // 1024, "KB", flush=True)
            elif first:
                print("panel", pname, "has no frames for its first clip: it stays still")
                break       # (nothing takes turns in a panel whose first picture does not move)
            first = False
    # the whole sheet: a little darker toward the corners
    vx = (xs - W * 0.5) / (W * 0.5)
    vy = (ys - H * 0.5) / (H * 0.5)
    out *= (1.0 - 0.16 * smooth(vx * vx + vy * vy, 0.55, 1.9))[:, :, None]
    return np.clip(out, 0.0, 1.0), clips


def write_clips(path, clips):
    """splash_clips.bin - the layout is at read_clips() in src/engine/vk_engine/loader_early.cpp."""
    import struct
    with open(path, "wb") as f:
        f.write(b"VIBECLP1")
        f.write(struct.pack("<III", W, H, len(clips)))
        for c in clips:
            x, y, w, h = c["box"]
            f.write(struct.pack("<iiiiIIIfI", x, y, w, h, c["fw"], c["fh"], len(c["frames"]), float(CLIP_FPS), len(c["mask"])))
            f.write(struct.pack("<%dI" % len(c["frames"]), *[len(b) for b in c["frames"]]))
        for c in clips:
            f.write(c["mask"])
            for b in c["frames"]:
                f.write(b)
    print("wrote", path, len(clips), "clips", os.path.getsize(path) // 1024, "KB")


# ---------------------------------------------------------------- the wordmark
def make_logo():
    LW, LH = 1500, 600
    xs, ys = grid(LW, LH)
    cap = 360.0                 # letter height
    top = 96.0
    lean = 0.20                 # italic: x moves by lean x height above the baseline
    # upright letter coordinates: u to the right, v down from the cap line (0 .. cap)
    v = ys - top
    u = xs - 70.0 + lean * (v - cap)

    def box(x0, y0, x1, y1):
        return np.minimum(np.minimum(u - x0, x1 - u), np.minimum(v - y0, y1 - v))

    def poly(pts):
        return poly_d(u, v, pts)

    s = 96.0                    # stroke
    letters = []
    # V: a block cut to a point, with a wedge taken out of the top
    x = 0.0
    vw = 330.0
    outer = poly([(x, 0), (x + vw, 0), (x + vw * 0.5 + s * 0.42, cap), (x + vw * 0.5 - s * 0.42, cap)])
    notch = poly([(x + s * 1.02, -40), (x + vw - s * 1.02, -40), (x + vw * 0.5, cap - s * 1.55)])
    letters.append(np.minimum(outer, -notch))
    # I: a rocket - a body with a pointed nose, two fins at the foot
    x += vw + 40.0
    iw = 104.0
    body = poly([(x, 86), (x + iw * 0.5, -34), (x + iw, 86), (x + iw, cap), (x, cap)])
    fin_l = poly([(x - 30, cap), (x + 6, cap - 84), (x + 6, cap)])
    fin_r = poly([(x + iw + 30, cap), (x + iw - 6, cap), (x + iw - 6, cap - 84)])
    port = (np.hypot(u - (x + iw * 0.5), v - 150.0) - 19.0)       # a round window (negative inside)
    letters.append(np.minimum(np.maximum(np.maximum(body, fin_l), fin_r), port))
    # B: a stem and two bowls with cut corners, the lower one wider
    x += iw + 30.0 + 44.0
    ch = 44.0

    def bowl(x0, y0, x1, y1, ch=44.0):
        return poly([(x0, y0), (x1 - ch, y0), (x1, y0 + ch), (x1, y1 - ch), (x1 - ch, y1), (x0, y1)])

    mid = cap * 0.47
    b_out = np.maximum(bowl(x, 0, x + 250, mid + s * 0.5), bowl(x, mid - s * 0.5, x + 276, cap))
    hole_t = bowl(x + s, s * 0.80, x + 250 - s * 0.86, mid - s * 0.36, 16.0)
    hole_b = bowl(x + s, mid + s * 0.36, x + 276 - s * 0.86, cap - s * 0.80, 16.0)
    letters.append(np.minimum(np.minimum(b_out, -hole_t), -hole_b))
    # E: a stem and three arms, the middle one short, the ends cut on the slant
    x += 276.0 + 40.0
    ew = 250.0
    arm_t = poly([(x, 0), (x + ew, 0), (x + ew - 26, s * 0.86), (x, s * 0.86)])
    arm_m = poly([(x, mid - s * 0.40), (x + ew * 0.74, mid - s * 0.40), (x + ew * 0.74 - 22, mid + s * 0.40), (x, mid + s * 0.40)])
    arm_b = poly([(x, cap - s * 0.86), (x + ew + 14, cap - s * 0.86), (x + ew - 12, cap), (x, cap)])
    stem = box(x, 0, x + s, cap)
    letters.append(np.maximum(np.maximum(stem, arm_t), np.maximum(arm_m, arm_b)))

    d = letters[0]
    for l in letters[1:]:
        d = np.maximum(d, l)
    # the underline: a long slanted bar under the word
    bar = poly([(-6, cap + 44), (x + ew + 30, cap + 44), (x + ew + 8, cap + 78), (-28, cap + 78)])
    d_all = np.maximum(d, bar)

    rgb = np.zeros((LH, LW, 3), np.float32)
    alpha = np.zeros((LH, LW), np.float32)

    def over(colour, a):
        nonlocal rgb, alpha
        a = np.clip(a, 0.0, 1.0)
        colour = np.asarray(colour, np.float32)
        if colour.ndim == 1:
            colour = colour[None, None, :]
        new_a = a + alpha * (1.0 - a)
        rgb = np.where(new_a[:, :, None] > 1e-5,
                       (colour * a[:, :, None] + rgb * (alpha * (1.0 - a))[:, :, None]) / np.maximum(new_a, 1e-5)[:, :, None], rgb)
        alpha = new_a

    def shifted(a, dx, dy):
        out = np.zeros_like(a)
        out[dy:, dx:] = a[:a.shape[0] - dy, :a.shape[1] - dx]
        return out

    out_w = 15.0                # ink outline
    solid = cov(d_all + out_w)
    # the block shadow: the outlined shape pushed down to the right, step by step
    depth = 30
    sh = np.zeros_like(solid)
    for i in range(2, depth + 1, 2):
        sh = np.maximum(sh, shifted(solid, i, i))
    sh_edge = shifted(cov(d_all + out_w + 7.0), depth, depth)
    over(INK, np.maximum(sh_edge, grow(sh, 3)))
    over(np.array([0.05, 0.42, 0.47], np.float32), sh)
    over(INK, solid)
    # the faces: a warm fall from pale yellow to orange in three flat bands, a light band across
    t = np.clip(v / cap, 0.0, 1.0)
    band = np.floor(t * 3.0 + 0.15 * np.sin(u * 0.012)) / 2.0
    band = np.clip(band, 0.0, 1.0)[:, :, None]
    c_top = np.array([1.00, 0.90, 0.52], np.float32)
    c_bot = np.array([0.98, 0.47, 0.12], np.float32)
    face = c_top * (1.0 - band) + c_bot * band
    gl = smooth(1.0 - np.abs((u * 0.5 + v) - 300.0) / 60.0, 0.0, 1.0)[:, :, None]
    face = np.clip(face + gl * 0.10, 0.0, 1.0)
    over(face, cov(d))
    # a thin ink line just inside the faces' edge (the comic "double line")
    inner = cov(d - 9.0) * (1.0 - cov(d - 13.0))
    over(INK, inner * 0.55)
    # the underline: teal
    over(np.array([0.10, 0.74, 0.76], np.float32), cov(bar))
    return np.dstack([rgb, alpha]).astype(np.float32)


def composite(panels, logo, x, y, w):
    lh, lw = logo.shape[:2]
    h = int(round(w * lh / lw))
    lg = resize(logo, w, h)
    out = panels.copy()
    a = lg[:, :, 3:4]
    out[y:y + h, x:x + w] = out[y:y + h, x:x + w] * (1.0 - a) + lg[:, :, :3] * a
    return out


def main():
    os.makedirs(OUT, exist_ok=True)
    panels, clips = make_panels()
    write_image(os.path.join(OUT, "splash_panels.jpg"), panels, quality=90)
    clips_path = os.path.join(OUT, "splash_clips.bin")
    if clips:
        write_clips(clips_path, clips)
    else:
        print("no captured frames: the panels stay still;", clips_path, "is left as it is")
    logo = make_logo()
    write_image(os.path.join(OUT, "splash_logo.png"), logo)
    # the preview: as the loader lays it out on a 16:9 screen
    prev = composite(panels, logo, 96, H - 150 - int(round(900 * logo.shape[0] / logo.shape[1])), 900)
    prev[H - 96:H - 84, 96:W - 96] = 0.16
    prev[H - 96:H - 84, 96:96 + 1500] = np.array([1.0, 0.62, 0.20], np.float32)
    write_image(PREVIEW, prev, quality=85)
    if os.environ.get("VIBE_SPLASH_SHOT"):
        write_image(os.environ["VIBE_SPLASH_SHOT"], prev, quality=92)


if __name__ == "__main__":
    try:
        main()
    except SystemExit:
        raise
    except Exception:
        import traceback
        traceback.print_exc()
        sys.exit(1)
