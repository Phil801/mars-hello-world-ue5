#!/usr/bin/env python3
"""Generate original, copyright-free weapon sound effects for Mars Hello World.

All audio is synthesized with numpy (no samples, no downloads). Output is
44.1 kHz, 16-bit mono PCM WAV, peak-normalised to -1 dBFS, with short fades so
nothing clicks.

  SFX_XBot_Laser_NN.wav       - classic descending "pew": exponential pitch sweep
                                (2.6 kHz -> ~280 Hz) of a sine + soft-clipped square
                                + 2nd harmonic, light ring-mod shimmer and a short
                                metallic ring from a tuned feedback comb.
  SFX_Venusian_Pop_NN.wav     - low pop: sine thump whose pitch drops ~170 -> 60 Hz in
                                a few ms, fast decay, soft low-passed click on top and
                                a little tanh warmth.
  SFX_Martian_Shloop_NN.wav   - wet "shloop" out of a tube: buzzy saw + noise glides up
                                then down through a swept resonant band-pass (the
                                mouth) and a feedback comb (the tube), with slurpy
                                rising bubble blips and a cork-pop at the exit.
  SFX_Venusian_Thunder_NN.wav - sonic-pulse thunderclap: instant broadband snap plus a
                                burst of high crackles (the bolt), then rolling brown-noise
                                rumble through a closing low-pass, a falling sub thump and
                                one distant echo.
  SFX_Astronaut_Rifle_NN.wav  - .30 cal rifle: supersonic N-wave crack + bright noise
                                transient, low-passed muzzle blast, short boomy body
                                (70 -> 42 Hz), then two dull slap-back echoes and a
                                diffuse decaying tail.

Each sound gets --variations takes (different seeds and small parameter jitter);
the Sound Cues pick between them at random.

Usage:
  python3 Tools/sfx/generate_sfx.py --out RawAudio/SFX --seed 801 --variations 2
"""
from __future__ import annotations

import argparse
import os
import wave

import numpy as np

SR = 44100


# --- primitives ----------------------------------------------------------------

def tvec(seconds):
    return np.arange(int(seconds * SR), dtype=np.float64) / SR


def env(t, attack, decay):
    a = np.clip(t / max(attack, 1e-5), 0.0, 1.0)
    return a * np.exp(-t / max(decay, 1e-5))


def phase_from_freq(freq):
    return 2.0 * np.pi * np.cumsum(freq) / SR


def onepole_lp(x, cutoff):
    """One-pole low-pass; cutoff may be a scalar or per-sample array (Hz)."""
    c = np.broadcast_to(np.asarray(cutoff, dtype=np.float64), x.shape)
    a = 1.0 - np.exp(-2.0 * np.pi * c / SR)
    y = np.empty_like(x)
    s = 0.0
    for i in range(len(x)):
        s += a[i] * (x[i] - s)
        y[i] = s
    return y


def onepole_hp(x, cutoff):
    return x - onepole_lp(x, cutoff)


def svf_bandpass(x, freq, q):
    """Chamberlin state-variable band-pass with a per-sample centre frequency."""
    f = np.broadcast_to(np.asarray(freq, dtype=np.float64), x.shape)
    damp = 1.0 / q
    low = band = 0.0
    y = np.empty_like(x)
    for i in range(len(x)):
        g = 2.0 * np.sin(np.pi * min(f[i], SR / 6.0) / SR)
        high = x[i] - low - damp * band
        band += g * high
        low += g * band
        y[i] = band
    return y


def feedback_comb(x, delay_s, feedback, damping=0.3):
    """Feedback comb with a damped loop: a cheap tube / metal resonance."""
    d = max(1, int(delay_s * SR))
    y = np.zeros(len(x) + d)
    lp = 0.0
    for i in range(len(x)):
        back = y[i] if i >= 0 else 0.0
        lp = (1.0 - damping) * back + damping * lp
        y[i + d] = x[i] + feedback * lp
    return y[d:] * 0.5 + x * 0.5


def delay(x, seconds, gain):
    d = int(seconds * SR)
    y = np.zeros_like(x)
    if d < len(x):
        y[d:] = x[:-d] * gain if d > 0 else x * gain
    return y


def fade(x, fade_in=0.0015, fade_out=0.012):
    n_in = max(1, int(fade_in * SR))
    n_out = max(1, int(fade_out * SR))
    x = x.copy()
    x[:n_in] *= np.linspace(0.0, 1.0, n_in)
    x[-n_out:] *= np.linspace(1.0, 0.0, n_out) ** 2
    return x


def finish(x, peak_db=-1.0, fade_in=0.0015):
    x = x - np.mean(x)                  # no DC offset
    x = fade(x, fade_in=fade_in)
    peak = np.max(np.abs(x)) or 1.0
    return x * (10 ** (peak_db / 20.0) / peak)


def write_wav(path, x):
    pcm = np.clip(np.round(x * 32767.0), -32768, 32767).astype("<i2")
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes(pcm.tobytes())


# --- sounds --------------------------------------------------------------------

def xbot_laser(rng):
    dur = 0.30 + rng.uniform(-0.03, 0.04)
    t = tvec(dur)
    f0 = 2600.0 * rng.uniform(0.9, 1.12)
    f1 = 280.0 * rng.uniform(0.85, 1.15)
    sweep = 0.17 * rng.uniform(0.85, 1.2)
    freq = f1 + (f0 - f1) * np.exp(-t / (sweep / 3.0))
    ph = phase_from_freq(freq)
    tone = (np.sin(ph)
            + 0.35 * np.tanh(3.0 * np.sin(ph))          # buzzy square-ish edge
            + 0.22 * np.sin(2.0 * ph + 0.3)
            + 0.08 * np.sin(3.0 * ph))
    tone *= 1.0 + 0.25 * np.sin(2 * np.pi * rng.uniform(55, 90) * t)   # shimmer
    tone *= env(t, 0.002, 0.085 * rng.uniform(0.9, 1.25))
    ring = feedback_comb(tone, 1.0 / rng.uniform(1800, 2600), 0.55, damping=0.2)
    zap = onepole_hp(rng.standard_normal(len(t)), 3000.0) * env(t, 0.0005, 0.006) * 0.25
    return finish(ring + zap)


def venusian_pop(rng):
    dur = 0.36 + rng.uniform(-0.03, 0.04)
    t = tvec(dur)
    fstart = 170.0 * rng.uniform(0.85, 1.15)
    fend = 60.0 * rng.uniform(0.9, 1.15)
    freq = fend + (fstart - fend) * np.exp(-t / 0.018)
    ph = phase_from_freq(freq)
    body = (np.sin(ph) + 0.18 * np.sin(2.0 * ph)) * env(t, 0.0015, 0.07 * rng.uniform(0.85, 1.2))
    click = onepole_lp(rng.standard_normal(len(t)), 2500.0) * env(t, 0.0003, 0.004) * 0.9
    bubble = np.sin(phase_from_freq(320.0 * rng.uniform(0.9, 1.1) * (1.0 + 0.6 * t))) \
        * env(np.maximum(t - 0.012, 0.0), 0.002, 0.03) * (t > 0.012) * 0.12
    x = np.tanh(1.6 * (body + click + bubble))
    return finish(onepole_lp(x, 3500.0))


def martian_shloop(rng):
    dur = 0.55 + rng.uniform(-0.04, 0.06)
    t = tvec(dur)
    up = 0.18 * rng.uniform(0.85, 1.15)              # glide up, then sag back down
    lo, hi, end = 110.0, 430.0 * rng.uniform(0.9, 1.12), 170.0
    rise = lo + (hi - lo) * np.clip(t / up, 0, 1) ** 0.7
    fall = hi + (end - hi) * (1.0 - np.exp(-np.maximum(t - up, 0) / 0.09))
    f = np.where(t < up, rise, fall) * (1.0 + 0.03 * np.sin(2 * np.pi * 9.0 * t))
    ph = phase_from_freq(f)
    saw = 2.0 * ((ph / (2 * np.pi)) % 1.0) - 1.0
    src = 0.7 * saw + 0.25 * rng.standard_normal(len(t))
    mouth = svf_bandpass(src, f * 2.6, q=6.0)          # wet, vowel-like resonance
    tube = feedback_comb(mouth, 1.0 / rng.uniform(230, 290), 0.72, damping=0.35)
    amp = env(t, 0.03, 0.16) * (0.6 + 0.4 * np.clip(t / up, 0, 1))
    x = tube * amp
    # slurpy bubbles: short rising blips scattered through the glide
    for _ in range(int(rng.integers(4, 7))):
        st = rng.uniform(0.01, up + 0.12)
        bt = np.maximum(t - st, 0.0)
        bf = rng.uniform(500, 900) * (1.0 + 4.0 * bt)
        x += np.sin(phase_from_freq(bf)) * env(bt, 0.001, 0.012) * (t >= st) * rng.uniform(0.15, 0.3)
    # cork pop as it leaves the tube
    pt = np.maximum(t - up * rng.uniform(0.95, 1.1), 0.0)
    x += np.sin(phase_from_freq(240.0 * np.exp(-pt / 0.02) + 90.0)) * env(pt, 0.001, 0.035) * (pt > 0) * 0.6
    x = np.tanh(1.3 * x / (np.max(np.abs(x)) or 1.0))
    return finish(onepole_lp(x, 5000.0))


def astronaut_rifle(rng):
    dur = 1.15 + rng.uniform(-0.05, 0.1)
    t = tvec(dur)
    n = len(t)
    x = np.zeros(n)
    # supersonic crack: a ~0.6 ms N-wave plus a bright noise spit
    nw = int(0.0006 * SR * rng.uniform(0.85, 1.2))
    x[:nw] += np.linspace(1.0, -1.0, nw) * 1.4
    x += onepole_hp(rng.standard_normal(n), 2500.0) * env(t, 0.0002, 0.003) * 1.1
    # muzzle blast ~1.5 ms later: low-passed noise burst
    bt = np.maximum(t - 0.0015, 0.0)
    blast = onepole_lp(rng.standard_normal(n), 1600.0 * rng.uniform(0.85, 1.2)) * env(bt, 0.0008, 0.035) * (t > 0.0015)
    x += blast * 2.2
    # boomy body
    freq = 42.0 + 30.0 * np.exp(-t / 0.05)
    x += np.sin(phase_from_freq(freq)) * env(t, 0.002, 0.12 * rng.uniform(0.85, 1.2)) * 0.9
    x = np.tanh(1.8 * x)
    # diffuse tail + two dull slap-back echoes off the terrain
    tail = onepole_lp(rng.standard_normal(n), 900.0) * env(np.maximum(t - 0.02, 0), 0.02, 0.28) * 0.18
    dry = x + tail
    wet = (onepole_lp(delay(dry, rng.uniform(0.17, 0.22), 0.32), 1800.0)
           + onepole_lp(delay(dry, rng.uniform(0.31, 0.38), 0.18), 1200.0))
    # 1 ms of pre-roll so the crack's leading edge survives the anti-click fade-in
    return finish(np.concatenate([np.zeros(int(0.001 * SR)), dry + wet]), fade_in=0.0004)


def venusian_thunder(rng):
    dur = 2.2 + rng.uniform(-0.1, 0.25)
    t = tvec(dur)
    n = len(t)
    # the hard clap: a near-instant broadband snap, then a dense burst of crackles (the branching bolt)
    snap = onepole_hp(rng.standard_normal(n), 1200.0) * env(t, 0.0003, 0.018) * 1.6
    crackle = np.zeros(n)
    for _ in range(int(rng.integers(10, 16))):
        st = rng.uniform(0.0, 0.16)
        ct = np.maximum(t - st, 0.0)
        crackle += onepole_hp(rng.standard_normal(n), 2000.0) * env(ct, 0.0002, rng.uniform(0.004, 0.012)) \
            * (t >= st) * rng.uniform(0.4, 1.0)
    # the boom: brown-ish noise through a low-pass that closes from ~600 Hz down to ~110 Hz
    brown = np.cumsum(rng.standard_normal(n))
    brown = onepole_hp(brown / (np.max(np.abs(brown)) or 1.0), 25.0)
    cutoff = 110.0 + 500.0 * np.exp(-t / 0.25)
    rumble = onepole_lp(onepole_lp(brown, cutoff), cutoff)
    roll = 1.0 + 0.45 * np.sin(2 * np.pi * rng.uniform(2.5, 4.0) * t + rng.uniform(0, 6.28))  # rolling swells
    rumble *= env(t, 0.01, 0.7 * rng.uniform(0.85, 1.2)) * roll
    rumble /= (np.max(np.abs(rumble)) or 1.0)
    sub = np.sin(phase_from_freq(38.0 + 25.0 * np.exp(-t / 0.08))) * env(t, 0.003, 0.35) * 0.6
    x = np.tanh(1.5 * (snap + crackle * 0.5) + 1.2 * rumble + sub)
    # one far-off echo of the clap off the terrain
    x += onepole_lp(delay(x, rng.uniform(0.28, 0.4), 0.25), 900.0)
    return finish(np.concatenate([np.zeros(int(0.001 * SR)), x]), fade_in=0.0004)


def astronaut_rifle_butt(rng):
    # rifle-butt strike: a short cloth/air whoosh as the stock swings, then a dull padded thud with a gear clack
    dur = 0.42 + rng.uniform(-0.03, 0.04)
    t = tvec(dur)
    n = len(t)
    hit = 0.11 + rng.uniform(-0.01, 0.015)
    sweep = 500.0 + 1400.0 * np.clip(t / hit, 0.0, 1.0)
    whoosh = svf_bandpass(rng.standard_normal(n), sweep, 1.2)
    whoosh *= np.clip(t / hit, 0.0, 1.0) ** 2 * (t < hit + 0.01) * 0.35
    ht = np.maximum(t - hit, 0.0)
    on = (t >= hit).astype(float)
    body = np.sin(phase_from_freq(95.0 * rng.uniform(0.9, 1.1) * (0.6 + 0.4 * np.exp(-ht / 0.03)))) * env(ht, 0.0008, 0.09) * on
    thock = svf_bandpass(rng.standard_normal(n), 320.0 * rng.uniform(0.85, 1.15), 3.0) * env(ht, 0.0005, 0.04) * on * 1.4
    clack = onepole_hp(rng.standard_normal(n), 2500.0) * env(ht, 0.0002, 0.006) * on * 0.5
    rattle = feedback_comb(clack * 0.6, rng.uniform(0.0025, 0.004), 0.55)
    x = np.tanh(1.8 * body + thock + clack + rattle * 0.5) + whoosh
    return finish(x, fade_in=0.004)


def martian_fireball(rng):
    # fireball: a hard compressed pop, a roaring low-passed noise body that opens then closes, crackling embers,
    # and a sub thump; tails off in about a second and a half
    dur = 1.5 + rng.uniform(-0.1, 0.2)
    t = tvec(dur)
    n = len(t)
    pop = onepole_hp(rng.standard_normal(n), 600.0) * env(t, 0.0004, 0.03) * 1.4
    cutoff = 180.0 + 2600.0 * np.exp(-t / 0.12) + 500.0 * np.exp(-t / 0.5)
    roar = onepole_lp(onepole_lp(rng.standard_normal(n), cutoff), cutoff)
    roar *= env(t, 0.006, 0.45 * rng.uniform(0.85, 1.2))
    roar /= (np.max(np.abs(roar)) or 1.0)
    embers = np.zeros(n)
    for _ in range(int(rng.integers(18, 28))):
        st = rng.uniform(0.03, 0.9)
        ct = np.maximum(t - st, 0.0)
        embers += onepole_hp(rng.standard_normal(n), 3000.0) * env(ct, 0.0002, rng.uniform(0.002, 0.006)) \
            * (t >= st) * rng.uniform(0.2, 0.6) * np.exp(-st / 0.5)
    sub = np.sin(phase_from_freq(55.0 + 70.0 * np.exp(-t / 0.05))) * env(t, 0.002, 0.25) * 0.9
    x = np.tanh(1.6 * pop + 1.4 * roar + sub + embers * 0.6)
    x += onepole_lp(delay(x, rng.uniform(0.18, 0.26), 0.2), 1200.0)
    return finish(x, fade_in=0.0004)


SOUNDS = {
    "SFX_XBot_Laser": xbot_laser,
    "SFX_Venusian_Pop": venusian_pop,
    "SFX_Martian_Shloop": martian_shloop,
    "SFX_Astronaut_Rifle": astronaut_rifle,
    "SFX_Venusian_Thunder": venusian_thunder,
    "SFX_Astronaut_RifleButt": astronaut_rifle_butt,
    "SFX_Martian_Fireball": martian_fireball,
}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", default="RawAudio/SFX")
    ap.add_argument("--seed", type=int, default=801)
    ap.add_argument("--variations", type=int, default=2)
    ap.add_argument("--only", help="generate just one base name, e.g. SFX_XBot_Laser")
    args = ap.parse_args()
    os.makedirs(args.out, exist_ok=True)
    for idx, (name, fn) in enumerate(SOUNDS.items()):
        if args.only and args.only != name:
            continue
        for v in range(args.variations):
            rng = np.random.default_rng(args.seed * 1000 + idx * 100 + v)
            path = os.path.join(args.out, f"{name}_{v + 1:02d}.wav")
            write_wav(path, fn(rng))
            print(path)


if __name__ == "__main__":
    main()
