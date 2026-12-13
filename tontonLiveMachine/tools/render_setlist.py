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

Usage :
  python3 tools/render_setlist.py                 # toute la setlist
  python3 tools/render_setlist.py --only Jonathan DPALST_rave
  python3 tools/render_setlist.py --from Charo    # reprendre à partir d'un morceau
  python3 tools/render_setlist.py --step          # Entrée avant chaque morceau
  python3 tools/render_setlist.py --dry-run       # montre ce qui serait joué
  python3 tools/render_setlist.py --venue mono    # écoute sur la sortie 1 seule

Ctrl-C : tlm arrête le morceau en gardant ce qui est enregistré, et le
script s'arrête là (relancer avec --from pour reprendre).
"""

import argparse
import datetime
import re
import subprocess
import sys
import time
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
from mc_patterns import DATA  # noqa: E402
PART = re.compile(r"▶ (\d+)/(\d+) (.*?)(?:\s{2,}|\s*$|\s+\()")


def mmss(t: float) -> str:
    return f"{int(t // 60)}:{t % 60:04.1f}"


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
            now = time.monotonic()
            sys.stdout.write(line)
            sys.stdout.flush()
            log.write(line)
            m = PART.search(line.replace("\r", ""))
            if m:
                # L'enregistrement commence avec le morceau, donc à la 1re partie.
                if t0 is None:
                    t0 = now
                parts.append((now - t0, m.group(3).strip()))
    except KeyboardInterrupt:
        p.wait()
        raise
    if p.wait() != 0:
        raise RuntimeError(f"tlm a échoué ({p.returncode}) sur {js.name}")
    return parts


def encode(wav: Path, mp3: Path, n: int, song: str, album: str) -> None:
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", str(wav),
                    "-c:a", "libmp3lame", "-b:a", "320k",
                    "-metadata", f"title={song}", "-metadata", f"album={album}",
                    "-metadata", f"track={n}", "-metadata", "artist=MJP (rendu tlm)",
                    str(mp3)], check=True)


def main() -> None:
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
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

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
    out = ROOT / "data" / "renders" / "setlist" / stamp  # hors du bundle
    print(f"{len(numbered)} morceau(x) → {out.relative_to(ROOT)}")
    for n, s in numbered:
        print(f"  {n:02d} {s}")
    if args.dry_run:
        return
    if not tlm.exists():
        sys.exit("target/release/tlm absent : cargo build --release")

    out.mkdir(parents=True, exist_ok=True)
    album = f"Setlist {stamp.replace('_', ' ')}"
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
    print(f"\n✓ {len(done)} morceau(x) rendus dans {out.relative_to(ROOT)}")
    print("  (parties.txt : début de chaque partie, à ±0,1 s)")


if __name__ == "__main__":
    main()
