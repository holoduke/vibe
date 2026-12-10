"""A cooked MetaHuman as the files have it, at rest, without the game: a picture sheet (2026-12-10, agent "kit").

    blender -b --python tools/character/qchar_sheet.py -- <cooked dir> <who>[@<outfit>] <out.png> [--lod=N] [--tiles=<dir>]

Body (of the outfit), head and hair (the outfit's own hair file when its .outfits line says "hat 1") in flat colours by
part: skin, the tinted garments in the outfit's first "tint" colours, hair in the rig's hair colour, the kit tile's plain
patches (steel, dark) as they are. Five views: whole from the front and the side, the head from the front, the side and
three quarters behind. For what the cook adds on a body - a hat, shoulder boards - and for hair cut under a hat; cloth
itself is judged on garments/pose_sheet.py.
"""
import bpy, sys, os, math, json, struct
import numpy as np

argv = sys.argv[sys.argv.index("--") + 1:]
flags = {a.split("=", 1)[0]: (a.split("=", 1)[1] if "=" in a else "1") for a in argv if a.startswith("--")}
pos = [a for a in argv if not a.startswith("--")]
D, WO, OUT = pos[0], pos[1], pos[2]
WHO, OUTFIT = (WO.split("@") + [None])[:2]
LOD = int(flags.get("--lod", 0))
VT = np.dtype([("p", "<3f4"), ("n", "<3f4"), ("uv", "<2f4"), ("b", "4u1"), ("w", "4u1")])


def read(path):
    d = open(path, "rb").read()
    _, nb, nv, ni = struct.unpack_from("<4sIII", d, 0)
    o = 16 + nb * 60
    return np.frombuffer(d, VT, nv, o), np.frombuffer(d, "<u4", ni, o + nv * 40).reshape(-1, 3)


def lines(path):
    return [l.split("#")[0].split() for l in open(path)] if os.path.exists(path) else []


tint = {"top": (0.4, 0.4, 0.42), "bottom": (0.2, 0.2, 0.25), "third": (0.5, 0.5, 0.5)}
hair_rgb, hat = (0.1, 0.07, 0.05), False
for w in lines(os.path.join(D, f"mh_{WHO}.rig")):
    if w[:1] == ["tint"] and not OUTFIT:
        tint[w[1]] = tuple(float(x) for x in w[2:5])
    if w[:1] == ["hair"]:
        hair_rgb = tuple(float(x) for x in w[1:4])
cur = None
for w in lines(os.path.join(D, f"mh_{WHO}.outfits")):
    if w[:1] == ["outfit"]:
        cur = w[1]
        if cur == OUTFIT:
            hat = "hat" in w[3:]
    elif w[:1] == ["tint"] and cur == OUTFIT:
        tint[w[1]] = tuple(float(x) for x in w[2:5])
kit = None
tp = os.path.join(flags.get("--tiles", ""), "wardrobe.json")
if os.path.exists(tp):
    for k, c in json.load(open(tp))["cells"].items():
        if k.startswith("kit"):
            kit = c
sfx = f"_lod{LOD}"
files = [os.path.join(D, f"mh_{WHO}_body{'_' + OUTFIT if OUTFIT else ''}{sfx}.qchar"), os.path.join(D, f"mh_{WHO}_head{sfx}.qchar"),
         os.path.join(D, f"mh_{WHO}_hair{'_' + OUTFIT if hat else ''}{sfx}.qchar")]
srgb = lambda c: tuple(max(x, 0.0) ** (1 / 2.2) for x in c[:3]) + (1.0,)
bpy.ops.wm.read_factory_settings(use_empty=True)
sc = bpy.context.scene
allp = []
for fp in files:
    if not os.path.exists(fp):
        print("[sheet] no", os.path.basename(fp)); continue
    v, tri = read(fp)
    P = np.stack([v["p"][:, 0], -v["p"][:, 2], v["p"][:, 1]], 1)
    me = bpy.data.meshes.new("m"); me.from_pydata(P.tolist(), [], tri.tolist())
    col = me.color_attributes.new("c", "BYTE_COLOR", "POINT")
    reg = np.floor(v["uv"][:, 0] / 4).astype(int) - 16
    fu, fv = (v["uv"][:, 0] - 4 * (reg + 16)) * 8192.0, v["uv"][:, 1] * 8192.0
    for i in range(len(P)):
        r = reg[i]
        c = (0.55, 0.38, 0.30) if r in (0, 1) else tint["top"] if r == 2 else tint["bottom"] if r == 3 else hair_rgb if r in (4, 5, 8, 9) else \
            (0.8, 0.8, 0.8) if r in (6, 7) else tint["third"] if r == 12 else (0.05, 0.05, 0.05) if r == 11 else (0.25, 0.27, 0.2)
        if r == 10 and kit and kit[0] <= fu[i] < kit[0] + kit[2] and kit[1] <= fv[i] < kit[1] + kit[3]:
            lu, lv = (fu[i] - kit[0]) / kit[2], (fv[i] - kit[1]) / kit[3]
            c = (0.55, 0.55, 0.55) if (0.25 <= lu < 0.3125 and 0.75 <= lv < 0.8125) else (0.006, 0.006, 0.006) if (lv >= 0.75 and lu >= 0.3125) else c
        col.data[i].color = srgb(c)
    o = bpy.data.objects.new("m", me); sc.collection.objects.link(o)
    allp.append(P)
    print(f"[sheet] {os.path.basename(fp)}: {len(tri)} triangles")
P = np.concatenate(allp)
sc.render.engine = "BLENDER_WORKBENCH"; sc.display.shading.light = "STUDIO"; sc.display.shading.color_type = "VERTEX"
sc.display.shading.show_backface_culling = False
sc.world = bpy.data.worlds.new("w"); sc.world.color = (0.30, 0.32, 0.35)
cam = bpy.data.objects.new("c", bpy.data.cameras.new("c")); sc.collection.objects.link(cam); sc.camera = cam
cam.data.type = "ORTHO"
lo, hi = P.min(0), P.max(0)
head_c = np.array([0.0, 0.5 * (lo[1] + hi[1]), hi[2] - 0.14])
body_c = 0.5 * (lo + hi)
W, H = 420, 640
shots = []
for c, scale, ang, elev in ((body_c, (hi[2] - lo[2]) * 1.05, 0, 0), (body_c, (hi[2] - lo[2]) * 1.05, 90, 0), (head_c, 0.52, 0, 0), (head_c, 0.52, 90, 0),
                            (head_c, 0.52, 215, 15), (head_c + np.array([0.0, 0.0, -0.22]), 0.62, 35, 35)):
    a, e = math.radians(ang), math.radians(elev)
    cam.data.ortho_scale = float(scale) * W / H if scale < 1.0 else float(scale)
    if scale < 1.0:
        cam.data.ortho_scale = float(scale)
    cam.location = (c[0] + math.sin(a) * math.cos(e) * 4.0, c[1] - math.cos(a) * math.cos(e) * 4.0, c[2] + math.sin(e) * 4.0)
    cam.rotation_euler = (math.radians(90.0) - e, 0.0, a)
    sc.render.resolution_x, sc.render.resolution_y = W, H
    sc.render.filepath = OUT[:-4] + f"_{len(shots)}.png"
    bpy.ops.render.render(write_still=True)
    im = bpy.data.images.load(sc.render.filepath)
    px = np.empty(W * H * 4, np.float32); im.pixels.foreach_get(px)
    shots.append(px.reshape(H, W, 4)); os.remove(sc.render.filepath); bpy.data.images.remove(im)
img = bpy.data.images.new("sheet", W * len(shots), H)
img.pixels.foreach_set(np.concatenate(shots, 1).ravel())
img.filepath_raw = OUT; img.file_format = "PNG"; img.save()
print("[sheet]", OUT)
