# The beach bar's evening music, made from nothing (no recording, no sample, no existing tune):
#   blender -b --python tools/music/make_party_music.py [-- amber papaya strut undertow lantern]
# (Blender only for its Python, numpy and its audio library `aud`, which writes Ogg Vorbis; 3 - 6 minutes.)
# Output (assets/music/): five stereo Ogg Vorbis files at 32 kHz and beach_party.txt, the index the game
# reads (src/engine/vk_engine/places/beach_music.cpp: the bar's programme through the evening).
#
#   amber_hour        sunset chill in A, 84 bpm: warm pads, a tine piano, shaker and rim, a soft lead
#   papaya_parade     tropical dance in C, 108 bpm: a steel-pan tune, congas, offbeat plucks, a light kick on every beat
#   boardwalk_strut   funk / disco in E minor, 116 bpm: octave bass, clavinet sixteenths, open hats off the beat,
#                     claps on two and four, string stabs, a tine piano
#   undertow          late-night house in A minor, 122 bpm: a heavy kick on every beat, sub bass off the beat,
#                     organ stabs that duck under the kick, a pad whose filter opens and closes
#   last_lantern      the closing tune in G, 72 bpm: a nylon guitar, a piano's tune, a pad, brushes
#
# The voices and the desk are tools/music/make_music.py's (its text is run here without its last part, at
# this file's sample rate); the voices a dance floor needs are added below.
#
# EVERY TRACK IS A LOOP WITHOUT A SEAM: it is rendered in a circle - a note or an echo that runs past the
# end comes round to the beginning (Loop.put), the room is a circular convolution, the compressor works on
# three copies in a row. A beat is a whole number of samples, so the length is exactly bars x 4 beats and
# the tempo written to the index is the true one (the lights follow it: phase = (pos - lead) / rate x bpm / 60).
#
# THE FILE holds 0.5 s before the loop (the loop's end) and 1 s after it (its beginning again), so that the
# coder has real music on both sides of the cut; the game plays [lead, lead + loop) round and round.
# The index: `track <slot> <file> <bpm> <bars> <lead samples> <loop samples> <rate> <channels> <title>`.
# Nobody listens while this runs: what each track is, is measured and written into the index as comments
# (level, spectrum, stereo width, where the beat falls, the cut read back from the coded file).
import math, os, sys, wave
import numpy as np

_here = os.path.dirname(os.path.abspath(__file__))
exec(open(os.path.join(_here, 'make_music.py')).read().split('\nonly = [a for a')[0])      # (everything but "render the station's songs")
SR = 32000          # (make_music.py's functions read this global when they are called)
LEAD_S, POST_S = 0.5, 1.0
BITRATE = 112000

# ------------------------------------------------------------------ voices for a dance floor
STR['clav'] = (0.07, 26, 6.5, 0.35, 1.5e-4, 14.0, 0.02)
STR['nylon'] = (0.30, 22, 2.4, 0.40, 0.3e-4, 7.0, 0.06)

@cached
def kick4(heavy=0):
    """A kick for every beat: a sine that falls from 120 - 140 Hz to 44, with the beater's click. Starts on its sample."""
    t = T_(0.5); f = 44.0 + (96.0 if heavy else 76.0) * np.exp(-t / 0.028)
    s = np.sin(TAU * np.cumsum(f) / SR) * np.exp(-t / (0.21 if heavy else 0.14))
    n = int(0.006 * SR); s[:n] += (0.22 if heavy else 0.16) * bandnoise(n, 1500.0, 6000.0, 12) * np.exp(-np.arange(n) / (0.0015 * SR))
    return s
@cached
def sub(m, dur_ms, vel_q):
    return tone(hz(m), dur_ms / 1000.0, (1.0, 2.0, 3.0), (1.0, 0.25, 0.06), (0.6, 1.2, 2.0), attack=0.006, release=0.05) * (vel_q / 8.0)
@cached
def synbass(m, dur_ms, vel_q):
    k = np.arange(1, 17); vel = vel_q / 8.0
    return tone(hz(m), dur_ms / 1000.0, k, 1.0 / k / (1.0 + (k / 5.0) ** 2), 2.5 * (1.0 + 0.3 * k), attack=0.003, release=0.04) * vel
@cached
def pad(m, dur_ms, vel_q, cut=1400, side=0, att_ms=350):
    """Three saws a few cents apart behind a filter that stands still: a pad (slow) or a string section's stab (quick)."""
    f = hz(m); k = np.arange(1, 25)
    a = 1.0 / k / (1.0 + (k * f / float(cut)) ** 2)
    out = None
    for d, vr in zip((0.996, 1.0, 1.005) if side == 0 else (0.994, 1.002, 1.007), (4.6, 5.1, 5.5)):
        o = tone(f * d, dur_ms / 1000.0, k, a, (0.0,) * len(k), attack=att_ms / 1000.0, release=0.5 if att_ms > 100 else 0.12, vib=(vr, 0.0025, 0.3))
        out = o if out is None else out + o
    return out * (vel_q / 8.0) * 0.33
@cached
def pluck(m, dur_ms, vel_q):
    k = np.arange(1, 15)
    return tone(hz(m), dur_ms / 1000.0, k, 1.0 / k, 5.0 * (1.0 + 0.6 * k), attack=0.002, release=0.04) * (vel_q / 8.0)
@cached
def steelpan(m, dur_ms, vel_q):
    vel = vel_q / 8.0
    return tone(hz(m), dur_ms / 1000.0, (1.0, 2.0, 3.0, 4.02, 5.4), (1.0, 0.55, 0.18, 0.12, 0.05 * vel), (5.0, 6.5, 9.0, 12.0, 18.0), attack=0.002, release=0.1) * vel
@cached
def marimba(m, dur_ms, vel_q):
    vel = vel_q / 8.0
    return tone(hz(m), dur_ms / 1000.0, (1.0, 4.0, 9.2), (1.0, 0.25, 0.05 * vel), (7.0, 14.0, 25.0), attack=0.002, release=0.06) * vel
@cached
def softlead(m, dur_ms, vel_q):
    return tone(hz(m), dur_ms / 1000.0, (1.0, 2.0, 3.0, 4.0), (1.0, 0.3, 0.12, 0.04), (0.3, 0.6, 1.0, 1.5), attack=0.03, release=0.12, vib=(5.0, 0.004, 0.2)) * (vel_q / 8.0)
@cached
def conga(kind=0):
    """0 the high drum open, 1 the low drum open, 2 a slap, 3 the finger tips."""
    t = T_(0.3); f = (330.0, 222.0, 360.0, 300.0)[kind] * (1.0 + 0.08 * np.exp(-t / 0.02))
    body = np.sin(TAU * np.cumsum(f) / SR) * np.exp(-t / (0.12, 0.15, 0.035, 0.03)[kind])
    nz = bandnoise(len(t), 600.0 if kind != 2 else 1800.0, 5000.0 if kind != 2 else 9000.0, 110 + kind) * np.exp(-t / (0.012 if kind != 2 else 0.03))
    return (body + (0.15, 0.12, 0.6, 0.25)[kind] * nz) * (1.0, 1.0, 0.8, 0.45)[kind]
@cached
def hat2(var=0, open_=0):
    t = T_(0.4 if open_ else 0.08); return 0.3 * bandnoise(len(t), 7000.0, 14000.0, 140 + var) * np.exp(-t / (0.13 if open_ else 0.02))

def pan_gains(p):
    a = (p + 1.0) * math.pi / 4.0
    return math.cos(a), math.sin(a)
def nice_beat(bpm):
    """Samples a beat: a multiple of 64 near 60 / bpm whose factors are small (the whole loop goes through one FFT)."""
    def big(v):
        p = 2; top = 1
        while v > 1:
            while v % p == 0: v //= p; top = max(top, p)
            p += 1
        return top
    k0 = int(round(60.0 / bpm * SR / 64.0))
    return 64 * min(range(k0 - 3, k0 + 4), key=lambda k: (big(k), abs(k - k0)))
def tiled(fn, x):
    n = len(x); return fn(np.tile(x, 3))[n:2 * n]
def cconv(x, ir):
    n = len(x); return np.fft.irfft(np.fft.rfft(x) * np.fft.rfft(ir[:n], n), n)

class Loop(Song):
    """A song rendered in a circle: bars x 4 beats of a whole number of samples each; what runs past the end comes round."""
    def __init__(s, name, title, bpm, bars, seed=1, swing=0.5):
        s.name, s.title, s.swing, s.bpb, s.bars = name, title, swing, 4, bars
        s.spb = nice_beat(bpm); s.bpm = 60.0 * SR / s.spb
        s.n = bars * 4 * s.spb
        s.bus = {}; s.rng = np.random.default_rng(seed); s.kicks = []
    def T(s, bar, beat, raw=False):
        p = bar * 4 + beat; ip = math.floor(p + 1e-9); fr = p - ip
        if not raw: fr = fr * 2.0 * s.swing if fr < 0.5 else s.swing + (fr - 0.5) * 2.0 * (1.0 - s.swing)
        return (ip + fr) * s.spb / SR
    def put(s, bus, sig, t, gain=1.0, human=0.006):
        b = s.bus.setdefault(bus, np.zeros(s.n))
        i = int(round((t + (s.rng.uniform(-human, human) if human else 0.0)) * SR)) % s.n
        L = min(len(sig), s.n); e = i + L
        if e <= s.n: b[i:e] += gain * sig[:L]
        else:
            k = s.n - i; b[i:] += gain * sig[:k]; b[:L - k] += gain * sig[k:L]
    def kick(s, bus, sig, bar, beat, vel=1.0):
        """On its sample exactly (the lights go by the beat); remembered for the ducking."""
        t = s.T(bar, beat, True); s.kicks.append(t); s.put(bus, sig, t, vel, human=0.0)
    def pump(s, depth=0.6, tau=0.17):
        """The gain of what ducks under the kick: down at each one, back up in a quarter of a second."""
        env = np.ones(s.n); m = int(0.6 * SR); sh = 1.0 - depth * np.exp(-np.arange(m) / (tau * SR)); sh[:64] = np.linspace(1.0, sh[64], 64)
        for t in s.kicks:
            idx = (int(round(t * SR)) + np.arange(m)) % s.n
            env[idx] = np.minimum(env[idx], sh)
        return env
    def echo(s, beats, g=0.3):
        d = int(round(beats * s.spb))
        return lambda x: x + g * np.roll(x, d) + g * g * np.roll(x, 2 * d)
    def sweep(s, bars, lo, hi):
        """A filter that opens and closes once every `bars` (a whole number of times round the loop)."""
        def f(x):
            dull = eq(x, lambda q: 1.0 / (1.0 + (q / lo) ** 4)); bright = eq(x, lambda q: 1.0 / (1.0 + (q / hi) ** 4))
            g = 0.5 - 0.5 * np.cos(TAU * np.arange(s.n) / (bars * 4 * s.spb))
            return dull * (1.0 - g) + bright * g
        return f

def pmaster(S, levels, sends, pans, decay=1.2, wet=0.2, fx=None, hp=45.0):
    L = np.zeros(S.n); R = np.zeros(S.n); snd = np.zeros(S.n); rep = []
    for b, x in S.bus.items():
        if fx and b in fx: x = fx[b](x)
        r = gated_rms(x)
        if r <= 0.0: rep.append(b + ' SILENT'); continue
        lv = levels[b]
        if isinstance(lv, tuple):          # (a drum: levelled by its PEAK - a few hits a bar have next to no RMS, and levelled by that they came out far too loud)
            r = float(np.percentile(np.abs(x[np.abs(x) > 1e-4 * np.abs(x).max()]), 99.9)); lv = lv[0]
        g = 10.0 ** (lv / 20.0) / r; gl, gr = pan_gains(pans.get(b, 0.0))
        L += g * gl * x; R += g * gr * x; snd += g * x * sends.get(b, 0.2)
        rep.append('%s %.0f%s' % (b, lv, 'pk' if isinstance(levels[b], tuple) else ''))
    L += wet * cconv(snd, room_ir(decay, 250.0, 7000.0, seed=31)); R += wet * cconv(snd, room_ir(decay, 250.0, 7000.0, pre=0.017, seed=32))
    both = lambda: gated_rms(np.concatenate([L, R]))
    g = 10.0 ** (-18.0 / 20.0) / (both() + 1e-12); L *= g; R *= g
    def gain(m):                                   # (one compressor for both sides: the picture does not wander)
        env = np.sqrt(smooth(m * m, 0.03) + 1e-12); thr = 10.0 ** (-19.0 / 20.0)
        return smooth(np.where(env > thr, (env / thr) ** (1.0 / 2.2 - 1.0), 1.0), 0.08)
    g = tiled(gain, np.sqrt(0.5 * (L * L + R * R))); L *= g; R *= g
    # speakers on stands under the open sky: real bass, a soft top
    curve = lambda f: 1.0 / np.sqrt(1.0 + (hp / f) ** 4) / np.sqrt(1.0 + (f / 13000.0) ** 6)
    L = eq(L, curve); R = eq(R, curve)
    g = 10.0 ** (-17.0 / 20.0) / (both() + 1e-12); L = np.tanh(L * g * 1.2) / 1.2; R = np.tanh(R * g * 1.2) / 1.2
    g = 10.0 ** (-16.5 / 20.0) / (both() + 1e-12); L *= g; R *= g
    pk = max(float(np.max(np.abs(L))), float(np.max(np.abs(R))))
    if pk > 0.89: L *= 0.89 / pk; R *= 0.89 / pk
    print('MIX', S.name, '| buses:', ', '.join(rep)); sys.stdout.flush()
    return np.stack([L, R], 1), rep

# ------------------------------------------------------------------ 1. sunset
def amber():
    S = Loop('amber_hour', 'Amber Hour', 84.0, 48, seed=41)
    prog = ['Dmaj7', 'C#m7', 'Bm7', 'E9', 'Dmaj7', 'C#m7', 'F#m7', 'E7']
    A = tune('F#5:1.5 E5:.5 C#5:2 | E5:1 C#5:1 B4:2 | D5:1.5 C#5:.5 B4:1 A4:1 | B4:3 r:1 | F#5:1 A5:1 F#5:1 E5:1 | E5:1.5 C#5:.5 G#4:2 | A4:1 C#5:1 E5:1.5 C#5:.5 | B4:3 r:1')
    B = tune('A5:2 F#5:1 E5:1 | G#5:1.5 E5:.5 C#5:2 | r:1 D5:1 F#5:1 A5:1 | G#5:2 E5:2 | A5:1.5 F#5:.5 D5:2 | E5:1 G#5:1 B5:2 | A5:1 F#5:1 E5:1 C#5:1 | E5:3 r:1')
    for bar in range(48):
        cyc, b = bar // 8, bar % 8; sym = prog[b]; R = root_at(sym, 33)
        out = bar >= 46
        drums = cyc in (1, 2, 4, 5) and not out
        for m in voicing(sym, 57, 4):
            S.note('pad_l', pad, m, bar, 0, 4.0, 0.6, raw=True, args=(2400, 0, 350)); S.note('pad_r', pad, m, bar, 0, 4.0, 0.6, raw=True, args=(2400, 1, 350))
        if cyc == 3:                       # the break: the tine piano walks up and down the chord
            v = voicing(sym, 61, 4)
            for p in range(8): S.note('keys', epiano, v[(0, 1, 2, 3, 2, 1, 2, 3)[p]], bar, p * 0.5, 0.9, 0.6 if p % 2 == 0 else 0.45)
        else:
            S.strum('keys', epiano, voicing(sym, 54, 4), bar, 0, 2.4, 0.6, spread=0.012)
            S.strum('keys', epiano, voicing(sym, 59, 3), bar, 2.5, 1.2, 0.45, spread=0.01)
        for p in range(8): S.hit('perc', shaker(p % 3), bar, p * 0.5, (0.85 if p % 2 == 1 else 0.5) * (0.7 if cyc == 0 else 1.0))
        if drums:
            S.kick('drums', kick(1), bar, 0, 0.9); S.kick('drums', kick(1), bar, 2.5, 0.6)
            for bt in (1, 3): S.hit('perc', rim(), bar, bt, 0.9)
        if cyc != 0:
            q = 0.6 if cyc == 3 or out else 1.0
            S.note('bass', 'ebass', R, bar, 0, 1.5, 0.85 * q, raw=True); S.note('bass', 'ebass', R, bar, 2.5, 0.5, 0.7 * q, raw=True)
            S.note('bass', 'ebass', R + 7 if R + 7 <= 45 else R - 5, bar, 3, 0.9, 0.7 * q, raw=True)
        mel = A if cyc in (2, 5) else B if cyc == 4 else None
        if mel and not out:
            for (bt, d, m) in mel[b]: S.note('lead', softlead, m, bar, bt, d * 0.95, 0.75)
    y, rep = pmaster(S, {'pad_l': -16.0, 'pad_r': -16.0, 'keys': -11.5, 'perc': (-7.0,), 'drums': (-6.0,), 'bass': -12.0, 'lead': -11.5},
                     {'pad_l': 0.4, 'pad_r': 0.4, 'keys': 0.4, 'perc': 0.25, 'drums': 0.1, 'bass': 0.05, 'lead': 0.55},
                     {'pad_l': -0.7, 'pad_r': 0.7, 'keys': -0.2, 'perc': 0.35, 'lead': 0.15}, decay=1.8, wet=0.28, fx={'lead': S.echo(0.75, 0.28)})
    return S, y, 'A major'

# ------------------------------------------------------------------ 2. tropical
def papaya():
    S = Loop('papaya_parade', 'Papaya Parade', 108.0, 64, seed=43)
    prog = ['C', 'F', 'G', 'C', 'Am', 'F', 'G', 'G']
    A = tune('E5:.5 G5:.5 C6:1 B5:.5 G5:.5 E5:1 | F5:.5 A5:.5 C6:1 A5:1 F5:1 | G5:.5 B5:.5 D6:1 B5:.5 G5:1.5 | E5:1 G5:1 C6:2 |'
             'C6:.5 A5:.5 E5:1 A5:.5 C6:1.5 | A5:.5 F5:.5 C5:1 F5:1 A5:1 | B5:.5 G5:.5 D5:1 G5:.5 B5:1.5 | D6:1 B5:1 G5:2')
    B = tune('G5:1.5 E5:.5 G5:.5 C6:1.5 | A5:1.5 F5:.5 A5:.5 C6:1.5 | B5:1 D6:1 B5:.5 G5:1.5 | C6:3 r:1 |'
             'E6:1 C6:.5 A5:.5 C6:2 | C6:1 A5:.5 F5:.5 A5:2 | D6:1 B5:.5 G5:.5 B5:1 D6:1 | D6:2 B5:1 G5:1')
    CG = (3, 3, 2, 3, 3, 3, 0, 0, 3, 3, 2, 3, 3, 1, 0, 0)
    for bar in range(64):
        cyc, b = bar // 8, bar % 8; sym = prog[b]; R = root_at(sym, 36)
        out = bar >= 62; brk = cyc == 4
        for p in range(16):
            k = CG[p]; S.hit('conga', conga(k), bar, p * 0.25, (0.9 if k < 2 else 0.8 if k == 2 else 0.5), raw=True)
            if cyc >= 1: S.hit('shk', shaker(p % 3), bar, p * 0.25, 0.8 if p % 2 == 0 else 0.45, raw=True)
        if not brk:
            for bt in range(4): S.strum('pluck', pluck, voicing(sym, 60, 3), bar, bt + 0.5, 0.4, 0.7, spread=0.004)
        if cyc >= 1 and not brk and not out:
            for bt in range(4): S.kick('kick', kick4(0), bar, bt, 0.95 if bt % 2 == 0 else 0.85)
            for (bt, o, d) in ((0, 0, 0.9), (1.5, 7, 0.45), (2.5, 12, 0.45), (3, 7, 0.9)): S.note('bass', synbass, R + o, bar, bt, d, 0.85, raw=True)
        if cyc in (3, 5, 6, 7) and not out:
            for bt in (1, 3): S.hit('clap', clap(), bar, bt, 0.9)
        if brk:                            # the break: the pans roll the chord, a marimba climbs it
            v = voicing(sym, 67, 3)
            for p in range(16): S.note('lead', steelpan, v[p % 3], bar, p * 0.25, 0.3, 0.35 + 0.02 * p, raw=True)
            for p in range(8): S.note('mar', marimba, voicing(sym, 60, 4)[(0, 1, 2, 3, 2, 3, 1, 2)[p]], bar, p * 0.5, 0.45, 0.6)
            if b >= 6:
                for bt in range(4): S.kick('kick', kick4(0), bar, bt, 0.6 + 0.08 * bt + 0.1 * (b - 6))
        mel = A if cyc in (2, 5, 7) else B if cyc in (3, 6) else None
        if mel and not out:
            for (bt, d, m) in mel[b]:
                S.note('lead', steelpan, m, bar, bt, d, 0.85)
                if cyc >= 6 and d >= 1.0: S.note('lead', steelpan, below(sym, m), bar, bt, d, 0.55)
        if cyc in (6, 7) and not out:
            for bt in range(4): S.note('mar', marimba, voicing(sym, 72, 3)[bt % 3], bar, bt + 0.5, 0.4, 0.55)
    y, rep = pmaster(S, {'conga': (-7.0,), 'shk': (-11.0,), 'pluck': -13.5, 'kick': (-6.0,), 'bass': -12.0, 'clap': (-8.0,), 'lead': -11.0, 'mar': -15.0},
                     {'conga': 0.25, 'shk': 0.2, 'pluck': 0.3, 'kick': 0.03, 'bass': 0.03, 'clap': 0.35, 'lead': 0.45, 'mar': 0.4},
                     {'conga': -0.45, 'shk': 0.5, 'pluck': 0.35, 'clap': -0.15, 'lead': 0.1, 'mar': -0.4}, decay=1.0, wet=0.2)
    return S, y, 'C major'

# ------------------------------------------------------------------ 3. funk / disco
def strut():
    S = Loop('boardwalk_strut', 'Boardwalk Strut', 116.0, 64, seed=47)
    PA = ['Em7', 'Em7', 'A7', 'A7'] * 2; PB = ['Cmaj7', 'Bm7', 'Am7', 'B7'] * 2
    line = tune('E5:4 | D5:4 | C5:2 E5:2 | F#5:3 r:1 | G5:4 | F#5:4 | E5:2 G5:2 | A5:2 B5:2')
    BL = ((0, 0), (2, 12), (3, 12), (4, 0), (6, 12), (7, 10), (8, 0), (10, 12), (11, 12), (12, 0), (14, 7), (15, 10))
    CL = (1, 0, 1, 1, 0, 1, 0, 1, 1, 0, 1, 1, 0, 1, 1, 0)
    for bar in range(64):
        sec, b = bar // 8, bar % 8; isB = sec in (3, 6); sym = (PB if isB else PA)[b]; R = root_at(sym, 38)
        out = bar >= 62; brk = sec == 4
        for bt in range(4): S.kick('kick', kick4(0), bar, bt, 0.95)
        if not brk:
            for bt in (1, 3): S.hit('snare', snare(bt), bar, bt, 0.9)
        if (sec >= 2 or brk) and not out:
            for bt in (1, 3): S.hit('clap', clap(), bar, bt, 0.9)
        for bt in range(4):
            S.hit('hat', hat2(bt % 3), bar, bt, 0.55, raw=True); S.hit('hat', hat2(0, 1), bar, bt + 0.5, 0.8, raw=True)
            if sec >= 5 and not out:
                for q in (0.25, 0.75): S.hit('hat', hat2(1), bar, bt + q, 0.3, raw=True)
        if out and b == 7:
            for k in range(4): S.hit('snare', snare(k % 3), bar, 3 + k * 0.25, 0.45 + 0.12 * k, raw=True)
        for (p, o) in BL: S.note('bass', 'ebass', R + o, bar, p * 0.25, 0.22 if o else 0.4, 0.9 if o == 0 else 0.7, raw=True)
        if sec >= 1 and not out:
            v = voicing(sym, 59, 3)
            for p in range(16):
                if CL[p]:
                    for m in v: S.note('clav', 'clav', m, bar, p * 0.25, 0.2, 0.8 if p % 4 == 0 else 0.55, raw=True)
        if sec in (2, 3, 5, 6, 7) and not out:
            S.strum('keys', epiano, voicing(sym, 55, 4), bar, 0, 1.5, 0.65, spread=0.006); S.strum('keys', epiano, voicing(sym, 55, 4), bar, 2.5, 1.0, 0.5, spread=0.006)
        if sec in (2, 5, 7) and not out:
            for (bt, d) in ((3.5, 0.4),) if b % 2 == 0 else ((1.5, 0.3), (3.0, 0.3)):
                for m in voicing(sym, 67, 3): S.note('str', pad, m, bar, bt, d, 0.8, raw=True, args=(3500, 0, 30))
        if isB:
            for (bt, d, m) in line[b]:
                S.note('str', pad, m, bar, bt, d * 0.97, 0.7, raw=True, args=(3500, 0, 60)); S.note('str', pad, m + 12, bar, bt, d * 0.97, 0.45, raw=True, args=(3500, 1, 60))
    y, rep = pmaster(S, {'kick': (-5.0,), 'snare': (-5.0,), 'clap': (-9.0,), 'hat': (-8.0,), 'bass': -11.5, 'clav': -12.5, 'keys': -14.0, 'str': -13.5},
                     {'kick': 0.03, 'snare': 0.2, 'clap': 0.35, 'hat': 0.1, 'bass': 0.03, 'clav': 0.2, 'keys': 0.35, 'str': 0.5},
                     {'hat': 0.3, 'clap': -0.1, 'clav': -0.5, 'keys': 0.45, 'str': 0.15}, decay=0.9, wet=0.18, fx={'clav': S.sweep(1, 900.0, 5000.0)})
    return S, y, 'E minor'

# ------------------------------------------------------------------ 4. late-night house
def undertow():
    S = Loop('undertow', 'Undertow', 122.0, 72, seed=53)
    prog = ['Am7', 'Am7', 'Fmaj7', 'Em7']
    motif = tune('E5:3 D5:1 | C5:2 r:2 | C5:3 A4:1 | B4:2 r:2')
    for bar in range(72):
        sec, b = bar // 8, bar % 8; sym = prog[bar % 4]; R = root_at(sym, 33)
        brk = sec == 4; last = sec == 8
        if not brk:
            for bt in range(4): S.kick('kick', kick4(1), bar, bt, 1.0)
            for bt in range(4): S.note('sub', sub, R, bar, bt + 0.5, 0.42, 0.9, raw=True)
        elif b >= 4: S.note('sub', sub, R, bar, 0, 3.6, 0.6, raw=True)
        for p in range(16):
            if not (brk and b < 4): S.hit('hat', hat2(p % 3), bar, p * 0.25, (0.7 if p % 4 == 2 else 0.35 if p % 2 == 0 else 0.22), raw=True)
        if sec >= 2 and not brk and not last:
            for bt in range(4): S.hit('ohat', hat2(0, 1), bar, bt + 0.5, 0.8, raw=True)
        if sec >= 2 and not (brk and b < 4) and not (last and b >= 4):
            for bt in (1, 3): S.hit('clap', clap(), bar, bt, 0.9, raw=True)
        if brk and b == 7:
            for k in range(16): S.hit('clap', snare(k % 3), bar, k * 0.25, 0.2 + 0.05 * k, raw=True)
        if sec >= 1:
            v = voicing(sym, 57, 4)
            for bt in ((0.75,) if (last and b >= 4) else (0.75, 1.5, 2.75, 3.5)):
                for m in v: S.note('stab', organ, m, bar, bt, 0.25, 0.8, raw=True, args=(0,))
        if 2 <= sec <= 7:
            for m in voicing(sym, 52, 4):
                S.note('pad_l', pad, m, bar, 0, 4.0, 0.6, raw=True, args=(2600, 0, 350)); S.note('pad_r', pad, m, bar, 0, 4.0, 0.6, raw=True, args=(2600, 1, 350))
        if sec in (3, 6, 7):
            v = voicing(sym, 69, 4)
            for p in range(16): S.note('arp', pluck, v[(0, 2, 1, 3, 2, 0, 3, 1)[p % 8]], bar, p * 0.25, 0.2, 0.75 if p % 4 == 0 else 0.5, raw=True)
        if sec in (5, 6, 7):
            for (bt, d, m) in motif[bar % 4]: S.note('lead', softlead, m, bar, bt, d * 0.95, 0.75, raw=True)
    # the break's riser: eight bars of hiss that grows, cut at the drop
    n = 8 * 4 * S.spb; t = np.arange(n) / n
    S.put('riser', bandnoise(n, 1500.0, 12000.0, 333) * t ** 2.5, S.T(32, 0, True), 1.0, human=0.0)
    duck = S.pump(0.6, 0.17)
    sw = S.sweep(24, 500.0, 6000.0)
    y, rep = pmaster(S, {'kick': (-5.0,), 'sub': -13.5, 'hat': (-10.0,), 'ohat': (-8.0,), 'clap': (-7.0,), 'stab': -12.0, 'pad_l': -15.5, 'pad_r': -15.5, 'arp': -14.5, 'lead': -14.0, 'riser': -20.0},
                     {'kick': 0.02, 'sub': 0.0, 'hat': 0.1, 'ohat': 0.15, 'clap': 0.4, 'stab': 0.45, 'pad_l': 0.4, 'pad_r': 0.4, 'arp': 0.45, 'lead': 0.6, 'riser': 0.3},
                     {'hat': 0.25, 'ohat': -0.3, 'clap': 0.1, 'stab': -0.2, 'pad_l': -0.8, 'pad_r': 0.8, 'arp': 0.4, 'lead': -0.15}, decay=1.5, wet=0.24,
                     fx={'stab': lambda x: x * duck, 'pad_l': lambda x: sw(x) * duck, 'pad_r': lambda x: sw(x) * duck, 'arp': lambda x: S.echo(0.75, 0.35)(x) * duck, 'lead': S.echo(1.5, 0.4)})
    return S, y, 'A minor'

# ------------------------------------------------------------------ 5. the closing tune
def lantern():
    S = Loop('last_lantern', 'Last Lantern', 72.0, 40, seed=59)
    PA = [('G',), ('Em7',), ('C',), ('D7',), ('G',), ('Bm7',), ('C', 'D7'), ('G',)]
    PB = [('Em7',), ('C',), ('G',), ('D7',), ('Em7',), ('C',), ('D7',), ('D7',)]
    A = tune('B4:1.5 D5:.5 G5:2 | G5:1 E5:1 B4:2 | E5:1.5 G5:.5 E5:1 C5:1 | D5:3 r:1 | B4:1 D5:1 G5:1 B5:1 | A5:1.5 F#5:.5 D5:2 | E5:1 G5:1 F#5:1 A5:1 | G5:3 r:1')
    B = tune('G5:1.5 E5:.5 B4:2 | E5:1 G5:1 C6:2 | B5:1.5 G5:.5 D5:2 | F#5:3 r:1 | G5:1 B5:1 E6:2 | E6:1 C6:1 G5:2 | A5:1.5 F#5:.5 D5:1 F#5:1 | A5:3 r:1')
    for bar in range(40):
        cyc, b = bar // 8, bar % 8; syms = (PB if cyc == 3 else PA)[b]
        out = bar >= 38
        for p in range(8):
            sym = syms[0] if (len(syms) == 1 or p < 4) else syms[1]
            v = voicing(sym, 50, 5)
            S.note('gtr', 'nylon', v[(0, 2, 3, 4, 3, 2, 3, 4)[p]], bar, p * 0.5, 1.6, 0.7 if p % 4 == 0 else 0.5)
            if cyc >= 1 and p in (0, 4): S.note('bass', 'bass', root_at(sym, 38), bar, p * 0.5, 1.8 if p == 0 else 1.4, 0.8 if p == 0 else 0.65)
            if cyc >= 1 and not out: S.hit('brush', brush(p % 3), bar, p * 0.5, 0.9 if p in (2, 6) else 0.4)
        if cyc in (2, 3) : S.kick('drums', kick(1), bar, 0, 0.8)
        for m in voicing(syms[0], 55, 3):
            S.note('pad_l', pad, m, bar, 0, 4.0, 0.55, raw=True, args=(1000, 0, 350)); S.note('pad_r', pad, m, bar, 0, 4.0, 0.55, raw=True, args=(1000, 1, 350))
        if cyc in (2, 3):
            for m in voicing(syms[0], 60, 3): S.note('ooh', ooh, m, bar, 0, 3.9, 0.6, raw=True)
        if cyc in (1, 2, 4):
            for (bt, d, m) in A[b]:
                S.note('piano', piano, m, bar, bt, d, 0.62 if cyc == 4 else 0.7, args=(0,))
                if cyc == 2 and d >= 1.5: S.note('piano', piano, below(syms[0], m), bar, bt, d, 0.45, args=(0,))
        if cyc == 3:
            for (bt, d, m) in B[b]: S.note('lead', 'nylon', m, bar, bt, d, 0.85, vib=1 if d >= 2.0 else 0)
    y, rep = pmaster(S, {'gtr': -11.5, 'bass': -12.5, 'brush': (-12.0,), 'drums': (-9.0,), 'pad_l': -18.5, 'pad_r': -18.5, 'ooh': -17.0, 'piano': -13.5, 'lead': -10.5},
                     {'gtr': 0.35, 'bass': 0.05, 'brush': 0.2, 'drums': 0.1, 'pad_l': 0.4, 'pad_r': 0.4, 'ooh': 0.7, 'piano': 0.45, 'lead': 0.5},
                     {'gtr': -0.35, 'brush': 0.3, 'pad_l': -0.7, 'pad_r': 0.7, 'piano': 0.3, 'lead': 0.1}, decay=1.9, wet=0.3)
    return S, y, 'G major'

# ------------------------------------------------------------------ what it is, in numbers
def measure(S, y):
    n = S.n; mid = 0.5 * (y[:, 0] + y[:, 1])
    Y = np.abs(np.fft.rfft(mid)) ** 2; f = np.fft.rfftfreq(n, 1.0 / SR); tot = Y.sum()
    bands = [Y[(f >= a) & (f < b)].sum() / tot * 100.0 for a, b in ((0, 200), (200, 2000), (2000, SR))]
    cen = float((Y * f).sum() / tot)
    pk = db(float(np.max(np.abs(y)))); rms = db(gated_rms(np.concatenate([y[:, 0], y[:, 1]])))
    corr = float(np.corrcoef(y[:, 0], y[:, 1])[0, 1]); dc = float(np.max(np.abs(y.mean(0))))
    # a third-octave band that stands 12 dB over both its neighbours is a fault
    cs = [50.0 * 2.0 ** (k / 3.0) for k in range(24)]
    tb = [10.0 * math.log10(Y[(f >= c / 2 ** (1 / 6)) & (f < c * 2 ** (1 / 6))].sum() + 1e-20) for c in cs]
    harsh = ['%.0f Hz' % cs[i] for i in range(1, len(cs) - 1) if tb[i] > tb[i - 1] + 12.0 and tb[i] > tb[i + 1] + 12.0]
    # where the beat falls: the onsets (the level's rises, 2 ms window) folded at the beat and at the bar
    env = tiled(lambda x: smooth(x, 0.002), mid * mid)
    on = np.maximum(np.diff(np.concatenate([env[-1:], env])), 0.0)
    fold = on.reshape(-1, S.spb).sum(0); p = int(np.argmax(fold)); p = p - S.spb if p > S.spb // 2 else p
    foldb = on.reshape(-1, 4 * S.spb).sum(0); pb = int(np.argmax(foldb))
    # ... and at the kicks themselves (their places are known: Loop.kick): where the level rises fastest within 15 ms of each
    ki = np.array([int(round(t * SR)) % n for t in S.kicks]); w = int(0.015 * SR)
    offs = np.array([(int(np.argmax(on[(i + np.arange(-w, w)) % n])) - w) / SR * 1000.0 for i in ki]) if len(ki) else np.zeros(1)
    grid = float(np.max(np.abs((ki + S.spb // 4) % (S.spb // 2) - S.spb // 4))) / SR * 1000.0 if len(ki) else 0.0
    # the tempo an onset detector would find (all bands)
    e2 = tiled(lambda x: smooth(x, 0.01), np.abs(mid)); o2 = np.maximum(np.diff(np.concatenate([e2[-1:], e2])), 0.0)[: (n // 64) * 64].reshape(-1, 64).sum(1)
    ac = np.fft.irfft(np.abs(np.fft.rfft(o2 - o2.mean())) ** 2); r = SR / 64.0
    lags = np.arange(int(r * 60.0 / 180.0), int(r * 60.0 / 55.0)); best = lags[int(np.argmax(ac[lags]))]
    found = 60.0 * r / best
    mult = min((1.0, 2.0, 0.5, 1.5, 0.75, 3.0), key=lambda k: abs(found * k - S.bpm))
    info = ('%s: %.1f s, %d bars at %.4f bpm, peak %.1f dBFS, RMS %.1f dBFS, energy below 200 Hz %.0f %%, 200 Hz - 2 kHz %.0f %%, above %.0f %%, centre of the spectrum %.0f Hz, '
            'left/right correlation %.2f, DC %.5f%s' % (S.name, n / SR, S.bars, S.bpm, pk, rms, bands[0], bands[1], bands[2], cen, corr, dc, (', A BAND STANDS OUT: ' + ' '.join(harsh)) if harsh else ''))
    tempo = ('%s beat: the onsets folded at the beat peak %.1f ms from the grid (%.1f x the mean), strongest beat of the bar %.2f; an onset autocorrelation finds %.1f bpm (x %.2g = %.1f); %d kicks, none more than %.2f ms off the half-beat grid, in the mix the level rises fastest %.1f ms after a kick (median; 90 %% within %.1f ms)'
             % (S.name, p / SR * 1000.0, float(fold.max() / (fold.mean() + 1e-20)), pb / S.spb, found, mult, found * mult, len(S.kicks), grid, float(np.median(offs)), float(np.percentile(np.abs(offs), 90))))
    return info, tempo, dict(len=n / SR, bpm=S.bpm, cen=cen, low=bands[0], high=bands[2], corr=corr)

def encode(S, y):
    """assets/music/<name>.ogg: 0.5 s of the loop's end, the loop, 1 s of its beginning. Read back and checked."""
    import aud
    lead, post, n = int(LEAD_S * SR), int(POST_S * SR), S.n
    x = np.concatenate([y[-lead:], y, y[:post]]).astype(np.float32)
    path = os.path.join(OUT, S.name + '.ogg')
    if os.path.exists(path): os.remove(path)
    aud.Sound.buffer(x, SR).write(path, SR, 2, aud.FORMAT_S16, aud.CONTAINER_OGG, aud.CODEC_VORBIS, BITRATE, 4096)
    snd = aud.Sound(path); rate, ch = snd.specs; d = snd.data().astype(np.float64)
    s = d.mean(1); src = x.astype(np.float64).mean(1)
    a0 = SR; w = 65536; ref = src[a0:a0 + w]
    off = max(range(-256, 257), key=lambda k: float(np.dot(ref, s[a0 + k:a0 + k + w])))
    m = min(len(s), len(src)); err = db(float(np.sqrt(np.mean((s[:m] - src[:m]) ** 2))) / (float(np.sqrt(np.mean(src ** 2))) + 1e-12))
    a = lead + n
    step = abs(s[lead] - s[a - 1]); own = abs(s[a] - s[a - 1])
    body = np.abs(np.diff(s[lead:a])); rms = float(np.sqrt(np.mean(s[lead:a] ** 2)))
    sp = np.abs(np.diff(np.concatenate([s[a - 320:a], s[lead:lead + 320]])))
    cc = float(np.corrcoef(s[a:a + post - 64], s[lead:lead + post - 64])[0, 1])
    size = os.path.getsize(path)
    seam = ('%s file: %d bytes Ogg Vorbis, %d Hz, %d channels, %d samples (asked %d); read back: %d samples off the source, coding error %.1f dB under the signal; '
            'the cut: a step of %.1f dB re RMS at the wrap (the step the uncut signal makes there %.1f dB; the loop\'s 99.9th percentile step %.1f dB), '
            'worst step in the 20 ms across it %.1f dB; the second after the loop against its first second: correlation %.4f'
            % (S.name, size, int(rate), int(ch), len(d), len(x), off, err, db(step / rms), db(own / rms), db(float(np.percentile(body, 99.9)) / rms), db(float(sp.max()) / rms), cc))
    return seam, size, int(rate), int(ch), lead, len(d)

def day_track():
    """The existing day tune as a loop, the file as it is: lead-in 0.3 s, 36 bars at 102 bpm; its last 0.7 s lie in the file's fade-out."""
    p = os.path.join(OUT, 'low_tide_bossa.wav')
    if not os.path.exists(p): return None, None
    with wave.open(p, 'rb') as w: rate = w.getframerate(); x = np.frombuffer(w.readframes(w.getnframes()), '<i2').astype(np.float64) / 32768.0
    bars = 36; lead = int(round(0.3 * rate)); n = int(round(bars * 4 * 60.0 / 102.0 * rate))
    if lead + n > len(x): return None, None
    rms = float(np.sqrt(np.mean(x[lead:lead + n] ** 2)))
    tail = float(np.sqrt(np.mean(x[lead + n - rate // 2:lead + n] ** 2))); head = float(np.sqrt(np.mean(x[lead:lead + rate // 2] ** 2)))
    step = abs(x[lead] - x[lead + n - 1])
    line = 'track day low_tide_bossa.wav %.4f %d %d %d %d 1 Low Tide Bossa' % (bars * 4 * 60.0 * rate / n, bars, lead, n, rate)
    info = ('low_tide_bossa as a loop (the file unchanged, %d samples): the step at the wrap %.1f dB re RMS, but the loop\'s last half second is %.1f dB re RMS and its first %.1f dB - '
            'the file\'s 1.2 s fade-out begins %.2f s before the loop\'s end and no tail comes round: NOT seamless, the player should cross-fade about 1 s over the wrap'
            % (len(x), db(step / rms), db(tail / rms), db(head / rms), (lead + n - (len(x) - 1.2 * rate)) / rate))
    return line, info

# ------------------------------------------------------------------ the run
if __name__ == '__main__':
    only = [a for a in sys.argv[sys.argv.index('--') + 1:]] if '--' in sys.argv else []
    songs = [('sunset', amber), ('tropical', papaya), ('funk', strut), ('house', undertow), ('closing', lantern)]
    index = os.path.join(OUT, 'beach_party.txt')
    tracks, notes = {}, {}                       # file's name -> its track line, its comment lines (kept for what is not rendered again)
    if os.path.exists(index):
        for ln in open(index).read().splitlines():
            if ln.startswith('track '): tracks[ln.split()[2].split('.')[0]] = ln
            elif ln.startswith('#   '): notes.setdefault(ln[4:].split(':')[0].split(' ')[0], []).append(ln)
    table = []
    for slot, fn in songs:
        if only and fn.__name__ not in only: continue
        _cache.clear()
        S, y, key = fn()
        info, tempo, m = measure(S, y)
        seam, size, rate, ch, lead, got = encode(S, y)
        tracks[S.name] = 'track %s %s.ogg %.4f %d %d %d %d %d %s' % (slot, S.name, S.bpm, S.bars, lead, S.n, rate, ch, S.title)
        notes[S.name] = ['#   ' + info + '; ' + key, '#   ' + tempo, '#   ' + seam]
        for l in notes[S.name]: print('PARTY', l[4:])
        table.append((S.name, m['bpm'], m['cen'], m['low'], m['high'], m['corr'], m['len'], size))
        sys.stdout.flush()
    # (the day slot is tools/music/bar_day_track.py's since 2026-12-10: its line and notes are kept as they are;
    #  the old bossa is the day track only when no other file holds the slot)
    day_other = [k for k, v in tracks.items() if v.split()[1] == 'day' and k != 'low_tide_bossa']
    dl, di = day_track() if not day_other else (None, None)
    if dl: tracks['low_tide_bossa'] = dl; notes['low_tide_bossa'] = ['#   ' + di]; print('PARTY', di)
    elif day_other: tracks.pop('low_tide_bossa', None); notes.pop('low_tide_bossa', None)
    with open(index, 'w', newline='\n') as f:
        f.write('# The beach bar\'s music through the day and the evening (the evening\'s: tools/music/make_party_music.py made every note, nothing recorded, nothing copied; the day\'s: a finished song made a loop by tools/music/bar_day_track.py).\n')
        f.write('# track <slot> <file> <true bpm> <bars> <lead samples> <loop samples> <rate> <channels> <title>\n')
        f.write('#   the game plays samples [lead, lead + loop) of the file round and round; beat phase = (pos - lead) / rate * bpm / 60, bar = 4 beats\n')
        order = ['low_tide_bossa'] + day_other + [fn.__name__ for _, fn in songs]
        names = {'amber': 'amber_hour', 'papaya': 'papaya_parade', 'strut': 'boardwalk_strut', 'undertow': 'undertow', 'lantern': 'last_lantern'}
        order = [names.get(o, o) for o in order]
        for o in order:
            if o in tracks: f.write(tracks[o] + '\n')
        f.write('#\n# What each is, measured (nobody listened):\n')
        for o in order:
            for l in notes.get(o, []): f.write(l + '\n')
    for t in table: print('TABLE %-16s %.2f bpm, centre %5.0f Hz, below 200 Hz %2.0f %%, above 2 kHz %2.0f %%, L/R %.2f, %.1f s, %d bytes' % t)
    print('PARTY MUSIC DONE')
