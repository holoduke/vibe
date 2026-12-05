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
import pickle
import sys
import numpy as np
import OpenImageIO as oiio

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
# (VIBE_SPLASH_SRC, VIBE_SPLASH_OUT: other folders, for a trial)
SRC = os.environ.get("VIBE_SPLASH_SRC") or os.path.join(HERE, "src")
OUT = os.environ.get("VIBE_SPLASH_OUT") or os.path.join(ROOT, "assets", "loader")
PREVIEW = os.path.join(os.environ.get("VIBE_SPLASH_OUT") or HERE, "preview.jpg")
CLIPS_DIR = os.environ.get("VIBE_SPLASH_CLIPS") or os.path.join(ROOT, "build", "trshot", "splashclip")
CLIP_QUALITY = 82
PLACES = {}         # a place's name -> its number in the file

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


def stylise(img, levels=5, line=1.0, lift=0.0, scale=1.0, sat=1.6):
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
    col = g + (col - g) * sat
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


# ---------------------------------------------------------------- the panels and the clips
M_OUT = 30.0        # outer margin
GUT = 13.0          # half the gutter between two panels
# A clip is the whole picture of the game, drawn over: any panel can play any clip (the loader
# cuts it to the panel's shape round the clip's centre of interest), so all are one size.
CLIP_W, CLIP_H = 1120, 630
CLIP_FPS = 10       # stored pictures a second (the loader blends between them)
CLIP_FRAMES = 40    # a loop: 4 s
CLIP_BLEND = 8      # pictures over which the loop's end runs into its start
CLIP_MEAN = 6       # captured frames (60 a second) averaged into one stored picture
CLIP_NEIGHBOUR = 0.08   # the share of each neighbour in time in a stored picture (the ink does not boil)
CLIP_STYLE = 0.75   # the line and step widths, against the still's
MASK_SCALE = 0.5    # the panels' shapes in the file, against the still's pixels


def C(name, place, cx=0.5, cy=0.5, line=1.0, lift=0.02, sat=1.6):
    # (sat: how much the colours are pushed - by night 1.6 turns the dark sky's noise red and blue)
    return (name, place, cx, cy, line, lift, sat)


# The clips: (name, place, centre of interest x, y, ink, lift). name: a folder of captured frames
# (tools/splash/capture.sh). place: the loader never shows one place in two panels at once.
# cx, cy: where a cut narrower than the picture keeps to (0 left / top .. 1 right / bottom).
CLIPS = [
    C("pad", "pad", 0.52, 0.35), C("fly", "pad", 0.48, 0.5), C("drone", "pad", 0.45, 0.5),
    C("walkback", "pad", 0.45, 0.6), C("walkfront", "pad", 0.75, 0.5),
    C("talk", "office", 0.5, 0.6),
    C("forest", "forest", 0.9, 0.35, lift=0.03),
    C("river", "river", 0.6, 0.5, 1.05, 0.0),
    C("road", "station", 0.5, 0.5, lift=0.03), C("night", "station", 0.5, 0.6, lift=0.06, sat=1.0),
    C("junction", "station", 0.4, 0.5), C("eat", "station", 0.6, 0.6),
    C("bar", "diner", 0.5, 0.4), C("till", "mart"), C("aisle", "mart"),
    C("drive", "highway", 0.55, 0.5), C("cartrack", "highway"), C("ambulance", "highway", lift=0.05), C("bus", "highway"),
    C("rainnight", "highway", 0.5, 0.6, lift=0.06, sat=1.0),
    C("busstop", "busstop"),
    C("plane", "air", 0.5, 0.75), C("jet", "air", 0.5, 0.6), C("takeoff", "air", 0.5, 0.55),
    C("gate", "airbase", 0.6, 0.5, lift=0.05),
    C("castle", "castle", 0.5, 0.6), C("castle2", "castle", 0.5, 0.8),
    C("race", "track", 0.45, 0.6), C("race2", "track", 0.45, 0.6),
    C("hill", "hilltrack", 0.45, 0.65),
]
# (captured before and left out - their lines are still in capture.sh: desk, tech, floor, fall, people, topdown, sideseat,
#  bonnet, wheel, nightcar, cockpit, gate2, hangar, hospital, hospital2, street, tipper, shark, soldier, tyres)

# The still: which clip's opening picture each panel shows, and its cut (x, y, zoom).
STILL = [
    ("hero", "pad", 0.40, 0.30, 1.25, 1.00, 0.02),
    ("p1", "forest", 0.90, 0.30, 1.15, 1.00, 0.03),
    ("p2", "river", 0.60, 0.50, 1.10, 1.05, 0.00),
    ("p3", "road", 0.50, 0.45, 1.00, 1.00, 0.03),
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
    d = os.path.join(CLIPS_DIR, name)
    if not os.path.isdir(d):
        return []
    fs = []
    for f in os.listdir(d):
        parts = f.split(".")
        if len(parts) == 3 and parts[0] == "f" and parts[2] == "ppm" and parts[1].isdigit():
            fs.append((int(parts[1]), os.path.join(d, f)))
    fs.sort()
    return [p for _, p in fs]


def edge_shade(d):
    """A panel toward its edge: darker, and a thin light line just inside the border (x 1 = as it is)."""
    rim = cov(d - 7.0) * (1.0 - cov(d - 10.0))
    return 0.80 + 0.20 * smooth(d, 0.0, 170.0), rim * 0.16


def sheet_shade(xs, ys):
    """The whole sheet: a little darker toward the corners."""
    vx = (xs - W * 0.5) / (W * 0.5)
    vy = (ys - H * 0.5) / (H * 0.5)
    return 1.0 - 0.16 * smooth(vx * vx + vy * vy, 0.55, 1.9)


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


def make_clip(entry):
    """One clip: its stored pictures (JPEG), a small one to look at, the raw picture it opens with."""
    name, place, cx, cy, line, lift, sat = entry
    files = frame_files(name)
    need = (CLIP_FRAMES + CLIP_BLEND) * CLIP_MEAN
    # (a clip that was made before with the same settings is taken as it is: its captured
    #  frames need not be there any more)
    key = repr((name, line, lift, CLIP_W, CLIP_H, CLIP_FPS, CLIP_FRAMES, CLIP_BLEND, CLIP_MEAN, CLIP_QUALITY, CLIP_NEIGHBOUR, CLIP_STYLE) + ((sat,) if sat != 1.6 else ()))
    cache = os.path.join(CLIPS_DIR, name + ".clip")
    if os.path.isfile(cache):
        with open(cache, "rb") as f:
            made = pickle.load(f)
        if made.get("key") == key:
            return made
    if len(files) < need:
        return None
    sty = []
    still = None
    for j in range(CLIP_FRAMES + CLIP_BLEND):
        acc = None
        for i in range(CLIP_MEAN):
            img = read_rgb(files[j * CLIP_MEAN + i])
            acc = img if acc is None else acc + img
        mean = acc / CLIP_MEAN
        # (the still's picture: the one the loop starts from - its first pictures come out of its end)
        if j == CLIP_FRAMES:
            still = (np.clip(mean, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)
        f = stylise(resize(mean, CLIP_W, CLIP_H), line=line, lift=lift, scale=CLIP_STYLE, sat=sat)
        sty.append((f * 255.0 + 0.5).astype(np.uint8))      # (bytes: 48 float pictures a clip is much memory)
    n, k = CLIP_FRAMES, CLIP_BLEND

    def at(i):
        i %= n
        a_ = sty[i].astype(np.float32)
        if i < k:
            wgt = (i + 0.5) / k
            a_ = sty[n + i].astype(np.float32) * (1.0 - wgt) + a_ * wgt
        return a_ / 255.0

    w_n = CLIP_NEIGHBOUR
    made = {
        "key": key,
        "frames": [jpeg_bytes(at(i) * (1.0 - 2.0 * w_n) + (at(i - 1) + at(i + 1)) * w_n, CLIP_QUALITY) for i in range(n)],
        "thumb": sty[n // 2][::3, ::3].copy(),
        "still": still,
    }
    with open(cache, "wb") as f:
        pickle.dump(made, f)
    return made


def make_panels():
    """The still sheet; the panels (box, shape, shade) and the clips for the file."""
    fields = panel_fields()
    xs, ys = grid(W, H)
    out = np.empty((H, W, 3), np.float32)
    out[:] = INK
    # a faint paper grain of diagonal hatching on the ink ground, seen in the gutters
    hatch = 0.5 + 0.5 * np.sin((xs + ys) * 0.35)
    out += (hatch * 0.012)[:, :, None]
    vig = sheet_shade(xs, ys)
    clips = []
    missing = []
    for entry in CLIPS:
        made = make_clip(entry)
        if made is None:
            print("no frames for", entry[0], "- left out", flush=True)
            missing.append(entry[0])
            continue
        name, place, cx, cy = entry[:4]
        clips.append({"name": name, "place": PLACES.setdefault(place, len(PLACES) + 1), "cx": cx, "cy": cy,
                      "frames": made["frames"], "thumb": made["thumb"], "still": made["still"]})
        print("clip", len(clips), name, "(" + place + ")", sum(len(b) for b in made["frames"]) // 1024, "KB", flush=True)
    by_name = {c["name"]: c for c in clips}
    panels = []
    for pname, name, cx, cy, zoom, line, lift in STILL:
        dq = fields[pname]
        inside = np.argwhere(dq > -1.0)
        y0, x0 = inside.min(axis=0)
        y1, x1 = inside.max(axis=0) + 1
        x1 -= (x1 - x0) % 2
        y1 -= (y1 - y0) % 2
        bw, bh = int(x1 - x0), int(y1 - y0)
        d = dq[y0:y1, x0:x1]
        still_png = os.path.join(SRC, name + ".png")
        if name in by_name:
            src = by_name[name]["still"].astype(np.float32) / 255.0
            write_image(still_png, src)       # (kept, so the still can be made again without the clips)
        elif os.path.isfile(still_png):
            src = read_rgb(still_png)
        else:
            raise SystemExit("no picture for the still's panel: " + name)
        rx, ry, rw, rh = crop_rect(src.shape[1], src.shape[0], bw, bh, cx, cy, zoom)
        shade, rim = edge_shade(d)
        pic = stylise(resize(src[ry:ry + rh, rx:rx + rw], bw, bh), line=line, lift=lift)
        pic = np.clip(pic * shade[:, :, None] + rim[:, :, None], 0.0, 1.0)
        a = cov(d)[:, :, None]
        out[y0:y1, x0:x1] = out[y0:y1, x0:x1] * (1.0 - a) + pic * a
        # for the file: the shape, and what the loader does to a clip's pixel there - x shade
        # (the edge's and the sheet's dark; 200 = as it is), + the light line
        mw, mh = int(bw * MASK_SCALE), int(bh * MASK_SCALE)
        small = lambda v: resize(v[:, :, None], mw, mh)[:, :, 0]
        panels.append({
            "box": (int(x0), int(y0), bw, bh), "mw": mw, "mh": mh, "first": name,
            "mask": jpeg_bytes(small(cov(d)), 95),
            "shade": jpeg_bytes(small((shade + rim) * vig[y0:y1, x0:x1]) * (200.0 / 255.0), 92),
        })
    out *= vig[:, :, None]
    return np.clip(out, 0.0, 1.0), panels, clips, missing


def write_clips(path, panels, clips):
    """splash_clips.bin - the layout is at read_clips() in src/engine/vk_engine/loader_early.cpp."""
    import struct
    with open(path, "wb") as f:
        f.write(b"VIBECLP4")
        f.write(struct.pack("<IIII", W, H, len(panels), len(clips)))
        for p in panels:
            x, y, w, h = p["box"]
            # (first: the clip the panel opens with - the still shows its opening picture there)
            first = next((i for i, c in enumerate(clips) if c["name"] == p["first"]), -1)
            f.write(struct.pack("<iiiiIIIIi", x, y, w, h, p["mw"], p["mh"], len(p["mask"]), len(p["shade"]), first))
        for c in clips:
            f.write(c["name"].encode("ascii")[:15].ljust(16, b"\0"))
            f.write(struct.pack("<IIIfIff", CLIP_W, CLIP_H, len(c["frames"]), float(CLIP_FPS), c["place"], c["cx"], c["cy"]))
            f.write(struct.pack("<%dI" % len(c["frames"]), *[len(b) for b in c["frames"]]))
        for p in panels:
            f.write(p["mask"])
            f.write(p["shade"])
        for c in clips:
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
    panels, shapes, clips, missing = make_panels()
    write_image(os.path.join(OUT, "splash_panels.jpg"), panels, quality=90)
    clips_path = os.path.join(OUT, "splash_clips.bin")
    # (a pack with clips left out is written only when asked: the clips of an earlier capture whose frames and
    #  made clip, build/trshot/splashclip/<name>.clip, are gone would silently drop out of the file - VIBE_SPLASH_PARTIAL=1)
    if clips and missing and os.path.isfile(clips_path) and not os.environ.get("VIBE_SPLASH_PARTIAL"):
        print("NOT writing", clips_path, "- no frames for", ", ".join(missing), "(VIBE_SPLASH_PARTIAL=1 writes it without them)")
    elif clips:
        write_clips(clips_path, shapes, clips)
        # (every clip's middle picture on one sheet, in the file's order: to look them over)
        tw, th, cols = 384, 216, 6
        sheet = np.zeros((((len(clips) + cols - 1) // cols) * th, cols * tw, 3), np.float32)
        for i, c in enumerate(clips):
            t = cover(c["thumb"].astype(np.float32) / 255.0, tw - 8, th - 8)
            sheet[(i // cols) * th + 4:(i // cols) * th + th - 4, (i % cols) * tw + 4:(i % cols) * tw + tw - 4] = t
        write_image(os.path.join(CLIPS_DIR, "sheet.jpg"), sheet, quality=85)
        print("sheet:", " ".join(c["name"] for c in clips))
    else:
        print("no captured frames: the panels stay still;", clips_path, "is left as it is")
    logo = make_logo()
    # The title in use (wordmark + chapter line) is a made picture, tools/splash/src/title.png, scaled to
    # 1792 x 768 into assets/loader/splash_logo.png by hand: while it is there this script leaves the
    # logo file alone (the drawn wordmark below is then only for the preview).
    if not os.path.exists(os.path.join(os.path.dirname(os.path.abspath(__file__)), "src", "title.png")):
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
