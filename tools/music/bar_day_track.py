# The beach bar's day track from a finished song (2026-12-10; the owner: "the music at the lounge bar at the sea:
# more like relaxed electronic jazz house" - the song itself is made outside the game and handed in as a file).
#
#   python tools/music/bar_day_track.py <song.wav|.ogg|.mp3|.flac> [--name driftwood_hours] [--title "Driftwood Hours"]
#                                       [--bpm 80 135] [--work DIR] [--for day|jukebox|radio]
#
# Any Python with numpy and scipy; ffmpeg (with libvorbis) on the PATH. ~1 minute on the CPU.
# Output: assets/music/<name>.ogg and the `track day` line of assets/music/beach_party.txt (the old day line and
# its notes are replaced; the evening's lines stay). The game (src/engine/vk_engine/places/beach_music.cpp) plays
# it by day from the stage's two speakers (its left channel from the east one, its right from the west one),
# loudness by distance, quieter behind the building; nothing in the engine needs to change for a new file.
# --for jukebox | radio (2026-12-10, "make high quality music in the fuel station"): the same loop for the service
# station instead - the diner's (jukebox) or the mart's (radio) music; the file's line in assets/music/playlist.txt
# becomes `<where> <name>.ogg <lead> <loop> <title>` (that place's old lines and their notes are replaced) and
# vk_engine/places/station_detail.cpp plays it from the room's ceiling speaker (engine/station_music.h).
#
# THE LOOP: the song is decoded to 32 kHz stereo; its beats are found (low-band onsets -> tempo by
# autocorrelation in the --bpm range -> a dynamic-programming beat tracker). The loop starts on the first beat
# where the song is fully in (its intro skipped: the level within 6 dB of the song's middle), and ends a whole
# number of bars later, before any fade-out, where the next two bars sound most like the loop's first two (chroma
# + band energies, a whole four-bar phrase a little preferred); the bar after the end is laid over the loop's
# first bar (equal power), so the loop has no seam. Levelled to the evening tracks' RMS (-16.5 dBFS), peaks held
# under -1 dBFS by a soft limiter. The file holds 0.5 s before the loop and 1 s after it (as make_party_music.py's
# do) so the coder has music on both sides of the cut; the index has the true tempo (bars x 4 beats over the
# loop's length) - what the lights and the dancers would count by.
# Nobody listens while this runs: what came out is measured and written into the index as comments.
# A WAV of the loop played twice (DIR/<name>_loop_x2.wav) is left for listening to the seam.
import argparse, math, os, subprocess, sys, tempfile, wave
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'assets', 'music')
SR = 32000
LEAD_S, POST_S = 0.5, 1.0
TARGET_RMS_DB, PEAK_DB = -16.5, -1.0

def db(x): return 20.0 * math.log10(max(float(x), 1e-12))

def write_wav(path, x, rate=SR):
    """x: (n, ch) float in [-1, 1] -> 16-bit PCM."""
    x = np.asarray(x, np.float64)
    if x.ndim == 1: x = x[:, None]
    q = np.clip(np.round(x * 32767.0), -32767, 32767).astype('<i2')
    with wave.open(path, 'wb') as w:
        w.setnchannels(x.shape[1]); w.setsampwidth(2); w.setframerate(rate); w.writeframes(q.tobytes())

def decode(path):
    """Any file ffmpeg reads -> (n, 2) float at SR (a mono song is put on both sides)."""
    r = subprocess.run(['ffmpeg', '-loglevel', 'error', '-i', path, '-ac', '2', '-ar', str(SR), '-f', 's16le', '-'], check=True, capture_output=True)
    return np.frombuffer(r.stdout, '<i2').astype(np.float64).reshape(-1, 2) / 32768.0

# ------------------------------------------------------------------ the beat
HOP = 320                                      # 10 ms at 32 kHz
def stft_mag(m, n_fft=2048, hop=HOP):
    win = np.hanning(n_fft)
    frames = 1 + (len(m) - n_fft) // hop
    idx = np.arange(n_fft)[None, :] + hop * np.arange(frames)[:, None]
    return np.abs(np.fft.rfft(m[idx] * win, axis=1))      # (frames, bins)

def onset_env(S):
    f = np.fft.rfftfreq(2048, 1.0 / SR)
    low = np.log1p(100.0 * S[:, (f > 30) & (f < 150)].sum(1))
    full = np.log1p(10.0 * S).sum(1) / S.shape[1]
    o = np.maximum(np.diff(low, prepend=low[0]), 0) + 0.5 * np.maximum(np.diff(full, prepend=full[0]), 0) * 20.0
    o -= np.convolve(o, np.ones(50) / 50, 'same')
    return np.maximum(o, 0)

def tempo_of(o, lo, hi):
    o = o - o.mean(); ac = np.correlate(o, o, 'full')[len(o) - 1:]
    fps = SR / HOP; best, lag_b = -1e9, 0.0
    for lag in np.arange(fps * 60.0 / hi, fps * 60.0 / lo, 0.02):
        i = int(lag); fr = lag - i; v = ac[i] * (1 - fr) + ac[i + 1] * fr
        i2 = int(2 * lag); f2 = 2 * lag - i2; v += 0.5 * (ac[i2] * (1 - f2) + ac[i2 + 1] * f2)
        if v > best: best, lag_b = v, lag
    return 60.0 * fps / lag_b, lag_b

def beat_track(o, period, tight=400.0):
    """Ellis' dynamic-programming beat tracker: beats on strong onsets, spaced close to `period` frames."""
    n = len(o); score = o.astype(np.float64).copy(); back = -np.ones(n, int)
    lo, hi = int(round(period * 0.5)), int(round(period * 2.0))
    for t in range(hi, n):
        prev = np.arange(t - hi, t - lo + 1)
        pen = -tight * np.log((t - prev) / period) ** 2
        c = score[prev] + pen; k = int(np.argmax(c))
        score[t] = o[t] + c[k]; back[t] = prev[k]
    t = int(np.argmax(score[n - hi:]) + n - hi); beats = []
    while t >= 0: beats.append(t); t = back[t]
    return np.array(beats[::-1])

def chroma(S):
    f = np.fft.rfftfreq(2048, 1.0 / SR); ok = (f > 60) & (f < 4000)
    pcs = (np.round(12 * np.log2(f[ok] / 440.0)) % 12).astype(int)
    C = np.zeros((S.shape[0], 12))
    for k in range(12): C[:, k] = (S[:, ok][:, pcs == k] ** 2).sum(1)
    return C

def bands(S):
    f = np.fft.rfftfreq(2048, 1.0 / SR); edges = [20, 120, 300, 800, 2000, 5000, 12000]
    return np.stack([np.log1p((S[:, (f >= a) & (f < b)] ** 2).sum(1)) for a, b in zip(edges[:-1], edges[1:])], 1)

def soft_limit(x, ceil):
    """A gentle limiter: a look-ahead gain that holds the peaks under `ceil` (linear), released over 80 ms; the
    loop is treated as a circle (its end's gain flows into its start)."""
    from scipy.ndimage import minimum_filter1d
    from scipy.signal import lfilter
    a = np.abs(x).max(1)
    need = np.minimum(1.0, ceil / np.maximum(a, 1e-9))
    win = int(0.004 * SR)
    g = minimum_filter1d(need, size=2 * win + 1, mode='wrap')
    rel = math.exp(-1.0 / (0.08 * SR)); out = np.empty_like(g); cur = 1.0
    for _ in range(2):
        for i in range(len(g)):
            cur = g[i] if g[i] < cur else g[i] + (cur - g[i]) * rel
            out[i] = cur
    k = math.exp(-1.0 / (0.001 * SR))
    sm = lfilter([1 - k], [1, -k], np.concatenate([out[-SR:], out]))[SR:]
    return x * np.minimum(sm, out)[:, None]

# ------------------------------------------------------------------ the loop, the file, the index
def make(song, name, title, bpm_lo, bpm_hi, work, where='day'):
    raw = decode(song)
    raw = raw - raw.mean(0)
    mono = raw.mean(1)
    S = stft_mag(mono); o = onset_env(S)
    bpm0, period = tempo_of(o, bpm_lo, bpm_hi)
    beats = beat_track(o, period)
    bt = beats * HOP + 1024                                 # (the frame's centre, samples)
    iv = np.diff(bt) / SR * 1000.0
    print('BAR song %.1f s; tempo %.2f bpm, %d beats, interval %.1f +- %.1f ms' % (len(mono) / SR, bpm0, len(beats), iv.mean(), iv.std()))
    # the song's level per beat: where it is fully in (no intro, no fade-out)
    lv = np.array([db(math.sqrt(float(np.mean(mono[bt[i]:bt[i + 1]] ** 2)))) for i in range(len(beats) - 1)])
    mid = float(np.median(lv))
    full_in = lv > mid - 6.0
    s0 = next(i for i in range(len(lv)) if bt[i] > 0.5 * SR and full_in[i:i + 8].all())
    last = max(i for i in range(len(lv)) if full_in[max(i - 8, 0):i + 1].all())   # the last beat before any fade-out
    C = chroma(S); C /= np.linalg.norm(C, axis=1, keepdims=True) + 1e-9; B = bands(S)
    def feat(b0, nb):                                      # two bars of beats from beat index b0: chroma per beat + band energies
        return np.concatenate([np.concatenate([C[beats[b0 + k]:beats[b0 + k + 1]].mean(0), 0.15 * B[beats[b0 + k]:beats[b0 + k + 1]].mean(0)]) for k in range(nb)])
    f0 = feat(s0, 8)
    body_s = (bt[last] - bt[s0]) / SR
    min_s = max(30.0, 0.5 * body_s)
    best = None
    for e in range(s0 + 16, last - 8, 4):                  # whole bars from the start; two bars of the song after the end
        if (bt[e] - bt[s0]) / SR < min_s: continue
        fe = feat(e, 8)
        sim = float(np.dot(f0, fe) / (np.linalg.norm(f0) * np.linalg.norm(fe)))
        bonus = 0.02 if (e - s0) % 16 == 0 else 0.0
        sim += bonus + 0.01 * (bt[e] - bt[s0]) / SR / body_s     # (and a longer loop a little preferred)
        if best is None or sim > best[0]: best = (sim, e, bonus + 0.01 * (bt[e] - bt[s0]) / SR / body_s)
    if best is None: sys.exit('BAR the song is too short for a loop of %.0f s with two bars after it' % min_s)
    sim, e0, extra = best; sim -= extra
    start, end = int(bt[s0]), int(bt[e0]); n = end - start; bars = (e0 - s0) // 4
    cf = int(bt[e0 + 4] - bt[e0])                           # a bar
    loop = raw[start:end].copy()
    w = (np.arange(cf) + 0.5) / cf
    loop[:cf] = raw[start:start + cf] * np.sin(w * math.pi / 2)[:, None] + raw[end:end + cf] * np.cos(w * math.pi / 2)[:, None]
    true_bpm = bars * 4 * 60.0 * SR / n
    print('BAR loop: %.2f .. %.2f s of the song, %d bars, %.2f s, true %.4f bpm, end-start similarity %.3f' % (start / SR, end / SR, bars, n / SR, true_bpm, sim))
    # level: no rumble, the evening tracks' RMS, peaks under the ceiling
    from scipy.signal import butter, sosfiltfilt
    hp = butter(2, 28.0, 'highpass', fs=SR, output='sos')
    loop = sosfiltfilt(hp, np.concatenate([loop[-SR:], loop, loop[:SR]]), axis=0)[SR:-SR]
    for _ in range(3):
        loop *= 10 ** (TARGET_RMS_DB / 20.0) / math.sqrt(float(np.mean(loop ** 2)))
        loop = soft_limit(loop, 10 ** (PEAK_DB / 20.0) * 0.98)
    # the file: the loop's last half second, the loop, its first second again
    lead, post = int(LEAD_S * SR), int(POST_S * SR)
    full = np.concatenate([loop[-lead:], loop, loop[:post]])
    wav = os.path.join(work, name + '.wav'); write_wav(wav, full)
    write_wav(os.path.join(work, name + '_loop_x2.wav'), np.concatenate([loop, loop]))
    ogg = os.path.join(OUT, name + '.ogg')
    subprocess.run(['ffmpeg', '-y', '-loglevel', 'error', '-i', wav, '-c:a', 'libvorbis', '-q:a', '4', ogg], check=True)
    d = decode(ogg)
    measure(loop, full, d, lead, n, bars, true_bpm, ogg, sim, name, title, os.path.basename(song), where)

def measure(loop, full, d, lead, n, bars, true_bpm, ogg, sim, name, title, src, where='day'):
    m = loop.mean(1)
    rms = math.sqrt(float(np.mean(loop ** 2))); peak = float(np.abs(loop).max())
    P = np.abs(np.fft.rfft(m)) ** 2; f = np.fft.rfftfreq(len(m), 1.0 / SR); tot = P.sum()
    low, high = P[f < 200].sum() / tot, P[f > 2000].sum() / tot; cen = float((P * f).sum() / tot)
    corr = float(np.corrcoef(loop[:, 0], loop[:, 1])[0, 1])
    # the beat, read again from the loop itself
    o = onset_env(stft_mag(np.concatenate([m, m[:SR]]))); bpm_found, _ = tempo_of(o, true_bpm * 0.8, true_bpm * 1.25)
    # the seam, in the coded file: the step at the wrap against the loop's own steps
    dm = d.mean(1)
    step = abs(dm[lead + n] - dm[lead + n - 1]); body = np.abs(np.diff(dm[lead:lead + n]))
    a = lead + n; cc = float(np.corrcoef(dm[a:a + SR // 2], dm[lead:lead + SR // 2])[0, 1])
    win = int(0.05 * SR)
    def r(x): return math.sqrt(float(np.mean(x ** 2)))
    jump = db(r(dm[a:a + win]) / max(r(dm[a - win:a]), 1e-9))
    k = min(len(d), len(full)); err = db(r(d[:k] - full[:k]) / r(full[:k]))
    size = os.path.getsize(ogg)
    what = {'day': "the day's lounge track", 'jukebox': "the diner's music", 'radio': "the mart's music"}[where]
    line = 'track day %s.ogg %.4f %d %d %d %d 2 %s' % (name, true_bpm, bars, lead, n, SR, title)
    notes = [
        '#   %s: %s (tools/music/bar_day_track.py from %s), %.1f s, %d bars at %.4f bpm, '
        'peak %.1f dBFS, RMS %.1f dBFS, energy below 200 Hz %.0f %%, above 2 kHz %.0f %%, centre of the spectrum %.0f Hz, left/right correlation %.2f'
        % (name, what, src, n / SR, bars, true_bpm, db(peak), db(rms), 100 * low, 100 * high, cen, corr),
        '#   %s beat: an onset autocorrelation of the loop finds %.1f bpm; the loop ends where its next two bars sound most like its first two (similarity %.3f) and that bar is laid over its first'
        % (name, bpm_found, sim),
        '#   %s file: %d bytes Ogg Vorbis, %d Hz, 2 channels, %d samples (asked %d), coding error %.1f dB under the signal; the cut: a step of %.1f dB re RMS at the wrap '
        '(the loop\'s 99.9th percentile step %.1f dB), 50 ms either side of it %.1f dB apart; the half second after the loop against its first: correlation %.4f'
        % (name, size, SR, len(d), len(full), err, db(step / rms), db(float(np.percentile(body, 99.9)) / rms), jump, cc),
    ]
    for l in notes: print('BAR', l[4:])
    if where != 'day': return station_index(where, name, title, lead, n, notes)
    index = os.path.join(OUT, 'beach_party.txt')
    lines = open(index).read().splitlines()
    old = [ln.split()[2].rsplit('.', 1)[0] for ln in lines if ln.startswith('track day ')]
    out, done = [], False
    for ln in lines:
        if ln.startswith('track day '):
            if not done: out.append(line); done = True
            continue
        if any(ln.startswith('#   ' + o) for o in old + [name]): continue
        out.append(ln)
        if ln.startswith('# What each is, measured'): out += notes
    if not done: out.insert(3, line)
    if out and out[0].startswith("# The beach bar's music"):
        out[0] = ("# The beach bar's music through the day and the evening (the evening's: tools/music/make_party_music.py made every note, "
                  "nothing recorded, nothing copied; the day's: a finished song made a loop by tools/music/bar_day_track.py).")
    with open(index, 'w', newline='\n') as fp: fp.write('\n'.join(out) + '\n')
    print('BAR index:', line)

def station_index(where, name, title, lead, n, notes):
    """The service station's index (playlist.txt): `<where>`'s lines become this one loop; the notes go under
    '# What each is, measured:' (the old ones of what is no longer listed go)."""
    index = os.path.join(OUT, 'playlist.txt')
    lines = open(index).read().splitlines()
    line = '%s %s.ogg %d %d %s' % (where, name, lead, n, title)
    old = [ln.split()[1].rsplit('.', 1)[0] for ln in lines if ln.split()[:1] == [where]]
    out, done = [], False
    for ln in lines:
        if ln.split()[:1] == [where]:
            if not done: out.append(line); done = True
            continue
        if any(ln.startswith('#   ' + o + ' ') or ln.startswith('#   ' + o + ':') for o in old + [name]): continue
        out.append(ln)
        if ln.startswith('# What each is, measured'): out += notes
    if not done: out.insert(2, line)
    with open(index, 'w', newline='\n') as fp: fp.write('\n'.join(out) + '\n')
    print('BAR index:', line)

if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('song')
    ap.add_argument('--name', default='driftwood_hours')
    ap.add_argument('--title', default='Driftwood Hours')
    ap.add_argument('--bpm', type=float, nargs=2, default=(80.0, 135.0))
    ap.add_argument('--for', dest='where', default='day', choices=('day', 'jukebox', 'radio'))
    ap.add_argument('--work', default=os.path.join(tempfile.gettempdir(), 'vibe_bar_day'))
    a = ap.parse_args()
    os.makedirs(a.work, exist_ok=True)
    make(a.song, a.name, a.title, a.bpm[0], a.bpm[1], a.work, a.where)
