#!/usr/bin/env python3
"""Generate fren's four UI blips as 16-bit PCM mono 44.1 kHz WAVs.

Committed for reproducibility; NOT part of the CMake build. Re-run after tweaking
the SOUNDS table to re-tune the character, then rebuild fren to re-embed:

    python tools/gen_sounds.py

Writes res/snd_tick.wav, snd_launch.wav, snd_open.wav, snd_click.wav.
"""
import math, os, struct, wave

SR = 44100  # sample rate (Hz)

def render(dur_ms, peak, f0, f1, attack_ms):
    """Phase-accumulated sine gliding f0->f1 across the clip, windowed with a
    linear attack, exponential decay, and a 5 ms fade-out (no edge clicks)."""
    n = int(SR * dur_ms / 1000.0)
    tau = dur_ms / 3.0                       # exp-decay time constant (ms)
    phase = 0.0
    out = bytearray()
    for i in range(n):
        frac = i / max(1, n - 1)
        f = f0 + (f1 - f0) * frac
        phase += 2.0 * math.pi * f / SR
        t_ms = i / SR * 1000.0
        a = min(1.0, t_ms / attack_ms) if attack_ms > 0 else 1.0
        d = math.exp(-t_ms / tau)
        tail_ms = (n - i) / SR * 1000.0
        fo = min(1.0, tail_ms / 5.0)
        v = math.sin(phase) * a * d * fo * peak
        s = int(max(-1.0, min(1.0, v)) * 32767)
        out += struct.pack('<h', s)
    return bytes(out)

# name -> (filename, dur_ms, peak, f0_hz, f1_hz, attack_ms)
# Downward/flat glides read as a calm settle; upward glides read as an
# excited "ta-da" — kept flat-to-falling and lower-register throughout for
# a sleeker, less cheerful character than the original rising-pitch set.
SOUNDS = {
    'tick':   ('snd_tick.wav',    35, 0.10, 1800, 1800, 3),  # soft low tick, no glide
    'launch': ('snd_launch.wav',  90, 0.16,  480,  430, 4),  # gentle downward settle
    'open':   ('snd_open.wav',    80, 0.13,  400,  380, 8),  # near-flat, slight fall
    'click':  ('snd_click.wav',   40, 0.10, 1000, 1000, 3),  # light, low click
}

def main():
    res = os.path.normpath(os.path.join(os.path.dirname(__file__), '..', 'res'))
    for name, (fn, dur, peak, f0, f1, atk) in SOUNDS.items():
        data = render(dur, peak, f0, f1, atk)
        path = os.path.join(res, fn)
        with wave.open(path, 'wb') as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(SR)
            w.writeframes(data)
        print(f'{name:7s} -> {fn}  ({len(data)} bytes, {dur} ms)')

if __name__ == '__main__':
    main()
