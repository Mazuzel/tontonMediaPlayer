#!/usr/bin/env python3
"""Rendu de la setlist par la chaîne live, morceau par morceau.

Chaque morceau de la setlist (setlist.toml du bundle) est joué en temps réel, comme sur scène :
`tlm play <morceau>.js --clock --record`, donc avec le Model:Cycles (par
les entrées audio), le profil matériel par défaut et les mêmes volumes. Rien
n'est sauté : tout est rejoué à chaque fois.

Sortie : data/renders/setlist/<date>_<heure>/
  NN_<Morceau>.mp3   à écouter / déposer sur Samply (tags : titre, album, n°)
  NN_<Morceau>.wav   seulement avec --keep-wav
  parties.txt        début de chaque partie (mm:ss) pour placer les commentaires
  rendu.log          sortie de tlm
  set.mp4            avec --video : tout le set d'un seul tenant, l'image de
                     Stage Mapper et le son

Usage :
  python3 tools/render_setlist.py                 # toute la setlist
  python3 tools/render_setlist.py --only Jonathan DPALST_rave
  python3 tools/render_setlist.py --from Charo    # reprendre à partir d'un morceau
  python3 tools/render_setlist.py --step          # Entrée avant chaque morceau
  python3 tools/render_setlist.py --dry-run       # montre ce qui serait joué
  python3 tools/render_setlist.py --venue mono    # écoute sur la sortie 1 seule
  python3 tools/render_setlist.py --video         # et un set.mp4 léger, à partager
  python3 tools/render_setlist.py --video --hq --out /run/media/…/DATA/rendus

--video : le set est joué d'un trait par `tlm live` en mode auto, avec ses vraies
transitions ; les MP3 y sont découpés. Fermer Stage Mapper avant, le script lance le sien, plein cadre (sans
le mapping du projecteur, qui n'est pas modifié) dans une fenêtre de 1600x900.
On peut la couvrir, mais ni la redimensionner, ni la fermer, ni la réduire.

Ctrl-C : tlm arrête le morceau en gardant ce qui est enregistré, et le
script s'arrête là (relancer avec --from pour reprendre).
"""

import argparse
import datetime
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import tomllib
from pathlib import Path
from typing import NamedTuple

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from mc_patterns import DATA  # noqa: E402
PART = re.compile(r"▶ (\d+)/(\d+) (.*?)(?:\s{2,}|\s*$|\s+\()")
START = re.compile(r"Départ du morceau : ([\d.]+)")

# --video : la fenêtre de Stage Mapper, prise à 48 i/s (il en dessine 24 : on
# n'en perd aucune), encodée par le GPU.
STAGE_MAPPER = ROOT.parent / "tontonStageMapper" / "tools" / "run.sh"
WINDOW = "Tonton Stage Mapper - Video Output"
W, H = 1600, 900            # la fenêtre
LQ = (600, 338, 1e6)        # largeur, hauteur, bits/s de l'image : à partager
HQ = (W, H, 6e6)            # --hq
# Aucun retard à corriger : l'avance de tlm sur Stage Mapper (`lead_ms`, 80 ms)
# compense le temps de dessiner (image à +2 ms du son, mesuré le 2026-12-17).


def mmss(t: float) -> str:
    return f"{int(t // 60)}:{t % 60:04.1f}"


def windows() -> list[str]:
    """Les fenêtres de sortie de Stage Mapper ouvertes (numéros X11)."""
    root = subprocess.run(["xprop", "-root", "_NET_CLIENT_LIST"], capture_output=True, text=True).stdout
    return [w for w in re.findall(r"0x[0-9a-f]+", root)
            if WINDOW in subprocess.run(["xprop", "-id", w, "WM_NAME"], capture_output=True, text=True).stdout]


class Part(NamedTuple):
    """Le début d'une partie (`tlm live --record`)."""
    unix: float
    at: float      # secondes dans le WAV
    song: str
    name: str


class Video:
    """Stage Mapper, plein cadre, et la prise de son image du début à la fin du set."""

    def __init__(self, data: Path, songs: list[str], out: Path, quality: tuple[int, int, float]):
        width, height, bitrate = quality
        self.out, self.raw, self.log = out, out / "image.mkv", out / "video.log"
        # Un bundle de liens vers le vrai, sauf le mapping, la taille de la fenêtre et
        # la setlist (--only, --from).
        self.bundle = tempfile.TemporaryDirectory(prefix="tlm_video_")
        root = Path(self.bundle.name)
        (root / ".tonton-bundle").touch()
        (root / "data").mkdir()
        for f in data.iterdir():
            if f.name not in ("mapping_mono.xml", "stage_mapper.xml", "setlist.toml"):
                (root / "data" / f.name).symlink_to(f.resolve())
        (root / "data" / "setlist.toml").write_text(f"songs = {json.dumps(songs)}\n")
        corners = ((0, 0), (1920, 0), (1920, 1080), (0, 1080))
        (root / "data" / "mapping_mono.xml").write_text("<surfaces><surface><vertices>" + "".join(
            f"<vertex><x>{x}</x><y>{y}</y></vertex>" for x, y in corners) + "</vertices></surface></surfaces>")
        settings = (data / "stage_mapper.xml").read_text()
        for tag, v in (("window_pos_w", W), ("window_pos_h", H)):
            settings = re.sub(rf"<{tag}>\d+</{tag}>", f"<{tag}>{v}</{tag}>", settings)
        (root / "data" / "stage_mapper.xml").write_text(settings)

        # Chacun dans sa session : le Ctrl-C du terminal ne va qu'à tlm et au script.
        self.processes = []
        try:
            with open(self.log, "w") as log:
                def start(cmd, **kw):
                    self.processes.append(subprocess.Popen(cmd, stdout=log, stderr=log, stdin=subprocess.DEVNULL,
                                                           start_new_session=True, **kw))
                start([str(STAGE_MAPPER), "--display_only"], env={**os.environ, "TONTON_BUNDLE": str(root)})
                if shutil.which("gnome-session-inhibit"):   # pas de mise en veille pendant le set
                    start(["gnome-session-inhibit", "--inhibit", "idle:suspend", "--inhibit-only"])
                window = self.wait(lambda: next(iter(windows()), None), "la fenêtre de Stage Mapper")
                time.sleep(3)   # placée, et les premiers médias chargés
                start(["ffmpeg", "-hide_banner", "-nostats", "-y", "-vaapi_device", "/dev/dri/renderD128",
                       "-f", "x11grab", "-framerate", "48", "-draw_mouse", "0", "-window_id", window,
                       "-i", os.environ.get("DISPLAY", ":0"),
                       "-vf", f"hwupload,scale_vaapi=w={width}:h={height}:format=nv12", "-c:v", "h264_vaapi", "-rc_mode", "VBR",
                       "-b:v", f"{bitrate:.0f}", "-maxrate", f"{1.5 * bitrate:.0f}", str(self.raw)])
            self.ffmpeg = self.processes[-1]
            self.began = float(self.wait(
                lambda: re.search(r"Video: rawvideo.* start ([\d.]+)", self.log.read_text(errors="replace")),
                "la prise d'image").group(1))
        except BaseException:
            self.stop()
            raise

    def wait(self, ready, what: str):
        limit = time.monotonic() + 30
        while time.monotonic() < limit:
            if (found := ready()):
                return found
            time.sleep(0.1)
        raise RuntimeError(f"{what} n'arrive pas (voir {self.log})")

    def stop(self) -> None:
        signal.signal(signal.SIGINT, signal.SIG_IGN)   # un second Ctrl-C laisserait tout ouvert
        for p in reversed(self.processes):   # ffmpeg d'abord : il termine son fichier
            if p.poll() is None:
                os.killpg(p.pid, signal.SIGINT if p.args[0] == "ffmpeg" else signal.SIGTERM)
                try:
                    p.wait(20)
                except subprocess.TimeoutExpired:
                    os.killpg(p.pid, signal.SIGKILL)
        self.bundle.cleanup()

    def mux(self, wav: Path, parts: list[Part]) -> Path:
        """L'image et le son dans un seul fichier."""
        final = self.out / "set.mp4"
        # La carte son et l'ordinateur ne comptent pas tout à fait pareil : sur une
        # heure, l'écart s'entendrait. L'image suit l'horloge du son.
        first, last = parts[0], parts[-1]
        scale = (last.at - first.at) / (last.unix - first.unix) if last.at > first.at + 60 else 1.0
        delay = (first.unix - self.began) * scale - first.at
        worst = max(abs((p.unix - first.unix) * scale - (p.at - first.at)) for p in parts)
        print(f"  horloges : {1e6 * (scale - 1):+.0f} ppm, écart image/son au plus {1000 * worst:.0f} ms")
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-itsscale", f"{scale:.9f}", "-i", str(self.raw), "-i", str(wav),
                        "-map", "0:v", "-map", "1:a", "-c:v", "copy", "-af", f"adelay={1000 * delay:.1f}:all=1",
                        "-c:a", "aac", "-b:a", "320k", "-movflags", "+faststart", str(final)], check=True)
        self.raw.unlink()
        return final


def film(tlm: Path, data: Path, numbered: list[tuple[int, str]], out: Path, args, album: str) -> None:
    """--video : tout le set joué d'un trait par `tlm live --record`, filmé."""
    if windows():
        out.rmdir()
        sys.exit("Stage Mapper est ouvert : le fermer, --video lance le sien")
    quality = HQ if args.hq else LQ
    # 4 min par morceau : l'image en double le temps de l'assemblage, le WAV, les MP3.
    need = len(numbered) * 240 * (2 * quality[2] / 8 + 288e3 + 80e3)
    free = shutil.disk_usage(out).free
    if free < need:
        out.rmdir()
        sys.exit(f"{free / 1e9:.1f} Go libres dans {args.out}, il en faut environ {need / 1e9:.1f} : "
                 "--out vers un autre disque")

    wav = out / "set.wav"
    video = Video(data.resolve(), [s for _, s in numbered], out, quality)
    try:
        cmd = [str(tlm), "live", "--clock", "--record", str(wav), "--data", str(Path(video.bundle.name) / "data")]
        cmd += ["--hardware", args.hardware] if args.hardware else []
        cmd += ["--venue", args.venue] if args.venue else []
        subprocess.run(cmd, cwd=ROOT, check=True)   # son écran, dans ce terminal
    finally:
        filmed = video.ffmpeg.poll() is None
        video.stop()
    if not filmed:
        print(f"⚠ la prise de l'image s'est arrêtée en route (voir {video.log})")

    tsv = wav.with_suffix(".tsv")
    parts = [Part(float(u), float(at), song, name)
             for u, at, song, name in (line.split("\t") for line in tsv.read_text().splitlines())]
    if not parts:
        sys.exit(f"rien n'a joué (voir {video.log})")
    starts = [p for i, p in enumerate(parts) if i == 0 or p.song != parts[i - 1].song]
    print("\nAssemblage…")
    for p, after in zip(starts, [*starts[1:], None]):
        n = next(n for n, s in numbered if s == p.song)
        encode(wav, out / f"{n:02d}_{p.song}.mp3", n, p.song, album, p.at, after and after.at)
    final = video.mux(wav, parts)
    lead = (parts[0].unix - video.began)   # parties.txt donne aussi le temps dans set.mp4
    with open(out / "parties.txt", "w") as f:
        for start in starts:
            f.write(f"{start.song}   (set.mp4 à {mmss(start.at - parts[0].at + lead)})\n")
            f.writelines(f"  {mmss(p.at - start.at)}  {p.name}\n" for p in parts if p.song == start.song)
            f.write("\n")
    tsv.unlink()
    if not args.keep_wav:
        wav.unlink()
    print(f"✓ {final}")
    print(f"✓ {len(starts)} morceau(x) sur {len(numbered)}")


def play(tlm: Path, js: Path, wav: Path, args, log) -> list[tuple[float, str]]:
    """Joue un morceau et l'enregistre ; renvoie les débuts de partie."""
    cmd = [str(tlm), "play", str(js), "--clock", "--record", str(wav),
           "--tail", str(args.tail), "--data", str(args.data)]
    if args.hardware:
        cmd += ["--hardware", args.hardware]
    if args.venue:
        cmd += ["--venue", args.venue]
    log.write(f"\n$ {' '.join(cmd)}\n")
    parts, t0 = [], None
    p = subprocess.Popen(cmd, cwd=ROOT, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         text=True, bufsize=1)
    try:
        for line in p.stdout:
            now = time.time()
            sys.stdout.write(line)
            sys.stdout.flush()
            log.write(line)
            if m := START.search(line):
                t0 = float(m.group(1))
            m = PART.search(line.replace("\r", ""))
            if m:
                # La 1re partie s'affiche un peu avant le départ.
                parts.append((max(0.0, now - (t0 or now)), m.group(3).strip()))
    except KeyboardInterrupt:
        p.wait()
        raise
    if p.wait() != 0:
        raise RuntimeError(f"tlm a échoué ({p.returncode}) sur {js.name}")
    return parts


def encode(wav: Path, mp3: Path, n: int, song: str, album: str, start: float = 0, end: float | None = None) -> None:
    cut = ["-ss", f"{start:.4f}"] + (["-to", f"{end:.4f}"] if end else [])
    subprocess.run(["ffmpeg", "-v", "error", "-y", *cut, "-i", str(wav),
                    "-c:a", "libmp3lame", "-b:a", "320k",
                    "-metadata", f"title={song}", "-metadata", f"album={album}",
                    "-metadata", f"track={n}", "-metadata", "artist=MJP (rendu tlm)",
                    str(mp3)], check=True)


def main() -> None:
    # Terminal fermé : s'arrêter en rangeant (Stage Mapper, ffmpeg).
    for sig in (signal.SIGTERM, signal.SIGHUP):
        signal.signal(sig, lambda *_: sys.exit(1))
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--data", default=DATA, type=Path)
    ap.add_argument("--only", nargs="+", metavar="MORCEAU", help="seulement ces morceaux")
    ap.add_argument("--from", dest="start", metavar="MORCEAU", help="commencer à ce morceau")
    ap.add_argument("--step", action="store_true", help="attendre Entrée avant chaque morceau")
    ap.add_argument("--pause", type=float, default=3, help="secondes entre deux morceaux (défaut 3)")
    ap.add_argument("--tail", type=float, default=2, help="secondes après la fin (réverb, défaut 2)")
    ap.add_argument("--hardware", help="profil matériel (défaut : celui de tlm)")
    ap.add_argument("--venue", help="profil de salle, pour l'écoute pendant le rendu "
                    "(le WAV est le même : la somme des bus)")
    ap.add_argument("--keep-wav", action="store_true", help="garder les WAV 24 bits")
    ap.add_argument("--video", action="store_true", help="filmer Stage Mapper : un seul set.mp4 (600x338), image et son")
    ap.add_argument("--hq", action="store_true", help="avec --video : en 1600x900")
    ap.add_argument("--out", type=Path, default=ROOT / "data" / "renders" / "setlist",
                    help="dossier des rendus (défaut data/renders/setlist)")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()
    if args.hq and not args.video:
        ap.error("--hq va avec --video")
    if args.video and args.step:
        ap.error("--video joue le set d'un trait : sans --step")

    data = args.data if args.data.is_absolute() else ROOT / args.data
    songs = tomllib.loads((data / "setlist.toml").read_text())["songs"]
    numbered = list(enumerate(songs, 1))           # numéro = place dans la setlist
    if args.only:
        unknown = set(args.only) - set(songs)
        if unknown:
            sys.exit(f"pas dans la setlist : {', '.join(sorted(unknown))}")
        numbered = [(n, s) for n, s in numbered if s in args.only]
    if args.start:
        names = [s for _, s in numbered]
        if args.start not in names:
            sys.exit(f"--from {args.start} : pas dans la liste à rendre")
        numbered = numbered[names.index(args.start):]
    missing = [s for _, s in numbered if not (data / "songs" / s / f"{s}.js").exists()]
    if missing:
        sys.exit(f"pas de songs/<morceau>/<morceau>.js pour : {', '.join(missing)}")

    tlm = ROOT / "target" / "release" / "tlm"
    stamp = datetime.datetime.now().strftime("%Y-%m-%d_%Hh%M")
    out = args.out.resolve() / stamp
    print(f"{len(numbered)} morceau(x) → {out}")
    for n, s in numbered:
        print(f"  {n:02d} {s}")
    if args.dry_run:
        return
    if not tlm.exists():
        sys.exit("target/release/tlm absent : cargo build --release")

    out.mkdir(parents=True, exist_ok=True)
    album = f"Setlist {stamp.replace('_', ' ')}"
    if args.video:
        film(tlm, data, numbered, out, args, album)
        return
    done = []
    with open(out / "rendu.log", "a") as log, open(out / "parties.txt", "a") as parts_file:
        try:
            for i, (n, song) in enumerate(numbered):
                if args.step:
                    input(f"\n── {n:02d} {song} : Entrée pour jouer (Ctrl-C pour arrêter) ")
                elif i:
                    time.sleep(args.pause)
                print(f"\n══ {n:02d} {song} ══")
                base = out / f"{n:02d}_{song}"
                wav = base.with_suffix(".wav")
                parts = play(tlm, data / "songs" / song / f"{song}.js", wav, args, log)
                encode(wav, base.with_suffix(".mp3"), n, song, album)
                if not args.keep_wav:
                    wav.unlink()
                parts_file.write(f"{n:02d} {song}\n")
                parts_file.writelines(f"  {mmss(t)}  {name}\n" for t, name in parts)
                parts_file.write("\n")
                parts_file.flush()
                done.append(song)
        except KeyboardInterrupt:
            print(f"\n✗ arrêté pendant « {song} » : son enregistrement est incomplet."
                  f"\n  Reprendre : python3 tools/render_setlist.py --from {song}")
    print(f"\n✓ {len(done)} morceau(x) rendus dans {out}")
    print("  (parties.txt : début de chaque partie, à ±0,1 s)")


if __name__ == "__main__":
    main()
