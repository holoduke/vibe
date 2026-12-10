# mbricks_table.py - measures the fixed turn table of src/anim/mbricks_table_data.inc (MotionBricks <-> canonical).
# Not part of the build; kept so the table can be measured again (e.g. when the canonical skeleton changes).
# Inputs (outside the repo): clips that exist on BOTH bodies -
#   <dir>/mb_<s>_soma.bvh : MotionBricks output on the SOMA body in the upright-T-pose convention (Root + 77 joints, cm)
#   <dir>/mbq_<s>.txt     : the same clip after `tools/anim/soma_to_smplh.pl` + `vibe_animcook --actions`, sampled on
#                           the canonical skeleton at 30 Hz: "J <n>", n lines "<name> <parent>", then one "F" line a frame
#                           with x y z qx qy qz qw (model space) per joint
#   <rig.npz>             : NVlabs/motionbricks tools/onnx/assets/soma_model_rig.npz (its standard_offsets)
# Usage: python -I mbricks_table.py <dir> <rig.npz> <clip> [<clip> ...]        (numpy, scipy)
# Solves W_soma_capture(j) = G * W_canonical(j) * C(j) for one constant C per joint (G: the cook's facing, yaw 0 or
# 180) and prints the table's rows with how constant C really was (2026-12-10: 0 - 1 degree median, legs to 12 at p95).
import sys
import numpy as np
from scipy.spatial.transform import Rotation as Rot

MAP30 = ("Hips Spine1 Spine2 Chest Neck1 Neck2 Head Jaw LeftEye RightEye LeftShoulder LeftArm LeftForeArm LeftHand "
         "LeftHandThumbEnd LeftHandMiddleEnd RightShoulder RightArm RightForeArm RightHand RightHandThumbEnd "
         "RightHandMiddleEnd LeftLeg LeftShin LeftFoot LeftToeBase RightLeg RightShin RightFoot RightToeBase").split()
PAIRS = [("Hips", "Hips"), ("Spine1", "Spine"), ("Spine2", "Spine1"), ("Chest", "Spine2"), ("Neck1", "Neck"),
         ("Head", "Head"), ("Jaw", "Jaw"), ("LeftEye", "LeftEye"), ("RightEye", "RightEye"),
         ("LeftShoulder", "LeftShoulder"), ("LeftArm", "LeftArm"), ("LeftForeArm", "LeftForeArm"), ("LeftHand", "LeftHand"),
         ("RightShoulder", "RightShoulder"), ("RightArm", "RightArm"), ("RightForeArm", "RightForeArm"), ("RightHand", "RightHand"),
         ("LeftLeg", "LeftUpLeg"), ("LeftShin", "LeftLeg"), ("LeftFoot", "LeftFoot"), ("LeftToeBase", "LeftToeBase"),
         ("RightLeg", "RightUpLeg"), ("RightShin", "RightLeg"), ("RightFoot", "RightFoot"), ("RightToeBase", "RightToeBase")]


def read_bvh_world_rots(path):
    """BVH -> names, per-joint world Rot over frames (channels ZYX intrinsic, as written)."""
    hier, motion = open(path).read().split("MOTION", 1)
    names, parents, chans, stack, last, end = [], [], [], [], -1, False
    for line in hier.splitlines():
        t = line.split()
        if not t:
            continue
        if t[0] in ("ROOT", "JOINT"):
            names.append(t[1]); parents.append(stack[-1] if stack else -1); chans.append([]); last = len(names) - 1
        elif t[0] == "End":
            end = True
        elif t[0] == "{":
            stack.append(-2 if end else last)
        elif t[0] == "}":
            if stack.pop() == -2:
                end = False
        elif t[0] == "CHANNELS":
            chans[last] = t[2:]
    rows = [l for l in motion.strip().splitlines() if l and (l[0].isdigit() or l[0] in "-.")]
    data = np.array([[float(x) for x in l.split()] for l in rows])
    c, world = 0, []
    for j in range(len(names)):
        axes, cols = "", []
        for ch in chans[j]:
            if not ch.endswith("position"):
                axes += ch[0]; cols.append(c)
            c += 1
        r = Rot.from_euler(axes, data[:, cols], degrees=True) if axes else Rot.identity(len(data))
        world.append(r if parents[j] < 0 else world[parents[j]] * r)
    return names, world


def load_dump(path):
    L = open(path).read().splitlines(); J = int(L[0].split()[1])
    names = [l.split()[0] for l in L[1:1 + J]]
    fr = np.array([[float(x) for x in l.split()[1:]] for l in L[1 + J:]]).reshape(-1, J, 7)
    return names, fr


def main():
    d, rig, clips = sys.argv[1], sys.argv[2], sys.argv[3:]
    S30 = np.load(rig, allow_pickle=False)["standard_offsets"]
    rows = {p[0]: [] for p in PAIRS}
    for s in clips:
        bn, bw = read_bvh_world_rots(f"{d}/mb_{s}_soma.bvh")
        cn, cf = load_dump(f"{d}/mbq_{s}.txt")
        F = min(len(cf), len(bw[0]))
        for sj, cj in PAIRS:
            Wcap = bw[bn.index(sj)][:F] * Rot.from_matrix(S30[MAP30.index(sj)])      # standard -> capture convention
            rows[sj].append((Rot.from_quat(cf[:F, cn.index(cj), 3:]), Wcap))
    best = None
    for gy in (0.0, 180.0):
        G = Rot.from_euler("y", gy, degrees=True)
        total, tab = 0.0, {}
        for sj, _ in PAIRS:
            qs = np.concatenate([(Wcan.inv() * G.inv() * Wcap).as_quat() for Wcan, Wcap in rows[sj]])
            qs[qs @ qs[0] < 0] *= -1
            m = Rot.from_quat(qs).mean()
            spread = np.degrees((Rot.from_quat(qs) * m.inv()).magnitude())
            tab[sj] = (m, np.median(spread), np.percentile(spread, 95))
            total += np.median(spread)
        if best is None or total < best[0]:
            best = (total, gy, tab)
    _, gy, tab = best
    print(f"// G yaw {gy:.0f}")
    for sj, cj in PAIRS:
        m, med, p95 = tab[sj]
        q = m.as_quat()
        print(f'    {{ "{cj}", {{ {q[3]:.6f}f, {q[0]:.6f}f, {q[1]:.6f}f, {q[2]:.6f}f }}, {{ 0.0f, 0.0f, 0.0f }} }},'
              f'   // SOMA {sj}: spread median {med:.1f} deg, p95 {p95:.1f}')


if __name__ == "__main__":
    main()
