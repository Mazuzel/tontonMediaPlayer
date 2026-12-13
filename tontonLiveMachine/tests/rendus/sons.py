#!/usr/bin/env python3
"""Fabrique les sons des morceaux de test (samples/ et stems/), une fois pour toutes.

Les fichiers produits sont commités : ce script sert de trace, et à les
refaire au besoin. Les refaire change les rendus de référence : il faut alors
les regénérer (voir COMMANDES.md, « Rendus de référence »).

Tout est déterministe (pas d'aléa du système) : 48 kHz, 16 bits, mono sauf
stereo.wav.
  samples/kick.wav   kick synthétique, 0,4 s : sinus de 150 à 45 Hz
  samples/pluck.wav  note pincée, 0,5 s : la 2 (110 Hz), dent de scie adoucie
  samples/stereo.wav 0,3 s, une note différente par canal : la 4 à gauche,
                     mi 5 à droite (pour voir le panoramique d'un sample stéréo)
  stems/nappe.flac  nappe de 4 s : accord do mineur qui respire (FLAC, par ffmpeg)

Usage : python3 tests/rendus/sons.py
"""

import math
import subprocess
import wave
from pathlib import Path

RATE = 48000
HERE = Path(__file__).resolve().parent


def write(path: Path, samples: list[float], channels: int = 1) -> None:
    """`samples` entrelacés si `channels` vaut 2."""
    path.parent.mkdir(parents=True, exist_ok=True)
    with wave.open(str(path), "wb") as w:
        w.setnchannels(channels)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(b"".join(
            int(max(-1.0, min(1.0, s)) * 32767).to_bytes(2, "little", signed=True) for s in samples))


def kick() -> list[float]:
    out, phase = [], 0.0
    for i in range(int(0.4 * RATE)):
        t = i / RATE
        freq = 45 + 105 * math.exp(-t / 0.035)
        phase += 2 * math.pi * freq / RATE
        out.append(0.9 * math.sin(phase) * math.exp(-t / 0.12) * min(1.0, t / 0.002))
    return out


def pluck() -> list[float]:
    # Huit partiels de dent de scie, les aigus s'éteignent plus vite.
    out = []
    for i in range(int(0.5 * RATE)):
        t = i / RATE
        s = sum(math.sin(2 * math.pi * 110 * k * t) / k * math.exp(-t * (4 + 3 * k)) for k in range(1, 9))
        out.append(0.5 * s * min(1.0, t / 0.003))
    return out


def stereo() -> list[float]:
    out = []
    for i in range(int(0.3 * RATE)):
        t = i / RATE
        env = 0.5 * math.exp(-t / 0.08) * min(1.0, t / 0.002)
        out += [env * math.sin(2 * math.pi * 440 * t), env * math.sin(2 * math.pi * 659.26 * t)]
    return out


def nappe() -> list[float]:
    # Do, mi bémol, sol (130,8 / 155,6 / 196 Hz), volume qui ondule à 0,5 Hz.
    out = []
    n = int(4 * RATE)
    for i in range(n):
        t = i / RATE
        s = sum(math.sin(2 * math.pi * f * t) for f in (130.81, 155.56, 196.0)) / 3
        env = min(1.0, t / 0.2, (n - i) / RATE / 0.2)
        out.append(0.6 * s * env * (0.7 + 0.3 * math.sin(2 * math.pi * 0.5 * t)))
    return out


def main() -> None:
    write(HERE / "samples" / "kick.wav", kick())
    write(HERE / "samples" / "pluck.wav", pluck())
    write(HERE / "samples" / "stereo.wav", stereo(), channels=2)
    tmp = HERE / "stems" / "nappe.wav"
    write(tmp, nappe())
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", str(tmp), "-c:a", "flac",
                    str(HERE / "stems" / "nappe.flac")], check=True)
    tmp.unlink()


if __name__ == "__main__":
    main()
