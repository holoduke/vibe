# The service station's music, made from nothing (no recording, no sample, no existing tune):
#   blender -b --python tools/music/make_music.py          (Blender only for its Python + numpy; 1 - 2 minutes)
# Output (assets/music/): five mono 16-bit WAV files at 24 kHz and playlist.txt, which the game reads
# (src/engine/vk_engine/station_detail.cpp: the diner's jukebox plays the `jukebox` lines in turn, the
# shop's radio the `radio` line).
#
#   drive_in_boogie      rock'n'roll, a twelve-bar blues in A, swung, 172 bpm: head, piano chorus, guitar
#                        chorus, a stop-time chorus, head out
#   two_lane_sweetheart  a country shuffle in G, 126 bpm: boom-chick bass, strummed guitar, train-beat
#                        brushes, a steel guitar's tune, slip-note piano
#   blue_plate_moon      a slow soul ballad in 12/8 in C, the I-vi-IV-V of its time: piano triplets, a
#                        tremolo guitar's tune, voices that hum, an organ in the bridge
#   coast_highway_twist  a surf instrumental, A minor going down to E, 160 bpm: double-picked lead in a
#                        spring reverb, a combo organ, tom fills
#   aisle_five_bossa     the shop's radio: a small bossa in F - electric piano, vibraphone, shaker
#
# HOW A SOUND IS MADE. Every pitched voice is a sum of partials (tone()): a plucked or struck string is
# its modes - the k-th partial as loud as the place it is plucked gives it, sharper by the string's
# stiffness, dying faster the higher it is - an organ its drawbars, a voice its harmonics under two
# formants. Drums are tuned sweeps and band-limited noise. Each instrument plays into its own bus; the
# buses are levelled against each other BY MEASUREMENT (nobody listens while this runs), sent in part to
# a room made of decaying noise, compressed a little, given a jukebox's warmth (a bass bump, no top
# above 9.5 kHz, a valve's soft clipping) and a record's faint crackle.
import math, os, sys, wave
import numpy as np

SR = 24000
OUT = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))), 'assets', 'music')
os.makedirs(OUT, exist_ok=True)
TAU = 2.0 * math.pi

# ------------------------------------------------------------------ notes and chords
NOTE = {'C': 0, 'D': 2, 'E': 4, 'F': 5, 'G': 7, 'A': 9, 'B': 11}
def pc(name):
    n = NOTE[name[0]]
    for ch in name[1:]: n += 1 if ch == '#' else -1 if ch == 'b' else 0
    return n % 12
def midi(name):
    i = 1
    while i < len(name) and name[i] in '#b': i += 1
    return NOTE[name[0]] + name[1:i].count('#') - name[1:i].count('b') + 12 * (int(name[i:]) + 1)
def hz(m): return 440.0 * 2.0 ** ((m - 69) / 12.0)
QUAL = {'': (0, 4, 7), 'm': (0, 3, 7), '7': (0, 4, 7, 10), 'm7': (0, 3, 7, 10), 'maj7': (0, 4, 7, 11), '6': (0, 4, 7, 9),
        'm6': (0, 3, 7, 9), '9': (0, 4, 7, 10, 14)}
def chord(sym):
    i = 2 if len(sym) > 1 and sym[1] in '#b' else 1
    return pc(sym[:i]), QUAL[sym[i:]]
def root_at(sym, lo):
    """The chord's root, the lowest one at or above midi note lo."""
    r, _ = chord(sym)
    return lo + ((r - lo) % 12)
def voicing(sym, lo, n=None):
    """The chord's notes going up from the first one at or above lo."""
    r, q = chord(sym)
    pcs = sorted(set((r + i) % 12 for i in q))
    out = []; m = lo
    while len(out) < (n or len(pcs)):
        if m % 12 in pcs: out.append(m)
        m += 1
    return out
def below(sym, m, gap=3):
    """The chord's note next under m (at least `gap` semitones under): a second voice for a tune."""
    r, q = chord(sym); pcs = set((r + i) % 12 for i in q)
    h = m - gap
    while h % 12 not in pcs: h -= 1
    return h
def tune(text):
    """'E5:2 G5:1 r:1 | ...' -> per bar a list of (beat, beats long, midi or None)."""
    bars = []
    for bar in text.split('|'):
        b = 0.0; row = []
        for tok in bar.split():
            nm, d = tok.split(':'); d = float(d)
            if nm != 'r': row.append((b, d, midi(nm)))
            b += d
        bars.append(row)
    return bars

# ------------------------------------------------------------------ the voices
_cache = {}
def cached(fn):
    def w(*a):
        k = (fn.__name__,) + a
        if k not in _cache: _cache[k] = fn(*a)
        return _cache[k]
    return w

def tone(freq, dur, ratios, amps, rates, attack=0.003, release=0.05, vib=None, slide=None, trem=None):
    n = int((dur + release) * SR)
    t = np.arange(n) / SR
    fm = np.ones(n)
    if slide: fm = fm * 2.0 ** (slide[0] / 12.0 * np.clip(1.0 - t / slide[1], 0.0, 1.0))
    if vib: fm = fm * (1.0 + vib[1] * np.sin(TAU * vib[0] * t) * np.clip((t - vib[2]) / 0.15, 0.0, 1.0))
    ph = TAU * freq * np.cumsum(fm) / SR
    out = np.zeros(n)
    top = 0.46 * SR / (freq * float(fm.max()))
    for r, a, d in zip(ratios, amps, rates):
        if r > top or abs(a) < 1e-5: continue
        out += a * np.exp(-d * t) * np.sin(r * ph)
    na = max(2, int(attack * SR)); nr = max(2, int(release * SR))
    out[:na] *= np.linspace(0.0, 1.0, na) ** 2
    out[-nr:] *= np.cos(np.linspace(0.0, 0.5 * math.pi, nr)) ** 2
    if trem: out *= 1.0 - trem[1] * (0.5 + 0.5 * np.sin(TAU * trem[0] * t))
    return out

STR = {  # where it is plucked, how many modes, decay 1/s, how much faster a mode higher dies, stiffness, top roll-off, release
    'egtr':  (0.17, 34, 1.9, 0.30, 1.0e-4, 16.0, 0.06),
    'mute':  (0.12, 16, 9.0, 0.90, 1.0e-4, 8.0, 0.03),
    'agtr':  (0.23, 36, 2.6, 0.22, 0.6e-4, 22.0, 0.05),
    'bass':  (0.36, 9, 2.6, 0.75, 0.0, 4.5, 0.05),
    'ebass': (0.22, 12, 2.0, 0.45, 0.0, 6.0, 0.04),
}
@cached
def string(kind, m, dur_ms, vel_q, vib=0, slide=0):
    pos, nh, r0, rk, stiff, roll, rel = STR[kind]
    f = hz(m); vel = vel_q / 8.0
    k = np.arange(1, nh + 1)
    a = np.sin(math.pi * k * pos) / k / (1.0 + (k / roll) ** 2) * vel ** (0.07 * k)
    out = tone(f, dur_ms / 1000.0, k * np.sqrt(1.0 + stiff * k * k), a, r0 * (1.0 + rk * k) * (f / 196.0) ** 0.35,
               attack=0.002, release=rel, vib=(5.6, 0.004, 0.18) if vib else None, slide=(-2.0, 0.09) if slide == 1 else (-1.0, 0.05) if slide == 2 else None)
    return out * vel

@cached
def piano(m, dur_ms, vel_q, honky=0):
    """Struck strings: two to a note, a few cents apart (a bar-room upright: more), with the hammer's thud."""
    f = hz(m); vel = vel_q / 8.0
    k = np.arange(1, 29)
    a = np.sin(math.pi * k * 0.115) / k ** 0.85 / (1.0 + (k / 11.0) ** 2) * vel ** (0.09 * k)
    r = (0.75 + 0.9 * (f / 220.0) ** 0.7) * (1.0 + 0.11 * k)
    det = 1.0028 if honky else 1.0009
    out = np.zeros(int((dur_ms / 1000.0 + 0.09) * SR))
    for d, g in ((1.0 / det, 0.55), (det, 0.45)):
        out += g * tone(f * d, dur_ms / 1000.0, k * np.sqrt(1.0 + 3.6e-4 * k * k), a, r, attack=0.0015, release=0.09)
    n = min(len(out), int(0.02 * SR))
    out[:n] += 0.10 * vel * bandnoise(n, 300.0, 2500.0, 7) * np.exp(-np.arange(n) / (0.004 * SR))
    return out * vel

@cached
def steel(m, dur_ms, vel_q, slide=1):
    """A steel guitar: a string that barely dies, slid into from below, with the bar's slow vibrato."""
    f = hz(m); k = np.arange(1, 19)
    a = np.sin(math.pi * k * 0.12) / k / (1.0 + (k / 9.0) ** 2)
    return tone(f, dur_ms / 1000.0, k, a, 0.55 * (1.0 + 0.16 * k), attack=0.018, release=0.12, vib=(5.3, 0.0045, 0.16),
                slide=(-2.0, 0.11) if slide else None) * (vel_q / 8.0)

@cached
def organ(m, dur_ms, vel_q, combo=0):
    f = hz(m)
    if combo: ratios, amps = (1, 2, 3, 4, 5, 6, 8), (1.0, 0.7, 0.45, 0.5, 0.25, 0.2, 0.25)        # (a reedy transistor organ)
    else:     ratios, amps = (0.5, 1, 1.5, 2, 3, 4), (0.7, 1.0, 0.55, 0.5, 0.18, 0.22)             # (drawbars)
    return tone(f, dur_ms / 1000.0, ratios, amps, (0.0,) * len(ratios), attack=0.008, release=0.04,
                vib=(6.4, 0.0028, 0.0), trem=(6.4, 0.22)) * (vel_q / 8.0) * 0.5

@cached
def ooh(m, dur_ms, vel_q):
    """Somebody humming 'ooh': harmonics under the two formants of that vowel, three voices not quite together."""
    f = hz(m); k = np.arange(1, 22); fk = f * k
    a = (np.exp(-((fk - 330.0) / 170.0) ** 2) + 0.30 * np.exp(-((fk - 820.0) / 210.0) ** 2) + 0.04) / k ** 0.6
    out = None
    for i, (d, vr) in enumerate(((0.9975, 5.0), (1.0, 5.4), (1.0027, 4.7))):
        o = tone(f * d, dur_ms / 1000.0, k, a, (0.0,) * len(k), attack=0.14, release=0.25, vib=(vr, 0.006, 0.25))
        out = o if out is None else out + o
    return out * (vel_q / 8.0) * 0.33

@cached
def vibes(m, dur_ms, vel_q):
    f = hz(m); vel = vel_q / 8.0
    return tone(f, dur_ms / 1000.0, (1.0, 4.0, 10.0), (1.0, 0.30 * vel, 0.07 * vel), (1.5, 4.5, 14.0), attack=0.002, release=0.12, trem=(4.6, 0.28)) * vel

@cached
def epiano(m, dur_ms, vel_q):
    """A tine piano: a soft fundamental, a bell that goes quickly."""
    f = hz(m); vel = vel_q / 8.0
    return tone(f, dur_ms / 1000.0, (1.0, 2.0, 3.0, 4.0, 7.07), (1.0, 0.28, 0.10, 0.05, 0.16 * vel), (1.4, 1.9, 2.6, 3.4, 10.0),
                attack=0.002, release=0.08, trem=(4.2, 0.10)) * vel

_seed = [100]
def bandnoise(n, lo, hi, seed=None):
    if seed is None: _seed[0] += 1; seed = _seed[0]
    x = np.random.default_rng(seed).standard_normal(n)
    X = np.fft.rfft(x); f = np.fft.rfftfreq(n, 1.0 / SR) + 1e-6
    X *= 1.0 / (1.0 + (lo / f) ** 4) / (1.0 + (f / hi) ** 4)
    y = np.fft.irfft(X, n)
    return y / (np.sqrt(np.mean(y * y)) + 1e-12)

def T_(sec): return np.arange(int(sec * SR)) / SR
@cached
def kick(soft=0):
    t = T_(0.4); f = 46.0 + (60.0 if soft else 85.0) * np.exp(-t / 0.035)
    s = np.sin(TAU * np.cumsum(f) / SR) * np.exp(-t / (0.13 if soft else 0.11))
    n = int(0.008 * SR); s[:n] += (0.10 if soft else 0.28) * bandnoise(n, 1200.0, 5000.0, 11) * np.exp(-np.arange(n) / (0.002 * SR))
    return s
@cached
def snare(var=0):
    t = T_(0.3)
    body = (np.sin(TAU * 186.0 * t) + 0.6 * np.sin(TAU * 331.0 * t)) * np.exp(-t / 0.05) * 0.55
    return body + 0.32 * bandnoise(len(t), 1300.0, 9000.0, 20 + var) * np.exp(-t / 0.075)
@cached
def brush(var=0):
    t = T_(0.14); return 0.3 * bandnoise(len(t), 2200.0, 9000.0, 30 + var) * np.exp(-t / 0.032) * np.minimum(1.0, t / 0.004)
@cached
def hat(var=0, open_=0):
    t = T_(0.35 if open_ else 0.09); return 0.3 * bandnoise(len(t), 6500.0, 11500.0, 40 + var) * np.exp(-t / (0.11 if open_ else 0.022))
@cached
def ride(var=0):
    t = T_(0.7); s = 0.22 * bandnoise(len(t), 5200.0, 11500.0, 50 + var) * np.exp(-t / 0.16)
    for i, f in enumerate((3140.0, 4230.0, 5390.0, 6710.0, 8120.0, 9460.0)):
        s += 0.05 * np.sin(TAU * f * t + i) * np.exp(-t / (0.42 - 0.04 * i))
    return s * np.minimum(1.0, t / 0.001)
@cached
def crash():
    t = T_(1.8); return 0.3 * bandnoise(len(t), 3200.0, 11500.0, 60) * np.exp(-t / 0.5) * np.minimum(1.0, t / 0.002)
@cached
def tom(f10):
    t = T_(0.4); f = f10 / 10.0 * (1.0 + 0.5 * np.exp(-t / 0.03))
    return np.sin(TAU * np.cumsum(f) / SR) * np.exp(-t / 0.16) + 0.06 * bandnoise(len(t), 800.0, 4000.0, 70) * np.exp(-t / 0.02)
@cached
def clap():
    t = T_(0.3); s = np.zeros(len(t)); nz = bandnoise(len(t), 1000.0, 3600.0, 80)
    for d in (0.0, 0.011, 0.023): s += np.where(t >= d, np.exp(-(t - d) / 0.008), 0.0)
    return 0.3 * nz * (s + 0.5 * np.exp(-t / 0.07))
@cached
def rim():
    t = T_(0.06); return (np.sin(TAU * 1760.0 * t) + 0.7 * np.sin(TAU * 480.0 * t)) * np.exp(-t / 0.011) * 0.6
@cached
def shaker(var=0):
    t = T_(0.09); return 0.3 * bandnoise(len(t), 5200.0, 11000.0, 90 + var) * np.minimum(1.0, t / 0.014) * np.exp(-np.maximum(t - 0.014, 0.0) / 0.022)
@cached
def tamb():
    t = T_(0.22); return 0.3 * bandnoise(len(t), 7000.0, 11500.0, 95) * np.exp(-t / 0.05) * (1.0 + 0.8 * np.sin(TAU * 38.0 * t))

# ------------------------------------------------------------------ the desk
def eq(x, curve):
    X = np.fft.rfft(x); f = np.fft.rfftfreq(len(x), 1.0 / SR) + 1e-6
    return np.fft.irfft(X * curve(f), len(x))
def conv(x, ir):
    n = 1
    while n < len(x) + len(ir): n *= 2
    return np.fft.irfft(np.fft.rfft(x, n) * np.fft.rfft(ir, n), n)[:len(x)]
def room_ir(decay, lo, hi, pre=0.012, seed=5):
    """A room (or a spring tank): noise that dies away, with three first reflections before it."""
    n = int((decay * 1.3 + pre) * SR); t = np.arange(n) / SR
    ir = bandnoise(n, lo, hi, seed) * np.exp(-6.9 * t / decay) * np.minimum(1.0, t / 0.01)
    ir = np.concatenate([np.zeros(int(pre * SR)), ir])[:n]
    for d, g in ((0.017, 0.5), (0.029, -0.4), (0.043, 0.3)): ir[int(d * SR)] += g * 6.0
    return ir / np.sqrt(np.sum(ir * ir))
def gated_rms(x, frame=0.2):
    F = int(frame * SR); m = len(x) // F
    if m == 0: return 0.0
    r = np.sqrt(np.mean(x[:m * F].reshape(m, F) ** 2, axis=1))
    if r.max() <= 0.0: return 0.0
    sel = r[r > 0.12 * r.max()]
    return float(np.sqrt(np.mean(sel * sel)))
def smooth(x, sec):
    n = max(1, int(sec * SR)); c = np.cumsum(np.concatenate([[0.0], x]))
    y = (c[n:] - c[:-n]) / n
    return np.concatenate([np.full(len(x) - len(y), y[0]), y])
def compress(x, thr_db=-20.0, ratio=2.5):
    env = np.sqrt(smooth(x * x, 0.03) + 1e-12)
    thr = 10.0 ** (thr_db / 20.0)
    g = np.where(env > thr, (env / thr) ** (1.0 / ratio - 1.0), 1.0)
    return x * smooth(g, 0.08)
def db(v): return 20.0 * math.log10(max(v, 1e-9))

class Song:
    def __init__(s, name, title, bpm, bars, swing=0.5, bpb=4, seed=1, lead_in=0.9, tail=3.2):
        s.name, s.title, s.bpm, s.swing, s.bpb = name, title, bpm, swing, bpb
        s.t0 = lead_in
        s.n = int((lead_in + bars * bpb * 60.0 / bpm + tail) * SR)
        s.bus = {}
        s.rng = np.random.default_rng(seed)
    def T(s, bar, beat, raw=False):
        p = bar * s.bpb + beat; ip = math.floor(p + 1e-9); fr = p - ip
        if not raw: fr = fr * 2.0 * s.swing if fr < 0.5 else s.swing + (fr - 0.5) * 2.0 * (1.0 - s.swing)
        return s.t0 + (ip + fr) * 60.0 / s.bpm
    def beats_ms(s, b): return int(round(b * 60000.0 / s.bpm / 10.0)) * 10
    def put(s, bus, sig, t, gain=1.0, human=0.006):
        b = s.bus.setdefault(bus, np.zeros(s.n))
        i = int((t + (s.rng.uniform(-human, human) if human else 0.0)) * SR)
        if i < 0: i = 0
        e = min(s.n, i + len(sig))
        if e > i: b[i:e] += gain * sig[:e - i]
    def vq(s, v): return int(np.clip(round(v * 8.0 + s.rng.uniform(-0.6, 0.6)), 1, 9))
    def note(s, bus, voice, m, bar, beat, beats, vel=0.8, raw=False, gain=1.0, **kw):
        """voice: a function (midi, ms, velocity step, ...) or a string kind."""
        ms = max(40, s.beats_ms(beats))
        sig = string(voice, m, ms, s.vq(vel), kw.get('vib', 0), kw.get('slide', 0)) if isinstance(voice, str) else voice(m, ms, s.vq(vel), *kw.get('args', ()))
        s.put(bus, sig, s.T(bar, beat, raw), gain)
    def hit(s, bus, sig, bar, beat, vel=1.0, raw=False):
        s.put(bus, sig, s.T(bar, beat, raw), vel * s.rng.uniform(0.9, 1.05), human=0.004)
    def strum(s, bus, voice, notes, bar, beat, beats, vel=0.7, spread=0.012, up=False, raw=False, **kw):
        ns = list(reversed(notes)) if up else list(notes)
        ms = max(40, s.beats_ms(beats))
        for i, m in enumerate(ns):
            sig = string(voice, m, ms, s.vq(vel)) if isinstance(voice, str) else voice(m, ms, s.vq(vel), *kw.get('args', ()))
            s.put(bus, sig, s.T(bar, beat, raw) + i * spread, 1.0, human=0.003)

def master(S, levels, sends, ir, wet=0.22, radio=False, fx=None, bar=False):
    """levels: bus -> dB (its gated RMS against the others); sends: bus -> share sent to the room."""
    mix = np.zeros(S.n); snd = np.zeros(S.n); rep = []
    for b, x in S.bus.items():
        if fx and b in fx: x = fx[b](x)
        r = gated_rms(x)
        if r <= 0.0: continue
        g = 10.0 ** (levels[b] / 20.0) / r
        mix += g * x; snd += g * x * sends.get(b, 0.2)
        rep.append('%s %.0f' % (b, levels[b]))
    y = mix + wet * conv(snd, ir) * 1.0
    y = y / (gated_rms(y) + 1e-12) * 10.0 ** (-18.0 / 20.0)
    y = compress(y, -19.0, 2.2)
    if radio:      # (a small set on a shelf: nothing below 250 Hz, nothing above 3.8 kHz, a little grit)
        y = eq(y, lambda f: 1.0 / np.sqrt(1.0 + (250.0 / f) ** 6) / np.sqrt(1.0 + (f / 3800.0) ** 6) * (1.0 + 0.6 * np.exp(-((np.log2(f / 1400.0)) / 0.8) ** 2)))
        drive = 2.2
    elif bar:      # (two weatherproof speakers under a thatched roof: clean, no deep bass, a soft top)
        y = eq(y, lambda f: 1.0 / np.sqrt(1.0 + (85.0 / f) ** 4) / np.sqrt(1.0 + (f / 8000.0) ** 6))
        drive = 1.2
    else:          # (a jukebox: a 15 inch speaker in a wooden box, a valve amplifier)
        y = eq(y, lambda f: 1.0 / np.sqrt(1.0 + (48.0 / f) ** 4) / np.sqrt(1.0 + (f / 9500.0) ** 6) * (1.0 + 0.22 * np.exp(-((np.log2(f / 120.0)) / 0.7) ** 2))
                            * (1.0 - 0.12 * np.exp(-((np.log2(f / 3200.0)) / 0.6) ** 2)))
        drive = 1.6
    y = y / (gated_rms(y) + 1e-12) * 10.0 ** (-17.0 / 20.0)
    y = np.tanh(y * drive) / drive                 # (soft clipping: the peaks lean over, the body stays)
    # a record: crackle and a little hiss, there before the music and after it
    rng = np.random.default_rng(900 + len(S.name))
    cr = np.zeros(S.n); k = rng.integers(0, S.n, int(S.n / SR * 5.0)); cr[k] = rng.lognormal(0.0, 0.9, len(k)) * rng.choice((-1.0, 1.0), len(k))
    cr = conv(cr, np.exp(-np.arange(40) / 6.0)) * 10.0 ** (-50.0 / 20.0) + bandnoise(S.n, 800.0, 7000.0, 901) * 10.0 ** (-62.0 / 20.0)
    y = y / (gated_rms(y) + 1e-12) * 10.0 ** (-16.5 / 20.0)
    if not radio and not bar: y = y + cr
    pk = float(np.max(np.abs(y)))
    if pk > 0.89: y *= 0.89 / pk
    nf = int(0.25 * SR); y[:nf] *= np.linspace(0.0, 1.0, nf); nt = int(1.2 * SR); y[-nt:] *= np.linspace(1.0, 0.0, nt) ** 2
    # what it is, in numbers
    Y = np.abs(np.fft.rfft(y)) ** 2; f = np.fft.rfftfreq(len(y), 1.0 / SR); tot = Y.sum()
    bands = [Y[(f >= a) & (f < b)].sum() / tot for a, b in ((0, 200), (200, 2000), (2000, 12001))]
    info = '%s: %.1f s, peak %.1f dBFS, RMS %.1f dBFS, energy below 200 Hz %.0f %%, 200 Hz - 2 kHz %.0f %%, above %.0f %%, centre of the spectrum %.0f Hz' % (
        S.name, len(y) / SR, db(float(np.max(np.abs(y)))), db(gated_rms(y)), bands[0] * 100, bands[1] * 100, bands[2] * 100, float((Y * f).sum() / tot))
    print('MUSIC', info, '| buses:', ', '.join(rep)); sys.stdout.flush()
    with wave.open(os.path.join(OUT, S.name + '.wav'), 'wb') as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(SR)
        w.writeframes((np.clip(y, -1.0, 1.0) * 32767.0).astype('<i2').tobytes())
    return info

def amp(drive, lo=90.0, hi=4800.0, slap=0.0, slap_g=0.3, trem=None):
    """A guitar amplifier: valves that lean, a speaker that passes the middle, a tape echo, a tremolo."""
    def f(x):
        r = gated_rms(x) + 1e-12
        y = np.tanh(x / r * 0.25 * drive) * r
        y = eq(y, lambda q: 1.0 / np.sqrt(1.0 + (lo / q) ** 4) / np.sqrt(1.0 + (q / hi) ** 4) * (1.0 + 0.5 * np.exp(-((np.log2(q / 2400.0)) / 0.7) ** 2)))
        if slap > 0.0:
            d = int(slap * SR); e = np.zeros(len(y)); e[d:] = y[:-d]; y = y + slap_g * e
        if trem: y = y * (1.0 - trem[1] * (0.5 + 0.5 * np.sin(TAU * trem[0] * np.arange(len(y)) / SR)))
        return y
    return f

# ------------------------------------------------------------------ 1. rock'n'roll
def rock():
    S = Song('drive_in_boogie', 'Drive-In Boogie', 172.0, 2 + 6 * 12 + 2, swing=0.645, seed=3)
    rng = S.rng
    prog = ['A', 'A', 'A', 'A', 'D', 'D', 'A', 'A', 'E', 'D', 'A', 'E']
    G1 = [(0, .5, (4, 7)), (.5, .5, (4, 7)), (1, .5, (5, 9)), (1.5, .5, (4, 7)), (2, .5, (4, 7)), (2.5, .5, (5, 9)), (3, 1, (4, 7))]
    G2 = [(0, .5, 12), (.5, .5, 10), (1, .5, 9), (1.5, .5, 7), (2, .5, 3), (2.5, .5, 4), (3, 1, 0)]
    G3 = [(0, 2, 7), (2, .5, 9), (2.5, .5, 7), (3, 1, 4)]
    G4 = [(.5, .5, (10, 12)), (1.5, .5, (10, 12)), (2.5, .5, (9, 12)), (3, .5, (7, 12)), (3.5, .5, (7, 12))]
    G5 = [(2, .5, 0), (2.5, .5, 3), (3, .5, 4), (3.5, .5, 7)]
    G6 = [(0, .5, 12), (.5, .5, 12), (1, .5, 15), (1.5, .5, 16), (2, 1, 19), (3, .5, 16), (3.5, .5, 12)]
    G7 = [(0, 1 / 3, 7), (1 / 3, 1 / 3, 9), (2 / 3, 1 / 3, 12), (1, 1 / 3, 7), (4 / 3, 1 / 3, 9), (5 / 3, 1 / 3, 12), (2, 1, 16), (3, 1, 12)]
    P1 = [(k / 3.0, 1 / 3, (19, 24)) for k in range(12)]
    P2 = [(0, .5, 24), (.5, .5, 21), (1, .5, 19), (1.5, .5, 16), (2, .5, 15), (2.5, .5, 16), (3, .5, 12), (3.5, .5, 9)]
    P3 = [(k * .5, .5, (16, 19) if k % 2 == 0 else (17, 21)) for k in range(8)]
    P4 = [(k * .0625, .1, 31 - (0, 2, 3, 5, 7, 8, 10, 12)[k]) for k in range(8)] + [(1.5, .5, (16, 19, 22)), (2.5, .5, (16, 19, 22)), (3.5, .5, (16, 19, 22))]
    P5 = [(0, 1 / 3, 15), (1 / 3, 1 / 3, 16), (2 / 3, 1 / 3, 19), (1, 1, (22, 24)), (2, 1 / 3, 15), (7 / 3, 1 / 3, 16), (8 / 3, 1 / 3, 19), (3, 1, (21, 24))]
    def lick(bus, voice, L, bar, R, vel=0.8, **kw):
        for (b, d, o) in L:
            raw = abs(b * 3.0 - round(b * 3.0)) < 1e-6 and abs(b * 2.0 - round(b * 2.0)) > 1e-6 or d < 0.2
            for oo in (o if isinstance(o, tuple) else (o,)):
                S.note(bus, voice, R + oo, bar, b, d * 0.92, vel * rng.uniform(0.85, 1.0), raw=raw, **kw)
    # two bars in: a roll on the snare, the piano coming down the keys
    for k in range(12): S.hit('drums', snare(k % 3) * 0.75, 1, k / 3.0, 0.35 + 0.05 * k, raw=True)
    S.hit('drums', kick(), 0, 0, 0.9); S.hit('drums', crash(), 0, 0, 0.6)
    S.strum('piano', piano, voicing('E7', 52, 4), 0, 0, 3.0, 0.8, args=(1,))
    for k in range(16): S.note('piano', piano, 88 - (0, 2, 3, 5, 7, 8, 10, 12)[k % 8] - 12 * (k // 8), 1, 2.0 + k * 0.125, 0.2, 0.6, raw=True, args=(1,))
    for ch in range(6):
        for b in range(12):
            bar = 2 + ch * 12 + b
            last = ch == 5
            sym = 'A' if (last and b == 11) else prog[b]
            nxt = prog[(b + 1) % 12]
            R = root_at(sym, 40)                    # (E2 .. D#3)
            stop = ch == 4 and b < 4
            # --- drums
            if stop:
                S.hit('drums', kick(), bar, 0, 1.0); S.hit('drums', snare(0), bar, 0, 0.8); S.hit('drums', hat(0, 1), bar, 0, 0.5)
            else:
                for bt in (0, 2): S.hit('drums', kick(), bar, bt, 0.95)
                if rng.random() < 0.35: S.hit('drums', kick(), bar, 2.5, 0.6)
                for bt in (1, 3): S.hit('drums', snare(int(bt)), bar, bt, 1.0)
                if rng.random() < 0.3: S.hit('drums', snare(2), bar, 3.5, 0.22)
                for bt, v in ((0, .75), (1, .9), (1.5, .5), (2, .75), (3, .9), (3.5, .5)): S.hit('cym', ride(int(bt * 2) % 3), bar, bt, v)
                if last or ch == 3:
                    for bt in (1, 3): S.hit('cym', clap(), bar, bt, 0.9)
                if b == 11 and not last:                                   # the fill into the next chorus
                    for k in range(6): S.hit('drums', snare(k % 3) if k < 3 else tom(1500 - 250 * (k - 3)), bar, 2 + k / 3.0, 0.6 + 0.07 * k, raw=True)
                if b == 0: S.hit('cym', crash(), bar, 0, 0.8)
            # --- bass: walking, two bars up and down where the chord stays
            if stop: S.note('bass', 'bass', R, bar, 0, 0.9, 1.0)
            else:
                run2 = b > 0 and prog[b - 1] == sym and (b < 2 or prog[b - 2] != sym or b % 2 == 1)
                line = [10, 9, 7, 4] if run2 else [0, 4, 7, 9]
                if nxt != sym and not last: line[3] = (root_at(nxt, 40) - R) + (1 if rng.random() < 0.5 else -1)
                for q in range(4): S.note('bass', 'bass', R + line[q], bar, q, 0.9, 0.95 if q == 0 else 0.8)
            # --- rhythm guitar: the shuffle, fifth and sixth over the root
            if not stop:
                for p in range(8):
                    top = 21 if p % 4 == 2 else 19
                    for m in (R + 12, R + top): S.note('rhythm', 'mute', m, bar, p * 0.5, 0.4, 0.75 if p % 2 == 0 else 0.5)
            # --- piano: stabs, or eighths hammered, or its own chorus
            v6 = voicing(sym + '6', 57, 4)
            if stop: S.strum('piano', piano, v6, bar, 0, 0.6, 0.9, spread=0.004, args=(1,))
            elif ch == 2:
                L = (P1, P2, P3, P5, P3, P2, P5, P1, P4, P3, P2, P5)[b]
                lick('piano', piano, L, bar, R + 24, 0.85, args=(1,))
                for bt in (0, 2): S.strum('piano', piano, voicing(sym + '7', 45, 3), bar, bt, 0.8, 0.5, spread=0.004, args=(1,))
            elif ch in (1, 4, 5):
                for p in range(8): S.strum('piano', piano, v6, bar, p * 0.5, 0.35, 0.72 if p % 2 == 0 else 0.5, spread=0.003, args=(1,))
            else:
                for bt in ((0.5, 2.5) if b % 2 == 0 else (1.5, 3.0)): S.strum('piano', piano, v6, bar, bt, 0.45, 0.7, spread=0.004, args=(1,))
            # --- the lead guitar
            Rl = R + 24
            if ch in (0, 5):
                L = (G1, G2, G1, G6, G1, G2, G1, G3, G4, G4, G7, G5)[b]
                if last and b == 11: L = [(0, .5, 7), (.5, .5, 6), (1, .5, 5), (1.5, .5, 4), (2, 2, (0, 4, 7, 12))]
                lick('lead', 'egtr', L, bar, Rl, 0.85)
            elif ch == 1:
                if b in (0, 1, 4, 5, 8, 9): lick('lead', 'egtr', (G1, G2, 0, 0, G1, G2, 0, 0, G4, G6)[b], bar, Rl, 0.85)
                else: lick('piano', piano, (0, 0, P5, P2, 0, 0, P3, P2, 0, 0, P5, P4)[b], bar, R + 24, 0.8, args=(1,))
            elif ch == 3:
                L = (G6, G7, G3, G2, G6, G4, G7, G2, G3, G6, G7, G5)[b]
                lick('lead', 'egtr', L, bar, Rl, 0.9, vib=1)
            elif ch == 4:
                lick('lead', 'egtr', (G5, G2, G5, G7, G1, G2, G6, G3, G4, G4, G7, G5)[b], bar, Rl, 0.88)
    # the last chord, everybody
    bar = 2 + 72
    S.hit('drums', kick(), bar, 0, 1.0); S.hit('drums', snare(0), bar, 0, 0.9); S.hit('cym', crash(), bar, 0, 1.0)
    S.note('bass', 'bass', 45, bar, 0, 4.0, 1.0)
    S.strum('piano', piano, [57, 61, 64, 66, 69, 73], bar, 0, 6.0, 0.9, spread=0.02, args=(1,))
    S.strum('lead', 'egtr', [57, 64, 69, 73, 78], bar, 0, 6.0, 0.9, spread=0.03)
    return master(S, {'drums': -9.5, 'cym': -18.0, 'bass': -10.5, 'rhythm': -17.0, 'piano': -12.0, 'lead': -10.5},
                  {'drums': 0.25, 'cym': 0.2, 'bass': 0.05, 'rhythm': 0.15, 'piano': 0.35, 'lead': 0.45}, room_ir(0.9, 250.0, 6000.0),
                  fx={'lead': amp(2.4, slap=0.118, slap_g=0.32), 'rhythm': amp(1.6, hi=3200.0)})

# ------------------------------------------------------------------ 2. country
def country():
    verse_p = ['G', 'G', 'C', 'G', 'G', 'G', 'D', 'D', 'G', 'G', 'C', 'C', 'G', 'D', 'G', 'G']
    chorus_p = ['C', 'C', 'G', 'G', 'D', 'D', 'G', 'G7', 'C', 'C', 'G', 'Em', 'A7', 'D', 'G', 'G']
    verse_m = tune('B4:1.5 A4:.5 G4:1 D4:1 | G4:1 B4:1 D5:2 | E5:1.5 D5:.5 C5:1 E5:1 | D5:3 r:1 | B4:1.5 A4:.5 G4:1 D4:1 | G4:1 B4:1 D5:2 |'
                   'E5:1 D5:1 C5:1 A4:1 | A4:2 r:1 D4:.5 E4:.5 | G4:1 B4:1 D5:1 B4:1 | G5:2 E5:1 D5:1 | E5:1.5 E5:.5 G5:1 E5:1 | E5:2 r:1 C5:.5 D5:.5 |'
                   'D5:1.5 B4:.5 G4:1 B4:1 | A4:1 C5:1 B4:1 A4:1 | G4:3 r:1 | r:4')
    chorus_m = tune('G5:1.5 E5:.5 C5:1 E5:1 | G5:2 A5:1 G5:1 | D5:1.5 B4:.5 G4:1 B4:1 | D5:3 r:1 | F#5:1.5 E5:.5 D5:1 A4:1 | C5:1 D5:1 E5:1 F#5:1 |'
                    'G5:3 r:1 | r:1 F5:1 D5:1 B4:1 | C5:1 E5:1 G5:1.5 E5:.5 | A5:2 G5:1 E5:1 | D5:1.5 B4:.5 D5:1 G5:1 | B5:2 G5:1 E5:1 |'
                    'C#5:1 E5:1 G5:1 E5:1 | F#5:1 E5:1 D5:1 A4:1 | B4:1 A4:1 G4:2 | G4:3 r:1')
    form = [('intro', chorus_p[12:], chorus_m[12:]), ('verse', verse_p, verse_m), ('chorus', chorus_p, chorus_m),
            ('solo', verse_p[:8], verse_m[:8]), ('chorus2', chorus_p, chorus_m), ('tag', ['G', 'G'], tune('G4:1 B4:1 D5:1 G5:1 | G5:4'))]
    S = Song('two_lane_sweetheart', 'Two-Lane Sweetheart', 126.0, sum(len(f[1]) for f in form) + 1, swing=0.57, seed=5)
    rng = S.rng; bar = 0
    for (sec, prog, mel) in form:
        for b, sym in enumerate(prog):
            nxt = prog[b + 1] if b + 1 < len(prog) else 'G'
            R = root_at(sym, 40)
            final = sec == 'tag' and b == 1
            # bass: boom on one and three, root and the fifth below; a walk up into a new chord
            if final: S.note('bass', 'bass', 43, bar, 0, 4.0, 0.95)
            else:
                S.note('bass', 'bass', R, bar, 0, 1.4, 0.95)
                if nxt != sym and sec != 'intro':
                    S.note('bass', 'bass', R + 7 - 12 if R + 7 - 12 >= 38 else R + 7, bar, 2, 0.9, 0.8)
                    nr = root_at(nxt, 40)
                    S.note('bass', 'bass', nr - 2, bar, 3, 0.45, 0.75); S.note('bass', 'bass', nr - 1, bar, 3.5, 0.45, 0.75)
                else: S.note('bass', 'bass', R + 7 - 12 if R + 7 - 12 >= 38 else R + 7, bar, 2, 1.4, 0.85)
            # the strummed guitar: chick on two and four, a light up-stroke after
            v = voicing(sym, 55, 5)
            if final: S.strum('strum', 'agtr', v, bar, 0, 4.0, 0.8, spread=0.03)
            else:
                for bt in (1, 3):
                    S.strum('strum', 'agtr', v, bar, bt, 0.45, 0.75)
                    S.strum('strum', 'agtr', v[2:], bar, bt + 0.5, 0.3, 0.4, up=True)
                S.strum('strum', 'agtr', v[:3], bar, 0, 0.5, 0.45); S.strum('strum', 'agtr', v[:3], bar, 2, 0.5, 0.45)
            # brushes: a train
            if not final:
                for p in range(8):
                    S.hit('drums', brush(p % 3), bar, p * 0.5, 1.0 if p in (2, 6) else 0.45)
                for bt in (1, 3): S.hit('drums', snare(1), bar, bt, 0.28)
                for bt in (0, 2): S.hit('drums', kick(1), bar, bt, 0.8)
                if sec == 'chorus2':
                    for bt in (1, 3): S.hit('cym', tamb(), bar, bt, 0.8)
            else: S.hit('drums', kick(1), bar, 0, 0.9); S.hit('cym', crash(), bar, 0, 0.35)
            # the tune
            row = mel[b]
            for (bt, d, m) in row:
                if sec in ('intro', 'verse', 'chorus', 'tag'):
                    S.put('steel', steel(m, max(60, S.beats_ms(d * 0.97)), S.vq(0.8), 1 if d >= 1.0 else 0), S.T(bar, bt), 1.0)
                if sec == 'solo':                    # the piano's turn: the tune in thirds, each long note slipped into from a tone below
                    if d >= 1.0: S.note('piano', piano, m + 10, bar, bt, 0.12, 0.6, args=(0,)); S.note('piano', piano, m + 12, bar, bt + 0.12, d - 0.12, 0.8, raw=True, args=(0,))
                    else: S.note('piano', piano, m + 12, bar, bt, d, 0.75, args=(0,))
                    S.note('piano', piano, below(sym, m + 12), bar, bt, d, 0.55, args=(0,))
                if sec == 'chorus2':
                    S.put('steel', steel(m, max(60, S.beats_ms(d * 0.97)), S.vq(0.8), 1 if d >= 1.5 else 0), S.T(bar, bt), 1.0)
                    S.note('twang', 'egtr', m - 12, bar, bt, d * 0.9, 0.8)
            # the piano answers where the tune rests: a slipped third under a held fifth
            rests = sum(d for (_, d, _) in row) < 3.5 or (row and row[-1][1] >= 3.0)
            if rests and sec != 'solo' and not final:
                Rp = root_at(sym, 60)
                for bt, hi in ((2.0, 7), (3.0, 12)):
                    S.note('piano', piano, Rp + 2, bar, bt, 0.12, 0.55, args=(0,))
                    S.note('piano', piano, Rp + 4, bar, bt + 0.12, 0.8, 0.7, raw=True, args=(0,)); S.note('piano', piano, Rp + hi, bar, bt, 0.9, 0.7, args=(0,))
            elif sec != 'solo' and not final and b % 2 == 0:
                S.strum('piano', piano, voicing(sym, 60, 3), bar, 1.5, 0.5, 0.4, spread=0.004, args=(0,))
            # a twang guitar's fill at the ends of lines
            if sec in ('verse', 'chorus') and b % 8 == 7:
                Rg = root_at(sym, 55)
                for k, o in enumerate((0, 2, 4, 7, 9, 7)): S.note('twang', 'egtr', Rg + o, bar, 1 + k * 0.5, 0.45, 0.8)
            bar += 1
    return master(S, {'drums': -13.0, 'cym': -21.0, 'bass': -10.5, 'strum': -13.0, 'steel': -10.5, 'piano': -12.5, 'twang': -13.0},
                  {'drums': 0.2, 'cym': 0.2, 'bass': 0.05, 'strum': 0.2, 'steel': 0.55, 'piano': 0.35, 'twang': 0.4}, room_ir(1.1, 250.0, 6000.0, seed=6),
                  fx={'twang': amp(1.8, hi=5200.0, slap=0.105, slap_g=0.28), 'steel': amp(1.2, hi=4200.0, slap=0.14, slap_g=0.18)})

# ------------------------------------------------------------------ 3. the ballad
def ballad():
    A_p = ['C', 'Am', 'F', 'G', 'C', 'Am', 'F', 'G']
    B_p = ['F', 'Fm', 'C', 'C7', 'F', 'Fm', 'D7', 'G7']
    A_m = tune('E5:2 G5:1 E5:1 | C5:2 A4:1 C5:1 | A4:1 C5:1 F5:1.6667 E5:.3333 | D5:3 r:1 | E5:1 G5:1 C6:2 | A5:1.6667 G5:.3333 E5:1 C5:1 | F5:1 E5:1 D5:1 C5:1 | D5:2 G4:1 B4:1')
    B_m = tune('A5:2 F5:1 A5:1 | Ab5:3 r:1 | G5:2 E5:1 G5:1 | Bb5:2 G5:1 E5:1 | A5:1 C6:1 A5:1 F5:1 | Ab5:2 F5:1 Ab5:1 | F#5:2 A5:1 C6:1 | B5:1 A5:1 G5:1 F5:1')
    form = [('intro', ['F', 'G'], None), ('a1', A_p, A_m), ('b', B_p, B_m), ('a3', A_p, A_m),
            ('out', ['C', 'Am', 'F', 'Fm', 'C'], tune('E5:2 G5:1 E5:1 | C5:2 A4:1 C5:1 | A4:1 C5:1 F5:2 | Ab5:2 F5:1 D5:1 | E5:4'))]
    S = Song('blue_plate_moon', 'Blue Plate Moon', 70.0, sum(len(f[1]) for f in form) + 1, seed=7, tail=4.0)
    rng = S.rng; bar = 0
    for (sec, prog, mel) in form:
        for b, sym in enumerate(prog):
            nxt = prog[b + 1] if b + 1 < len(prog) else prog[0]
            R = root_at(sym, 36)
            final = sec == 'out' and b == 4
            v = voicing(sym, 60, 3)
            if final:
                S.strum('piano', piano, voicing('C6', 48, 6), bar, 0, 4.0, 0.7, spread=0.07, raw=True, args=(0,))
                S.note('bass', 'ebass', 36, bar, 0, 4.0, 0.9, raw=True)
                S.hit('cym', ride(0), bar, 0, 0.8, raw=True); S.hit('drums', kick(1), bar, 0, 0.8, raw=True)
                for m in voicing('C', 60, 3): S.note('ooh', ooh, m, bar, 0, 4.0, 0.7, raw=True)
            else:
                # the piano's triplets
                for bt in range(4):
                    for k in range(3):
                        S.strum('piano', piano, v, bar, bt + k / 3.0, 0.3, (0.62, 0.42, 0.46)[k] * (1.1 if sec in ('b', 'a3') else 1.0), spread=0.003, raw=True, args=(0,))
                # bass
                S.note('bass', 'ebass', R, bar, 0, 1.7, 0.9, raw=True)
                S.note('bass', 'ebass', R + 7 if R + 7 <= 47 else R - 5, bar, 2, 1.0, 0.8, raw=True)
                if nxt != sym:
                    nr = root_at(nxt, 36)
                    S.note('bass', 'ebass', nr + (2 if nr < R else -2), bar, 3, 0.6, 0.7, raw=True); S.note('bass', 'ebass', nr + (1 if nr < R else -1), bar, 3 + 2 / 3.0, 0.3, 0.7, raw=True)
                else: S.note('bass', 'ebass', R, bar, 3, 0.9, 0.7, raw=True)
                # drums: twelve soft ticks, the stick across the rim (later the snare) on two and four
                if sec != 'intro':
                    for k in range(12): S.hit('cym', hat(k % 3), bar, k / 3.0, 0.8 if k % 3 == 0 else 0.4, raw=True)
                    S.hit('drums', kick(1), bar, 0, 0.9, raw=True); S.hit('drums', kick(1), bar, 2, 0.8, raw=True)
                    if rng.random() < 0.5: S.hit('drums', kick(1), bar, 1 + 2 / 3.0, 0.5, raw=True)
                    for bt in (1, 3):
                        if sec == 'a1' and b < 4: S.hit('drums', rim(), bar, bt, 0.9, raw=True)
                        else: S.hit('drums', snare(bt), bar, bt, 0.6, raw=True)
                    if b == len(prog) - 1 and sec in ('a1', 'b'):
                        for k in range(6): S.hit('drums', snare(k % 3) if k < 4 else tom(1100), bar, 2 + k / 3.0, 0.35 + 0.08 * k, raw=True)
                # the voices
                if sec in ('b', 'a3', 'out') or (sec == 'a1' and b >= 4):
                    for m in voicing(sym, 55, 3): S.note('ooh', ooh, m, bar, 0, 3.9, 0.7, raw=True)
            # the tune
            if mel and not final:
                for (bt, d, m) in mel[b]:
                    if sec == 'b':
                        S.note('organ', organ, m - 12, bar, bt, d * 0.96, 0.8, raw=True, args=(0,))
                    else:
                        S.note('lead', 'egtr', m - 12, bar, bt, d * 0.98, 0.85, raw=True, vib=1 if d >= 1.5 else 0, slide=2 if d >= 2.0 else 0)
                        if sec in ('a3', 'out'): S.note('lead', 'egtr', m, bar, bt, d * 0.98, 0.55, raw=True)
            elif final:
                S.strum('lead', 'egtr', [48, 55, 60, 64, 69], bar, 0, 4.0, 0.8, spread=0.05, raw=True)
            if sec == 'a3':        # high tinkles
                for k in range(12): S.note('piano', piano, voicing(sym, 84, 3)[(0, 1, 2, 1)[k % 4]], bar, k / 3.0, 0.3, 0.35, raw=True, args=(0,))
            bar += 1
    return master(S, {'drums': -14.0, 'cym': -21.0, 'bass': -11.0, 'piano': -11.5, 'ooh': -15.5, 'lead': -10.0, 'organ': -12.5},
                  {'drums': 0.3, 'cym': 0.25, 'bass': 0.05, 'piano': 0.4, 'ooh': 0.7, 'lead': 0.6, 'organ': 0.45}, room_ir(1.7, 220.0, 5500.0, seed=8), wet=0.30,
                  fx={'lead': amp(1.4, hi=4500.0, trem=(4.8, 0.45))})

# ------------------------------------------------------------------ 4. surf
def surf():
    A_p = ['Am', 'Am', 'G', 'G', 'F', 'F', 'E', 'E']
    B_p = ['C', 'C', 'G', 'G', 'F', 'F', 'E', 'E7']
    A_m = tune('A4:1 C5:1 E5:1 A5:1 | G5:.5 A5:.5 G5:.5 E5:.5 C5:1 E5:1 | D5:1 G4:1 B4:1 D5:1 | G5:2 F5:1 D5:1 | C5:1 F4:1 A4:1 C5:1 | F5:2 E5:1 C5:1 |'
               'B4:1 E4:1 G#4:1 B4:1 | E5:1 D5:.5 C5:.5 B4:.5 G#4:.5 E4:1')
    B_m = tune('E5:1.5 G5:.5 C6:2 | B5:.5 C6:.5 B5:.5 G5:.5 E5:2 | D5:1.5 G5:.5 B5:2 | A5:.5 B5:.5 A5:.5 G5:.5 D5:2 | C5:1.5 F5:.5 A5:2 | G5:.5 A5:.5 G5:.5 F5:.5 C5:2 |'
               'B4:1 E5:1 G#5:1 B5:1 | E6:2 r:2')
    form = [('intro', ['E', 'E', 'E', 'E7'], None), ('a', A_p, A_m), ('a', A_p, A_m), ('b', B_p, B_m), ('a', A_p, A_m), ('org', A_p, A_m), ('b', B_p, B_m), ('a', A_p, A_m), ('out', ['Am', 'Am'], None)]
    S = Song('coast_highway_twist', 'Coast Highway Twist', 160.0, sum(len(f[1]) for f in form) + 1, seed=9)
    rng = S.rng; bar = 0
    for si, (sec, prog, mel) in enumerate(form):
        for b, sym in enumerate(prog):
            nxt = prog[b + 1] if b + 1 < len(prog) else 'Am'
            R = root_at(sym, 40)
            final = sec == 'out' and b == 1
            if sec == 'intro':
                # toms going round, a slide down the low string
                for p in range(8): S.hit('drums', tom((1700, 1700, 1300, 1300, 1000, 1000, 1300, 1700)[p] if b < 3 else 1700 - 100 * p), bar, p * 0.5, 0.7 + 0.04 * p if b == 3 else 0.75)
                S.hit('drums', kick(), bar, 0, 0.9)
                if b >= 2:
                    for p in range(8): S.note('bass', 'ebass', 40, bar, p * 0.5, 0.45, 0.85)
                if b == 0:
                    for k in range(24): S.note('lead', 'egtr', 64 - k, bar, k * 0.16, 0.2, 0.8, raw=True)
                if b >= 2:
                    for p in range(16): S.note('lead', 'egtr', 52 if b == 2 else (52, 56, 59, 62)[p // 4], bar, p * 0.25, 0.22, 0.8)
                bar += 1; continue
            if final:
                S.hit('drums', kick(), bar, 0, 1.0); S.hit('drums', snare(0), bar, 0, 0.9); S.hit('cym', crash(), bar, 0, 1.0)
                S.note('bass', 'ebass', 45, bar, 0, 4.0, 1.0)
                S.strum('lead', 'egtr', [45, 52, 57, 60, 64, 69], bar, 0, 6.0, 0.9, spread=0.035)
                S.strum('organ', organ, [57, 60, 64], bar, 0, 4.0, 0.7, spread=0.0, args=(1,))
                bar += 1; continue
            # drums: the surf beat - snare on two, two-and, four
            S.hit('drums', kick(), bar, 0, 0.95); S.hit('drums', kick(), bar, 2, 0.9); S.hit('drums', kick(), bar, 2.5, 0.7)
            for bt, v in ((1, 1.0), (1.5, 0.75), (3, 1.0)): S.hit('drums', snare(int(bt * 2) % 3), bar, bt, v)
            for p in range(8): S.hit('cym', ride(p % 3) if sec in ('b',) else hat(p % 3), bar, p * 0.5, 0.85 if p % 2 == 0 else 0.55)
            if b == 0: S.hit('cym', crash(), bar, 0, 0.8)
            if b == len(prog) - 1:
                for p in range(8): S.hit('drums', tom(1700 - 110 * p), bar, 2 + p * 0.25, 0.6 + 0.05 * p)
            # bass: eighths, root root fifth root
            for p in range(8):
                o = (0, 0, 7, 0, 0, 0, 7, 5)[p] if sec != 'out' else 0
                S.note('bass', 'ebass', R + o, bar, p * 0.5, 0.42, 0.9 if p % 2 == 0 else 0.75)
            # rhythm: damped chords on the eighths, an accent with the snare
            r, q = chord(sym)
            pw = [R + 12, R + 19, R + 24, R + 24 + q[1]]
            for p in range(8):
                acc = p in (2, 3, 6)
                S.strum('rhythm', 'mute' if not acc else 'egtr', pw, bar, p * 0.5, 0.3 if not acc else 0.4, 0.8 if acc else 0.55, spread=0.004)
            # the organ holds the chord in the middle section, and takes the tune once
            if sec == 'b':
                for m in voicing(sym, 57, 3): S.note('organ', organ, m, bar, 0, 3.9, 0.6, args=(1,))
            # the tune: long notes double-picked
            if mel:
                for (bt, d, m) in mel[b]:
                    if sec == 'org':
                        S.note('organ', organ, m, bar, bt, d * 0.9, 0.85, args=(1,))
                    elif d >= 1.0:
                        n = int(round(d * 4))
                        for k in range(n): S.note('lead', 'egtr', m, bar, bt + k * 0.25, 0.3 if k < n - 1 else 0.6, 0.9 if k % 2 == 0 else 0.7, vib=0)
                    else: S.note('lead', 'egtr', m, bar, bt, d * 0.95, 0.9)
                if sec == 'org' and b % 2 == 1:      # the guitar answers the organ low down
                    for k, o in enumerate((12, 10, 7, 3, 0)): S.note('lead', 'egtr', R + 12 + o, bar, 1.5 + k * 0.5, 0.45, 0.8)
            bar += 1
    spring = room_ir(2.0, 500.0, 4200.0, pre=0.03, seed=10)
    return master(S, {'drums': -10.5, 'cym': -19.0, 'bass': -11.0, 'rhythm': -15.0, 'lead': -9.5, 'organ': -13.0},
                  {'drums': 0.2, 'cym': 0.2, 'bass': 0.05, 'rhythm': 0.2, 'lead': 1.0, 'organ': 0.4}, spring, wet=0.30,
                  fx={'lead': amp(2.0, hi=5000.0), 'rhythm': amp(1.6, hi=3600.0)})

# ------------------------------------------------------------------ 5. the shop's radio
def bossa():
    A_p = [('Fmaj7',), ('Gm7', 'C7'), ('Fmaj7',), ('Am7', 'D7'), ('Gm7',), ('C7',), ('Fmaj7',), ('C7',)]
    B_p = [('Bbmaj7',), ('Bbm6',), ('Am7',), ('D7',), ('Gm7',), ('G7',), ('Gm7',), ('C7',)]
    A_m = tune('A4:1.5 C5:.5 E5:2 | D5:1 Bb4:1 C5:1 E5:1 | A5:1.5 G5:.5 E5:1 C5:1 | E5:2 F#5:1 A5:1 | G5:1.5 F5:.5 D5:2 | E5:1 G5:1 Bb5:1 G5:1 | A5:3 r:1 | r:1 G4:1 Bb4:1 C5:1')
    B_m = tune('D5:1.5 F5:.5 A5:2 | Db5:1.5 F5:.5 G5:2 | C5:1.5 E5:.5 G5:2 | F#5:1 A5:1 C6:1 A5:1 | Bb5:2 G5:1 D5:1 | B4:1 D5:1 F5:1 G5:1 | F5:1.5 D5:.5 Bb4:2 | C5:1 E5:1 G5:1 Bb5:1')
    form = [('intro', A_p[4:], None), ('a', A_p, A_m), ('a', A_p, A_m), ('b', B_p, B_m), ('a', A_p, A_m)]
    S = Song('aisle_five_bossa', 'Aisle Five Bossa', 124.0, sum(len(f[1]) for f in form), seed=11, lead_in=0.3, tail=0.6)
    rng = S.rng; bar = 0
    for si, (sec, prog, mel) in enumerate(form):
        for b, syms in enumerate(prog):
            for p in range(8):
                sym = syms[0] if (len(syms) == 1 or p < 4) else syms[1]
                bt = p * 0.5
                R = root_at(sym, 36)
                if p in (0, 3, 4, 7): S.note('bass', 'ebass', R if p in (0, 3) else (R + 7 if R + 7 <= 48 else R - 5), bar, bt, 0.9 if p in (0, 4) else 0.45, 0.85)
                if p in ((0, 3, 6) if bar % 2 == 0 else (1, 4, 6)): S.strum('keys', epiano, voicing(sym, 55, 4), bar, bt, 0.9, 0.6, spread=0.006)
                S.hit('perc', shaker(p % 3), bar, bt, 0.9 if p % 2 == 1 else 0.55)
                if p in ((0, 3, 6) if bar % 2 == 0 else (2, 5)): S.hit('perc', rim(), bar, bt, 0.5)
                if p in (0, 3, 4, 7): S.hit('drums', kick(1), bar, bt, 0.6 if p in (0, 4) else 0.4)
            if mel:
                for (bt, d, m) in mel[b]:
                    S.note('vibes', vibes, m, bar, bt + (0.0 if rng.random() < 0.7 else 0.5 if d > 1.0 else 0.0), d, 0.8)
                    if si >= 2 and d >= 1.5: S.note('vibes', vibes, below(syms[0], m), bar, bt, d, 0.5)
            bar += 1
    return master(S, {'drums': -16.0, 'perc': -20.0, 'bass': -10.0, 'keys': -11.5, 'vibes': -10.0},
                  {'drums': 0.1, 'perc': 0.2, 'bass': 0.05, 'keys': 0.35, 'vibes': 0.5}, room_ir(1.0, 300.0, 5000.0, seed=12), wet=0.2, radio=True)

# ------------------------------------------------------------------ 6. the beach bar (2026-12-06)
def beach():
    """A slow bossa for the bar on Shoreside's beach: a nylon guitar's chords, vibes with the tune, a shaker; it loops."""
    A_p = [('Dmaj7',), ('Em7', 'A7'), ('Dmaj7',), ('Bm7',), ('Em7',), ('A7',), ('Dmaj7',), ('Em7', 'A7')]
    B_p = [('Gmaj7',), ('Gm6',), ('F#m7',), ('B7',), ('Em7',), ('E7',), ('Em7',), ('A7',)]
    A_m = tune('F#5:2 A5:1 F#5:1 | G5:1.5 E5:.5 C#5:2 | r:1 F#5:1 A5:1 C#6:1 | B5:2 F#5:2 | G5:1.5 B5:.5 D6:2 | C#6:1 A5:1 G5:1 E5:1 | F#5:3 r:1 | r:2 E5:1 G5:1')
    B_m = tune('B5:1.5 D6:.5 B5:2 | Bb5:1.5 D6:.5 G5:2 | A5:2 F#5:1 E5:1 | D#5:1 F#5:1 A5:2 | G5:1.5 E5:.5 B4:2 | G#4:1 B4:1 D5:1 E5:1 | D5:1.5 B4:.5 G4:2 | A4:1 C#5:1 E5:1 G5:1')
    form = [('intro', A_p[4:], None), ('a', A_p, A_m), ('b', B_p, B_m), ('solo', A_p, None), ('a', A_p, A_m)]
    S = Song('low_tide_bossa', 'Low Tide Bossa', 102.0, sum(len(f[1]) for f in form), seed=23, lead_in=0.3, tail=0.5)
    rng = S.rng; bar = 0
    for si, (sec, prog, mel) in enumerate(form):
        for b, syms in enumerate(prog):
            for p in range(8):
                sym = syms[0] if (len(syms) == 1 or p < 4) else syms[1]
                bt = p * 0.5
                R = root_at(sym, 38)
                if p in (0, 3, 4, 7): S.note('bass', 'bass', R if p in (0, 3) else (R + 7 if R + 7 <= 50 else R - 5), bar, bt, 0.9 if p in (0, 4) else 0.45, 0.8)
                if p in ((0, 3, 6) if bar % 2 == 0 else (1, 4, 6)): S.strum('gtr', 'agtr', voicing(sym, 52, 4), bar, bt, 1.2, 0.55, spread=0.014)
                S.hit('perc', shaker(p % 3), bar, bt, 0.85 if p % 2 == 1 else 0.5)
                if p in ((0, 3, 6) if bar % 2 == 0 else (2, 5)): S.hit('perc', rim(), bar, bt, 0.45)
                if p in (0, 3, 4, 7): S.hit('drums', kick(1), bar, bt, 0.55 if p in (0, 4) else 0.35)
                if sec == 'solo' and p in (1, 2, 5, 6) and rng.random() < 0.8:      # (the tine piano wanders over the chords)
                    v = voicing(sym, 66, 4)
                    S.note('keys', epiano, v[int(rng.integers(0, 4))] + (12 if rng.random() < 0.2 else 0), bar, bt, 0.9, 0.6)
            if sec in ('b', 'solo'):
                for m in voicing(syms[0], 57, 3): S.note('keys', epiano, m, bar, 0, 3.6, 0.4)
            if mel:
                for (bt, d, m) in mel[b]:
                    S.note('vibes', vibes, m, bar, bt + (0.0 if rng.random() < 0.75 else 0.5 if d > 1.0 else 0.0), d, 0.75)
                    if si >= 3 and d >= 1.5: S.note('vibes', vibes, below(syms[0], m), bar, bt, d, 0.45)
            bar += 1
    return master(S, {'drums': -17.0, 'perc': -20.0, 'bass': -10.5, 'gtr': -11.0, 'keys': -14.0, 'vibes': -10.5},
                  {'drums': 0.1, 'perc': 0.2, 'bass': 0.05, 'gtr': 0.3, 'keys': 0.4, 'vibes': 0.5}, room_ir(0.8, 300.0, 6000.0, seed=24), wet=0.16, bar=True)

only = [a for a in sys.argv[sys.argv.index('--') + 1:]] if '--' in sys.argv else []
songs = [('jukebox', rock), ('jukebox', country), ('jukebox', ballad), ('jukebox', surf), ('radio', bossa), ('beachbar', beach)]
lines = []
for kind, fn in songs:
    if only and fn.__name__ not in only: continue
    info = fn()
    name = info.split(':')[0]
    title = {'drive_in_boogie': 'Drive-In Boogie', 'two_lane_sweetheart': 'Two-Lane Sweetheart', 'blue_plate_moon': 'Blue Plate Moon',
             'coast_highway_twist': 'Coast Highway Twist', 'aisle_five_bossa': 'Aisle Five Bossa', 'low_tide_bossa': 'Low Tide Bossa'}[name]
    lines.append((kind, name, title, info))
if not only:
    with open(os.path.join(OUT, 'playlist.txt'), 'w') as f:
        f.write('# The service station\'s music (tools/music/make_music.py made every note: nothing recorded, nothing copied).\n')
        f.write('# <where> <file> <title>   - the jukebox plays its lines in turn; the radio loops its one; beachbar: the bar on Shoreside\'s beach loops its one\n')
        for kind, name, title, info in lines: f.write('%s %s.wav %s\n' % (kind, name, title))
        f.write('#\n# What each is, measured:\n')
        for kind, name, title, info in lines: f.write('#   %s\n' % info)
print('MUSIC DONE')
