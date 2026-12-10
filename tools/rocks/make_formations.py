# Rock formations for the landscape: a KIT of large rock pieces with real gaps - an arch, a
# cleft wall, an overhang, a stack of slabs, leaning pillars, a boulder pile, a cliff buttress,
# a low outcrop - each made from a seed, at three levels of detail, with a collision grid.
#
#   "C:\Program Files\Blender Foundation\Blender 5.3\blender.exe" -b --python tools/rocks/make_formations.py
#
# writes assets/rocks/kit.rockf (read by src/engine/vk_engine/rock_formations.cpp).
# Options after "--":  --only arch,pile   make only these (the file then holds only these)
#                      --quick            a quarter of the dense triangles (a fast look)
#                      --preview DIR      also render each piece to DIR/<name>.png
#                      --out FILE         another output file (the bake goes beside it)
#                      --bake N           the bake's size (1024; 512 with --quick)
#                      --set river        the big river rocks (RIVER_ROCKS) into assets/rocks/river.rockf
#                      --set worn         the water-worn rocks of the river (WORN) into assets/rocks/worn.rockf
#                      --set sand         the white sandstone formations (SAND) into assets/rocks/sand.rockf
# Deterministic: the same script gives the same file (every random number comes from the
# piece's seed; no Blender random operators are used).
#
# HOW A PIECE IS MADE
#   1. Block-out: boxes and chopped lumps, laid through each other (blockout_*).
#   2. Fused by a voxel remesh, then bent out of true by slow noise.
#   3. Holes: boolean cuts - the arch's opening, the cleft, the hollow under the overhang,
#      a chimney, windows.
#   4. Voxel remesh at the dense resolution (1.5 - 2.5 million triangles), then the geology:
#      a. beds - level layers of uneven thickness, each with its own hardness: hard beds stand
#         out as ledges, soft ones are eaten back (and undercut the bed above); a parting line
#         between two beds;
#      b. joints - two sets of upright cracks that cut every bed into blocks; a block sits a
#         little in or out of line, here and there one has fallen out;
#      c. weathering - tops rounded and hollowed, the joints opened into grooves on them;
#      then a second remesh and the fine relief along the normal: lumps, thin laminations
#      on the faces, hair cracks, pits (less of all of it on the weathered tops).
#   5. Three game meshes by edge-collapse decimation of the dense mesh (the holes stay: a
#      collapse does not close a hole). Normals: smooth, split at edges sharper than 42 degrees.
#   6. THE BAKE (bake_piece): level 0 is unwrapped (smart projection; the coarser levels are
#      decimated from it and keep its unwrap) and the dense mesh is baked onto it with Cycles
#      on the CPU: its normal in the piece's own axes, its place (from which the height over
#      the level-0 surface), ambient occlusion; from those, in numpy, the weight of the
#      ground on tops and ledges (up-facing, open to the sky). Written block-compressed
#      (two channels a layer) with five mip levels into <out>_bake.bin, three layers a piece:
#        layer 3p     : normal x, normal z (game axes)
#        layer 3p + 1 : normal y, height (0.5 = on the level-0 surface, +- the piece's range)
#        layer 3p + 2 : ambient occlusion, the ground's weight on tops
#      and after the pieces two layers of the BREAKER pattern shared by every steep rock face
#      (breaker_pattern): strata tone, stain tone / relief, cracks. A tile is 24 m.
#      The tiling rock material (colour, normal, height) stays as the fine detail on top.
#   7. Collision: the piece's solid cells in a coarse grid (0.5 - 1.4 m), so the arch's
#      opening and the big gaps stay open; the engine turns them into boxes where it stands.
#
# FILE (little endian): "RKF2", u32 pieces; per piece: char name[24], u32 levels; per level:
# u32 vertices, u32 indices, f32 bmin[3], f32 bmax[3], vertices (f32 pos[3], normal[3], the
# bake's u, v), indices u32; then the grid: f32 origin[3] (its least corner), f32 cell,
# u32 nx, ny, nz, u8 solid[nx * ny * nz] (x fastest, then y, then z).
# BAKE FILE: "RKB1", u32 size, u32 layers, u32 mips, u32 pieces, f32 height range (m) per
# piece, then per layer, per mip (largest first) its 4 x 4 blocks, 16 bytes each (two
# single-channel blocks: the format the GPU calls BC5); row 0 is v = 0.
# Game axes: x = the piece's width, y = up, z = toward its FRONT (its back, z < 0, is what is
# sunk into a slope). y = 0 is where the ground is meant to be; every piece has a root below.
import bpy
import bmesh
import math
import os
import struct
import sys
import time
import numpy as np
from mathutils import Matrix, Vector, Euler
from mathutils.bvhtree import BVHTree

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
OUT = os.path.join(ROOT, "assets", "rocks", "kit.rockf")
ONLY = None
QUICK = False
PREVIEW = None
BAKE = 0
SET = "kit"           # --set cliffs: the cliff-wall family (CLIFFS) into assets/cliffs/cliffs.rockf, bake 512; --set river: RIVER_ROCKS into assets/rocks/river.rockf, bake 512
i = 0
while i < len(argv):
    if argv[i] == "--only": ONLY = argv[i + 1].split(","); i += 1
    elif argv[i] == "--quick": QUICK = True
    elif argv[i] == "--preview": PREVIEW = os.path.abspath(argv[i + 1]); i += 1
    elif argv[i] == "--out": OUT = os.path.abspath(argv[i + 1]); i += 1
    elif argv[i] == "--bake": BAKE = int(argv[i + 1]); i += 1
    elif argv[i] == "--set": SET = argv[i + 1]; i += 1
    i += 1
if SET == "cliffs" and "--out" not in argv: OUT = os.path.join(ROOT, "assets", "cliffs", "cliffs.rockf")
if SET == "cliffs" and BAKE == 0: BAKE = 512
if SET == "river" and "--out" not in argv: OUT = os.path.join(ROOT, "assets", "rocks", "river.rockf")
if SET == "river" and BAKE == 0: BAKE = 512
if SET == "worn" and "--out" not in argv: OUT = os.path.join(ROOT, "assets", "rocks", "worn.rockf")      # (the water-worn kit: WORN)
if SET == "sand" and "--out" not in argv: OUT = os.path.join(ROOT, "assets", "rocks", "sand.rockf")      # (the white sandstone: SAND, bake 1024)
if SET == "sea" and "--out" not in argv: OUT = os.path.join(ROOT, "assets", "rocks", "sea.rockf")        # (the sea's boulders and reef rocks: SEA, bake 1024)

DENSE_TRIS = 500000 if QUICK else 2000000
if BAKE == 0: BAKE = 512 if QUICK else 1024
BAKE_MIPS = 5
BAKE_OUT = os.path.splitext(OUT)[0] + "_bake.bin"
T0 = time.time()


def log(*a):
    print("[formations %6.1fs]" % (time.time() - T0), *a, flush=True)


# ---------------------------------------------------------------- noise (numpy) ----------
M32 = np.uint64(0xFFFFFFFF)


def hash3(ix, iy, iz, seed):
    """0..1 from three integer arrays (any shape) and a seed."""
    a = (np.asarray(ix).astype(np.int64) & 0xFFFFFFFF).astype(np.uint64)
    b = (np.asarray(iy).astype(np.int64) & 0xFFFFFFFF).astype(np.uint64)
    c = (np.asarray(iz).astype(np.int64) & 0xFFFFFFFF).astype(np.uint64)
    h = (a * np.uint64(0x9E3779B1)) ^ ((b + np.uint64(0x7F4A7C15)) * np.uint64(0x85EBCA6B)) ^ ((c + np.uint64(0x165667B1)) * np.uint64(0xC2B2AE35))
    h = (h ^ np.uint64((seed * 0x27D4EB2F) & 0xFFFFFFFF)) & M32
    h ^= h >> np.uint64(15); h = (h * np.uint64(0x2C1B3C6D)) & M32
    h ^= h >> np.uint64(12); h = (h * np.uint64(0x297A2D39)) & M32
    h ^= h >> np.uint64(15)
    return h.astype(np.float64) / 4294967296.0


def vnoise(p, seed):
    """Value noise 0..1 at points p (N, 3)."""
    f = np.floor(p)
    t = p - f
    t = t * t * (3.0 - 2.0 * t)
    ix, iy, iz = f[:, 0], f[:, 1], f[:, 2]
    out = np.zeros(len(p))
    for dx in (0, 1):
        wx = t[:, 0] if dx else 1.0 - t[:, 0]
        for dy in (0, 1):
            wy = t[:, 1] if dy else 1.0 - t[:, 1]
            for dz in (0, 1):
                wz = t[:, 2] if dz else 1.0 - t[:, 2]
                out += wx * wy * wz * hash3(ix + dx, iy + dy, iz + dz, seed)
    return out


def fbm(p, seed, octaves, gain=0.5):
    out = np.zeros(len(p)); a = 1.0; tot = 0.0; q = p.copy()
    for o in range(octaves):
        out += a * vnoise(q, seed + o * 17)
        tot += a; a *= gain; q = q * 2.03 + 11.7
    return out / tot


def sstep(a, b, x):
    t = np.clip((x - a) / (b - a), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


# ---------------------------------------------------------------- Blender helpers --------
def new_obj(name, bm):
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me); bm.free()
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    return ob


def apply_mod(ob, mod):
    deps = bpy.context.evaluated_depsgraph_get()
    deps.update()
    me = bpy.data.meshes.new_from_object(ob.evaluated_get(deps))
    ob.modifiers.remove(mod)
    old = ob.data
    ob.data = me
    bpy.data.meshes.remove(old)


def remesh(ob, voxel):
    m = ob.modifiers.new("fuse", "REMESH")
    m.mode = "VOXEL"; m.voxel_size = voxel; m.adaptivity = 0.0
    apply_mod(ob, m)


def cut(ob, cutter):
    m = ob.modifiers.new("cut", "BOOLEAN")
    m.operation = "DIFFERENCE"; m.object = cutter
    try: m.solver = "MANIFOLD"
    except Exception: m.solver = "EXACT"
    apply_mod(ob, m)
    me = cutter.data
    bpy.data.objects.remove(cutter)
    bpy.data.meshes.remove(me)


def coords(me):
    a = np.empty(len(me.vertices) * 3)
    me.vertices.foreach_get("co", a)
    return a.reshape(-1, 3)


def normals(me):
    a = np.empty(len(me.vertices) * 3)
    me.vertices.foreach_get("normal", a)
    return a.reshape(-1, 3)


def set_coords(me, co):
    me.vertices.foreach_set("co", co.reshape(-1))
    me.update()


def tri_count(me):
    return sum(len(p.vertices) - 2 for p in me.polygons) if len(me.polygons) < 200000 else int(len(me.loops) - 2 * len(me.polygons))


def area(me):
    a = np.empty(len(me.polygons))
    me.polygons.foreach_get("area", a)
    return float(a.sum())


def rot(rx, ry, rz):
    return Euler((rx, ry, rz), "XYZ").to_matrix().to_4x4()


def box(bm, c, size, r=(0.0, 0.0, 0.0)):
    m = Matrix.Translation(Vector(c)) @ rot(*r) @ Matrix.Diagonal((size[0], size[1], size[2], 1.0))
    bmesh.ops.create_cube(bm, size=1.0, matrix=m)


def lump(bm, rng, c, radii, chops=11, sub=3, r=None):
    """A chopped ball: an icosphere with flats cut into it (a rock, not a potato)."""
    ret = bmesh.ops.create_icosphere(bm, subdivisions=sub, radius=1.0)
    vs = ret["verts"]
    co = np.array([v.co[:] for v in vs])
    for k in range(chops):
        d = rng.normal(size=3); d /= np.linalg.norm(d)
        o = rng.uniform(0.42, 0.85)
        t = co @ d - o
        co -= np.outer(np.maximum(t, 0.0), d)
    if r is None: r = rng.uniform(-3.14, 3.14, size=3)
    m = Matrix.Translation(Vector(c)) @ rot(*r) @ Matrix.Diagonal((radii[0], radii[1], radii[2], 1.0))
    for v, p in zip(vs, co):
        v.co = m @ Vector(p)


def cutter_box(name, c, size, r=(0.0, 0.0, 0.0)):
    bm = bmesh.new()
    box(bm, c, size, r)
    return new_obj(name, bm)


def cutter_ball(name, rng, c, radii, r=(0.0, 0.0, 0.0), rough=0.12, seed=1):
    """A hollow to cut: a ball with an uneven wall."""
    bm = bmesh.new()
    ret = bmesh.ops.create_icosphere(bm, subdivisions=4, radius=1.0)
    vs = ret["verts"]
    co = np.array([v.co[:] for v in vs])
    co *= (1.0 + rough * 2.0 * (fbm(co * 1.7 + 3.0, seed, 3) - 0.5))[:, None]
    m = Matrix.Translation(Vector(c)) @ rot(*r) @ Matrix.Diagonal((radii[0], radii[1], radii[2], 1.0))
    for v, p in zip(vs, co):
        v.co = m @ Vector(p)
    return new_obj(name, bm)


def cutter_tunnel(name, c, radius, length, zscale):
    """A round-topped passage along y."""
    bm = bmesh.new()
    m = Matrix.Translation(Vector(c)) @ Matrix.Diagonal((1.0, 1.0, zscale, 1.0)) @ rot(math.pi / 2, 0.0, 0.0)
    bmesh.ops.create_cone(bm, cap_ends=True, cap_tris=False, segments=40, radius1=radius, radius2=radius, depth=length, matrix=m)
    return new_obj(name, bm)


# ---------------------------------------------------------------- block-outs --------------
# Blender axes while building: x = width, y = depth (the BACK is +y), z = up; z = 0 the ground.
# Each returns (bmesh of solids, list of cutters, parameters).
def blockout_arch(rng, seed):
    bm = bmesh.new()
    # two piers, each a pile of blocks that do not line up, and a span that is thickest in the middle
    box(bm, (-6.0, 0.2, 0.2), (5.6, 5.8, 6.6), (0.0, 0.05, 0.22))
    box(bm, (-5.4, -0.2, 5.0), (4.4, 4.6, 5.0), (0.04, -0.06, -0.15))
    box(bm, (5.9, 0.3, -0.2), (5.8, 6.2, 6.0), (0.03, -0.05, -0.28))
    box(bm, (5.3, 0.0, 4.6), (4.6, 4.8, 5.2), (-0.04, 0.06, 0.12))
    box(bm, (0.0, 0.0, 7.6), (15.5, 4.2, 2.6), (0.0, 0.05, 0.03))
    box(bm, (0.4, 0.2, 8.5), (9.0, 3.4, 2.6), (0.05, -0.04, -0.08))
    lump(bm, rng, (-5.6, 0.3, 9.2), (3.6, 2.8, 1.5))
    lump(bm, rng, (4.6, -0.2, 9.3), (3.4, 2.6, 1.3))
    lump(bm, rng, (-8.6, 0.4, 0.9), (2.6, 2.8, 2.8))
    lump(bm, rng, (8.8, -0.3, 0.7), (2.4, 3.0, 2.5))
    lump(bm, rng, (-7.4, -1.6, 4.4), (1.8, 1.9, 2.2))
    lump(bm, rng, (7.6, 1.4, 5.2), (1.9, 1.8, 2.0))
    cuts = [cutter_tunnel("c0", (-0.1, 0.0, 2.6), 3.6, 14.0, 1.22),
            cutter_box("c1", (-0.1, 0.0, -0.6), (7.2, 14.0, 6.4)),
            cutter_ball("c2", rng, (5.7, 0.0, 5.0), (1.0, 4.5, 1.4), seed=seed)]
    return bm, cuts, dict(bed=0.80, joint=2.0, lods=(36000, 7000, 1500))


def blockout_cleft(rng, seed):
    bm = bmesh.new()
    box(bm, (0.0, 0.5, 4.0), (14.0, 4.6, 14.0), (0.0, 0.0, 0.03))
    box(bm, (-8.0, 0.8, 2.0), (3.5, 4.0, 8.0), (0.0, 0.05, 0.1))
    box(bm, (8.2, 0.6, 1.2), (3.6, 3.8, 6.6), (0.03, -0.04, -0.08))
    lump(bm, rng, (-4.5, 0.5, 10.6), (3.4, 2.4, 2.0))
    lump(bm, rng, (3.8, 0.4, 11.2), (3.8, 2.5, 2.4))
    lump(bm, rng, (-3.0, -2.6, 0.4), (2.6, 1.6, 1.6))
    lump(bm, rng, (4.5, -2.5, 0.2), (2.2, 1.5, 1.3))
    cuts = [cutter_box("c0", (0.6, 0.0, 3.1), (0.9, 12.0, 4.2), (0.0, 0.10, 0.0)),
            cutter_box("c1", (1.1, 0.0, 6.8), (1.25, 12.0, 4.8), (0.0, -0.07, 0.04)),
            cutter_box("c2", (0.7, 0.0, 11.4), (1.9, 12.0, 5.8), (0.0, 0.05, -0.03)),
            cutter_ball("c3", rng, (-6.4, -2.2, 5.6), (1.5, 2.2, 1.9), seed=seed)]
    return bm, cuts, dict(bed=0.90, joint=2.2, lods=(30000, 6000, 1400))


def blockout_overhang(rng, seed):
    bm = bmesh.new()
    box(bm, (0.0, 2.6, 2.0), (12.0, 4.4, 10.0), (0.0, 0.0, 0.02))
    lump_m(bm, rng, Matrix.Translation(Vector((0.3, -1.0, 5.8))) @ Matrix.Rotation(0.07, 4, "X") @ Matrix.Rotation(0.05, 4, "Y"), (6.9, 4.9, 1.9), chops=16, sub=4, boxy=0.5)     # (the roof: a thick block, its edges broken and rounded)
    box(bm, (-5.6, -0.8, 1.2), (2.6, 5.5, 8.4), (0.0, 0.03, 0.06))
    lump(bm, rng, (-2.0, 1.5, 7.6), (4.5, 3.2, 1.6))
    lump(bm, rng, (3.5, 1.0, 7.4), (3.6, 3.0, 1.4))
    lump(bm, rng, (5.6, 1.6, 0.8), (2.2, 2.6, 2.4))
    cuts = [cutter_ball("c0", rng, (1.2, -2.4, 1.8), (5.2, 4.5, 2.7), seed=seed),
            cutter_box("c1", (-1.8, -1.0, 5.8), (0.25, 12.0, 4.0), (0.0, 0.1, 0.25))]      # (a joint through the roof)
    return bm, cuts, dict(missing=0.12, warp=0.9, bed=0.70, joint=2.0, lods=(30000, 6000, 1400))


def blockout_stack(rng, seed):
    """A LAYERED OUTCROP (2026-11-27; was a stack of eight flat plates): beds of uneven
    thickness, each a block with rounded, broken edges, stepping back unevenly as the softer
    ones are eaten in; joints cut across the beds (they do not line up from bed to bed); blocks
    fallen off at the foot. Its lower beds go well into the ground - it grows out of the slope.
    The engine tilts it to the region's bedding (rockf::structure_at, rock_formations.cpp)."""
    bm = bmesh.new()
    I = Matrix.Identity(4)
    z = -2.2
    lump_m(bm, rng, Matrix.Translation(Vector((0.0, 0.3, 1.2))), (3.0, 2.6, 4.6), chops=10, sub=3, boxy=0.5)     # (the core)
    for k in range(6):
        t = rng.uniform(0.5, 1.7) * (1.15 if k < 2 else 1.0)
        shrink = 1.0 - 0.06 * k
        w, d = rng.uniform(4.6, 6.6) * shrink, rng.uniform(3.6, 5.0) * shrink
        M = Matrix.Translation(Vector((rng.uniform(-0.9, 0.9), rng.uniform(-0.7, 0.7), z + 0.5 * t))) @ \
            Matrix.Rotation(rng.uniform(-0.07, 0.07), 4, "X") @ Matrix.Rotation(rng.uniform(-0.07, 0.07), 4, "Y") @ Matrix.Rotation(rng.uniform(-0.4, 0.4), 4, "Z")
        lump_m(bm, rng, M, (0.5 * w, 0.5 * d, 0.62 * t), chops=14, sub=3, boxy=0.55)
        z += t * rng.uniform(0.78, 0.95)          # (beds overlap a little: one rock, not a pile of plates)
    lump_m(bm, rng, Matrix.Translation(Vector((0.3, 0.2, z + 0.2))), (2.0, 1.7, 0.9), chops=10, sub=3, boxy=0.3)
    for k in range(3):                            # (fallen off: at the foot, half buried)
        a = rng.uniform(0.0, math.tau)
        r = rng.uniform(0.6, 1.2)
        lump(bm, rng, (4.2 * math.cos(a), 4.2 * math.sin(a), 0.1), (r * 1.3, r, r * 0.8), chops=9, sub=3)
    cuts = []
    for k in range(4):                            # (joints across the beds, each through part of the height)
        a = rng.uniform(0.0, math.pi)
        zc = rng.uniform(0.0, z)
        cuts.append(cutter_box("sj%d" % k, (rng.uniform(-2.0, 2.0), rng.uniform(-1.5, 1.5), zc), (0.22, 12.0, rng.uniform(1.5, 3.5)), (0.0, rng.uniform(-0.15, 0.15), a)))
    return bm, cuts, dict(bed=0.55, joint=1.9, missing=0.14, warp=0.9, amp=1.1, lods=(34000, 7000, 1600))


def blockout_pillars(rng, seed):
    bm = bmesh.new()
    P = [((-4.2, 0.5), (2.2, 1.9, 11.0), (0.06, 0.10)), ((-1.2, -0.6), (1.7, 1.6, 8.5), (-0.12, -0.05)),
         ((1.9, 0.9), (2.5, 2.1, 12.5), (0.03, -0.08)), ((4.8, -0.3), (1.8, 1.7, 7.0), (0.14, 0.12)),
         ((0.6, 3.0), (1.9, 2.0, 9.5), (-0.20, 0.04))]
    for (bx, by), (wx, wy, h), (rx, ry) in P:
        R = rot(rx, ry, rng.uniform(-0.4, 0.4))
        c = Vector((bx, by, -3.0)) + R @ Vector((0.0, 0.0, 0.5 * (h + 3.0)))
        m = Matrix.Translation(c) @ R @ Matrix.Diagonal((wx, wy, h + 3.0, 1.0))
        bmesh.ops.create_cube(bm, size=1.0, matrix=m)
        lump(bm, rng, (bx + rng.uniform(-0.5, 0.5), by + rng.uniform(-0.5, 0.5), 0.1), (1.7, 1.6, 1.1))
    box(bm, (3.3, -2.7, 2.3), (1.5, 1.4, 7.6), (0.5, 1.0, 0.3))        # one that fell and leans on its neighbour
    return bm, [], dict(bed=0.60, joint=1.3, amp=0.7, missing=0.05, lods=(34000, 7000, 1600))


def blockout_pile(rng, seed):
    bm = bmesh.new()
    for k in range(6):
        a = k * math.tau / 6 + rng.uniform(-0.2, 0.2)
        r = rng.uniform(1.35, 1.95)
        d = rng.uniform(2.7, 3.3)
        lump(bm, rng, (d * math.cos(a), d * math.sin(a), 0.42 * r), (r, r * rng.uniform(0.8, 1.0), r * 0.78), chops=8, sub=4)
    for k in range(3):
        a = k * math.tau / 3 + 0.5 + rng.uniform(-0.3, 0.3)
        r = rng.uniform(1.15, 1.5)
        lump(bm, rng, (1.45 * math.cos(a), 1.45 * math.sin(a), 2.25 + rng.uniform(-0.1, 0.2)), (r, r * 0.9, r * 0.8), chops=8, sub=4)
    lump(bm, rng, (0.1, -0.1, 3.75), (1.25, 1.1, 0.95), chops=8, sub=4)
    for k in range(5):
        a = k * math.tau / 5 + 0.2 + rng.uniform(-0.3, 0.3)
        r = rng.uniform(0.6, 0.95)
        lump(bm, rng, (4.7 * math.cos(a), 4.7 * math.sin(a), 0.3 * r), (r, r, r * 0.8), chops=7, sub=3)
    return bm, [], dict(bed=0.50, joint=1.5, amp=0.45, missing=0.0, warp=0.4, lods=(30000, 6000, 1400))


def blockout_buttress(rng, seed):
    bm = bmesh.new()
    box(bm, (0.0, 1.5, 1.0), (22.0, 11.0, 14.0), (0.0, 0.0, 0.02))
    box(bm, (-1.0, 2.5, 11.5), (17.0, 9.0, 11.0), (0.0, 0.02, -0.04))
    box(bm, (1.0, 3.4, 20.0), (12.5, 7.4, 10.0), (0.02, 0.0, 0.05))
    box(bm, (-0.5, 4.2, 27.5), (8.0, 5.6, 9.0), (0.0, -0.03, -0.03))
    box(bm, (-6.5, -3.6, 4.0), (4.2, 5.0, 20.0), (0.05, 0.02, 0.1))
    box(bm, (5.5, -3.0, 2.5), (5.0, 5.5, 17.0), (0.03, -0.03, -0.08))
    box(bm, (0.5, -1.6, 9.0), (3.6, 4.0, 24.0), (0.04, 0.0, 0.03))
    for k in range(7):
        zc = rng.uniform(6.0, 30.0)
        half = 11.0 - 0.28 * zc
        lump(bm, rng, (rng.uniform(-half, half), rng.uniform(-3.5, 1.0) + 0.12 * zc, zc), (rng.uniform(2.0, 3.6), rng.uniform(2.0, 3.0), rng.uniform(1.4, 2.6)))
    cuts = [cutter_box("c0", (-2.6, -4.2, 12.0), (1.7, 6.0, 22.0), (0.0, 0.04, 0.05)),
            cutter_ball("c1", rng, (3.2, -5.0, 1.6), (3.2, 3.2, 2.7), seed=seed),
            cutter_ball("c2", rng, (5.6, -1.2, 12.5), (1.7, 5.0, 2.3), seed=seed + 5)]
    return bm, cuts, dict(bed=1.50, joint=3.4, lods=(44000, 9000, 2000))


def blockout_outcrop(rng, seed):
    """A LOW OUTCROP of tilted beds (2026-11-27; was four sawn plates): three or four beds of
    uneven thickness dipping about 30 degrees, their up-dip ends broken and rounded, cut by
    joints, the lowest half under the ground; a few loose blocks."""
    bm = bmesh.new()
    y = -1.4
    for k in range(4):
        t = rng.uniform(0.45, 0.95)
        L = 5.2 - 0.6 * k + rng.uniform(-0.4, 0.4)
        M = Matrix.Translation(Vector((rng.uniform(-0.3, 0.3), y, 0.05 + 0.16 * k))) @ Matrix.Rotation(0.5 + rng.uniform(-0.06, 0.06), 4, "X") @ \
            Matrix.Rotation(rng.uniform(-0.05, 0.05), 4, "Y") @ Matrix.Rotation(rng.uniform(-0.08, 0.08), 4, "Z")
        lump_m(bm, rng, M, (0.5 * L, 0.6 * t, 1.9 + rng.uniform(-0.2, 0.2)), chops=13, sub=3, boxy=0.55)
        y += t * rng.uniform(1.05, 1.25)
    lump(bm, rng, (0.0, 0.3, -0.5), (2.9, 2.3, 1.0))
    for k in range(2):
        lump(bm, rng, (rng.uniform(-2.6, 2.6), -2.4 + rng.uniform(-0.4, 0.4), 0.05), (0.7, 0.6, 0.45), chops=8, sub=3)
    cuts = [cutter_box("oj%d" % k, (rng.uniform(-1.8, 1.8), 0.0, 0.6), (0.18, 9.0, 4.0), (0.0, 0.0, rng.uniform(-0.3, 0.3))) for k in range(2)]
    return bm, cuts, dict(bed=0.30, joint=1.1, amp=0.75, missing=0.08, warp=0.8, lods=(14000, 3500, 800))


KIT = [("arch", 11, blockout_arch), ("cleft", 23, blockout_cleft), ("overhang", 37, blockout_overhang),
       ("stack", 41, blockout_stack), ("pillars", 53, blockout_pillars), ("pile", 67, blockout_pile),
       ("buttress", 79, blockout_buttress), ("outcrop", 83, blockout_outcrop)]


# ---------------------------------------------------------------- river boulders ---
# Single water-worn stones for the river's banks (rock_formations.cpp place_river_boulders):
# four small (0.6 - 1.1 m across), four medium (1.6 - 2.4 m), four large (3.4 - 5.2 m). A
# boulder is one chopped ball - few chops, so it is round with a flat or two, as a stone the
# water has rolled - squashed a little, its middle at 55 % of its height so a root goes into
# the ground; the large ones lean on a second stone. Little of the bedding and jointing the
# outcrops get (amp 0.12): a boulder is one block, worn smooth.
def boulder(radii, chops, extra=None, lods=(10000, 2600, 650)):
    def fn(rng, seed):
        bm = bmesh.new()
        rx, ry, rz = radii
        lump(bm, rng, (0.0, 0.0, 0.55 * rz), (rx, ry, rz), chops=chops, sub=5 if rx > 1.0 else 4,
             r=(rng.uniform(-0.12, 0.12), rng.uniform(-0.12, 0.12), rng.uniform(-3.14, 3.14)))
        if extra:
            ex, ey, er = extra
            lump(bm, rng, (ex, ey, 0.5 * er), (er, er * 0.85, er * 0.75), chops=chops, sub=4)
        return bm, [], dict(bed=max(0.9 * rz, 0.3), joint=max(1.6 * rx, 0.6), amp=0.12, missing=0.0, warp=0.25, lods=lods)
    return fn


_S, _M, _L = (5000, 1400, 350), (10000, 2600, 650), (18000, 4500, 1100)
BOULDERS = [      # (added after the whole kit, cliff faces included, in main(): every older piece keeps its number)
    ("boulder_s1", 201, boulder((0.45, 0.38, 0.30), 4, lods=_S)),
    ("boulder_s2", 203, boulder((0.38, 0.33, 0.30), 3, lods=_S)),
    ("boulder_s3", 205, boulder((0.55, 0.40, 0.28), 5, lods=_S)),
    ("boulder_s4", 207, boulder((0.42, 0.42, 0.36), 4, lods=_S)),
    ("boulder_m1", 211, boulder((0.95, 0.75, 0.60), 4, lods=_M)),
    ("boulder_m2", 213, boulder((1.10, 0.80, 0.55), 5, lods=_M)),
    ("boulder_m3", 215, boulder((0.85, 0.80, 0.70), 3, lods=_M)),
    ("boulder_m4", 217, boulder((1.20, 0.90, 0.75), 4, lods=_M)),
    ("boulder_l1", 221, boulder((1.90, 1.50, 1.20), 5, lods=_L)),
    ("boulder_l2", 223, boulder((2.30, 1.60, 1.10), 4, extra=(1.9, 0.9, 0.9), lods=_L)),
    ("boulder_l3", 225, boulder((1.70, 1.60, 1.40), 4, lods=_L)),
    ("boulder_l4", 227, boulder((2.60, 1.90, 1.30), 5, extra=(-2.2, -0.6, 1.0), lods=_L)),
]

# THE RIVER'S BIG ROCKS (2026-11-27, --set river -> assets/rocks/river.rockf, bake 512; a fourth kit
# after the cliff walls, rock_formations.cpp place_river_big_rocks): tall stones standing up out of
# the big river, 3.5 - 5.5 m from root to top at size 1 (the engine scales them to 3 - 7 m), upright
# and rounded by the water - one chopped ball stretched up, few chops, a leaning second stone at the
# foot of one of them. Little bedding or jointing (amp 0.10): one block, worn smooth.
RIVER_ROCKS = [
    ("river_tall1", 401, boulder((1.25, 1.05, 2.40), 4, lods=_L)),
    ("river_tall2", 403, boulder((1.50, 1.15, 2.90), 3, extra=(1.4, 0.5, 1.1), lods=_L)),
    ("river_tall3", 405, boulder((1.05, 0.95, 2.10), 5, lods=_L)),
    # (2026-11-27, "many many more": rounded, blocky and slab-topped big stones for the boulder gardens -
    #  scaled by the engine to 1.5 - 7 m across)
    ("river_round1", 411, boulder((1.60, 1.40, 1.10), 3, lods=_L)),
    ("river_round2", 413, boulder((1.90, 1.50, 1.30), 4, extra=(1.6, -0.6, 0.8), lods=_L)),
    ("river_block1", 415, boulder((1.40, 1.20, 1.50), 7, lods=_L)),
    ("river_slab1", 417, boulder((2.00, 1.40, 0.80), 6, lods=_L)),
]


# ---------------------------------------------------------------- the cliff-face family ---
# Sheer faces to stand side by side along a cliff line (the white cliffs of a chalk coast; in
# the dark rock, an inland crag band). A piece is FACE_W wide and FACE_H high at size 1; its
# two ENDS are the same on every variant - the same block-out there, and the relief of the
# face (face_field) goes over, within 4.5 m of an end, into one relief that every piece
# shares - so any two stood FACE_W apart (the engine lays them a little into each other) meet
# without a step. The headland matches at its left end only and turns the corner at its
# right; the sea stack stands alone.
# What a face is made of: a wall leaning back 3.5 degrees; buttresses and gullies between
# upright joints; faint level beds a metre thick with a parting between them and, every fourth
# bed, a line of flint nodules; blocks a little in or out of line, and scars where a panel of
# them fell; a ragged wave notch at the foot; a rubble ramp and fallen blocks in front (the
# blocks are added after the relief of the face, so they keep their shape); the turf of the
# top hanging over the lip, slumped behind it.
FACE_W, FACE_H = 30.0, 45.0


def face_base(bm, x0=-15.2, x1=15.2):
    box(bm, (0.5 * (x0 + x1), 5.0, 0.5 * (FACE_H - 4.0)), (x1 - x0, 14.0, FACE_H + 4.0))
    box(bm, (0.5 * (x0 + x1), -4.6, 0.3), (x1 - x0, 7.5, 2.4), (0.36, 0.0, 0.0))        # the rubble ramp


def talus(rng, n, x0=-13.5, x1=13.5, around=None, bm=None):
    if bm is None: bm = bmesh.new()
    for k in range(n):
        d = abs(rng.normal()) * 2.6 + 0.4
        r = rng.uniform(0.3, 1.0) * (1.9 if rng.uniform() < 0.12 else 1.0)
        zs = max(0.0, 2.6 - 0.36 * d)
        if around is None: c = (rng.uniform(x0, x1), -2.2 - d, zs + 0.3 * r)
        else:
            a = rng.uniform(0.0, math.tau)
            c = (around[0] + (around[2] + d) * math.cos(a), around[1] + (around[3] + d) * math.sin(a), zs + 0.3 * r)
        lump(bm, rng, c, (r, r * rng.uniform(0.7, 1.0), r * rng.uniform(0.6, 0.9)), chops=9, sub=2)
    return bm


def blockout_face_a(rng, seed):
    bm = bmesh.new(); face_base(bm)
    return bm, [], dict(bed=0.5, style="face", ends="both", height=FACE_H, late=talus(rng, 45), lods=(60000, 12000, 2500))


def blockout_face_b(rng, seed):
    bm = bmesh.new(); face_base(bm)
    cuts = [cutter_box("c0", (4.0, 0.4, 25.0), (9.0, 3.2, 17.0), (0.05, 0.0, 0.12))]       # a fresh scar
    late = talus(rng, 45)
    for k in range(16):                                                                     # ... and what fell out of it
        r = rng.uniform(0.6, 1.7)
        lump(late, rng, (4.0 + rng.normal() * 3.0, -3.0 - abs(rng.normal()) * 2.5, 0.5 * r + 0.6), (r, r * 0.8, r * 0.7), chops=9, sub=2)
    return bm, cuts, dict(bed=0.5, style="face", ends="both", height=FACE_H, scars=0.24, late=late, lods=(60000, 12000, 2500))


def blockout_face_c(rng, seed):
    bm = bmesh.new(); face_base(bm)
    box(bm, (-1.0, -2.1, 15.0), (17.0, 3.0, 2.2), (0.0, 0.02, 0.0))                       # a ledge across the face
    box(bm, (-7.5, -2.0, 24.0), (3.2, 1.7, 20.0), (-0.03, 0.02, 0.1))                     # a flake standing against it
    cuts = [cutter_box("c0", (-7.5, -0.75, 30.5), (2.3, 0.8, 9.0), (-0.03, 0.02, 0.1))]   # ... parted from it at the top
    return bm, cuts, dict(bed=0.5, style="face", ends="both", height=FACE_H, late=talus(rng, 40), lods=(60000, 12000, 2500))


def blockout_face_cave(rng, seed):
    bm = bmesh.new(); face_base(bm)
    cuts = [cutter_ball("c0", rng, (2.5, 0.5, 2.0), (4.5, 7.0, 5.2), seed=seed),
            cutter_ball("c1", rng, (-6.5, -0.6, 1.4), (2.2, 4.0, 3.0), seed=seed + 3)]
    return bm, cuts, dict(bed=0.5, style="face", ends="both", height=FACE_H, late=talus(rng, 30), lods=(60000, 12000, 2500))


def blockout_headland(rng, seed):
    bm = bmesh.new(); face_base(bm, -15.2, 7.0)
    box(bm, (7.0, 5.0, 0.5 * (FACE_H - 4.0)), (10.0, 10.0, FACE_H + 4.0), (0.0, 0.0, 0.785))      # the nose
    box(bm, (9.5, 5.0, 0.2), (13.0, 15.0, 2.4), (0.0, -0.3, 0.3))
    late = talus(rng, 35, -13.5, 9.0)
    talus(rng, 30, around=(8.5, 5.0, 6.5, 7.5), bm=late)
    return bm, [], dict(bed=0.5, style="face", ends="left", height=FACE_H, late=late, lods=(60000, 12000, 2500))


def blockout_seastack(rng, seed):
    bm = bmesh.new()
    box(bm, (0.0, 0.0, 9.0), (9.0, 8.0, 26.0), (0.02, -0.03, 0.2))
    box(bm, (0.5, 0.3, 21.0), (6.6, 6.0, 20.0), (-0.03, 0.02, 0.7))
    lump(bm, rng, (-0.5, 0.4, 1.0), (6.5, 6.0, 2.6))
    return bm, [], dict(bed=0.5, style="face", ends="none", height=31.0, lean=0.0, late=talus(rng, 26, around=(0.0, 0.0, 4.5, 4.0)), lods=(30000, 6000, 1400))


KIT += [("face_a", 101, blockout_face_a), ("face_b", 103, blockout_face_b), ("face_c", 107, blockout_face_c),
        ("face_cave", 109, blockout_face_cave), ("headland", 113, blockout_headland), ("seastack", 127, blockout_seastack)]


def face_window(x, ends):
    if ends == "both": return sstep(15.0, 10.5, np.abs(x))
    if ends == "left": return sstep(-15.0, -10.5, x)
    return np.ones(len(x))


def face_field(u, z, seed, P):
    """How far a sheer face is set back (m) at `u` along it and height z."""
    H = P["height"]
    zero = np.zeros(len(u))
    def n2(a, b, s): return vnoise(np.stack([a, b, zero], 1), s)
    # buttresses and gullies: broad swells, and V-shaped gullies where a second noise crosses its middle
    g = (n2(u / 8.0, z / 70.0, seed + 1) - 0.5) * 5.5 + 2.4 * (1.0 - np.abs(2.0 * n2(u / 3.6, z / 45.0, seed + 2) - 1.0)) ** 2 - 0.6
    # upright joints: they wander, and each runs for one or two 7 m stretches of height, then another takes over
    zone = np.floor(z / 7.0 + 0.5 * n2(u / 9.0, zero, seed + 11))
    uj = u / 3.1 + 1.6 * (n2(u * 0.04, z * 0.06, seed + 3) - 0.5) + hash3(zone, 3, 0, seed)
    fj = uj - np.floor(uj)
    joint = 0.45 * (1.0 - sstep(0.0, 0.07, np.minimum(fj, 1.0 - fj) * 3.1)) * (hash3(np.floor(uj), zone, 5, seed) > 0.3)
    bc = z / 0.9 + 0.5 * (n2(u * 0.03, z * 0.2, seed + 4) - 0.5)
    bid = np.floor(bc); bf = bc - bid
    bed = (hash3(bid, 0, 0, seed + 5) - 0.5) * 0.09 + 0.06 * (1.0 - sstep(0.0, 0.12, np.minimum(bf, 1.0 - bf)))
    flint = -0.06 * (np.mod(bid, 4) == 1) * (1.0 - sstep(0.0, 0.12, np.abs(bf - 0.5))) * (n2(u * 2.5, bid, seed + 6) > 0.45)
    blk = (hash3(bid, np.floor(uj), 0, seed + 7) - 0.5) * 0.08
    # scars: patches of no particular shape where a slab has come away, their edge ragged and sharp
    sn = n2(u / 7.5, z / 10.0, seed + 8) + 0.10 * (n2(u / 1.3, z / 1.7, seed + 9) - 0.5)
    scar = sstep(1.0 - 2.2 * P.get("scars", 0.15), 1.0 - 2.2 * P.get("scars", 0.15) + 0.012, sn) * (0.5 + 0.8 * n2(u / 11.0, z / 13.0, seed + 12)) * (z > 5.0) * (z < H - 4.0)
    notch = 1.9 * np.exp(-((z - 1.6) / 1.3) ** 2) * (0.6 + 0.8 * n2(u / 3.0, zero + 1.0, seed + 10))
    lip = -0.7 * sstep(H - 1.6, H - 0.5, z) + 0.5 * sstep(H - 3.0, H - 1.6, z) * (1.0 - sstep(H - 1.6, H - 0.9, z))
    return g + joint + bed + flint + blk + scar + notch + lip


def geology_face(co, no, P, seed):
    x, y, z = co[:, 0], co[:, 1], co[:, 2]
    nh = np.sqrt(no[:, 0] ** 2 + no[:, 1] ** 2)
    side = sstep(0.3, 0.7, nh)
    u = np.where(np.abs(no[:, 1]) >= np.abs(no[:, 0]), x, y + 100.0)
    win = face_window(x, P["ends"])
    f = win * face_field(u, z, seed, P) + (1.0 - win) * face_field(np.zeros(len(u)), z, 999, dict(P, scars=0.0))
    # (the flat ends that lie inside the neighbour stay as they are)
    if P["ends"] == "both": side = side * (1.0 - (np.abs(x) > 14.6) * (np.abs(no[:, 0]) > 0.7))
    if P["ends"] == "left": side = side * (1.0 - (x < -14.6) * (no[:, 0] < -0.7))
    inv = 1.0 / np.maximum(nh, 1e-6)
    co[:, 0] -= no[:, 0] * inv * side * f
    co[:, 1] -= no[:, 1] * inv * side * f
    top = sstep(0.5, 0.85, no[:, 2])
    zero = np.zeros(len(co))
    co[:, 2] += top * win * 0.9 * (fbm(np.stack([x / 5.0, y / 5.0, zero], 1), seed + 6, 3) - 0.5)


# ---------------------------------------------------------------- the cliff-wall family ---
# ROCK WALLS THAT COVER STEEP GROUND (--set cliffs -> assets/cliffs/cliffs.rockf + _bake.bin,
# placed by rock_formations.cpp cliff_stream round the camera wherever the ground is steeper
# than about 55 degrees). The landscape is a height field: on near-vertical ground its
# texture stretches. These pieces lie ON such a slope as a skin of real rock.
#
# Every piece is built round one PLANE - the slope it is laid on, leaning back 25 degrees from
# the vertical (a 65-degree slope; the engine tilts a piece by up to +-15 degrees to the slope it
# finds: kCliffLean). Behind the plane is a block 0.16 x its size + 1.4 m deep (always inside the hill);
# in front of it the rock stands out as one relief (cliff_pillow: up to 0.1 x its size plus
# 0.6 m) that goes back INTO the plane along all four edges (cliff_window: the outer 22 % of its
# width, 16 % at the foot, 20 % at the top). So every piece's ends are the same - the slope's
# plane - and pieces laid over and beside each other, up and along a slope, meet there without
# a step; what is behind the plane is never seen and gets a sixteenth of the bake's texels.
# On the relief: ledges (level, with the ground's weight on their tops from the bake),
# overhangs (a block standing out, hollowed under), gullies, a notch at the foot, flakes.
# Four kinds of rock, by the geology's numbers (geology_coarse):
#   sand  - layered sandstone: beds 0.75 m of uneven hardness, wide joints, soft beds eaten back
#   gran  - blocky granite: sheets 2.4 m, close joints, blocks out of line and fallen out
#   slate - fractured slate: thin beds dipping steeply into the slope, many joints
#   round - rounded, weathered rock: swelling bosses, little bedding
# Three sizes, two shapes each: large (34 x 28 m, 40 x 22 m), medium (16 x 14, 12 x 18),
# small (7 x 6, 5 x 8) - and the engine scales them 0.8 - 1.25: 4 - 50 m.
# Game axes as the kit: x width, y up, z front; the plane is z = -y * CLIFF_TL (its foot at the
# origin), its middle at (0, H / 2, -H / 2 * CLIFF_TL).
CLIFF_TL = math.tan(math.radians(25.0))
CLIFF_NF = np.array([0.0, -math.cos(math.radians(25.0)), math.sin(math.radians(25.0))])   # (the plane's front normal, Blender axes)

CLIFF_GEO = {
    # Five kinds, by the GRAIN of the rock on the face (rock_cliffs.cpp picks the kind from the
    # structure field - the bedding's strike and dip where the wall stands - and the face's own
    # direction: rockf::structure_at). `rake`: the angle the beds' traces make with the level on
    # the face, in the piece's own axes (geology is worked out turned by it about the face's
    # normal); 90 degrees = upright grain.
    #   vert - limestone wall with upright ribs, buttresses and chimneys (beds standing on end)
    #   col  - jointed granite: pillars parted by upright joints, cross joints far apart
    #   dipl / dipr - tilted strata: slab edges running across the face at 40 degrees, down to the
    #          left / to the right, their undersides in shadow
    #   mass - massive rock, rounded by weather, with fracture lines (low faces, beds along the face)
    # (2026-12-10, the owner on the mountains' ridges: "too spiky - bigger and rounder and less spiky". The five
    #  kinds of the TALL faces are now weathered rock: broad rounded bosses and buttresses instead of ribs and
    #  pillars, beds and joints a third as deep and twice as far apart, no blocks fallen out (`missing` 0), and
    #  two roundings - `round`: Taubin passes on the fused block-out before the dense mesh (edges of a metre or
    #  two), `soft`: after the beds and joints (their ledges and grooves rounded off). Both weighted by
    #  cliff_round_w, so a piece's edges stay in the slope's plane and pieces still meet without a step.
    #  `pillow` "boss": the relief in front is swelling domes with hollows between (as `mass` had).)
    "vert": dict(bed=3.4, joint=12.0, amp=0.42, missing=0.0, warp=0.9, rake=90.0, lean=0.02, pillow="boss", bosses=1.1, round=16, soft=14),
    "col":  dict(bed=3.0, joint=13.0, amp=0.38, missing=0.0, warp=0.8, rake=88.0, joint_angle=0.05, lean=0.0, pillow="boss", bosses=1.2, round=18, soft=16),
    "dipl": dict(bed=2.2, joint=9.0, amp=0.55, missing=0.0, warp=0.8, rake=40.0, round=14, soft=12),
    "dipr": dict(bed=2.2, joint=9.0, amp=0.55, missing=0.0, warp=0.8, rake=-40.0, round=14, soft=12),
    "mass": dict(bed=4.5, joint=12.0, amp=0.3, missing=0.0, warp=1.6, pillow="boss", bosses=1.4, rake=78.0, round=16, soft=12),
    #   layer - (2026-11-28, the owner on a river bank's walls: "super spiky rocks, like the tail of a
    #          dinosaur - make realistic formations, layers on top of each other, not sticking out so
    #          much") near-level beds stacked up the face, a little tilted and wavering, each standing
    #          out a little by its hardness with a shadowed groove under it; wider than tall, low relief.
    #          rock_cliffs.cpp lays it on the low faces (banks) and where the beds run along the face.
    "layer": dict(bed=0.8, joint=6.5, amp=0.55, missing=0.03, warp=0.5, rake=5.0),
}


def cliff_window(co, P):
    W, H = P["W"], P["H"]
    x, z = co[:, 0], co[:, 2]
    return sstep(0.0, 0.22 * W, 0.5 * W - np.abs(x)) * sstep(0.0, 0.16 * H, z) * sstep(0.0, 0.2 * H, H - z)


def cliff_round_w(co, P):
    """How much a cliff wall's point may be rounded (2026-12-10): all of it but a band round the piece's
    four edges, which stays where the block-out put it (in the slope's plane: pieces meet there)."""
    W, H = P["W"], P["H"]
    x, z = co[:, 0], co[:, 2]
    return sstep(0.0, 0.07 * W, 0.5 * W - np.abs(x)) * sstep(0.0, 0.06 * H, z) * sstep(0.0, 0.06 * H, H - z)


def taubin(me, w, iters, lam=0.5, mu=-0.53):
    """Taubin smoothing of a mesh's points, weighted per point by w (0..1): rounds edges and takes off what
    sticks out sharply without shrinking the whole (a plain Laplacian pass would deflate the bosses)."""
    nv = len(me.vertices)
    e = np.empty(len(me.edges) * 2, dtype=np.int64)
    me.edges.foreach_get("vertices", e)
    e = e.reshape(-1, 2)
    a = np.concatenate([e[:, 0], e[:, 1]]); b = np.concatenate([e[:, 1], e[:, 0]])
    deg = np.maximum(np.bincount(a, minlength=nv).astype(np.float64), 1.0)[:, None]
    co = coords(me)
    w = np.clip(w, 0.0, 1.0)[:, None]
    for it in range(2 * int(iters)):
        f = lam if it % 2 == 0 else mu
        s = np.stack([np.bincount(a, weights=co[b, i], minlength=nv) for i in range(3)], 1)
        co += (f * w) * (s / deg - co)
    set_coords(me, co)


def cliff_pillow(P, seed):
    W, H, r = P["W"], P["H"], P["relief"]
    def fn(co, no):
        fw = sstep(0.25, 0.7, no @ CLIFF_NF)
        x, z = co[:, 0], co[:, 2]
        zero = np.zeros(len(co))
        if P.get("pillow") == "boss":     # (bosses: swelling domes with hollows between)
            b = vnoise(np.stack([x / (0.22 * W), z / (0.22 * H), zero], 1), seed + 33)
            sh = 0.35 + 0.75 * np.sqrt(np.clip(1.0 - np.abs(2.0 * b - 1.0), 0.0, 1.0))
        else:
            sh = 0.35 + 0.9 * fbm(np.stack([x / (0.32 * W), z / (0.32 * H), zero], 1), seed + 31, 3)
        co += np.outer(fw * cliff_window(co, P) * r * P.get("bosses", 1.0) * sh, CLIFF_NF)
    return fn


def plane_y(z): return z * CLIFF_TL


def f_ledge(h, w, out=2.0, x=0.0):
    """A level ledge across the face at h x its height, w x its width, standing out `out` x size/10 m."""
    def f(bm, cuts, rng, W, H, rel, k):
        zl = h * H + rng.uniform(-0.04, 0.04) * H
        o = 0.5 * out * min(W, H) / 10.0 * rng.uniform(0.8, 1.2) + 0.9 * rel
        t = max(0.5, 0.05 * min(W, H)) * rng.uniform(0.8, 1.3)
        # (a chopped slab, not a plank: flat on top, its front and ends broken)
        lump(bm, rng, (x * W + rng.uniform(-0.08, 0.08) * W, plane_y(zl) - 0.5 * o + 1.0, zl), (0.5 * w * W, 0.5 * o + 1.0, 0.5 * t), chops=12, sub=3,
             r=(rng.uniform(-0.05, 0.05), rng.uniform(-0.04, 0.04), rng.uniform(-0.05, 0.05)))
    return f


def f_overhang(h, x=0.0, w=0.35, out=2.2):
    """A block standing out near the top, hollowed under (a roof one can shelter under)."""
    def f(bm, cuts, rng, W, H, rel, k):
        zl = h * H
        o = 0.6 * out * min(W, H) / 10.0 + 0.9 * rel
        t = 0.14 * H
        cx = x * W + rng.uniform(-0.05, 0.05) * W
        box(bm, (cx, plane_y(zl) - 0.5 * o + 1.0, zl), (w * W, o + 2.0, t), (0.06, rng.uniform(-0.05, 0.05), rng.uniform(-0.08, 0.08)))
        lump(bm, rng, (cx + 0.1 * w * W, plane_y(zl) - 0.6 * o, zl + 0.2 * t), (0.42 * w * W, 0.45 * o, 0.6 * t), chops=9, sub=3)
        zu = zl - 0.75 * t
        cuts.append(cutter_ball("ov%d" % k, rng, (cx, plane_y(zu) - 0.25 * rel, zu - 0.35 * t), (0.42 * w * W, 0.55 * rel + 0.6, 0.55 * t), seed=k + 5))
    return f


def f_gully(x=0.0, w=0.09):
    """An upright gully (a chimney) cut into the face."""
    def f(bm, cuts, rng, W, H, rel, k):
        zc = 0.55 * H
        cuts.append(cutter_ball("gu%d" % k, rng, (x * W + rng.uniform(-0.05, 0.05) * W, plane_y(zc) - 0.55 * rel, zc), (0.5 * w * W, 0.65 * rel + 0.5, 0.38 * H), (-0.436, rng.uniform(-0.06, 0.06), rng.uniform(-0.1, 0.1)), rough=0.25, seed=k + 13))
    return f


def f_notch(x=0.0, w=0.3):
    """A hollow at the foot (an overhanging notch, a shallow cave)."""
    def f(bm, cuts, rng, W, H, rel, k):
        zc = 0.2 * H
        cuts.append(cutter_ball("no%d" % k, rng, (x * W, plane_y(zc) - 0.15 * rel, zc), (0.5 * w * W, 0.8 * rel + 0.5, 0.13 * H), seed=k + 9))
    return f


def f_flake(x=0.25):
    """A slab standing proud of the face, upright, parted from it at the top."""
    def f(bm, cuts, rng, W, H, rel, k):
        zc = 0.5 * H
        box(bm, (x * W, plane_y(zc) - 0.8 * rel, zc), (0.14 * W, 0.6 * rel + 1.0, 0.62 * H), (-0.436, rng.uniform(-0.05, 0.05), rng.uniform(-0.12, 0.12)))
        zt = 0.78 * H
        cuts.append(cutter_box("fl%d" % k, (x * W, plane_y(zt) - 0.55 * rel, zt), (0.1 * W, 0.25 * rel + 0.2, 0.12 * H), (-0.436, 0.0, 0.0)))
    return f


def face_mat(a, c):
    """Placed at c, turned by `a` (radians) about the face's normal, then leaning back with the
    slope's plane (25 degrees): a solid's own x then runs along a bed's trace of rake `a`."""
    return Matrix.Translation(Vector(c)) @ Matrix.Rotation(-0.436, 4, "X") @ Matrix.Rotation(a, 4, "Y")


def lump_m(bm, rng, M, radii, chops=11, sub=3, boxy=0.0):
    """lump() with a matrix of its own; `boxy` 0..1 squares it toward a block (a prism of rock,
    not an egg)."""
    ret = bmesh.ops.create_icosphere(bm, subdivisions=sub, radius=1.0)
    vs = ret["verts"]
    co = np.array([v.co[:] for v in vs])
    if boxy > 0.0: co = (1.0 - boxy) * co + boxy * np.clip(co * 1.7, -1.0, 1.0)
    for k in range(chops):
        d = rng.normal(size=3); d /= np.linalg.norm(d)
        o = rng.uniform(0.5, 0.9)
        t = co @ d - o
        co -= np.outer(np.maximum(t, 0.0), d)
    m = M @ Matrix.Diagonal((radii[0], radii[1], radii[2], 1.0))
    for v, p in zip(vs, co):
        v.co = m @ Vector(p)


def cutter_m(name, M, size):
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0, matrix=M @ Matrix.Diagonal((size[0], size[1], size[2], 1.0)))
    return new_obj(name, bm)


def f_rib(x, w=0.14, out=1.2, h0=0.04, h1=0.94):
    """An upright rib (a buttress): a run of chopped blocks up the face from h0 to h1 of its
    height, each a little out of line with the last, half sunk into the slope's plane."""
    def f(bm, cuts, rng, W, H, rel, k):
        z0, z1 = h0 * H, h1 * H
        n = max(1, int((z1 - z0) / max(4.0, 0.3 * H)))
        seg = (z1 - z0) / n
        o = (0.45 + 0.35 * out) * rel
        cx = x * W + rng.uniform(-0.02, 0.02) * W
        for i in range(n):
            z = z0 + (i + 0.5) * seg
            ww = 0.5 * w * W * rng.uniform(0.8, 1.15)
            oo = o * rng.uniform(0.75, 1.15) * (0.75 if i == n - 1 else 1.0)
            c = (cx + rng.uniform(-0.25, 0.25) * ww, plane_y(z) - 0.35 * oo, z)
            lump_m(bm, rng, face_mat(rng.uniform(-0.05, 0.05), c), (ww, 0.5 * oo + 0.8, 0.58 * seg), chops=10, sub=3, boxy=0.75)
    return f


def f_columns(n):
    """Jointed rock: n pillars side by side, parted by upright joints cut deep; now and then a
    block fallen out of one (a cross joint)."""
    def f(bm, cuts, rng, W, H, rel, k):
        span = 0.86
        for i in range(n):
            x = -0.5 * span + (i + 0.5) * span / n
            f_rib(x, w=0.92 * span / n, out=rng.uniform(0.7, 1.7), h0=rng.uniform(0.02, 0.12), h1=rng.uniform(0.8, 0.97))(bm, cuts, rng, W, H, rel, k * 31 + i)
        for i in range(1, n):
            x = (-0.5 * span + i * span / n) * W + rng.uniform(-0.01, 0.01) * W
            cuts.append(cutter_m("cj%d_%d" % (k, i), face_mat(rng.uniform(-0.04, 0.04), (x, plane_y(0.5 * H) - 0.4 * rel, 0.5 * H)), (max(0.25, 0.012 * W), 1.6 * rel + 2.0, 0.92 * H)))
        for i in range(max(1, n // 2)):
            x = rng.uniform(-0.4, 0.4) * W; z = rng.uniform(0.25, 0.8) * H
            cuts.append(cutter_m("cx%d_%d" % (k, i), face_mat(rng.uniform(-0.1, 0.1), (x, plane_y(z) - 0.6 * rel, z)), (0.7 * span / n * W, 1.2 * rel + 1.0, max(0.3, 0.015 * H))))
    return f


def f_boss(x, h, w, hh, out=1.0, a=0.0):
    """A weathered BOSS (2026-12-10): a broad rounded mass of rock half sunk into the face at (x, h) of its
    width / height, w x hh of them across, standing out `out` x the relief's share; a few broad facets (the
    roundings that follow take their edges off). `a`: turned about the face's normal (radians)."""
    def f(bm, cuts, rng, W, H, rel, k):
        z = h * H + rng.uniform(-0.02, 0.02) * H
        o = 0.6 * out * rel * rng.uniform(0.9, 1.1)
        c = (x * W + rng.uniform(-0.02, 0.02) * W, plane_y(z) - 0.3 * o, z)
        lump_m(bm, rng, face_mat(a + rng.uniform(-0.12, 0.12), c), (0.5 * w * W, 0.5 * o + 0.8, 0.5 * hh * H), chops=5, sub=3, boxy=0.08)
    return f


def f_sheets(n, out=0.7, x0=-0.36, x1=0.36):
    """Sheeting (2026-12-10): n broad rounded slabs laid over each other down the face like scales, each a
    little proud of the one above - the curved, layered skin of weathered granite, not fins."""
    def f(bm, cuts, rng, W, H, rel, k):
        for i in range(n):
            z = (0.82 - 0.66 * (i + 0.5) / n) * H
            cx = (x0 + (x1 - x0) * rng.uniform(0.3, 0.7)) * W
            ww = (x1 - x0) * W * rng.uniform(0.45, 0.65)
            o = 0.45 * out * rel * (0.8 + 0.4 * i / max(1, n - 1))
            c = (cx, plane_y(z) - 0.35 * o, z)
            lump_m(bm, rng, face_mat(rng.uniform(-0.15, 0.15), c), (0.5 * ww, 0.5 * o + 0.6, 0.55 * H / n), chops=4, sub=3, boxy=0.25)
    return f


def f_strata(rake_deg, n, out=1.0, boxy=0.8):
    """Tilted strata: n beds whose edges run across the face at the rake (down to the right for a
    positive rake), each standing out by its own hardness, a shadowed groove under each. `out`: how far
    they stand out (x the relief's share)."""
    def f(bm, cuts, rng, W, H, rel, k):
        rel = rel * out
        a = math.radians(rake_deg)
        g = np.array([math.cos(a), -math.sin(a)])        # (the trace in (x, z))
        e = np.array([math.sin(a), math.cos(a)])         # (across the beds, upward)
        sp = 0.84 * min(W / max(abs(e[0]), 0.3), H / max(abs(e[1]), 0.3)) / (n + 0.4)
        sp = min(sp, 0.84 * H / n * 1.4)
        for i in range(n):
            s = (i - 0.5 * (n - 1)) * sp + rng.uniform(-0.12, 0.12) * sp
            cx, cz = e[0] * s, 0.5 * H + e[1] * s
            # (how long the bed's line through the window is)
            L = 1e9
            for d, lo, hi, p in ((g[0], -0.44 * W, 0.44 * W, cx), (g[1], 0.08 * H, 0.92 * H, cz)):
                if abs(d) > 1e-4:
                    t1, t2 = (lo - p) / d, (hi - p) / d
                    L = min(L, max(t1, t2) - min(t1, t2))
            L = (0.75 if boxy > 0.5 else 0.6) * L      # (round beds bulge further at their ends: kept inside the piece)
            if L < 2.0: continue
            t = 0.5 * sp * rng.uniform(0.85, 1.05)
            o = rel * rng.uniform(0.35, 0.75)
            sh = rng.uniform(-0.08, 0.08) * L
            c = (cx + g[0] * sh, plane_y(cz) - 0.3 * o, cz + g[1] * sh)
            lump_m(bm, rng, face_mat(a + rng.uniform(-0.03, 0.03), c), (0.5 * L, 0.5 * o + 0.9, t), chops=12 if boxy > 0.5 else 6, sub=3, boxy=boxy)
            # (the groove under it: the softer bed eaten back, in shadow)
            gc = (c[0] - e[0] * 0.75 * t, plane_y(c[2] - e[1] * 0.75 * t) - 0.2 * rel, c[2] - e[1] * 0.75 * t)
            cuts.append(cutter_m("sg%d_%d" % (k, i), face_mat(a, gc), (0.8 * L, 0.7 * rel + 0.5, max(0.2, 0.18 * t))))
    return f


def f_fracture(x, rake_deg=78.0, w=0.3):
    """A fracture line: a narrow cleft cut into the face along the rake."""
    def f(bm, cuts, rng, W, H, rel, k):
        a = math.radians(90.0 - rake_deg)
        cuts.append(cutter_m("fr%d" % k, face_mat(a, (x * W, plane_y(0.5 * H) - 0.5 * rel, 0.5 * H)), (max(w, 0.015 * W), 1.4 * rel + 0.6, 0.78 * H)))
    return f


def cliff_blockout(geo, W, H, feats):
    def fn(rng, seed):
        bm = bmesh.new()
        D = 0.16 * min(W, H) + 1.4                     # (shallow: on a ridge or a bulge a deep block would come out of the hill behind)
        rel = 0.10 * min(W, H) + 1.2                   # (0.6 m of it only brings the front out to the plane)
        ret = bmesh.ops.create_cube(bm, size=1.0)
        for v in ret["verts"]:
            x, y, z = v.co
            zz = (z + 0.5) * (H + 1.0) - 1.0
            yy = 0.6 + (y + 0.5) * (D - 0.6)
            v.co = Vector((x * W, yy + plane_y(zz), zz))
        cuts = []
        for k, f in enumerate(feats): f(bm, cuts, rng, W, H, rel, seed * 10 + k)
        big = max(W, H)
        lods, dense = ((40000, 9000, 2000), 2000000) if big > 25.0 else (((16000, 4000, 900), 1200000) if big > 10.0 else ((6000, 1600, 400), 500000))
        if QUICK: dense //= 4
        P = dict(style="cliff", geo=geo, W=W, H=H, relief=rel, lods=lods, dense=dense, **CLIFF_GEO[geo])
        P["pre"] = cliff_pillow(P, seed)
        return bm, cuts, P
    return fn


CLIFF_SHAPES = {   # per kind: (size + n, W, H, features)
    # (2026-12-10: the tall faces' kinds redone as big, rounded, weathered rock - see CLIFF_GEO. The ribs, the
    #  jointed pillars and the sharp-edged strata stood on the mountains' ridges as rows of spikes. Larger too:
    #  30 - 34 m, 15 - 20 m and 8 - 10 m against 22 - 26, 11 - 13 and 6 - 7: fewer pieces cover a face. The same
    #  names, sizes classes and triangle budgets per class, so nothing that places them changes.)
    "vert": [       # rounded buttresses: two or three broad bosses up the face, hollows between them
        ("l1", 30.0, 36.0, [f_boss(-0.24, 0.48, 0.36, 0.8, 1.2), f_boss(0.14, 0.55, 0.4, 0.84, 1.5), f_boss(-0.02, 0.86, 0.34, 0.22, 0.8),
                            f_boss(0.3, 0.3, 0.18, 0.4, 0.9)]),
        ("l2", 34.0, 32.0, [f_boss(-0.22, 0.52, 0.4, 0.78, 1.4), f_boss(0.2, 0.45, 0.36, 0.72, 1.2), f_boss(0.0, 0.18, 0.5, 0.22, 0.8),
                            f_notch(0.1, 0.25)]),
        ("m1", 15.0, 20.0, [f_boss(-0.17, 0.5, 0.46, 0.8, 1.3), f_boss(0.2, 0.44, 0.38, 0.66, 1.1)]),
        ("s1", 8.0, 10.0, [f_boss(0.0, 0.5, 0.72, 0.76, 1.2)]),
    ],
    "col": [        # granite: big rounded domes with curved sheets over them
        ("l1", 32.0, 34.0, [f_boss(-0.22, 0.38, 0.44, 0.56, 1.5), f_boss(0.18, 0.64, 0.48, 0.5, 1.4), f_boss(0.06, 0.18, 0.5, 0.24, 0.9),
                            f_sheets(3, 0.6)]),
        ("m1", 15.0, 20.0, [f_boss(-0.12, 0.38, 0.56, 0.52, 1.3), f_boss(0.16, 0.7, 0.5, 0.4, 1.1), f_sheets(2, 0.5)]),
        ("s1", 8.0, 10.0, [f_boss(0.0, 0.48, 0.74, 0.72, 1.3)]),
    ],
    "dipl": [       # tilted beds, thick and with rounded broken ends; a boss where the beds are worn through
        ("l1", 32.0, 32.0, [f_strata(-40.0, 4, 0.8, 0.25), f_boss(0.2, 0.3, 0.3, 0.3, 0.8), f_fracture(0.18, 80.0)]),
        ("m1", 16.0, 18.0, [f_strata(-40.0, 3, 0.8, 0.25)]),
        ("s1", 9.0, 10.0, [f_strata(-40.0, 2, 0.8, 0.25)]),
    ],
    "dipr": [
        ("l1", 32.0, 32.0, [f_strata(40.0, 4, 0.8, 0.25), f_boss(-0.2, 0.3, 0.3, 0.3, 0.8), f_fracture(-0.18, 80.0)]),
        ("m1", 16.0, 18.0, [f_strata(40.0, 3, 0.8, 0.25)]),
        ("s1", 9.0, 10.0, [f_strata(40.0, 2, 0.8, 0.25)]),
    ],
    "mass": [       # massive rock: swelling bosses, a soft fracture or two, a hollow at the foot
        ("l1", 34.0, 32.0, [f_boss(-0.18, 0.55, 0.5, 0.6, 1.1), f_boss(0.22, 0.35, 0.4, 0.45, 1.0), f_notch(-0.15, 0.3), f_fracture(0.2, 78.0)]),
        ("m1", 17.0, 17.0, [f_boss(0.0, 0.5, 0.6, 0.6, 1.1), f_fracture(0.1, 82.0)]),
        ("s1", 9.0, 9.0, [f_boss(0.0, 0.5, 0.7, 0.7, 1.0)]),
    ],
    "layer": [      # (wider than tall: bands along the bank, not a row of upright blocks)
        ("l1", 28.0, 14.0, [f_strata(5.0, 7, 0.55), f_fracture(0.22, 84.0, 0.2)]),
        ("m1", 16.0, 8.0, [f_strata(-4.0, 5, 0.55)]),
        ("s1", 9.0, 4.5, [f_strata(3.0, 3, 0.5)]),
    ],
}
CLIFFS = []
for gi, geo in enumerate(("vert", "col", "dipl", "dipr", "mass", "layer")):
    for si, (tag, W, H, feats) in enumerate(CLIFF_SHAPES[geo]):
        CLIFFS.append(("cliff_%s_%s" % (geo, tag), 501 + 20 * gi + 2 * si, cliff_blockout(geo, W, H, feats)))


# ---------------------------------------------------------------- geology ----------------
def geology_coarse(co, no, P, seed):
    """Beds, joints, blocks, weathered tops: moves the points level (faces) or upright (tops)."""
    tb = P["bed"]; amp = P.get("amp", 1.0)
    x, y, z = co[:, 0], co[:, 1], co[:, 2]
    zero = np.zeros(len(co))
    slow = vnoise(np.stack([x * 0.07 / tb, y * 0.07 / tb, zero], 1), seed + 1)
    zw = z + P.get("dip_x", 0.03) * x + P.get("dip_y", 0.0) * y + 0.9 * tb * (slow - 0.5)
    bc = zw / tb
    bc = bc + 0.40 * np.sin(bc * 1.7 + seed) + 0.9 * (vnoise(np.stack([bc * 0.37, zero, zero], 1), seed + 9) - 0.5)   # beds of uneven thickness
    bid = np.floor(bc); bf = bc - bid
    hard = hash3(bid, 0, 0, seed + 2)
    off = (hard - 0.55) * 2.0 * 0.16 * tb - np.where(hard < 0.25, 0.20 * tb, 0.0)
    parting = -0.07 * tb * (1.0 - sstep(0.0, 0.10, np.minimum(bf, 1.0 - bf)))
    th = P.get("joint_angle", 0.35 + 0.1 * (seed % 7))
    sj = P["joint"]
    wob = 0.6 * (vnoise(co * (0.13 / tb), seed + 5) - 0.5) + 0.2 * (vnoise(co * (0.5 / tb), seed + 8) - 0.5) + P.get("lean", 0.12) * z / sj
    u1 = (x * math.cos(th) + y * math.sin(th)) / sj + hash3(bid, 7, 0, seed) + wob
    u2 = (x * math.cos(th + 1.4) + y * math.sin(th + 1.4)) / (sj * 1.3) + hash3(bid, 9, 0, seed) - wob
    j1 = np.floor(u1); f1 = u1 - j1
    j2 = np.floor(u2); f2 = u2 - j2
    boff = (hash3(bid, j1, j2, seed + 3) - 0.5) * 2.0 * 0.10 * tb
    boff = boff - np.where(hash3(bid, j1, j2, seed + 4) < P.get("missing", 0.10), 0.30 * tb, 0.0)
    wj = 0.07 * tb
    g1 = 1.0 - sstep(0.0, wj, np.minimum(f1, 1.0 - f1) * sj)
    g2 = 1.0 - sstep(0.0, wj, np.minimum(f2, 1.0 - f2) * sj * 1.3)
    groove = -0.14 * tb * np.maximum(g1, g2)
    nh = np.sqrt(no[:, 0] ** 2 + no[:, 1] ** 2)
    side = sstep(0.2, 0.6, nh)
    dh = amp * side * (off + boff + parting + groove)
    inv = 1.0 / np.maximum(nh, 1e-6)
    co[:, 0] += no[:, 0] * inv * dh
    co[:, 1] += no[:, 1] * inv * dh
    top = sstep(0.5, 0.85, no[:, 2])
    hollow = fbm(np.stack([x / (2.2 * tb), y / (2.2 * tb), zero], 1), seed + 6, 3) - 0.5
    under = sstep(0.4, 0.8, -no[:, 2])
    co[:, 2] += amp * (top * (0.8 * groove + 0.45 * tb * hollow) + under * 0.8 * boff)


def geology_fine(co, no, P, seed):
    """The relief along the normal: lumps, laminations on the faces, hair cracks, pits."""
    s = P["bed"]; amp = P.get("amp", 1.0) * 0.5 + 0.5
    q = co / s
    nh = np.sqrt(no[:, 0] ** 2 + no[:, 1] ** 2)
    side = sstep(0.2, 0.6, nh)
    top = sstep(0.5, 0.85, no[:, 2])
    d = (fbm(q * 1.6, seed + 10, 4) - 0.5) * 0.10 * s
    lam = (vnoise(np.stack([q[:, 0] * 1.2, q[:, 1] * 1.2, q[:, 2] * 15.0], 1), seed + 11) - 0.5) * 0.04 * s * side
    r = fbm(q * 1.1 + 5.0, seed + 12, 3)
    crack = -(np.clip(1.0 - np.abs(2.0 * r - 1.0) * 10.0, 0.0, 1.0) ** 2) * 0.05 * s
    pit = -np.clip(vnoise(q * 8.0, seed + 13) - 0.74, 0.0, 1.0) * 0.14 * s
    co += no * ((d + lam + crack + pit) * amp * (1.0 - 0.5 * top))[:, None]


# ---------------------------------------------------------------- water-worn rock -----------
# (2026-11-28, the owner: "near the river the rocks can be much much smoother, carved by the
#  river, with horizontal marks from millions of years of erosion") - style "worn": no blocks,
# no joints, no cracks or pits. The shape is rounded first (worn_round: a smoothing of the fused
# block-out, so every edge the water ran over is a curve), then
#   * BANDS: level layers of uneven thickness, each its own hardness - the soft ones eaten back
#     in a smooth round groove, the hard ones standing as soft ribs; the depth wanders slowly
#     along the face, as the current reached each part;
#   * THE NOTCH: a deeper scoured hollow along the water line (P["notch"] m above the ground),
#     the rock above it a little overhanging;
#   * SCALLOPS: shallow dish-shaped hollows on the faces, drawn out along the flow (x);
#   * tops polished - only broad low swells and here and there a pothole;
# and in the fine pass only faint level laminations and a smooth grain.
def worn_round(ob, big, P):
    """Rounds the fused block-out: a coarse remesh and a Laplacian smoothing."""
    remesh(ob, big / 90.0)
    m = ob.modifiers.new("round", "SMOOTH")
    m.factor = 1.0
    m.iterations = int(P.get("round", 30))
    apply_mod(ob, m)


def geology_worn(co, no, P, seed):
    x, y, z = co[:, 0], co[:, 1], co[:, 2]
    zero = np.zeros(len(co))
    tb = P.get("band", 0.32)                      # (a band's mean thickness, m)
    A = P.get("band_amp", 0.07)                   # (how deep a soft band is eaten back, m)
    nh = np.sqrt(no[:, 0] ** 2 + no[:, 1] ** 2)
    side = sstep(0.15, 0.55, nh)
    top = sstep(0.55, 0.9, no[:, 2])
    # bands of uneven thickness, a little tilted and wavy
    slow = vnoise(np.stack([x * 0.05 / tb, y * 0.05 / tb, zero], 1), seed + 1)
    zw = z + P.get("dip_x", 0.02) * x + 0.6 * tb * (slow - 0.5)
    bc = zw / tb
    bc = bc + 0.35 * np.sin(bc * 1.3 + seed) + 0.8 * (vnoise(np.stack([bc * 0.31, zero, zero], 1), seed + 9) - 0.5)
    bid = np.floor(bc); bf = bc - bid
    hard = hash3(bid, 0, 0, seed + 2)
    reach = 0.45 + 0.55 * fbm(np.stack([x / (3.5 * tb), y / (3.5 * tb), z / (8.0 * tb)], 1), seed + 3, 3)   # (where the current ate more)
    groove = -A * (1.0 - hard) * reach * (0.5 - 0.5 * np.cos(2.0 * math.pi * bf))
    rib = A * 0.35 * hard * sstep(0.25, 0.5, np.minimum(bf, 1.0 - bf))
    # the notch along the water line, the rock above a little overhanging
    zn = P.get("notch", 0.45) + 0.08 * (vnoise(np.stack([x * 0.3, y * 0.3, zero], 1), seed + 4) - 0.5)
    wn = P.get("notch_w", 0.28)
    notch = -P.get("notch_amp", 0.16) * np.exp(-((z - zn) / wn) ** 2) * (0.6 + 0.4 * reach)
    # scallops drawn out along the flow
    sc = vnoise(np.stack([x * 0.9 / tb, y * 2.6 / tb, z * 2.6 / tb], 1), seed + 5)
    scallop = -0.35 * A * np.clip(sc - 0.45, 0.0, 1.0) * 2.0
    dh = side * (groove + rib + notch + scallop)
    co += no * dh[:, None]
    # tops: broad low swells, a pothole here and there
    swell = (fbm(np.stack([x / (6.0 * tb), y / (6.0 * tb), zero], 1), seed + 6, 2) - 0.5) * 0.5 * A
    pot = -np.clip(vnoise(np.stack([x * 0.45, y * 0.45, zero], 1), seed + 7) - 0.82, 0.0, 1.0) * 1.6 * A * 5.0
    co[:, 2] += top * (swell + pot)


def geology_worn_fine(co, no, P, seed):
    tb = P.get("band", 0.32)
    nh = np.sqrt(no[:, 0] ** 2 + no[:, 1] ** 2)
    side = sstep(0.15, 0.55, nh)
    q = co / tb
    lam = (vnoise(np.stack([q[:, 0] * 0.8, q[:, 1] * 0.8, q[:, 2] * 9.0], 1), seed + 11) - 0.5) * 0.010 * side
    grain = (fbm(q * 2.5, seed + 12, 3) - 0.5) * 0.008
    co += no * (lam + grain)[:, None]


def worn(blockout, **over):
    """A block-out made water-worn: its holes kept (the river carves arches too), its geology the
    worn style, its parameters overridden by `over`."""
    def fn(rng, seed):
        bm, cuts, P = blockout(rng, seed)
        P = dict(P)
        P.update(style="worn", warp=0.6 * P.get("warp", 1.0))
        P.update(over)
        return bm, cuts, P
    return fn


def blockout_whaleback(rng, seed):
    """A WHALEBACK: a long low rock the river has run over for ages - one stretched dome, a
    second lower one beside it, mostly under the ground."""
    bm = bmesh.new()
    lump(bm, rng, (0.0, 0.0, -0.2), (4.2, 2.3, 1.5), chops=5, sub=5, r=(0.0, 0.05, rng.uniform(-0.3, 0.3)))
    lump(bm, rng, (rng.uniform(2.4, 3.2), rng.uniform(-1.6, 1.6), -0.4), (2.2, 1.6, 1.0), chops=4, sub=4)
    return bm, [], dict(bed=0.30, joint=1.5, amp=0.3, warp=0.5, lods=(16000, 4000, 950))


def blockout_scoured_pillar(rng, seed):
    """A SCOURED PILLAR: an upright block standing in the current, narrowed at the water line."""
    bm = bmesh.new()
    lump(bm, rng, (0.0, 0.0, 1.1), (1.3, 1.1, 2.3), chops=6, sub=5, r=(rng.uniform(-0.08, 0.08), rng.uniform(-0.08, 0.08), rng.uniform(-3.1, 3.1)))
    lump(bm, rng, (0.0, 0.0, -0.6), (1.8, 1.5, 1.0), chops=5, sub=4)
    return bm, [], dict(bed=0.30, joint=1.5, amp=0.3, warp=0.5, lods=(16000, 4000, 950))


def blockout_bank_shelf(rng, seed):
    """A BANK SHELF: the edge of a bed of rock along the bank, level slabs stepping down to the
    water, their lips rounded off."""
    bm = bmesh.new()
    for k in range(3):
        lump(bm, rng, (rng.uniform(-0.4, 0.4), -0.9 * k, 0.35 - 0.38 * k), (4.6 - 0.5 * k, 1.6, 0.55), chops=9, sub=4,
             r=(rng.uniform(-0.04, 0.04), rng.uniform(-0.04, 0.04), rng.uniform(-0.1, 0.1)))
    lump(bm, rng, (0.0, 0.6, -0.6), (4.4, 2.2, 1.0))
    return bm, [], dict(bed=0.30, joint=1.5, amp=0.3, warp=0.5, lods=(16000, 4000, 950))


# The water-worn kit (--set worn -> assets/rocks/worn.rockf, bake 1024): for the river's banks and
# bed. Dense meshes at the full 2 million triangles - the bands and the notch are geometry.
_W = (18000, 4500, 1100)
WORN = [
    ("worn_whale1", 501, worn(blockout_whaleback, band=0.30, notch=0.40, lods=_W)),
    ("worn_whale2", 503, worn(blockout_whaleback, band=0.24, notch=0.30, band_amp=0.06, lods=_W)),
    ("worn_pillar1", 505, worn(blockout_scoured_pillar, band=0.28, notch=0.55, notch_amp=0.24, lods=_W)),
    ("worn_pillar2", 507, worn(blockout_scoured_pillar, band=0.36, notch=0.70, notch_amp=0.20, lods=_W)),
    ("worn_shelf1", 509, worn(blockout_bank_shelf, band=0.20, notch=0.15, band_amp=0.05, lods=_W)),
    ("worn_shelf2", 511, worn(blockout_bank_shelf, band=0.26, notch=0.25, lods=_W)),
    ("worn_outcrop", 513, worn(blockout_outcrop, band=0.30, notch=0.35, round=24, lods=_W)),
    ("worn_stack", 515, worn(blockout_stack, band=0.34, notch=0.45, round=20, lods=_W)),
    ("worn_arch", 517, worn(blockout_arch, band=0.40, notch=0.60, round=16, notch_amp=0.22, lods=_W)),
]


# ---------------------------------------------------------------- rocks in the sea ----------
# (2026-12-01, the owner: "a few realistic boulders and rocks in the ocean, also near the shore")
# --set sea -> assets/rocks/sea.rockf + sea_bake.bin (bake 1024); a seventh kit after the white
# sandstone (rock_formations_gpu.cpp, rock_bake.cpp; placed by rock_formations.cpp place_sea_rocks).
# Style "sea": hard rock the surf has worked on. z = 0 is the WATER LINE; every piece reaches 2.5 m
# and more under it. The fused block-out is rounded (less than the river's rocks: the sea breaks as
# well as polishes), then
#   * FACETS AND FRACTURES: broad planes where blocks came off, a few long open cracks;
#   * THE WAVE NOTCH: a scoured hollow just over the water line, the rock above standing out;
#   * THE SPLASH ZONE (0.2 m under to ~1.6 m over the water): pitted like a honeycomb - the small
#     hollows of salt weathering and limpets - densest low down, fading upward;
#   * under water smooth and swollen (weed-covered rock), on top broad swells and a rock pool;
# and in the fine pass grain everywhere, fine pits in the splash zone.
def geology_sea(co, no, P, seed):
    x, y, z = co[:, 0], co[:, 1], co[:, 2]
    zero = np.zeros(len(co))
    s = P.get("grain", 1.0)
    nh = np.sqrt(no[:, 0] ** 2 + no[:, 1] ** 2)
    side = sstep(0.15, 0.6, nh)
    top = sstep(0.55, 0.9, no[:, 2])
    above = sstep(-0.5, 0.4, z)                     # (0 well under water, 1 above it)
    q = co / s
    # facets: the cells of a coarse noise, each pushed in or out as a whole
    cell = np.floor(q * 0.55 + (fbm(q * 0.35, seed + 1, 2)[:, None] - 0.5) * 1.6)
    facet = (hash3(cell[:, 0], cell[:, 1], cell[:, 2], seed + 2) - 0.5) * 0.16 * s
    lumps = (fbm(q * 0.9, seed + 3, 4) - 0.5) * 0.22 * s
    # fractures: thin deep lines where a noise crosses its middle
    r1 = fbm(q * 0.45 + 7.0, seed + 4, 3)
    crack = -(np.clip(1.0 - np.abs(2.0 * r1 - 1.0) * 14.0, 0.0, 1.0) ** 2) * 0.11 * s
    r2 = fbm(np.stack([q[:, 0] * 0.8, q[:, 1] * 0.8, q[:, 2] * 0.25], 1) + 21.0, seed + 5, 3)
    crack2 = -(np.clip(1.0 - np.abs(2.0 * r2 - 1.0) * 18.0, 0.0, 1.0) ** 2) * 0.07 * s
    # the wave notch
    zn = P.get("notch", 0.35) + 0.12 * (vnoise(np.stack([x * 0.4, y * 0.4, zero], 1), seed + 6) - 0.5)
    notch = -P.get("notch_amp", 0.16) * np.exp(-((z - zn) / P.get("notch_w", 0.30)) ** 2) * side
    # the splash zone's honeycomb
    zone = sstep(-0.3, 0.1, z) * (1.0 - sstep(0.9, 1.9, z))
    pv = vnoise(q * 5.5, seed + 7)
    honey = -np.clip(pv - 0.52, 0.0, 1.0) * 0.20 * s * zone * (0.4 + 0.6 * fbm(q * 0.6 + 3.0, seed + 8, 2))
    dh = above * (facet + crack + crack2) * (1.0 - 0.6 * top) + lumps * (0.5 + 0.5 * above) + notch + honey
    co += no * dh[:, None]
    # tops: broad swells, a rock pool here and there
    swell = (fbm(np.stack([x * 0.35 / s, y * 0.35 / s, zero], 1), seed + 9, 2) - 0.5) * 0.10 * s
    pool = -np.clip(vnoise(np.stack([x * 0.55, y * 0.55, zero], 1), seed + 10) - 0.80, 0.0, 1.0) * 0.9 * s
    co[:, 2] += top * above * (swell + pool)


def geology_sea_fine(co, no, P, seed):
    s = P.get("grain", 1.0)
    z = co[:, 2]
    q = co / s
    zone = sstep(-0.3, 0.1, z) * (1.0 - sstep(1.0, 2.2, z))
    grain = (fbm(q * 3.0, seed + 11, 4) - 0.5) * 0.022 * s
    pits = -np.clip(vnoise(q * 16.0, seed + 12) - 0.60, 0.0, 1.0) * 0.07 * s * (0.25 + 0.75 * zone)
    hair = fbm(q * 1.7 + 11.0, seed + 13, 3)
    hairline = -(np.clip(1.0 - np.abs(2.0 * hair - 1.0) * 26.0, 0.0, 1.0) ** 2) * 0.018 * s * sstep(-0.2, 0.3, z)
    co += no * (grain + pits + hairline)[:, None]


def sea(radii_list, lods, **over):
    """A sea rock from lumps: (centre, radii, chops) each; z = 0 the water line."""
    def fn(rng, seed):
        bm = bmesh.new()
        for c, rad, chops in radii_list:
            lump(bm, rng, c, rad, chops=chops, sub=5, r=(rng.uniform(-0.12, 0.12), rng.uniform(-0.12, 0.12), rng.uniform(-3.1, 3.1)))
        P = dict(style="sea", bed=0.4, joint=2.0, amp=0.3, warp=0.5, round=12, lods=lods)
        P.update(over)
        return bm, [], P
    return fn


_S1 = (20000, 5000, 1200)
_S2 = (30000, 7500, 1800)
SEA = [
    # boulders: one stone each, two thirds of it showing
    ("sea_boulder1", 701, sea([((0.0, 0.0, 0.2), (2.3, 1.9, 2.9), 7)], _S1)),
    ("sea_boulder2", 703, sea([((0.0, 0.0, 0.0), (3.2, 2.3, 2.7), 8), ((1.6, 0.9, -0.9), (1.8, 1.5, 1.8), 5)], _S1, round=16)),
    ("sea_boulder3", 705, sea([((0.0, 0.0, -0.3), (1.7, 1.5, 2.4), 6)], _S1, round=18, notch_amp=0.12)),
    # a skerry: a low reef the swell washes over
    ("sea_skerry", 707, sea([((0.0, 0.0, -1.2), (6.5, 3.6, 2.3), 9), ((3.4, 1.0, -1.1), (3.2, 2.4, 2.6), 7), ((-3.6, -0.8, -1.5), (3.0, 2.2, 2.1), 6),
                             ((0.8, -1.6, -1.0), (2.2, 1.6, 2.3), 6)], _S2, round=10)),
    # a crag: a taller broken rock, 6 m over the water
    ("sea_crag", 709, sea([((0.0, 0.0, 1.2), (3.0, 2.5, 5.0), 10), ((1.9, 0.6, -0.4), (2.4, 2.0, 3.2), 8), ((-1.6, 1.2, -0.8), (2.2, 1.9, 2.4), 7),
                           ((0.4, -2.0, -1.2), (1.9, 1.5, 1.9), 6)], _S2, round=8, notch_amp=0.22, grain=1.3)),
    # a group: five stones against each other
    ("sea_group", 711, sea([((0.0, 0.0, -0.2), (2.2, 1.8, 2.6), 7), ((2.9, 0.7, -0.7), (1.6, 1.4, 1.9), 6), ((-2.4, 1.4, -0.9), (1.5, 1.2, 1.7), 6),
                            ((0.9, -2.4, -1.0), (1.3, 1.1, 1.5), 5), ((-1.3, -2.0, -1.1), (1.0, 0.9, 1.3), 5), ((0.0, 0.0, -2.2), (4.6, 3.8, 1.3), 6)], _S2, round=12)),
]


# ---------------------------------------------------------------- white sandstone ------------
# (2026-12-01, the owner: "large areas of white sandstone formations ... really high-res ones ...
#  near the river") - style "sand", --set sand -> assets/rocks/sand.rockf + sand_bake.bin (bake
# 1024, the dense meshes at 3 - 4 million triangles). Wind-eroded cross-bedded sandstone:
#   * SETS: beds 0.9 - 2.4 m thick whose bounding surfaces wave slowly; each set its own
#     hardness - soft ones eaten back, hard ones standing as ledges (the butte's steps);
#   * CROSS-BEDDING inside each set: laminae 12 - 18 cm apart, dipping 17 - 29 degrees in a
#     direction of the set's own, curved into TROUGHS (festoons) and truncated where one trough
#     cuts the next - etched by the wind into fine ribs and grooves, so the flowing wave-like
#     lines show on faces and on the slickrock's tops alike;
#   * SCOOPS: broad wind-carved hollows; the shape rounded first (worn_round), so every edge flows;
#   * TAFONI: honeycomb weathering - cells hollowed out of a face with thin walls between them
#     (Worley cells: F2 - F1 small = a wall), in patches on the lower faces;
#   * POTHOLES on the domes' tops.
# THE BAKE's third layer carries, instead of the ground's weight on tops, the ALBEDO's key
# (sand_tone): 0 .. 0.55 the beds' colour (cream-white, pale pink, ochre - per set, per lamina,
# iron bands), 0.6 .. 1 DESERT VARNISH (dark streaks hanging from rims down steep faces). The
# game's shader (rock_form.glsl rf_sand_colour, normal index -11) turns the key into colour.
def worley(p, seed):
    """F1, F2 of a cellular noise at points p (N, 3), in cell units."""
    f = np.floor(p).astype(np.int64)
    F1 = np.full(len(p), 1e9); F2 = np.full(len(p), 1e9)
    for dx in (-1, 0, 1):
        for dy in (-1, 0, 1):
            for dz in (-1, 0, 1):
                cx, cy, cz = f[:, 0] + dx, f[:, 1] + dy, f[:, 2] + dz
                o = np.stack([hash3(cx, cy, cz, seed), hash3(cx, cy, cz, seed + 1), hash3(cx, cy, cz, seed + 2)], 1)
                d2 = ((np.stack([cx, cy, cz], 1) + o - p) ** 2).sum(1)
                F2 = np.where(d2 < F1, F1, np.minimum(F2, d2))
                F1 = np.minimum(F1, d2)
    return np.sqrt(F1), np.sqrt(F2)


def sand_field(x, y, z, P, seed):
    """The sandstone's structure at points: the set (id, place 0..1 through it) and the lamina's
    coordinate (one unit = one lamina) - trough cross-bedding."""
    tset = P.get("set", 1.8); L = P.get("trough", 11.0); lsp = P.get("lam", 0.16)
    zero = np.zeros(len(x))
    warp = (fbm(np.stack([x / 35.0, y / 35.0, zero], 1), seed + 31, 3) - 0.5) * 1.2 * tset
    sc = (z + warp + P.get("dip_x", 0.0) * x) / tset
    sid = np.floor(sc); fs = sc - sid
    ang = hash3(sid, 1, 0, seed) * 2.0 * math.pi
    dip = 0.30 + 0.25 * hash3(sid, 2, 0, seed)
    u = x * np.cos(ang) + y * np.sin(ang) + 2.5 * (vnoise(np.stack([x / 9.0, y / 9.0, sid * 3.1], 1), seed + 32) - 0.5)
    uu = u / L + hash3(sid, 3, 0, seed) * 7.0
    fa = uu - np.floor(uu)
    bowl = (2.0 * fa - 1.0) ** 2
    lam_h = fs * tset + dip * L * fa * 0.5 - 0.35 * tset * bowl
    lp = lam_h / lsp + 0.6 * (vnoise(np.stack([x * 0.4, y * 0.4, z * 0.4], 1), seed + 35) - 0.5)
    return sid, fs, lp


def geology_sand(co, no, P, seed):
    x, y, z = co[:, 0], co[:, 1], co[:, 2]
    nh = np.sqrt(no[:, 0] ** 2 + no[:, 1] ** 2)
    side = sstep(0.15, 0.55, nh)
    top = sstep(0.5, 0.85, no[:, 2])
    sid, fs, lp = sand_field(x, y, z, P, seed)
    lid = np.floor(lp); lf = lp - lid
    hl = hash3(lid, sid, 4, seed)
    lam = P.get("lam_amp", 0.04) * ((0.55 + 0.45 * hl) * (0.5 - 0.5 * np.cos(2.0 * math.pi * lf)) - 0.5)
    bound = -P.get("bound_amp", 0.10) * (1.0 - sstep(0.0, 0.05, np.minimum(fs, 1.0 - fs)))
    hs = hash3(sid, 5, 0, seed)
    setoff = (hs - 0.5) * P.get("set_amp", 0.25)
    scoop = (fbm(co / P.get("scoop", 6.0), seed + 33, 3) - 0.5) * P.get("scoop_amp", 0.5)
    dh = lam * (side + 0.6 * top) + bound * (side + 0.4 * top) + side * (setoff + scoop)
    ta = P.get("tafoni", 0.0)
    if ta > 0.0:
        mask = side * (1.0 - top) * sstep(0.42, 0.58, fbm(co / 4.0, seed + 34, 2)) * (1.0 - sstep(0.55, 0.9, z / max(float(z.max()), 1.0)))
        idx = np.nonzero(mask > 0.01)[0]
        if len(idx):
            F1, F2 = worley(co[idx] / P.get("cell", 0.7), seed + 40)
            cav = sstep(0.04, 0.35, F2 - F1)
            dh[idx] -= ta * cav * mask[idx] * (0.6 + 0.4 * hash3(np.floor(co[idx, 0] / 3.0), np.floor(co[idx, 2] / 3.0), 9, seed))
        log("  tafoni on %d points" % len(idx))
    pot = -np.clip(vnoise(np.stack([x / 3.5, y / 3.5, np.zeros(len(x))], 1), seed + 36) - 0.8, 0.0, 1.0) * 5.0 * P.get("pot", 0.3) * top
    dh += pot
    co += no * dh[:, None]


def geology_sand_fine(co, no, P, seed):
    x, y, z = co[:, 0], co[:, 1], co[:, 2]
    nh = np.sqrt(no[:, 0] ** 2 + no[:, 1] ** 2)
    side = sstep(0.15, 0.55, nh)
    sid, fs, lp = sand_field(x, y, z, P, seed)
    fine = (0.5 - 0.5 * np.cos(2.0 * math.pi * lp * 3.0)) - 0.5
    grain = fbm(co / 0.07, seed + 37, 2) - 0.5
    co += no * (0.008 * fine * (0.4 + 0.6 * side) + 0.005 * grain)[:, None]


def sand_tone(pos, nrm, P, seed, zmax):
    """The albedo's key at baked points (Blender axes): 0..0.55 the beds' colour, 0.6..1 varnish."""
    x, y, z = pos[:, 0], pos[:, 1], pos[:, 2]
    sid, fs, lp = sand_field(x, y, z, P, seed)
    hs = hash3(sid, 6, 0, seed); hv = hash3(sid, 7, 0, seed)
    base = np.where(hs < 0.55, 0.02 + 0.10 * hv, np.where(hs < 0.85, 0.24 + 0.10 * hv, 0.42 + 0.12 * hv))
    base = base + 0.06 * (hash3(np.floor(lp), sid, 8, seed) - 0.5)
    lb = np.sin(z * 2.1 + 3.0 * vnoise(pos / 5.0, seed + 51)) * 0.5 + 0.5          # (iron bands across the laminae)
    base = base + 0.09 * sstep(0.72, 0.95, lb)
    base = base * (1.0 - 0.5 * sstep(0.6, 0.9, nrm[:, 2]))                           # (tops bleached)
    base = np.clip(base, 0.0, 0.55)
    # (a hoodoo's CAPROCK: the harder, iron-cemented bed that shields the column - ochre, darker in
    #  its laminae, not the column's cream; P["caps"] from hoodoo())
    for cx, cy, cz, cr in P.get("caps", []):
        dxy = np.sqrt((x - cx) ** 2 + (y - cy) ** 2)
        m = sstep(cr + 0.4, cr - 0.2, dxy) * sstep(1.05, 0.7, np.abs(z - cz))
        cap = 0.50 + 0.05 * (hash3(np.floor(lp), sid, 10, seed) - 0.5)
        base = base * (1.0 - m) + cap * m
    nh = np.sqrt(nrm[:, 0] ** 2 + nrm[:, 1] ** 2)
    face = sstep(0.55, 0.88, nh)
    streak = vnoise(np.stack([x * 0.9, y * 0.9, z * 0.06], 1), seed + 52)
    s2 = fbm(pos / 4.0, seed + 53, 2)
    v = face * sstep(0.55, 0.78, streak) * sstep(0.35, 0.62, s2) * sstep(0.15 * zmax, 0.55 * zmax, z) * P.get("varnish", 1.0)
    k = sstep(0.05, 0.25, v)
    return np.clip(base * (1.0 - k) + (0.6 + 0.4 * v) * k, 0.0, 1.0)


def sand(**P0):
    def deco(fn):
        def f(rng, seed):
            bm, cuts, P = fn(rng, seed)
            Q = dict(style="sand", warp=0.5, bed=1.0, joint=3.0, round=20, seed=seed)
            Q.update(P0); Q.update(P)
            return bm, cuts, Q
        return f
    return deco


@sand(set=2.4, lam=0.16, lam_amp=0.045, bound_amp=0.10, set_amp=0.18, scoop=7.0, scoop_amp=0.5, round=30, pot=0.5, dense=3500000, lods=(50000, 12000, 2600))
def blockout_sand_dome(rng, seed):
    """SLICKROCK DOMES: one broad dome and two smaller ones grown into it, a joint or two between."""
    bm = bmesh.new()
    lump(bm, rng, (0.0, 0.0, -2.0), (13.0, 10.0, 8.5), chops=3, sub=5, r=(0.0, 0.0, rng.uniform(-0.4, 0.4)))
    lump(bm, rng, (9.0, 4.0, -1.5), (7.0, 6.0, 5.5), chops=3, sub=4, r=(0.0, 0.0, rng.uniform(-3.0, 3.0)))
    lump(bm, rng, (-8.5, -3.5, -1.8), (6.0, 5.0, 4.5), chops=3, sub=4, r=(0.0, 0.0, rng.uniform(-3.0, 3.0)))
    cuts = [cutter_box("j0", (3.0, 0.0, 3.0), (0.5, 30.0, 9.0), (0.0, 0.0, 0.3)),
            cutter_box("j1", (-5.0, 0.0, 3.0), (0.4, 30.0, 9.0), (0.0, 0.0, -0.5))]
    return bm, cuts, {}


@sand(set=2.0, lam=0.14, lam_amp=0.05, bound_amp=0.10, set_amp=0.15, scoop=9.0, scoop_amp=0.4, round=34, pot=0.8, dense=3000000, lods=(45000, 10000, 2200))
def blockout_sand_pavement(rng, seed):
    """A LOW SLICKROCK SPREAD: a wide whaleback with three small domes on it."""
    bm = bmesh.new()
    lump(bm, rng, (0.0, 0.0, -2.5), (16.0, 12.0, 4.5), chops=3, sub=5, r=(0.0, 0.0, rng.uniform(-0.4, 0.4)))
    for k in range(3):
        a = k * math.tau / 3 + rng.uniform(-0.4, 0.4)
        r = rng.uniform(3.0, 4.5)
        lump(bm, rng, (7.0 * math.cos(a), 5.0 * math.sin(a), 0.2), (r, r * 0.85, r * 0.75), chops=2, sub=4, r=(rng.uniform(-0.06, 0.06), rng.uniform(-0.06, 0.06), rng.uniform(-3.0, 3.0)))
    return bm, [], {}


@sand(set=1.6, lam=0.12, lam_amp=0.07, bound_amp=0.14, set_amp=0.25, trough=9.0, scoop=5.0, scoop_amp=0.6, round=26, dense=3500000, lods=(50000, 12000, 2600))
def blockout_sand_wave(rng, seed):
    """THE WAVE: a long ridge of cross-bedded rock scooped out by the wind - the laminae run in
    flowing curves over its bowls."""
    bm = bmesh.new()
    lump(bm, rng, (0.0, 0.0, -1.0), (15.0, 6.0, 6.5), chops=4, sub=5, r=(0.0, 0.0, rng.uniform(-0.2, 0.2)))
    lump(bm, rng, (6.0, 2.0, -1.0), (8.0, 5.0, 5.0), chops=3, sub=4, r=(rng.uniform(-0.06, 0.06), rng.uniform(-0.06, 0.06), rng.uniform(-3.0, 3.0)))
    lump(bm, rng, (-7.0, 1.5, -1.2), (7.0, 5.0, 4.6), chops=3, sub=4, r=(rng.uniform(-0.06, 0.06), rng.uniform(-0.06, 0.06), rng.uniform(-3.0, 3.0)))
    cuts = [cutter_ball("s0", rng, (2.0, -6.5, 3.0), (7.0, 3.5, 4.5), seed=seed),
            cutter_ball("s1", rng, (-8.0, -5.5, 2.0), (4.0, 3.0, 3.0), seed=seed + 3),
            cutter_ball("s2", rng, (9.0, 6.0, 3.6), (4.5, 3.0, 3.2), seed=seed + 5)]
    return bm, cuts, {}


def hoodoo(bm, rng, bx, by, h, r, caps=1):
    """Returns its caps (x, y, the cap's middle height, radius) - the bake colours them as caprock (sand_tone)."""
    out = []
    lump(bm, rng, (bx, by, 0.6), (r * 1.8, r * 1.6, 2.2), chops=5, sub=4, r=(rng.uniform(-0.06, 0.06), rng.uniform(-0.06, 0.06), rng.uniform(-3.0, 3.0)))
    lump(bm, rng, (bx, by, h * 0.42), (r, r * 0.9, h * 0.45), chops=6, sub=4, r=(rng.uniform(-0.05, 0.05), rng.uniform(-0.05, 0.05), rng.uniform(-3.0, 3.0)))
    lump(bm, rng, (bx, by, h * 0.80), (r * 0.6, r * 0.55, h * 0.12), chops=4, sub=3, r=(rng.uniform(-0.06, 0.06), rng.uniform(-0.06, 0.06), rng.uniform(-3.0, 3.0)))
    for c in range(caps):
        zc = h * (0.93 if c == 0 else 0.62)
        lump_m(bm, rng, Matrix.Translation(Vector((bx + rng.uniform(-0.2, 0.2), by + rng.uniform(-0.2, 0.2), zc))) @ Matrix.Rotation(rng.uniform(-0.08, 0.08), 4, "X") @ Matrix.Rotation(rng.uniform(-3.0, 3.0), 4, "Z"),
               (r * 1.35, r * 1.2, 0.55 + 0.1 * c), chops=9, sub=3, boxy=0.45)
        out.append((bx, by, zc, r * 1.35 + 0.5))
    return out


@sand(set=0.9, lam=0.12, lam_amp=0.03, bound_amp=0.08, set_amp=0.35, scoop=3.0, scoop_amp=0.25, round=10, dense=3000000, lods=(45000, 10000, 2200))
def blockout_sand_hoodoos(rng, seed):
    """HOODOOS: three columns of banded rock on a common apron, each with a harder cap on a
    narrow neck."""
    bm = bmesh.new()
    lump(bm, rng, (0.0, 0.0, -0.8), (7.5, 4.5, 1.6), chops=5, sub=4, r=(rng.uniform(-0.06, 0.06), rng.uniform(-0.06, 0.06), rng.uniform(-3.0, 3.0)))
    caps = []
    for bx, by, h, r in ((-3.5, 0.5, 10.0, 1.3), (1.0, -0.6, 13.0, 1.5), (4.6, 1.2, 8.0, 1.1)):
        caps += hoodoo(bm, rng, bx, by, h, r)
    return bm, [], {"caps": caps}


@sand(set=1.1, lam=0.13, lam_amp=0.03, bound_amp=0.09, set_amp=0.40, scoop=3.5, scoop_amp=0.3, round=10, dense=2500000, lods=(36000, 8000, 1800))
def blockout_sand_hoodoo_tall(rng, seed):
    """ONE TALL HOODOO, 15 m, two caps (the lower half undercut)."""
    bm = bmesh.new()
    caps = hoodoo(bm, rng, 0.0, 0.0, 15.0, 1.8, caps=2)
    lump(bm, rng, (0.0, 0.0, -0.6), (4.5, 4.0, 1.5), chops=5, sub=4, r=(rng.uniform(-0.06, 0.06), rng.uniform(-0.06, 0.06), rng.uniform(-3.0, 3.0)))
    return bm, [], {"caps": caps}


@sand(set=1.3, lam=0.18, lam_amp=0.035, bound_amp=0.12, set_amp=0.70, scoop=8.0, scoop_amp=0.6, round=8, tafoni=0.25, cell=0.8, dense=4000000, lods=(60000, 14000, 3000))
def blockout_sand_butte(rng, seed):
    """A BUTTE: tiers of rock stepping back, a hard cap, a talus apron, alcoves in its faces."""
    bm = bmesh.new()
    lump(bm, rng, (0.0, 0.0, -1.5), (19.0, 16.0, 3.5), chops=6, sub=4, r=(rng.uniform(-0.06, 0.06), rng.uniform(-0.06, 0.06), rng.uniform(-3.0, 3.0)))
    box(bm, (0.0, 0.0, 1.0), (30.0, 25.0, 6.0), (0.0, 0.0, 0.05))
    box(bm, (0.5, 0.8, 6.5), (24.0, 19.0, 5.5), (0.02, -0.02, 0.12))
    box(bm, (1.0, 1.2, 11.0), (19.0, 15.0, 4.5), (-0.02, 0.0, 0.2))
    box(bm, (1.2, 1.4, 14.5), (18.0, 14.0, 2.6), (0.0, 0.02, 0.22))
    cuts = [cutter_ball("a0", rng, (-6.0, -10.5, 4.0), (4.0, 3.0, 3.0), seed=seed),
            cutter_ball("a1", rng, (8.0, 9.0, 9.0), (3.5, 3.0, 2.6), seed=seed + 3),
            cutter_box("g0", (11.5, -7.0, 8.0), (2.2, 6.0, 20.0), (0.0, 0.0, 0.6))]
    return bm, cuts, {}


@sand(set=1.8, lam=0.17, lam_amp=0.035, bound_amp=0.12, set_amp=0.50, scoop=10.0, scoop_amp=0.8, round=8, tafoni=0.3, cell=0.9, dense=4000000, lods=(60000, 14000, 3000))
def blockout_sand_mesa(rng, seed):
    """A MESA: a broad flat-topped block, its rim broken, alcoves and a gully in its walls."""
    bm = bmesh.new()
    box(bm, (0.0, 0.0, 5.0), (46.0, 32.0, 14.0), (0.0, 0.0, 0.03))
    lump(bm, rng, (0.0, 0.0, -1.5), (27.0, 20.0, 3.5), chops=6, sub=4, r=(rng.uniform(-0.06, 0.06), rng.uniform(-0.06, 0.06), rng.uniform(-3.0, 3.0)))
    for k in range(4):
        a = k * math.tau / 4 + 0.6 + rng.uniform(-0.3, 0.3)
        lump(bm, rng, (21.0 * math.cos(a), 14.0 * math.sin(a), 6.0), (5.0, 4.5, 6.5), chops=6, sub=3, r=(rng.uniform(-0.06, 0.06), rng.uniform(-0.06, 0.06), rng.uniform(-3.0, 3.0)))
    cuts = [cutter_ball("a0", rng, (-12.0, -16.5, 4.5), (5.0, 3.5, 3.6), seed=seed),
            cutter_ball("a1", rng, (10.0, -16.0, 7.0), (4.0, 3.0, 3.0), seed=seed + 3),
            cutter_ball("a2", rng, (23.5, 3.0, 5.0), (3.0, 4.5, 3.4), seed=seed + 5),
            cutter_box("g0", (-3.0, 15.5, 8.0), (3.0, 8.0, 22.0), (0.0, 0.0, 0.4))]
    return bm, cuts, {}


@sand(set=1.5, lam=0.15, lam_amp=0.05, bound_amp=0.10, set_amp=0.25, scoop=5.0, scoop_amp=0.4, round=16, dense=3500000, lods=(50000, 12000, 2600))
def blockout_sand_arch(rng, seed):
    """AN ARCH: a fin of rock with a window worn through it, 9 m wide."""
    bm = bmesh.new()
    box(bm, (0.0, 0.0, 6.0), (28.0, 6.0, 14.0), (0.0, 0.0, 0.03))
    lump(bm, rng, (-9.0, 0.3, 11.0), (5.5, 3.6, 3.0), chops=4, sub=4, r=(rng.uniform(-0.06, 0.06), rng.uniform(-0.06, 0.06), rng.uniform(-3.0, 3.0)))
    lump(bm, rng, (8.0, -0.3, 11.5), (6.0, 3.5, 2.8), chops=4, sub=4, r=(rng.uniform(-0.06, 0.06), rng.uniform(-0.06, 0.06), rng.uniform(-3.0, 3.0)))
    lump(bm, rng, (0.0, 0.0, -0.8), (15.0, 5.0, 2.0), chops=5, sub=4, r=(rng.uniform(-0.06, 0.06), rng.uniform(-0.06, 0.06), rng.uniform(-3.0, 3.0)))
    cuts = [cutter_tunnel("a0", (1.0, 0.0, 3.8), 4.8, 14.0, 1.25),
            cutter_box("a1", (1.0, 0.0, -1.6), (9.0, 14.0, 4.0))]
    return bm, cuts, {}


@sand(set=1.0, lam=0.12, lam_amp=0.03, bound_amp=0.08, set_amp=0.2, scoop=3.0, scoop_amp=0.3, round=14, tafoni=0.45, cell=0.6, dense=3000000, lods=(40000, 10000, 2200))
def blockout_sand_tafoni(rng, seed):
    """A HONEYCOMBED BLOCK: a rounded mass whose faces are eaten into cells, an alcove under it."""
    bm = bmesh.new()
    lump(bm, rng, (0.0, 0.0, 1.5), (6.5, 4.0, 4.5), chops=6, sub=4, r=(rng.uniform(-0.06, 0.06), rng.uniform(-0.06, 0.06), rng.uniform(-3.0, 3.0)))
    lump(bm, rng, (3.0, 1.0, 0.5), (4.0, 3.0, 3.0), chops=5, sub=4, r=(rng.uniform(-0.06, 0.06), rng.uniform(-0.06, 0.06), rng.uniform(-3.0, 3.0)))
    cuts = [cutter_ball("a0", rng, (-1.0, -4.0, 2.0), (3.0, 2.0, 2.2), seed=seed)]
    return bm, cuts, {}


@sand(set=1.4, lam=0.14, lam_amp=0.045, bound_amp=0.10, set_amp=0.25, scoop=4.0, scoop_amp=0.4, round=22, dense=3500000, lods=(50000, 12000, 2600))
def blockout_sand_fins(rng, seed):
    """FINS: three narrow parallel walls of rock, rounded on top, passages between them."""
    bm = bmesh.new()
    for k in (-1, 0, 1):
        h = rng.uniform(8.0, 11.0)
        box(bm, (k * 4.6, rng.uniform(-1.0, 1.0), 0.5 * h - 1.0), (2.4, rng.uniform(15.0, 19.0), h + 2.0), (0.0, rng.uniform(-0.04, 0.04), rng.uniform(-0.08, 0.08)))
        lump(bm, rng, (k * 4.6, 0.0, h - 1.0), (1.4, 7.5, 1.4), chops=3, sub=4)
    lump(bm, rng, (0.0, 0.0, -1.0), (8.0, 10.0, 1.8), chops=4, sub=4)
    return bm, [], {}


# BIG BOULDERS (2026-12-01, fourth pass - the owner: "no pillars, only big boulders"): rounded,
# layered, wind-worn blocks of 4 - 12 m - the beds show as ribs and ledges on them, the wind has
# scooped their feet and rounded every edge.
@sand(set=1.3, lam=0.14, lam_amp=0.045, bound_amp=0.11, set_amp=0.30, scoop=4.5, scoop_amp=0.45, round=24, pot=0.4, dense=2500000, lods=(40000, 9000, 2000))
def blockout_sand_boulder_round(rng, seed):
    """A BIG ROUNDED BOULDER, 9 x 7 m, 5.5 m high: one worn mass with a smaller one grown into its
    side, its foot scooped by the wind."""
    bm = bmesh.new()
    lump(bm, rng, (0.0, 0.0, 1.8), (4.6, 3.6, 3.4), chops=4, sub=5, r=(rng.uniform(-0.05, 0.05), rng.uniform(-0.05, 0.05), rng.uniform(-3.0, 3.0)))
    lump(bm, rng, (3.2, 1.6, 0.8), (2.6, 2.2, 2.2), chops=3, sub=4, r=(0.0, 0.0, rng.uniform(-3.0, 3.0)))
    cuts = [cutter_ball("s0", rng, (-1.0, -4.3, 0.6), (3.2, 1.6, 1.4), seed=seed)]
    return bm, cuts, {}


@sand(set=1.1, lam=0.15, lam_amp=0.04, bound_amp=0.12, set_amp=0.45, scoop=5.0, scoop_amp=0.4, round=12, tafoni=0.18, cell=0.7, dense=2500000, lods=(40000, 9000, 2000))
def blockout_sand_boulder_block(rng, seed):
    """A LAYERED BLOCK, 11 x 7 m, 6.5 m high: a squared mass of beds, a narrower tier on it, the
    soft beds eaten back into ledges."""
    bm = bmesh.new()
    lump_m(bm, rng, Matrix.Translation(Vector((0.0, 0.0, 2.0))) @ Matrix.Rotation(rng.uniform(-0.05, 0.05), 4, "X") @ Matrix.Rotation(rng.uniform(-3.0, 3.0), 4, "Z"),
           (5.6, 3.6, 3.2), chops=6, sub=4, boxy=0.55)
    lump_m(bm, rng, Matrix.Translation(Vector((0.8, 0.3, 5.0))) @ Matrix.Rotation(rng.uniform(-0.06, 0.06), 4, "Y") @ Matrix.Rotation(rng.uniform(-0.3, 0.3), 4, "Z"),
           (3.6, 2.6, 1.5), chops=5, sub=4, boxy=0.45)
    return bm, [], {}


@sand(set=1.5, lam=0.15, lam_amp=0.045, bound_amp=0.10, set_amp=0.25, scoop=5.0, scoop_amp=0.4, round=20, pot=0.4, dense=2500000, lods=(40000, 9000, 2000))
def blockout_sand_boulder_split(rng, seed):
    """A SPLIT BOULDER, 10 x 8 m, 5 m high: one rounded mass cracked along a joint, the two halves
    a little apart."""
    bm = bmesh.new()
    lump(bm, rng, (0.0, 0.0, 1.5), (5.0, 4.0, 3.5), chops=4, sub=5, r=(rng.uniform(-0.04, 0.04), rng.uniform(-0.04, 0.04), rng.uniform(-3.0, 3.0)))
    cuts = [cutter_box("j0", (0.6, 0.0, 2.0), (0.9, 14.0, 10.0), (0.0, 0.08, 0.25))]
    return bm, cuts, {}


@sand(set=1.2, lam=0.14, lam_amp=0.04, bound_amp=0.10, set_amp=0.30, scoop=4.0, scoop_amp=0.4, round=22, dense=2500000, lods=(40000, 9000, 2000))
def blockout_sand_boulder_pile(rng, seed):
    """A PILE OF BOULDERS, 12 x 8 m: three rounded blocks of 4 - 7 m leaning together."""
    bm = bmesh.new()
    lump(bm, rng, (-2.2, 0.0, 1.4), (3.6, 3.0, 2.9), chops=4, sub=4, r=(rng.uniform(-0.08, 0.08), rng.uniform(-0.08, 0.08), rng.uniform(-3.0, 3.0)))
    lump(bm, rng, (2.6, 1.0, 1.0), (2.9, 2.4, 2.3), chops=4, sub=4, r=(rng.uniform(-0.1, 0.1), rng.uniform(-0.1, 0.1), rng.uniform(-3.0, 3.0)))
    lump(bm, rng, (0.8, -2.6, 0.6), (2.2, 2.0, 1.8), chops=3, sub=4, r=(rng.uniform(-0.1, 0.1), rng.uniform(-0.1, 0.1), rng.uniform(-3.0, 3.0)))
    return bm, [], {}


# The kit the game loads (--set sand). The pillars - the hoodoos, the tall hoodoo, the fins, the
# arch - and the wave ridge and the mesa stay in this script but out of the kit (the owner, fourth
# pass: big boulders only); SAND_ALL has them all.
SAND = [
    ("sand_dome", 601, blockout_sand_dome),
    ("sand_pavement", 603, blockout_sand_pavement),
    ("sand_butte", 611, blockout_sand_butte),
    ("sand_tafoni", 617, blockout_sand_tafoni),
    ("sand_boulder_round", 621, blockout_sand_boulder_round),
    ("sand_boulder_block", 623, blockout_sand_boulder_block),
    ("sand_boulder_split", 625, blockout_sand_boulder_split),
    ("sand_boulder_pile", 627, blockout_sand_boulder_pile),
]
SAND_ALL = SAND + [
    ("sand_wave", 605, blockout_sand_wave),
    ("sand_hoodoos", 607, blockout_sand_hoodoos),
    ("sand_hoodoo_tall", 609, blockout_sand_hoodoo_tall),
    ("sand_mesa", 613, blockout_sand_mesa),
    ("sand_arch", 615, blockout_sand_arch),
    ("sand_fins", 619, blockout_sand_fins),
]


# ---------------------------------------------------------------- game meshes -------------
def decimate(ob_dense, target):
    me = ob_dense.data
    tris = int(len(me.loops) - 2 * len(me.polygons))
    tmp = bpy.data.objects.new("lod", me)
    bpy.context.scene.collection.objects.link(tmp)
    m = tmp.modifiers.new("d", "DECIMATE")
    m.decimate_type = "COLLAPSE"; m.ratio = min(1.0, target / max(tris, 1)); m.use_collapse_triangulate = True
    deps = bpy.context.evaluated_depsgraph_get(); deps.update()
    out = bpy.data.meshes.new_from_object(tmp.evaluated_get(deps))
    bpy.data.objects.remove(tmp)
    bm = bmesh.new(); bm.from_mesh(out)
    bmesh.ops.triangulate(bm, faces=bm.faces[:])
    bm.to_mesh(out); bm.free()
    ob = bpy.data.objects.new("lodm", out)
    bpy.context.scene.collection.objects.link(ob)
    return ob


def hemi_dirs(k):
    out = []
    for i in range(k):
        u = (i + 0.5) / k
        r = math.sqrt(u); ph = i * 2.399963
        out.append((r * math.cos(ph), r * math.sin(ph), math.sqrt(1.0 - u)))
    return np.array(out)


def vertex_ao(me, bvh, reach):
    co = coords(me); no = normals(me)
    H = hemi_dirs(20)
    a = np.where(np.abs(no[:, 0:1]) < 0.9, np.array([[1.0, 0.0, 0.0]]), np.array([[0.0, 1.0, 0.0]]))
    t = np.cross(no, a); t /= np.maximum(np.linalg.norm(t, axis=1, keepdims=True), 1e-9)
    b = np.cross(no, t)
    ao = np.ones(len(co))
    for i in range(len(co)):
        o = Vector(co[i] + no[i] * 0.04)
        occ = 0.0
        for h in H:
            d = t[i] * h[0] + b[i] * h[1] + no[i] * h[2]
            hit = bvh.ray_cast(o, Vector(d), reach)
            if hit[0] is not None:
                f = hit[3] / reach
                occ += 1.0 - f * f
        ao[i] = 1.0 - occ / len(H)
    return ao


def vertex_curvature(me):
    co = coords(me); no = normals(me)
    e = np.empty(len(me.edges) * 2, dtype=np.int32)
    me.edges.foreach_get("vertices", e)
    e = e.reshape(-1, 2)
    d = co[e[:, 0]] - co[e[:, 1]]
    ln = np.maximum(np.linalg.norm(d, axis=1), 1e-9)
    acc = np.zeros(len(co)); cnt = np.zeros(len(co))
    np.add.at(acc, e[:, 0], np.einsum("ij,ij->i", no[e[:, 0]], d) / ln)
    np.add.at(acc, e[:, 1], np.einsum("ij,ij->i", no[e[:, 1]], -d) / ln)
    np.add.at(cnt, e[:, 0], 1.0); np.add.at(cnt, e[:, 1], 1.0)
    return np.clip(0.5 + 1.5 * acc / np.maximum(cnt, 1.0), 0.0, 1.0)


def game_mesh(me, bvh, reach):
    """Vertices (pos, normal, the bake's uv) and indices, in game axes."""
    for p in me.polygons: p.use_smooth = True
    me.set_sharp_from_angle(angle=math.radians(42.0))
    nl = len(me.loops)
    vi = np.empty(nl, dtype=np.int32); me.loops.foreach_get("vertex_index", vi)
    cn = np.empty(nl * 3); me.corner_normals.foreach_get("vector", cn); cn = cn.reshape(-1, 3)
    ls = np.empty(len(me.polygons), dtype=np.int32); me.polygons.foreach_get("loop_start", ls)
    co = coords(me)
    uv = np.zeros(nl * 2)
    if me.uv_layers.active is not None: me.uv_layers.active.uv.foreach_get("vector", uv)
    uv = uv.reshape(-1, 2)
    key = np.concatenate([vi[:, None].astype(np.int64), np.round(cn * 100.0).astype(np.int64), np.round(uv * 8192.0).astype(np.int64)], 1)
    uniq, first, inv = np.unique(key, axis=0, return_index=True, return_inverse=True)
    inv = inv.reshape(-1)
    v = vi[first]; n = cn[first]
    n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-9)
    p = co[v]
    t = uv[first]
    verts = np.stack([p[:, 0], p[:, 2], -p[:, 1], n[:, 0], n[:, 2], -n[:, 1], t[:, 0], t[:, 1]], 1).astype("<f4")
    idx = np.stack([inv[ls], inv[ls + 1], inv[ls + 2]], 1).astype("<u4")
    return verts, idx


def solid_grid(bvh, lo, hi, cell):
    """Which cells of a grid are inside the rock (Blender axes in, game axes out)."""
    lo = np.array([lo[0], lo[1], max(lo[2], -1.0)])
    n = np.maximum(np.ceil((hi - lo) / cell).astype(int), 1)
    occ = np.zeros((n[0], n[1], n[2]), dtype=np.uint8)
    for ix in range(n[0]):
        for iy in range(n[1]):
            for iz in range(n[2]):
                p = Vector((lo[0] + (ix + 0.5) * cell, lo[1] + (iy + 0.5) * cell, lo[2] + (iz + 0.5) * cell))
                loc, nrm, _, dist = bvh.find_nearest(p)
                if loc is not None and (p - loc).dot(nrm) < 0.0: occ[ix, iy, iz] = 1
    # game axes: x = x, y = z, z = -y  ->  cell (i, j, k) = blender (i, ny - 1 - k, j)
    g = occ[:, ::-1, :].transpose(0, 2, 1)
    org = (lo[0], lo[2], -(lo[1] + n[1] * cell))
    return org, g


def preview(ob, name):
    try:
        sc = bpy.context.scene
        sc.render.engine = "BLENDER_WORKBENCH"
        sc.render.resolution_x = 720; sc.render.resolution_y = 540
        sh = sc.display.shading
        sh.light = "STUDIO"; sh.show_cavity = True; sh.cavity_type = "BOTH"; sh.show_shadows = True
        sh.color_type = "SINGLE"; sh.single_color = (0.55, 0.52, 0.48)
        co = coords(ob.data)
        lo, hi = co.min(0), co.max(0)
        c = 0.5 * (lo + hi); c[2] = max(c[2], 0.3 * hi[2])
        r = float(np.linalg.norm(hi - lo))
        for tag, d in (("a", Vector((-0.55, -1.0, 0.38))), ("b", Vector((0.85, 0.75, 0.3))), ("c", Vector((1.0, -0.22, 0.12)))):      # (c: along the face - its outline, what stands out)
            cam_d = bpy.data.cameras.new("cam"); cam = bpy.data.objects.new("cam", cam_d)
            sc.collection.objects.link(cam)
            cam.location = Vector(c) + d.normalized() * r * 1.25
            cam.rotation_euler = (Vector(c) - cam.location).to_track_quat("-Z", "Y").to_euler()
            cam_d.clip_end = 1000.0
            sc.camera = cam
            sc.render.filepath = os.path.join(PREVIEW, "%s_%s.png" % (name, tag))
            bpy.ops.render.render(write_still=True)
            bpy.data.objects.remove(cam)
    except Exception as e:
        log("preview failed:", e)


# ---------------------------------------------------------------- the bake ----------------
def unwrap(ob, P):
    """Charts of a rough mesh: every face goes to the one of six axes its SMOOTHED normal is
    nearest (the normal averaged over a metre or so of neighbours - a projection by the face's
    own normal cuts a rock into thousands of crumbs), small patches are given to their
    surroundings, the borders become seams, each chart is flattened (conformal) and the charts
    packed at one scale. What is never seen - the root under the ground line, a face piece's
    back and the ends that lie inside its neighbours - is cut off into charts of its own and
    given a quarter of the scale (a sixteenth of the texels)."""
    me = ob.data
    bm = bmesh.new(); bm.from_mesh(me)
    bm.faces.ensure_lookup_table(); bm.edges.ensure_lookup_table()
    fn = np.array([f.normal[:] for f in bm.faces])
    fc = np.array([f.calc_center_median()[:] for f in bm.faces])

    pe = [(i, e.link_faces[0].index, e.link_faces[1].index) for i, e in enumerate(bm.edges) if len(e.link_faces) == 2]
    pe = np.array(pe, dtype=np.int64)
    a, b = pe[:, 1], pe[:, 2]
    s = fn.copy()
    for it in range(60):
        acc = s.copy()
        np.add.at(acc, a, s[b]); np.add.at(acc, b, s[a])
        s = acc / np.maximum(np.linalg.norm(acc, axis=1, keepdims=True), 1e-9)
    D = np.array([[1, 0, 0], [-1, 0, 0], [0, 1, 0], [0, -1, 0], [0, 0, 1], [0, 0, -1]], dtype=np.float64)
    ax = np.argmax(s @ D.T, axis=1)
    for it in range(8):
        # (a face takes the axis most of its neighbours and itself have; ties: its own)
        votes = np.zeros((len(ax), 6))
        votes[np.arange(len(ax)), ax] += 1.5
        np.add.at(votes, (a, ax[b]), 1.0); np.add.at(votes, (b, ax[a]), 1.0)
        ax = np.argmax(votes, axis=1)
    # (by the charts' axes, so that the hidden parts are whole charts and not crumbs)
    hid = fc[:, 2] < -0.6
    if P.get("style") == "cliff": hid |= (fc[:, 1] - fc[:, 2] * CLIFF_TL) > 1.2      # (inside the slope: behind the plane)
    if P.get("style") == "face" and P.get("ends") != "none":
        hid |= (ax == 2) & (fc[:, 1] > 8.0)
        hid |= (ax == 1) & (fc[:, 0] < -14.0)
        if P["ends"] == "both": hid |= (ax == 0) & (fc[:, 0] > 14.0)
    seam = (ax[a] != ax[b]) | (hid[a] != hid[b])
    for k in range(len(pe)): bm.edges[int(pe[k, 0])].seam = bool(seam[k])
    bm.to_mesh(me); bm.free()
    sc = bpy.context.scene
    for o in sc.objects: o.select_set(False)
    ob.select_set(True); bpy.context.view_layer.objects.active = ob
    if not me.uv_layers: me.uv_layers.new(name="bake")
    for method in ("CONFORMAL",):          # (minimum stretch tried first until 2026-11-26: the arch lost 13 % of its bake rays to its folds, 0.1 % conformal)
        bpy.ops.object.mode_set(mode="EDIT")
        bpy.ops.mesh.select_all(action="SELECT")
        try: bpy.ops.uv.unwrap(method=method, margin=0.003)           # (areas kept: a conformal chart of a bent face pinches)
        except Exception: bpy.ops.uv.unwrap(method="CONFORMAL", margin=0.003)
        bpy.ops.uv.select_all(action="SELECT")
        bpy.ops.uv.average_islands_scale()
        bpy.ops.object.mode_set(mode="OBJECT")
        # (minimum stretch can fold a chart over itself on a bent face - flipped triangles, and a
        #  chart whose box is far larger than its area, which the packing then shrinks everything
        #  else to fit: three face pieces came out with 0.3 % of the picture covered. Measured
        #  here; a folded unwrap is made again conformal, which does not fold.)
        nl = len(me.loops)
        uvq = np.empty(nl * 2); me.uv_layers.active.uv.foreach_get("vector", uvq); uvq = uvq.reshape(-1, 2)
        ls = np.empty(len(me.polygons), dtype=np.int32); me.polygons.foreach_get("loop_start", ls)
        lt = np.empty(len(me.polygons), dtype=np.int32); me.polygons.foreach_get("loop_total", lt)
        tri = lt >= 3
        p0, p1, p2 = uvq[ls[tri]], uvq[ls[tri] + 1], uvq[ls[tri] + 2]
        ar = (p1[:, 0] - p0[:, 0]) * (p2[:, 1] - p0[:, 1]) - (p2[:, 0] - p0[:, 0]) * (p1[:, 1] - p0[:, 1])
        flipped = float(min((ar < 0).mean(), (ar > 0).mean()))
        ext = uvq.max(0) - uvq.min(0)
        fill = float(np.abs(ar).sum() * 0.5 / max(ext[0] * ext[1], 1e-12))
        log("  unwrap %s: %.2f %% of the triangles folded, the charts fill %.1f %% of their box" % (method.lower(), 100.0 * flipped, 100.0 * fill))
        if flipped < 0.005: break
    if hid.any():
        nl = len(me.loops)
        uv = np.empty(nl * 2); me.uv_layers.active.uv.foreach_get("vector", uv); uv = uv.reshape(-1, 2)
        lt = np.empty(len(me.polygons), dtype=np.int32); me.polygons.foreach_get("loop_total", lt)
        uv[np.repeat(hid, lt)] *= 0.25
        me.uv_layers.active.uv.foreach_set("vector", uv.reshape(-1)); me.update()
    bpy.ops.object.mode_set(mode="EDIT")
    bpy.ops.mesh.select_all(action="SELECT")
    bpy.ops.uv.select_all(action="SELECT")
    bpy.ops.uv.pack_islands(margin=0.004, rotate=True)
    bpy.ops.object.mode_set(mode="OBJECT")


def spread(maps, cov, passes=24):
    """The covered texels' values carried out into the empty ones round them (every map by the same
    neighbours), so filtering and the small mips mix in the chart's own edge, not nothing."""
    C = np.stack(maps, 2)
    M = cov.copy()
    for it in range(passes):
        acc = np.zeros_like(C); cnt = np.zeros(M.shape)
        for dy in (-1, 0, 1):
            for dx in (-1, 0, 1):
                if dx == 0 and dy == 0: continue
                m = np.roll(np.roll(M, dy, 0), dx, 1)
                acc += np.roll(np.roll(C, dy, 0), dx, 1) * m[:, :, None]; cnt += m
        fill = (~M) & (cnt > 0)
        C[fill] = acc[fill] / cnt[fill][:, None]
        M = M | fill
    return [C[:, :, i] for i in range(C.shape[2])], M


def pos_material(name, lo, hi, img):
    """Emits the point's place, 0..1 within the box lo..hi; `img`: the picture a bake onto this object fills."""
    m = bpy.data.materials.new(name)
    try: m.use_nodes = True
    except Exception: pass
    nt = m.node_tree; nt.nodes.clear()
    geo = nt.nodes.new("ShaderNodeNewGeometry")
    sub = nt.nodes.new("ShaderNodeVectorMath"); sub.operation = "SUBTRACT"; sub.inputs[1].default_value = tuple(lo)
    div = nt.nodes.new("ShaderNodeVectorMath"); div.operation = "DIVIDE"; div.inputs[1].default_value = tuple(hi - lo)
    em = nt.nodes.new("ShaderNodeEmission"); out = nt.nodes.new("ShaderNodeOutputMaterial")
    nt.links.new(geo.outputs["Position"], sub.inputs[0]); nt.links.new(sub.outputs[0], div.inputs[0])
    nt.links.new(div.outputs[0], em.inputs["Color"]); nt.links.new(em.outputs[0], out.inputs["Surface"])
    if img is not None:
        tex = nt.nodes.new("ShaderNodeTexImage"); tex.image = img
        for n in nt.nodes: n.select = False
        tex.select = True; nt.nodes.active = tex
    return m


def bake_pass(kind, low, high, img, extr, samples=1):
    sc = bpy.context.scene
    sc.cycles.samples = samples
    for o in sc.objects: o.select_set(False)
    if high is not None: high.select_set(True)
    low.select_set(True); bpy.context.view_layer.objects.active = low
    bpy.ops.object.bake(type=kind, normal_space="OBJECT", use_selected_to_active=high is not None, cage_extrusion=extr if high is not None else 0.0,
                        max_ray_distance=3.0 * extr if high is not None else 0.0, margin=0, use_clear=True, target="IMAGE_TEXTURES")
    S = img.size[0]
    a = np.empty(S * S * 4, dtype=np.float32); img.pixels.foreach_get(a)
    return a.reshape(S, S, 4)[:, :, :3].astype(np.float64)


def blur(a, r):
    out = np.zeros_like(a)
    for dy in range(-r, r + 1):
        for dx in range(-r, r + 1):
            out += np.roll(np.roll(a, dy, 0), dx, 1)
    return out / float((2 * r + 1) ** 2)


def bake_piece(low, dense, name, P):
    """The dense mesh baked onto level 0's unwrap: three two-channel layers and the height's range (m)."""
    t0 = time.time()
    S = BAKE
    unwrap(low, P)
    t1 = time.time()
    sc = bpy.context.scene
    sc.render.engine = "CYCLES"
    sc.cycles.device = "CPU"
    try: sc.cycles.use_denoising = False
    except Exception: pass
    if sc.world is None: sc.world = bpy.data.worlds.new("w")
    img = bpy.data.images.new("bake", width=S, height=S, alpha=False, float_buffer=True)
    img.colorspace_settings.name = "Non-Color"
    co = coords(dense.data)
    lo = co.min(0) - 0.5; hi = co.max(0) + 0.5
    ml = pos_material("m_low", lo, hi, img); mh = pos_material("m_high", lo, hi, None)
    low.data.materials.clear(); low.data.materials.append(ml)
    dense.data.materials.clear(); dense.data.materials.append(mh)
    dense.data.polygons.foreach_set("use_smooth", np.ones(len(dense.data.polygons), dtype=bool)); dense.data.update()
    for p in low.data.polygons: p.use_smooth = True
    big = float((hi - lo).max())
    extr = float(np.clip(0.012 * big, 0.08, 0.35))
    if P.get("style") == "sand": extr = float(np.clip(0.025 * big, 0.15, 0.5))      # (the tafoni's cells and the scoops lie deeper than the usual cage: 12 % of the texels were missed)
    n_hi = bake_pass("NORMAL", low, dense, img, extr) * 2.0 - 1.0
    p_hi = bake_pass("EMIT", low, dense, img, extr)
    ao = bake_pass("AO", low, dense, img, extr, samples=24)[:, :, 0]
    n_lo = bake_pass("NORMAL", low, None, img, 0.0) * 2.0 - 1.0
    p_lo = bake_pass("EMIT", low, None, img, 0.0)
    cov = p_lo.max(2) > 0.0                                   # the texels a chart covers
    miss = cov & ((p_hi.max(2) <= 0.0) | (np.abs(n_hi + 1.0).max(2) < 1e-4))
    if miss.sum() > 0.01 * max(cov.sum(), 1):
        # (where the level-0 mesh stands further off the sculpt than the cage - the arch's span,
        #  thin fins: once more from a cage four times as far, for the missed texels only)
        n2 = bake_pass("NORMAL", low, dense, img, 4.0 * extr) * 2.0 - 1.0
        p2 = bake_pass("EMIT", low, dense, img, 4.0 * extr)
        a2 = bake_pass("AO", low, dense, img, 4.0 * extr, samples=24)[:, :, 0]
        ok2 = miss & (p2.max(2) > 0.0) & (np.abs(n2 + 1.0).max(2) >= 1e-4)
        n_hi[ok2] = n2[ok2]; p_hi[ok2] = p2[ok2]; ao[ok2] = a2[ok2]
        log("  second cage: %.2f %% of the charts' texels were missed, %.2f %% after it" % (100.0 * miss.sum() / max(cov.sum(), 1), 100.0 * (miss & ~ok2).sum() / max(cov.sum(), 1)))
        miss = miss & ~ok2
    n_hi[miss] = n_lo[miss]; p_hi[miss] = p_lo[miss]; ao[miss] = 1.0
    ln = np.maximum(np.linalg.norm(n_hi, axis=2, keepdims=True), 1e-6); n_hi = n_hi / ln
    ll = np.maximum(np.linalg.norm(n_lo, axis=2, keepdims=True), 1e-6); n_lo = n_lo / ll
    h = (((p_hi - p_lo) * (hi - lo)[None, None, :]) * n_lo).sum(2)
    hr = float(np.clip(np.percentile(np.abs(h[cov]), 99.0), 0.01, 0.5))
    H = np.clip(0.5 + 0.5 * h / hr, 0.0, 1.0)
    # (sandstone: the albedo's key from the sculpt's own strata at each texel's point - sand_tone)
    T = None
    if P.get("style") == "sand":
        pos = lo[None, None, :] + p_hi * (hi - lo)[None, None, :]
        T = sand_tone(pos.reshape(-1, 3), n_hi.reshape(-1, 3), P, P.get("seed", 1), float(co[:, 2].max())).reshape(S, S)
    (nx, ny, nz, H, ao, lz), full = spread([n_hi[:, :, 0], n_hi[:, :, 1], n_hi[:, :, 2], H, ao, n_lo[:, :, 2]], cov)
    if T is not None: (T,), _ = spread([T], cov)
    nx[~full] = 0.0; ny[~full] = 0.0; nz[~full] = 1.0; H[~full] = 0.5; ao[~full] = 1.0; lz[~full] = 0.0
    n_hi = np.stack([nx, ny, nz], 2)
    n_hi = n_hi / np.maximum(np.linalg.norm(n_hi, axis=2, keepdims=True), 1e-6)
    # the ground's weight: broad tops and ledges open to the sky (not faces, not under overhangs)
    W = sstep(0.70, 0.92, lz) * sstep(0.50, 0.90, n_hi[:, :, 2]) * sstep(0.45, 0.75, blur(ao, 2))
    W = blur(W, 1)
    if T is not None: W = np.where(full, T, 0.0)          # (sandstone: the third layer's second channel is the albedo's key, not the tops' weight)
    bpy.data.images.remove(img)
    low.data.materials.clear(); dense.data.materials.clear()
    bpy.data.materials.remove(ml); bpy.data.materials.remove(mh)
    log("  bake %d x %d: unwrap %.1f s, five passes %.1f s; missed %.2f %%, height range +-%.3f m, tops %.1f %%" %
        (S, S, t1 - t0, time.time() - t1, 100.0 * miss.sum() / max(cov.sum(), 1), hr, 100.0 * (W > 0.5).mean()))
    log("  charts cover %.1f %% of the picture" % (100.0 * cov.mean()))
    if PREVIEW:
        # (the bake as pictures, to look at: normal, height / occlusion / tops)
        for tag, rgb in (("n", np.stack([0.5 + 0.5 * n_hi[:, :, 0], 0.5 + 0.5 * n_hi[:, :, 1], 0.5 + 0.5 * n_hi[:, :, 2]], 2)), ("haw", np.stack([H, ao, W], 2))):
            im = bpy.data.images.new("pv", width=S, height=S, alpha=False)
            im.colorspace_settings.name = "Non-Color"
            im.pixels.foreach_set(np.concatenate([rgb, np.ones((S, S, 1))], 2).astype(np.float32).reshape(-1))
            im.filepath_raw = os.path.join(PREVIEW, "%s_bake_%s.png" % (name, tag)); im.file_format = "PNG"; im.save()
            bpy.data.images.remove(im)
    # game axes: x = x, y = z, z = -y
    return [(0.5 + 0.5 * n_hi[:, :, 0], 0.5 - 0.5 * n_hi[:, :, 1]), (0.5 + 0.5 * n_hi[:, :, 2], H), (ao, W)], hr


def bc4(ch):
    """A single-channel picture 0..1 as 4 x 4 blocks of 8 bytes."""
    S = ch.shape[0]
    v = np.clip(np.rint(ch * 255.0), 0, 255).astype(np.int64)
    b = v.reshape(S // 4, 4, S // 4, 4).transpose(0, 2, 1, 3).reshape(-1, 16)
    r0 = b.max(1); r1 = b.min(1)
    d = np.maximum(r0 - r1, 1)
    k = np.rint((r0[:, None] - b) * 7.0 / d[:, None]).astype(np.int64)        # 0 = the high end ... 7 = the low end
    idx = np.where(k == 0, 0, np.where(k == 7, 1, k + 1)).astype(np.uint64)
    bits = np.zeros(len(b), dtype=np.uint64)
    for i in range(16): bits |= idx[:, i] << np.uint64(3 * i)
    out = np.zeros((len(b), 8), dtype=np.uint8)
    out[:, 0] = r0; out[:, 1] = r1
    for i in range(6): out[:, 2 + i] = ((bits >> np.uint64(8 * i)) & np.uint64(255)).astype(np.uint8)
    return out


def bc5_mips(a, b):
    out = bytearray()
    for m in range(BAKE_MIPS):
        out += np.concatenate([bc4(a), bc4(b)], 1).tobytes()
        a = 0.25 * (a[0::2, 0::2] + a[1::2, 0::2] + a[0::2, 1::2] + a[1::2, 1::2])
        b = 0.25 * (b[0::2, 0::2] + b[1::2, 0::2] + b[0::2, 1::2] + b[1::2, 1::2])
    return out


def pnoise(S, cx, cy, seed):
    """Value noise 0..1 on an S x S picture that repeats: cx by cy lattice cells across it."""
    y, x = np.mgrid[0:S, 0:S].astype(np.float64)
    px = x * cx / S; py = y * cy / S
    ix = np.floor(px); iy = np.floor(py)
    fx = px - ix; fy = py - iy
    fx = fx * fx * (3.0 - 2.0 * fx); fy = fy * fy * (3.0 - 2.0 * fy)
    def g(dx, dy): return hash3(np.mod(ix + dx, cx), np.mod(iy + dy, cy), 0, seed)
    return (g(0, 0) * (1 - fx) + g(1, 0) * fx) * (1 - fy) + (g(0, 1) * (1 - fx) + g(1, 1) * fx) * fy


def breaker_pattern(S, seed=777):
    """The pattern every steep rock face shares (a tile is 24 m; u along the face, v up): beds
    of uneven thickness and hardness, offset where three faults cross them, cut by joints that
    do not line up from bed to bed; streaks and blotches. Two layers: (strata tone, stain
    tone), (relief, cracks). Tones: 0.5 = no change."""
    y, x = np.mgrid[0:S, 0:S].astype(np.float64) / S
    rng = np.random.RandomState(seed)
    warp = (pnoise(S, 3, 3, seed + 1) - 0.5) * 0.050 + (pnoise(S, 9, 7, seed + 2) - 0.5) * 0.014
    fx = np.array([0.13, 0.44, 0.71]); foff = np.array([0.0, 0.037, -0.026, 0.0])
    xw = np.mod(x + 0.018 * np.sin(2.0 * math.pi * y) + (pnoise(S, 2, 5, seed + 3) - 0.5) * 0.02, 1.0)
    seg = np.searchsorted(fx, xw)
    fdist = np.min(np.abs(xw[:, :, None] - fx[None, None, :]), 2)
    vb = np.mod(y + warp + foff[seg], 1.0)
    th = rng.uniform(0.4, 1.0, 20) ** 2.0 + 0.08
    edges = np.cumsum(th) / th.sum()
    bid = np.minimum(np.searchsorted(edges, vb), len(th) - 1)
    b0 = np.concatenate([[0.0], edges[:-1]])[bid]
    bf = (vb - b0) / (edges[bid] - b0)
    hard = hash3(bid, 1, 0, seed)
    lam = pnoise(S, 6, 96, seed + 4)
    strata = np.clip(0.5 + (hard - 0.5) * 0.62 + (lam - 0.5) * 0.16, 0.0, 1.0)
    part = 1.0 - sstep(0.0, 0.07, np.minimum(bf, 1.0 - bf))                    # the parting between two beds
    nj = 3.0 + np.floor(hash3(bid, 2, 0, seed) * 6.0)
    uj = xw * nj + hash3(bid, 3, 0, seed) + 0.25 * (pnoise(S, 5, 14, seed + 5) - 0.5)
    jf = uj - np.floor(uj)
    joint = (1.0 - sstep(0.0, 0.010 * nj, np.minimum(jf, 1.0 - jf))) * (hash3(bid, np.floor(uj), 4, seed) > 0.25)
    fault = 1.0 - sstep(0.0, 0.006, fdist)
    blk = hash3(bid, np.floor(uj), 5, seed)
    relief = np.clip((0.06 + 0.22 * hard * sstep(0.0, 0.2, np.minimum(bf, 1.0 - bf)) + 0.10 * (blk - 0.5) * hard) * (1.0 - joint) * (1.0 - 0.8 * fault), 0.0, 1.0)
    cracks = np.clip(np.maximum(np.maximum(joint, 0.7 * part), fault), 0.0, 1.0)
    streak = pnoise(S, 40, 3, seed + 6) * 0.6 + pnoise(S, 90, 5, seed + 7) * 0.4
    blotch = pnoise(S, 5, 5, seed + 8) * 0.65 + pnoise(S, 13, 13, seed + 9) * 0.35
    stain = np.clip(0.5 + 0.55 * (blotch - 0.5) - 0.45 * sstep(0.58, 0.78, streak) * sstep(0.35, 0.6, pnoise(S, 4, 2, seed + 10)), 0.0, 1.0)
    return [(strata, stain), (relief, cracks)]


def make(name, seed, blockout):
    rng = np.random.RandomState(seed)
    bm, cuts, P = blockout(rng, seed)
    ob = new_obj(name, bm)
    co = coords(ob.data)
    size = co.max(0) - co.min(0)
    big = float(size.max())
    # 2. fuse, bend
    remesh(ob, big / 170.0)
    co = coords(ob.data)
    if P.get("pre") is not None:
        # (a cliff wall: its front pushed out of the slope's plane as one relief - cliff_pillow)
        P["pre"](co, normals(ob.data))
    w = P.get("warp", 1.0) * 0.055 * big
    f = 1.0 / (0.33 * big)
    face = P.get("style") == "face"
    bend = np.stack([fbm(co * f + 3.1, seed + 20, 3), fbm(co * f + 17.3, seed + 21, 3), fbm(co * f + 41.9, seed + 22, 3)], 1) * w * 2.0 - w
    if face:
        # (a face: bent only away from its ends, and leaning back)
        bend *= 0.3 * face_window(co[:, 0], P["ends"])[:, None]
        co[:, 1] += P.get("lean", 0.06) * np.maximum(co[:, 2], 0.0)
    if P.get("style") == "cliff":
        bend *= 0.45 * cliff_window(co, P)[:, None]          # (its edges stay in the slope's plane: pieces meet there)
    co += bend
    set_coords(ob.data, co)
    # 3. holes
    for c in cuts: cut(ob, c)
    if P.get("style") in ("worn", "sand", "sea"): worn_round(ob, big, P)          # (water-worn / wind-worn: every edge rounded before the dense mesh)
    elif P.get("style") == "cliff" and P.get("round"):
        # (a weathered cliff wall, 2026-12-10: the fused block-out rounded - edges of a metre or two - but not
        #  its outer band, which must stay in the slope's plane)
        remesh(ob, big / 110.0)
        taubin(ob.data, cliff_round_w(coords(ob.data), P), P["round"])
    elif SET == "kit" and P.get("style") not in ("face", "cliff"):
        # (the main kit, 2026-11-28 - the owner: "really make sure we dont have those spikey rocks,
        #  much more smooth": every block-out rounded a little before the geology, and the beds and
        #  joints softened after it - see SOFT_AFTER below)
        worn_round(ob, big, dict(round=P.get("soft", 10)))
    # 4. dense, geology
    voxel = float(np.clip(math.sqrt(2.0 * area(ob.data) / P.get("dense", DENSE_TRIS)), 0.012, 0.09))
    remesh(ob, voxel)
    co = coords(ob.data); no = normals(ob.data)
    # (a cliff wall's beds run at its rake: the geology is worked out turned by it about the face's
    #  normal - the beds' traces level in that frame - and turned back)
    Rk = np.array(Matrix.Rotation(-math.radians(P["rake"]), 3, "Y")) if P.get("rake") is not None else None
    if Rk is not None: co = co @ Rk.T; no = no @ Rk.T
    if face: geology_face(co, no, P, seed)
    elif P.get("style") == "worn": geology_worn(co, no, P, seed)
    elif P.get("style") == "sand": geology_sand(co, no, P, seed)
    elif P.get("style") == "sea": geology_sea(co, no, P, seed)
    else: geology_coarse(co, no, P, seed)
    if Rk is not None: co = co @ Rk
    set_coords(ob.data, co)
    if SET == "kit" and not face and P.get("style") not in ("worn", "cliff"):
        # SOFT_AFTER: the beds' ledges and the joints' grooves rounded off (no knife edges, no spikes)
        m = ob.modifiers.new("soft", "SMOOTH"); m.factor = 1.0; m.iterations = int(P.get("soft_after", 40)); apply_mod(ob, m)
    if P.get("style") == "cliff" and P.get("soft"):
        # (a weathered cliff wall: the beds' ledges and the joints' grooves rounded off, the edges kept)
        taubin(ob.data, cliff_round_w(coords(ob.data), P), P["soft"])
    if P.get("late") is not None:
        # (what lies loose in front - fallen blocks - joins now, so the relief of the face leaves it alone)
        late = new_obj("late", P["late"])
        bm2 = bmesh.new(); bm2.from_mesh(ob.data); bm2.from_mesh(late.data)
        bm2.to_mesh(ob.data); bm2.free()
        lm = late.data; bpy.data.objects.remove(late); bpy.data.meshes.remove(lm)
    remesh(ob, voxel)
    co = coords(ob.data); no = normals(ob.data)
    if Rk is not None: co = co @ Rk.T; no = no @ Rk.T
    if P.get("style") == "worn": geology_worn_fine(co, no, P, seed)
    elif P.get("style") == "sand": geology_sand_fine(co, no, P, seed)
    elif P.get("style") == "sea": geology_sea_fine(co, no, P, seed)
    else: geology_fine(co, no, P, seed)
    if Rk is not None: co = co @ Rk
    set_coords(ob.data, co)
    dense = int(len(ob.data.loops) - 2 * len(ob.data.polygons))
    lo, hi = co.min(0), co.max(0)
    log("%s: dense mesh %d triangles (voxel %.3f m), %.1f x %.1f x %.1f m (root to %.1f m)" % (name, dense, voxel, hi[0] - lo[0], hi[1] - lo[1], hi[2], lo[2]))
    # 5. - 7. game meshes, vertex data, collision grid
    levels = []
    src = ob; bvh = None
    reach = float(np.clip(0.22 * hi[2], 0.8, 5.0))
    made = []
    for target in P["lods"]:
        lod = decimate(src, target)
        made.append(lod)
        if bvh is None:
            me = lod.data
            vs = [v.co.copy() for v in me.vertices]
            ps = [tuple(p.vertices) for p in me.polygons]
            bvh = BVHTree.FromPolygons(vs, ps)
            src = lod                                    # the coarser levels from the first: fast
            layers, hr = bake_piece(lod, ob, name, P)
            if PREVIEW: preview(lod, name)
        verts, idx = game_mesh(lod.data, bvh, reach)
        levels.append((verts, idx))
        log("  level %d: %d triangles, %d vertices" % (len(levels) - 1, len(idx), len(verts)))
    cell = float(np.clip(max(hi[0] - lo[0], hi[1] - lo[1]) / 20.0, 0.5, 1.4))
    org, grid = solid_grid(bvh, lo, hi, cell)
    log("  collision grid %d x %d x %d cells of %.2f m, %d solid" % (grid.shape[0], grid.shape[1], grid.shape[2], cell, int(grid.sum())))
    for o in made + [ob]:
        me = o.data
        bpy.data.objects.remove(o)
        if me.users == 0: bpy.data.meshes.remove(me)
    return levels, (org, cell, grid), layers, hr


def main():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    if PREVIEW: os.makedirs(PREVIEW, exist_ok=True)
    kit = [k for k in (CLIFFS if SET == "cliffs" else RIVER_ROCKS if SET == "river" else WORN if SET == "worn" else SAND if SET == "sand" else SEA if SET == "sea" else KIT + BOULDERS) if ONLY is None or k[0] in ONLY]
    blob = bytearray()
    blob += b"RKF2" + struct.pack("<I", len(kit))
    bake = []; ranges = []
    for name, seed, fn in kit:
        levels, (org, cell, grid), layers, hr = make(name, seed, fn)
        bake += layers; ranges.append(hr)
        blob += struct.pack("<24sI", name.encode("ascii"), len(levels))
        for verts, idx in levels:
            lo = verts[:, 0:3].min(0); hi = verts[:, 0:3].max(0)
            blob += struct.pack("<II6f", len(verts), idx.size, *lo, *hi)
            blob += verts.tobytes() + idx.tobytes()
        blob += struct.pack("<4f3I", org[0], org[1], org[2], cell, grid.shape[0], grid.shape[1], grid.shape[2])
        blob += np.ascontiguousarray(grid.transpose(2, 1, 0)).tobytes()
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "wb") as f:
        f.write(blob)
    log("wrote %s (%d pieces, %.1f MB)" % (OUT, len(kit), len(blob) / 1e6))
    bake += breaker_pattern(BAKE)
    bb = bytearray()
    bb += b"RKB1" + struct.pack("<4I", BAKE, len(bake), BAKE_MIPS, len(kit)) + struct.pack("<%df" % len(kit), *ranges)
    for a, b in bake: bb += bc5_mips(a, b)
    with open(BAKE_OUT, "wb") as f:
        f.write(bb)
    log("wrote %s (%d layers of %d x %d, %.1f MB)" % (BAKE_OUT, len(bake), BAKE, BAKE, len(bb) / 1e6))


main()
