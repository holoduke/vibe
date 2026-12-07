# Audio2Face-3D v3.0 (diffusion) offline bake: a 16 kHz mono wav -> 60 fps ARKit (52) + tongue (16) weights.
# Re-implements the SDK's diffusion geometry executor (windows of 1 s, stride 0.5 s, 30 centre frames each, GRU state
# carried) and its CPU blendshape solve (bounded least squares with L1/L2/temporal/symmetry terms) in numpy.
# Usage: python -I bake_face.py <model_dir> <out_dir> <emotions.txt> <wav16> [<wav16> ...]
#   emotions.txt: lines "<name> <amazement> <anger> <cheekiness> <disgust> <fear> <grief> <joy> <outofbreath> <pain> <sadness>"
import sys, os, json, time
import numpy as np
import soundfile as sf
import onnxruntime as ort
from scipy.optimize import lsq_linear

model_dir, out_dir, emo_path = sys.argv[1], sys.argv[2], sys.argv[3]
wavs = sys.argv[4:]
IDENT = 0  # Claire

info = json.load(open(os.path.join(model_dir, "network_info.json")))
P = info["params"]
SK, TG, JW, EY = P["skin_size"], P["tongue_size"], P["jaw_size"], P["eyes_size"]
L, R, C = P["num_frames_left_truncate"], P["num_frames_right_truncate"], P["num_frames_center"]
NF = L + R + C
BUF = info["audio_params"]["buffer_len"]
PADL = info["audio_params"]["padding_left"]
STRIDE = BUF * C // NF          # 8000
TOFF = BUF * L // NF            # 4000
FR = NF * 16000 / BUF           # 60 fps

emos = {}
for line in open(emo_path):
    p = line.split()
    if len(p) == 11: emos[p[0]] = np.array([float(x) for x in p[1:]], np.float32)

prov = ["CUDAExecutionProvider", "CPUExecutionProvider"] if os.environ.get("A2F_GPU") else ["CPUExecutionProvider"]
so = ort.SessionOptions(); so.intra_op_num_threads = os.cpu_count()
sess = ort.InferenceSession(os.path.join(model_dir, "network.onnx"), so, providers=prov)
print("providers", sess.get_providers(), flush=True)

md = np.load(os.path.join(model_dir, "model_data_Claire.npz"))
neutral_skin = md["neutral_skin"].reshape(-1)
neutral_tongue = md["neutral_tongue"].reshape(-1)


class Solver:
    def __init__(self, npz, cfg):
        z = np.load(npz)
        names = [n.decode() for n in z["poseNames"]][1:]
        self.names = names
        bp = json.load(open(cfg))["blendshape_params"]
        self.active = [i for i, a in enumerate(bp["bsSolveActivePoses"]) if a]
        self.mult = np.array(bp["bsWeightMultipliers"], np.float32)
        self.off = np.array(bp["bsWeightOffsets"], np.float32)
        neu = z["neutral"].astype(np.float64)
        mask = z["frontalMask"] if "frontalMask" in z.files else None
        idx = np.arange(neu.shape[0]) if mask is None else mask
        self.idx = np.stack([3 * idx, 3 * idx + 1, 3 * idx + 2], 1).reshape(-1)
        self.neutral = neu.reshape(-1)[self.idx]
        A = np.stack([z[names[i]].astype(np.float64).reshape(-1)[self.idx] for i in self.active], 1)
        self.A = A
        n = len(self.active)
        bb = np.linalg.norm(neu.max(0) - neu.min(0))
        sf_ = (bb / bp["templateBBSize"]) ** 2
        self.sf = sf_
        sym = bp["bsSolveSymmetryPoses"]
        act_sym = [sym[i] for i in self.active]
        rows = []
        for pid in set(act_sym):
            if pid < 0: continue
            ii = [k for k, s in enumerate(act_sym) if s == pid]
            if len(ii) == 2:
                r = np.zeros(n); r[ii[0]] = 1; r[ii[1]] = -1; rows.append(r)
        S = np.array(rows) if rows else np.zeros((0, n))
        l1, l2, tr, sr = bp["strengthL1regularization"], bp["strengthL2regularization"], bp["strengthTemporalSmoothing"], bp["strengthSymmetry"]
        self.tr = tr
        self.M = A.T @ A + l1 * l1 * 0.25 * sf_ * np.ones((n, n)) + l2 * 10 * sf_ * np.eye(n) + tr * 100 * sf_ * np.eye(n) + sr * 10 * sf_ * S.T @ S
        # (a square system M x = b, bounded 0..1: solved as least squares on its Cholesky factor)
        self.Lc = np.linalg.cholesky(self.M)
        self.prev = np.zeros(n)

    def solve(self, pose):
        d = pose.astype(np.float64)[self.idx] - self.neutral
        b = self.A.T @ d + self.tr * self.sf * self.prev
        # min 0.5 x'Mx - b'x, 0<=x<=1  ==  min |Lc' x - Lc^-1 b|^2
        y = np.linalg.solve(self.Lc, b)
        x = lsq_linear(self.Lc.T, y, bounds=(0.0, 1.0), method="bvls", tol=1e-10).x
        self.prev = x
        out = np.zeros(len(self.names))
        out[self.active] = x
        return out * self.mult + self.off


rng = np.random.default_rng(7)


def run(audio, emo, seed):
    """audio (16 kHz floats) -> (frames, 68) weights: 52 face units + 16 tongue, 60 fps from the first sample."""
    rng = np.random.default_rng(seed)
    N = len(audio)
    lat = np.zeros((2, 2, 1, 256), np.float32)
    ident = np.zeros((1, 3), np.float32); ident[0, IDENT] = 1
    emo_in = np.tile(emo, (1, C, 1)).astype(np.float32)
    fs, ft = [], []
    k = 0
    while True:
        s = -PADL + k * STRIDE
        if s + TOFF >= N: break
        win = np.zeros(BUF, np.float32)
        a, b = max(s, 0), min(s + BUF, N)
        if b > a: win[a - s:b - s] = audio[a:b]
        noise = rng.standard_normal((1, 3, NF, SK + TG + JW + EY)).astype(np.float32)
        pred, lat = sess.run(["prediction", "output_latents"], {"window": win[None], "identity": ident, "emotion": emo_in, "input_latents": lat, "noise": noise})
        for j in range(C):
            tgt = s + TOFF + j * BUF / NF
            if tgt < 0: continue
            if tgt >= N: break
            f = pred[0, L + j]
            fs.append(f[:SK]); ft.append(f[SK:SK + TG])
        k += 1
    sk = Solver(os.path.join(model_dir, "bs_skin_Claire.npz"), os.path.join(model_dir, "bs_skin_config_Claire.json"))
    tg = Solver(os.path.join(model_dir, "bs_tongue_Claire.npz"), os.path.join(model_dir, "bs_tongue_config_Claire.json"))
    W = np.array([sk.solve(neutral_skin + d) for d in fs])
    T = np.array([tg.solve(neutral_tongue + d) for d in ft])
    return np.concatenate([W, T], 1).clip(0, 1), sk.names + tg.names


os.makedirs(out_dir, exist_ok=True)
for wp in wavs:
    name = os.path.splitext(os.path.basename(wp))[0]
    audio, sr = sf.read(wp, dtype="float32")
    assert sr == 16000
    emo = emos.get(name, np.zeros(10, np.float32))
    t0 = time.time()
    allw, names = run(audio, emo, 7)
    # the face at rest with the same emotion (2 s of silence): taken away - the game's mood gives the still expression,
    # the curve only what speaking adds (the network's rest is not all zeros: a little frown, shrug, press)
    rest, _ = run(np.zeros(32000, np.float32), emo, 7)
    rest = np.median(rest[30:], axis=0)
    allw = (allw - rest[None]).clip(0, 1)
    np.save(os.path.join(out_dir, name + ".npy"), allw)
    with open(os.path.join(out_dir, name + ".names"), "w") as fo: fo.write("\n".join(names))
    print(f"{name}: {len(allw)} frames ({len(audio)/16000:.2f} s) in {time.time()-t0:.1f} s; jawOpen max {allw[:, names.index('jawOpen')].max():.2f}", flush=True)
    # ---- the game's curve file (src/engine/face_curve.h): the columns that move, 60 fps, 3 decimals
    keep = [i for i in range(allw.shape[1]) if allw[:, i].max() > 0.01]
    with open(os.path.join(out_dir, name + ".face"), "w", newline="\n") as fo:
        fo.write("# %s: Audio2Face-3D v3.0 (diffusion, identity Claire) from %s.ogg, the SDK's blendshape solve, its rest taken away (tools/voice/bake_face.py)\n" % (name, name))
        fo.write("# emotion in: %s\n" % " ".join("%.2f" % x for x in emo))
        fo.write("face 1\nfps %g\nkeys %s\n" % (FR, " ".join(names[i] for i in keep)))
        for r in allw[:, keep]:
            fo.write(" ".join(("%.3f" % x).rstrip("0").rstrip(".") if x > 0.0005 else "0" for x in r) + "\n")
