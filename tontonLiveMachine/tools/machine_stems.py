#!/usr/bin/env python3
"""Stems d'une machine (Digitakt ou Model:Cycles), piste par piste.

Part d'un fichier Strudel par morceau : celui du set (songs/<Morceau>/<Morceau>.js du bundle)
ou un autre qui choisit les patterns de la machine, et écrit
data/<machine>-stems/STEMS.md : les commandes à lancer une par une. Pour
chaque piste, muter les autres sur la machine, puis enregistrer avec
`tlm play <Morceau>.js --clock --machines-only --record` (profil matériel
<machine>-stems, qui n'a que cette machine) : tlm joue la structure du
morceau et n'envoie que le MIDI (program changes, clock, notes du Cycles),
sans aucun son à lui ni stems. Puis convertir au format des stems
(songs/<Morceau>/audio/, FLAC 48 kHz mono 24 bits).

Pistes à enregistrer :
- Digitakt : celles qui ont des trigs dans les patterns du morceau, hors
  pistes au volume 0 (mutées), lues dans le backup du projet (.dtprj, via
  tools/dtprj/dtprj_dump.py) ;
- Model:Cycles : les 6 (il peut jouer ses propres trigs en plus des notes
  de tlm) ; une prise muette se jette (crête affichée à la fin).

Le Digitakt ne joue plus dans le set : ses parties n'y choisissent plus de
pattern. Il faut alors un .js qui les choisit (`{ Digitakt: 'A01' }`), par
exemple une copie de celui du set, ou ceux déjà dans data/digitakt-stems/.

    python3 tools/machine_stems.py mc Charo                      # songs/Charo/Charo.js
    python3 tools/machine_stems.py digitakt data/digitakt-stems/Charo.js
"""

import argparse
import re
import sys
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))
sys.path.insert(0, str(TOOLS / "dtprj"))
import dtprj_dump  # noqa: E402
from mc_patterns import DATA, strip_comments  # noqa: E402

ROLES = ["Kick", "Snare", "Bass", "HiHat", "Cymb", "Perc", "Lead", "Pad"]

# Par machine : nom dans les profils et les programs, nombre de pistes,
# consignes.
MACHINES = {
    "digitakt": {
        "name": "Digitakt", "label": "le Digitakt", "tracks": 8,
        "other": "le Model:Cycles ne reçoit rien ; comme il passe par l'entrée du Digitakt, "
                 "vérifier qu'il est **arrêté** et muet (ou débranché de l'entrée du Digitakt).",
        "setup": "Digitakt : volume et MASTER comme en live (repères de `data/hardware/default.toml`), "
                 "le projet du set chargé.",
        "mute": "mute global : [FUNC] + [TRIG] de la piste, les mutes tiennent d'un pattern à l'autre",
    },
    "mc": {
        "name": "MC", "label": "le Model:Cycles", "tracks": 6,
        "other": "le Digitakt ne reçoit rien et n'est pas dans la chaîne : le son est pris "
                 "directement sur l'USB du Cycles (son entrée audio USB, pas la Scarlett).",
        # Entrées du profil : l'audio USB du Cycles, sans passer par le Digitakt.
        "inputs": 'machines_l = { port = "Model Cycles.*:capture_FL" }\n'
                  'machines_r = { port = "Model Cycles.*:capture_FR" }\n',
        "setup": "Model:Cycles : le projet du set chargé. Vérifier le niveau sur "
                 "la première prise (crête affichée à la fin), le Cycles ne devant pas saturer son USB.",
        "mute": "mutes du Cycles ; vérifier qu'ils tiennent d'un pattern à l'autre",
    },
}

PROFILE = '''\
# Profil matériel pour enregistrer les pistes {of} (tools/machine_stems.py).
# Comme default.toml, mais seule cette machine est pilotée : les autres ne
# reçoivent ni program change, ni clock, ni Start. Écrit par l'outil s'il
# manque ; à retoucher à la main si les ports changent (repris de default.toml).

name = "{profile}"

[audio]
client_name = "tontonLiveMachine"

[audio.outputs]
{outputs}
[audio.inputs]
{inputs}
[sources]
"strudel" = {{ internal = "strudel" }}
"machines.l" = {{ input = "machines_l" }}
"machines.r" = {{ input = "machines_r" }}

[default_routing]
"strudel" = "bus.main"
"machines.l" = "bus.main"
"machines.r" = "bus.main"

[[machine]]
name = "{machine}"
{block}'''


def section(text: str, header: str) -> str:
    """Les lignes non commentées d'une section TOML d'un fichier, telles quelles."""
    lines, inside = [], False
    for line in text.splitlines():
        if line.startswith("["):
            inside = line.strip() == header
            continue
        if inside and line.strip() and not line.lstrip().startswith("#"):
            lines.append(line)
    return "\n".join(lines) + "\n"


def machine_block(text: str, name: str) -> str:
    """Les réglages du [[machine]] `name` de default.toml, sans son nom."""
    blocks = text.split("[[machine]]")[1:]
    for block in blocks:
        if f'name = "{name}"' in block:
            keep = [l for l in block.splitlines()
                    if l.strip() and not l.lstrip().startswith("#") and not l.startswith("name")]
            return "\n".join(keep) + "\n"
    sys.exit(f"pas de [[machine]] {name} dans data/hardware/default.toml")


def write_profile(data: Path, key: str) -> str:
    profile = f"{key}-stems"
    path = data / "hardware" / f"{profile}.toml"
    if not path.exists():
        default = (data / "hardware" / "default.toml").read_text()
        name = MACHINES[key]["name"]
        path.write_text(PROFILE.format(
            machine=name,
            of="du " + MACHINES[key]["label"].removeprefix("le "),
            profile=profile,
            outputs=section(default, "[audio.outputs]"),
            inputs=MACHINES[key].get("inputs") or section(default, "[audio.inputs]"),
            block=machine_block(default, name),
        ))
    return profile


def programs(code: str, machine: str) -> list[str]:
    """Patterns de `machine` choisis par les parties (`{ Digitakt: 'A01' }`)."""
    found = re.findall(r"""\b%s\s*:\s*(['"])([A-Ha-h])(\d{1,2})\1""" % re.escape(machine), code)
    return sorted({f"{bank.upper()}{int(num):02d}" for _, bank, num in found})


def digitakt_tracks(dtprj: Path, patterns: list[str]) -> tuple[dict[int, list[str]], dict[int, str], list[str]]:
    """Piste → patterns où elle a des trigs (au volume 0 : mutée, sautée) ;
    piste → rôle ; patterns sans trig."""
    _, project = dtprj_dump.load(dtprj)
    tracks: dict[int, list[str]] = {}
    empty = []
    for code in patterns:
        p = dtprj_dump.pattern(project, code)
        used = False
        for t in range(8):
            words, length = dtprj_dump.track(p, t)
            if dtprj_dump.volume(project, code, t) > 0 and any(w & 1 for w in words[:length]):
                tracks.setdefault(t + 1, []).append(code)
                used = True
        if not used:
            empty.append(code)
    return dict(sorted(tracks.items())), {t: ROLES[t - 1] for t in tracks}, empty


def mc_tracks(code: str) -> tuple[dict[int, list[str]], dict[int, str], list[str]]:
    """Les 6 pistes : le Cycles peut jouer ses propres trigs en plus des notes
    de tlm, et seul le .mcprj les connaît. Piste → [] ; piste → nom de
    l'instrument qui la joue (`const mcKick = mc(1)`), sinon T<n>."""
    labels = {t: f"T{t}" for t in range(1, 7)}
    for name, track in re.findall(r"\b(?:const|let|var)\s+([A-Za-z_$][\w$]*)\s*=\s*mc\(\s*(\d)", code):
        label = name.removeprefix("mc") or name
        if labels.get(int(track), "").startswith("T"):
            labels[int(track)] = label[0].upper() + label[1:]
    return {t: [] for t in labels}, labels, []


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("machine", choices=sorted(MACHINES), help="digitakt ou mc (Model:Cycles)")
    ap.add_argument("songs", nargs="+", help="fichier .js, ou nom d'un morceau du set (songs/<nom>/<nom>.js)")
    ap.add_argument("--data", default=DATA, type=Path)
    ap.add_argument("--dtprj", default=TOOLS.parent / "MJP DG4.dtprj", type=Path,
                    help="backup du projet du Digitakt (pistes qui ont des trigs)")
    args = ap.parse_args()
    data: Path = args.data
    key: str = args.machine
    m = MACHINES[key]
    out = TOOLS.parent / "data" / f"{key}-stems"  # les prises, hors du bundle
    out.mkdir(exist_ok=True)
    profile = write_profile(data, key)
    if key == "digitakt":
        source = f"pistes qui ont des trigs dans `{args.dtprj.name}` ; si le Digitakt a changé depuis ce backup, " \
                 "en refaire un ou ajouter les pistes à la main"
    else:
        source = "les 6 : le Cycles peut jouer ses propres trigs en plus des notes de tlm (`mc(n)`, " \
                 "qui donnent leur nom aux pistes). Une prise muette (crête affichée à la fin) se jette"

    md = [
        f"# Stems : {m['label']}",
        "",
        f"Généré par `python3 tools/machine_stems.py {key} " + " ".join(args.songs) + "`.",
        "Commandes à lancer une par une depuis la racine du dépôt.",
        "",
        "## Avant de commencer",
        "",
        f"- Profil matériel `data/hardware/{profile}.toml` : seul {m['label']} est piloté",
        f"  (program changes, Start, clock) ; {m['other']}",
        f"- {m['setup']}",
        "- `--machines-only` : tlm joue la structure du morceau du set sans aucun son à",
        "  lui (synthés, samples, stems) ; seul le MIDI part.",
        "- Avant chaque enregistrement : **muter toutes les pistes sauf celle",
        f"  indiquée** ({m['mute']}).",
        f"- Pistes à enregistrer : {source}.",
        "- Chaque WAV va du début du morceau à sa fin + 2 s ; les boucles sont jouées",
        "  une fois. La latence de la machine (clock → son → entrée) est enregistrée",
        "  telle quelle (≈ 1 ms mesuré avec le Digitakt).",
        "",
    ]
    for arg in args.songs:
        js = Path(arg) if arg.endswith(".js") else data / "songs" / arg / f"{arg}.js"
        name = js.stem
        if not js.exists():
            sys.exit(f"{js} : introuvable")
        code = strip_comments(js.read_text(encoding="utf-8"))
        patterns = programs(code, m["name"])
        if key == "digitakt":
            tracks, labels, empty_patterns = digitakt_tracks(args.dtprj, patterns)
        else:
            tracks, labels, empty_patterns = mc_tracks(code)
        md += [f"## {name}", "", f"`{js}`. Patterns {m['label'].removeprefix('le ')} : " + (", ".join(patterns) or "aucun") + "."]
        if not patterns:
            md.append(f"⚠ Aucune partie ne choisit de pattern {m['label'].removeprefix('le ')} : la machine ne recevra pas de "
                      f"program change. Partir d'une copie du fichier qui ajoute `{m['name']}: 'A01'` aux parties.")
        if empty_patterns:
            md.append("Sans trig dans le backup : " + ", ".join(empty_patterns) + ".")
        empty = [str(t) for t in range(1, m["tracks"] + 1) if t not in tracks]
        if empty:
            md.append("Pistes sautées : " + ", ".join(empty) + ".")
        md.append("")
        stems = []
        for t, used in tracks.items():
            stem = f"{key}-T{t}-{labels[t]}"
            stems.append(stem)
            wav = out / "wav" / name / f"{stem}.wav"
            flac = data / "songs" / name / "audio" / f"{stem}.flac"
            md += [
                f"### {name} — piste {t} ({labels[t]})" + (" : " + ", ".join(used) if used else ""),
                "",
                f"{m['label'][0].upper() + m['label'][1:]} : seule la piste **{t}** sonne.",
                "",
                "```sh",
                f"mkdir -p '{wav.parent}' '{flac.parent}'",
                f"./target/release/tlm play '{js}' --clock --machines-only --hardware {profile} --record '{wav}'",
                f"ffmpeg -n -i '{wav}' -ac 1 -c:a flac -sample_fmt s32 -bits_per_raw_sample 24 '{flac}'",
                "```",
                "",
            ]
        md += [
            f"Dans `{js}` :",
            "",
            "```js",
            *[f"stem('songs/{name}/audio/{stem}.flac').mixbus('midhigh')," for stem in stems],
            "```",
            "",
        ]
    (out / "STEMS.md").write_text("\n".join(md))
    print(f"{out / 'STEMS.md'} ; profil data/hardware/{profile}.toml")


if __name__ == "__main__":
    main()
