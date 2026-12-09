"""Made garments in a few poses, without the game: a picture sheet and the numbers (does cloth go through the body or the
garment under it, which triangles stretch).

    blender -b --python tools/character/garments/pose_sheet.py -- <raw dir> <made dir> <out.png> <garment>[:<print>[:r,g,b]] ...
                                                                  [--close collar|placket|ties,...] [--lod N]
      garments   innermost first (<made dir>/<garment>_<name>.blend, its tile <garment>[.<print>]_c.png; r,g,b: the person's
                 colour for a tinted tile, linear)
      --close    close-ups after the poses: collar (the neck from the front, the side and behind, the chest), armpit (the left
                 one with the arms up, from the front and from behind, and with the arms hanging), placket (the chest),
                 ties (the waist from behind)
      --lod      the garment level looked at (1, 2 or 3; default 1 = the game's nearest)

The sheet's columns: as made (front, side, back), arms hanging (front), arms up (front), sitting (three-quarter), bowing
(side), then the close-ups. The body is the person's whole body (mh_body.py) on the export's own skeleton; a garment follows
by the weights sew.py gave it - plain linear skinning, as the game's. Printed per pose and garment: vertices inside the
body (deeper than 2 mm) and the deepest, vertices inside the garment worn under it, and how many triangles have an edge
1.5 x its length as made (where: the height of the worst).
"""
import bpy, bmesh, sys, os, math
import numpy as np
from mathutils import Vector, Matrix
from mathutils.bvhtree import BVHTree

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import mh_body
from sew import png_write

argv = sys.argv[sys.argv.index("--") + 1:]
opt, pos, i = {}, [], 0
while i < len(argv):
    if argv[i] in ("--close", "--lod"):
        opt[argv[i]] = argv[i + 1]; i += 2; continue
    pos.append(argv[i]); i += 1
raw, made, out = pos[0].rstrip("/\\"), pos[1], pos[2]
who = os.path.basename(raw)
LOD = int(opt.get("--lod", 1))

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
bpy.ops.import_scene.fbx(filepath=f"{raw}/fbx/build/{who}/{who}/Body/SKM_{who}_BodyMesh.fbx", use_anim=False)
arm = next(o for o in bpy.data.objects if o.type == "ARMATURE")
fbx0 = next(o for o in bpy.data.objects if o.type == "MESH" and "LOD0" in o.name)
d = mh_body.dump(raw, 0)
Mx, worst = mh_body.align(d, fbx0)
for o in [o for o in bpy.data.objects if o.type == "MESH"]:
    bpy.data.objects.remove(o)
body = mh_body.build("body", d, Mx)
bones = {b.name for b in arm.data.bones}


def bind(o):
    m = o.modifiers.new("arm", "ARMATURE"); m.object = arm


# the head: the face file's coarsest level; what is weighted to the face's own joints goes with the head joint
bpy.ops.import_scene.fbx(filepath=f"{raw}/fbx/build/{who}/{who}/Face/SKM_{who}_FaceMesh.fbx", use_anim=False)
hm = [o for o in bpy.data.objects if o.type == "MESH" and o is not body]
lodn = max(int(o.name.rsplit("_LOD", 1)[1][:1]) if "_LOD" in o.name else 0 for o in hm)
head = next(o for o in hm if (int(o.name.rsplit("_LOD", 1)[1][:1]) if "_LOD" in o.name else 0) == lodn)
mw = head.matrix_world.copy(); head.parent = None
for m in list(head.modifiers):
    head.modifiers.remove(m)
head.data.transform(mw); head.matrix_world.identity()
hg = head.vertex_groups.get("head") or head.vertex_groups.new(name="head")
names = {g.index: g.name for g in head.vertex_groups}
for v in head.data.vertices:
    extra = sum(g.weight for g in v.groups if names[g.group] not in bones)
    if extra > 0.0:
        hg.add([v.index], extra + sum(g.weight for g in v.groups if g.group == hg.index), "REPLACE")
for o in [o for o in bpy.data.objects if o.type in ("MESH", "ARMATURE") and o not in (body, head, arm)]:
    bpy.data.objects.remove(o)
skin = bpy.data.materials.new("skin"); skin.diffuse_color = (0.62, 0.45, 0.36, 1.0)
for o in (body, head):
    o.data.materials.clear(); o.data.materials.append(skin); bind(o)

garments = []
for spec in pos[3:]:
    part = spec.split(":")
    g, pr = part[0], (part[1] if len(part) > 1 else "")
    tint = [float(x) for x in part[2].split(",")] if len(part) > 2 else [0.55, 0.55, 0.52]
    with bpy.data.libraries.load(os.path.join(made, f"{g}_{who}.blend")) as (src, dst):
        dst.objects = [n for n in src.objects if n.endswith(f"_LOD{LOD}")]
    o = dst.objects[0]
    scene.collection.objects.link(o); bind(o)
    tile = os.path.join(made, g + ("." + pr if pr else "") + "_c.png")
    im = bpy.data.images.load(tile)
    px = np.empty(im.size[0] * im.size[1] * 4, np.float32); im.pixels.foreach_get(px)
    px = px.reshape(-1, 4)
    lin = np.where(px[:, :3] <= 0.04045, px[:, :3] / 12.92, ((px[:, :3] + 0.055) / 1.055) ** 2.4)
    a = px[:, 3:4]
    lin = (1.0 - a) * lin + a * np.clip(lin * 2.0 * np.array(tint, np.float32), 0.0, 1.0)      # (the game's: mix(own, shade x 2 x colour, a))
    px[:, :3] = np.where(lin <= 0.0031308, lin * 12.92, 1.055 * np.power(lin, 1.0 / 2.4) - 0.055); px[:, 3] = 1.0
    im2 = bpy.data.images.new(g + "_tinted", im.size[0], im.size[1]); im2.pixels.foreach_set(px.ravel())
    mat = o.data.materials[0]; mat.use_nodes = True
    tex = mat.node_tree.nodes.new("ShaderNodeTexImage"); tex.image = im2
    mat.node_tree.nodes.active = tex
    garments.append(o)

J = {b.name: arm.matrix_world @ b.head_local for b in arm.data.bones}


def turn(name, axis, deg):
    """The bone (and what hangs from it) turned about a world axis through its own joint."""
    pb = arm.pose.bones[name]
    M = arm.matrix_world @ pb.matrix
    p = M.translation.copy()
    Mn = Matrix.Translation(p) @ Matrix.Rotation(math.radians(deg), 4, axis) @ Matrix.Translation(-p) @ M
    pb.matrix = arm.matrix_world.inverted() @ Mn
    bpy.context.view_layer.update()


def arms(to_deg):
    """Both arms to that angle from hanging straight down (the body is made with them about 45 degrees out)."""
    for s, sg in (("l", 1.0), ("r", -1.0)):
        a, b = J[f"upperarm_{s}"], J[f"lowerarm_{s}"]
        now = math.degrees(math.atan2(abs(b.x - a.x), a.z - b.z))
        turn(f"upperarm_{s}", "Y", -sg * (to_deg - now))


def pose(kind):
    for pb in arm.pose.bones:
        pb.matrix_basis.identity()
    bpy.context.view_layer.update()
    if kind == "hang":
        arms(10.0)
    elif kind == "up":
        arms(150.0)
    elif kind == "sit":
        arms(12.0)
        for s in ("l", "r"):
            turn(f"thigh_{s}", "X", 85.0)
            turn(f"calf_{s}", "X", -85.0)
    elif kind == "bow":
        arms(15.0)
        for n in ("spine_01", "spine_02", "spine_03", "spine_04", "spine_05"):
            if n in arm.pose.bones:
                turn(n, "X", 11.0)
        turn("neck_01", "X", 12.0)
    bpy.context.view_layer.update()


def world_mesh(o):
    dg = bpy.context.evaluated_depsgraph_get()
    ev = o.evaluated_get(dg); me = ev.to_mesh()
    V = np.array([tuple(o.matrix_world @ v.co) for v in me.vertices])
    T = []
    for p in me.polygons:
        vs = list(p.vertices)
        T += [[vs[0], vs[k], vs[k + 1]] for k in range(1, len(vs) - 1)]
    ev.to_mesh_clear()
    return V, T


REST = {o.name: world_mesh(o) for o in garments}


def check(kind):
    bv, bt = world_mesh(body)
    btree = BVHTree.FromPolygons([Vector(p) for p in bv], bt)
    under = None
    for o in garments:
        V, T = world_mesh(o)
        ins, deep = 0, 0.0
        for p in V:
            loc, nrm, _, dist = btree.find_nearest(Vector(p), 0.05)
            if loc is not None:
                sd = (Vector(p) - loc).dot(nrm)
                if sd < -0.002:
                    ins += 1; deep = min(deep, sd)
        inu = 0
        if under is not None:
            for p in V:
                loc, nrm, _, dist = under.find_nearest(Vector(p), 0.03)
                if loc is not None and (Vector(p) - loc).dot(nrm) < -0.002:
                    inu += 1
        R, _ = REST[o.name]
        Ta = np.array(T)
        worst, zw, n15 = 1.0, 0.0, 0
        if len(R) == len(V):
            st = np.zeros(len(Ta))
            for a_, b_ in ((0, 1), (1, 2), (2, 0)):
                e0 = np.linalg.norm(R[Ta[:, a_]] - R[Ta[:, b_]], axis=1); e1 = np.linalg.norm(V[Ta[:, a_]] - V[Ta[:, b_]], axis=1)
                st = np.maximum(st, e1 / np.maximum(e0, 1e-6))
            n15 = int((st > 1.5).sum()); k = int(np.argmax(st)); worst = float(st[k]); zw = float(R[Ta[k, 0], 2])
        print(f"[pose] {kind:5s} {o.name:28s} {len(V):5d} vertices: {ins:4d} in the body (deepest {-deep * 1000:.0f} mm), "
              f"{inu:4d} in the garment under it; triangles stretched over 1.5 x: {n15} of {len(Ta)} (worst {worst:.2f} at {zw:.2f} m)", flush=True)
        tr = BVHTree.FromPolygons([Vector(p) for p in V], T)
        under = tr


scene.render.engine = "BLENDER_WORKBENCH"
scene.display.shading.light = "STUDIO"
scene.display.shading.color_type = "TEXTURE"
scene.display.shading.show_cavity = True
scene.display.shading.show_specular_highlight = False
scene.view_settings.view_transform = "Standard"
scene.render.film_transparent = False
if scene.world is None:
    scene.world = bpy.data.worlds.new("w")
scene.world.color = (0.16, 0.17, 0.19)
cam = bpy.data.objects.new("cam", bpy.data.cameras.new("cam"))
scene.collection.objects.link(cam); scene.camera = cam
cam.data.type = "ORTHO"
shots = []


def shot(ang, z=1.12, scale=1.35, w=420, h=560, y=0.0, x=0.0):
    a = math.radians(ang)
    cam.data.ortho_scale = scale * max(1.0, w / h)
    cam.location = (x + math.sin(a) * 4.0, y - math.cos(a) * 4.0, z)
    cam.rotation_euler = (math.radians(90.0), 0.0, a)
    scene.render.resolution_x, scene.render.resolution_y = w, h
    scene.render.filepath = out[:-4] + f"_{len(shots)}.png"
    bpy.ops.render.render(write_still=True)
    im = bpy.data.images.load(scene.render.filepath)
    px = np.empty(w * h * 4, np.float32); im.pixels.foreach_get(px)
    shots.append(px.reshape(h, w, 4)[::-1]); os.remove(scene.render.filepath)
    bpy.data.images.remove(im)


for kind, views in (("made", (0.0, 90.0, 180.0)), ("hang", (0.0,)), ("up", (0.0,)), ("sit", (40.0,)), ("bow", (90.0,))):
    pose(kind)
    check(kind)
    for a in views:
        shot(a, z=1.0 if kind == "sit" else 1.12, y=-0.2 if kind == "sit" else 0.0)
zn = J["neck_01"].z
zb = J["pelvis"].z + 0.08
for c in [c for c in opt.get("--close", "").split(",") if c]:
    pose("hang")
    if c == "collar":
        shot(0.0, z=zn - 0.03, scale=0.42); shot(55.0, z=zn - 0.03, scale=0.42); shot(180.0, z=zn - 0.03, scale=0.42); shot(0.0, z=zn - 0.30, scale=0.55)
    elif c == "armpit":                            # (the armpit with the arms up, from the front and from behind, and with the arms hanging)
        za = J["upperarm_l"].z - 0.06; xa = J["upperarm_l"].x
        pose("up"); shot(20.0, z=za, scale=0.5, x=xa); shot(160.0, z=za, scale=0.5, x=xa)
        pose("hang"); shot(20.0, z=za - 0.04, scale=0.5, x=xa)
    elif c == "placket":
        shot(60.0, z=zn - 0.20, scale=0.55)
    elif c == "ties":
        shot(180.0, z=zb - 0.06, scale=0.55); shot(125.0, z=zb - 0.06, scale=0.55); shot(0.0, z=zb - 0.14, scale=0.62)
per = 6 if len(shots) > 8 else len(shots)
while len(shots) % per:
    shots.append(np.zeros_like(shots[0]) + np.array([0.16, 0.17, 0.19, 1.0], np.float32))
sheet = np.concatenate([np.concatenate(shots[k:k + per], 1) for k in range(0, len(shots), per)], 0)
png_write(out, (np.clip(sheet, 0, 1) * 255 + 0.5).astype(np.uint8))
print("[pose] ->", out, flush=True)
