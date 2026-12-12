# THE AIM POSE GRID, authored in Blender on the player's own skeleton (2026-12-12, agent "aimgrid";
# docs/animation/aim_grid.md, src/anim/aim_grid.h).
#
#   vibe_animaimgrid skeleton assets/character/soldier.qanim <tmp>/player_skeleton.json
#   blender -b --factory-startup --python tools/anim/aim_grid.py -- <tmp>/player_skeleton.json src/anim/aim_grid_data.inc [out.blend]
#
# Builds the player's armature from the exported rest pose (the canonical skeleton: rest orientations are the identity in
# the model), poses it nine times - a rifle shouldered, the cheek on the stock, aimed at pitch -60 / 0 / +60 by yaw (from
# the hips) -60 / 0 / +60 - and writes, per pose and per joint of the grid, the joint's turn in model space from the centre
# pose. The poses are the table POSES below, set by hand like an animator's keys: nothing comes from a capture.
# With a third argument the posed armature is saved as a .blend (one action, frames 1..9, row by row) to look at or edit.
#
# How the poses are made (each value in degrees, each a turn in the PARENT joint's frame, as an animator rotates a bone):
#   yaw    + turns to the right (about the vertical)       pitch  + up / back (about the right axis)
#   side   + leans over to the right (about forward)
#   collarbones: fwd + brings the shoulder forward (protraction), up + lifts it (elevation) - each about the chest
# The rules they follow (a person aiming a rifle off the centre):
#   - pitch: the trunk leans back to aim up and folds over to aim down - lumbar 8, chest 11 + 13 = 32 degrees at 60 (the
#     player's stance already leans 20 forward at the centre: +60 ends 12 back of the hips, -60 52 over, both inside a
#     back's range); the neck and head carry the rest so the face stays on the stock, pitched some 6 - 8 degrees less than
#     the line of sight (the cheek lies on the stock, the eye looks along it; arms() turns the head the last bit);
#   - yaw: the trunk winds up from the waist (lumbar 8, chest 13 + 19 = 40 degrees at 60) and the neck and head take the
#     rest - a chest twisted 60 degrees on the hips is past a spine's range and looks like a statue on a turntable;
#   - the head leans a little over to the stock where the rifle's line passes further right of the face (aiming up, aimed
#     right): 2 - 3 degrees on the neck and on the head;
#   - the collarbones go with the gun: aiming up both lift a little (the support side more: its hand is high); aiming down
#     both come forward over the gun; aimed left the trigger shoulder comes forward and the support one back, aimed right
#     the other way round (the support arm reaches across). (The trigger collarbone is turned to the butt afterwards by
#     arms() - what it has to lift is what the trunk's lean did not already bring.)
#   - in the corners the twist is a little less than the sum (a spine bent back twists less), the head aiming up a little
#     higher (a head turned on a neck bent back looks less high), and the
#     trunk leans over toward the low side: up-right lifts the right shoulder, down-right drops it.
import json
import math
import sys

import bpy
from mathutils import Matrix, Quaternion, Vector

PITCHES = (-60, 0, 60)
YAWS = (-60, 0, 60)
SPINE = ("Spine", "Spine1", "Spine2", "Neck", "Head")

# Per cell (pitch, yaw): for each of Spine, Spine1, Spine2, Neck, Head a (yaw, pitch, side) turn in its parent's frame, and
# the collarbones (fwd, up) for Left / Right. The centre is the identity.
def edge_pitch(p):
    # aiming up (p = +1) or down (p = -1), yaw 0
    if p > 0:
        return {"Spine": (0, 8, 0), "Spine1": (0, 11, 0), "Spine2": (0, 13, 0), "Neck": (0, 8, 2), "Head": (0, 12, 3),
                "LeftShoulder": (5, 6), "RightShoulder": (3, 4)}
    return {"Spine": (0, -8, 0), "Spine1": (0, -11, 0), "Spine2": (0, -13, 0), "Neck": (0, -10, 0), "Head": (0, -12, 0),
            "LeftShoulder": (8, 0), "RightShoulder": (10, 0)}


def edge_yaw(y):
    s = 1 if y > 0 else -1
    return {"Spine": (8 * s, 0, 0), "Spine1": (13 * s, 0, 0), "Spine2": (19 * s, 0, 0), "Neck": (8 * s, 0, 3 if s > 0 else 0), "Head": (12 * s, 0, 3 if s > 0 else 0),
            # aimed right (s = +1): the support (left) shoulder forward, the trigger one back; aimed left the other way
            "LeftShoulder": (12 if s > 0 else -5, 0), "RightShoulder": (-5 if s > 0 else 12, 0)}


def corner(p, y):
    a, b = edge_pitch(p), edge_yaw(y)
    out = {}
    for j in SPINE:
        out[j] = (0.9 * b[j][0], a[j][1], a[j][2] + b[j][2])
    # (a head turned on a bent neck looks less far up or down: the up corners give it 7 more, the down ones 4, so the face
    #  is on the line)
    out["Head"] = (out["Head"][0], out["Head"][1] + (7 if p > 0 else -4), out["Head"][2])
    # the trunk over toward the low side: up-right lifts the right shoulder (leans left), down-right drops it (leans right)
    lean = (-3 if y > 0 else 2) if p > 0 else (3 if y > 0 else -2)
    out["Spine1"] = (out["Spine1"][0], out["Spine1"][1], lean)
    out["Spine2"] = (out["Spine2"][0], out["Spine2"][1], lean)
    for c in ("LeftShoulder", "RightShoulder"):
        out[c] = (0.8 * (a[c][0] + b[c][0]), a[c][1])
    return out


def pose_of(p, y):
    if p == 0 and y == 0:
        return {}
    if y == 0:
        return edge_pitch(1 if p > 0 else -1)
    if p == 0:
        return edge_yaw(y)
    return corner(1 if p > 0 else -1, y)


# ---- our model axes (+x right, +y up, -z forward) <-> Blender's (+X right, +Y forward, +Z up) ----
def to_bl(v):
    return Vector((v[0], -v[2], v[1]))


def quat_to_ours(q):
    # a rotation in Blender's axes as one in ours: the vector part mapped like a point (x, y, z)_bl -> (x, z, -y)
    return (q.w, q.x, q.z, -q.y)


R, U, F = Vector((1, 0, 0)), Vector((0, 0, 1)), Vector((0, 1, 0))      # right, up, forward (Blender)


def turn(yaw, pitch, side):
    # yaw + right (about -up), then pitch + up (about right), then side + right (about forward): in the parent's frame
    return Quaternion(U, -math.radians(yaw)) @ Quaternion(R, math.radians(pitch)) @ Quaternion(F, math.radians(side))


def clav_turn(side_sign, fwd, up):
    # side_sign +1 right collarbone (points +X), -1 left (points -X); forward about the vertical, up about forward
    return Quaternion(U, side_sign * math.radians(fwd)) @ Quaternion(F, -side_sign * math.radians(up))


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if len(argv) < 2:
        print("usage: blender -b --factory-startup --python aim_grid.py -- skeleton.json out.inc [out.blend]")
        sys.exit(2)
    sk = json.load(open(argv[0]))
    joints = sk["joints"]
    roles = sk["roles"]
    names = [j["name"] for j in joints]
    for r in SPINE + ("LeftShoulder", "RightShoulder"):
        if roles.get(r, -1) < 0:
            raise SystemExit("the skeleton has no " + r)
    grid_names = [names[roles[r]] for r in SPINE + ("LeftShoulder", "RightShoulder")]

    bpy.ops.wm.read_factory_settings(use_empty=True)
    arm = bpy.data.armatures.new("player")
    obj = bpy.data.objects.new("player", arm)
    bpy.context.scene.collection.objects.link(obj)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.object.mode_set(mode="EDIT")
    for j in joints:
        eb = arm.edit_bones.new(j["name"])
        h, t = to_bl(j["pos"]), to_bl(j["tail"])
        if (t - h).length < 1e-3:
            t = h + Vector((0, 0, 0.03))
        eb.head, eb.tail = h, t
    for j in joints:
        if j["parent"] >= 0:
            arm.edit_bones[j["name"]].parent = arm.edit_bones[names[j["parent"]]]
            arm.edit_bones[j["name"]].use_connect = False
    bpy.ops.object.mode_set(mode="POSE")
    for pb in obj.pose.bones:
        pb.rotation_mode = "QUATERNION"

    role_of = {names[roles[r]]: r for r in SPINE + ("LeftShoulder", "RightShoulder")}
    parent_of = {"Spine": None, "Spine1": "Spine", "Spine2": "Spine1", "Neck": "Spine2", "Head": "Neck",
                 "LeftShoulder": "Spine2", "RightShoulder": "Spine2"}

    def set_pose(keys):
        # every bone back to rest, then the grid's joints turned, parents first: each bone's armature-space matrix is its
        # rest matrix turned (about its own head) by its parent's turn times its own key
        for pb in obj.pose.bones:
            pb.rotation_quaternion = Quaternion()
            pb.location = Vector()
        bpy.context.view_layer.update()
        D = {}
        for r in SPINE + ("LeftShoulder", "RightShoulder"):
            par = parent_of[r]
            base = D[par] if par else Quaternion()
            if r in ("LeftShoulder", "RightShoulder"):
                f, u = keys.get(r, (0, 0))
                inc = clav_turn(1 if r == "RightShoulder" else -1, f, u)
            else:
                inc = turn(*keys.get(r, (0, 0, 0)))
            # the key is in the parent's (turned) frame: base @ inc @ base^-1 in the model
            D[r] = (base @ inc).normalized()
            pb = obj.pose.bones[names[roles[r]]]
            rest = pb.bone.matrix_local
            head = pb.head.copy()                     # (where the parents' turns have put it)
            m = D[r].to_matrix().to_4x4() @ rest
            m.translation = head
            pb.matrix = m
            bpy.context.view_layer.update()

    def read_turns():
        # each grid joint's armature-space turn from its rest, as Blender evaluates the pose
        out = []
        for n in grid_names:
            pb = obj.pose.bones[n]
            q = (pb.matrix.to_quaternion() @ pb.bone.matrix_local.to_quaternion().inverted()).normalized()
            if q.w < 0:
                q = -q
            out.append(quat_to_ours(q))
        return out

    cells = {}
    action = bpy.data.actions.new("aim_grid")
    obj.animation_data_create().action = action
    frame = 1
    for p in PITCHES:
        for y in YAWS:
            set_pose(pose_of(p, y))
            cells[(p, y)] = read_turns()
            for pb in obj.pose.bones:
                if pb.name in role_of:
                    pb.keyframe_insert("rotation_quaternion", frame=frame)
            frame += 1

    with open(argv[1], "w", newline="\n") as f:
        f.write("// GENERATED by tools/anim/aim_grid.py (Blender, on the player's skeleton) - do not edit; edit POSES there and run it again.\n")
        f.write("// [pitch -60, 0, +60][yaw -60, 0, +60]; per pose: " + ", ".join(SPINE + ("LeftShoulder", "RightShoulder")) + "\n")
        f.write("// each a model-space turn from the centre pose: glm::quat(w, x, y, z), model axes +x right, +y up, -z forward\n")
        for p in PITCHES:
            f.write("{\n")
            for y in YAWS:
                qs = ", ".join("glm::quat(%.6ff, %.6ff, %.6ff, %.6ff)" % q for q in cells[(p, y)])
                f.write("    { { %s } },   // pitch %+d, yaw %+d\n" % (qs, p, y))
            f.write("},\n")
    print("aim grid: 9 poses of", len(grid_names), "joints ->", argv[1])
    if len(argv) > 2:
        bpy.context.scene.frame_start, bpy.context.scene.frame_end = 1, 9
        bpy.ops.wm.save_as_mainfile(filepath=argv[2])
        print("saved", argv[2])


main()
