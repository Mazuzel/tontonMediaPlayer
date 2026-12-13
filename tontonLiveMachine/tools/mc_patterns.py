#!/usr/bin/env python3
"""Patterns du Model:Cycles et morceaux qui s'en servent.

Lit tous les fichiers Strudel (songs/*/*.js du bundle, anciennes versions
comprises), relève les parties qui choisissent un pattern du Cycles
(`part('Ver', 16, { MC: 'A05' }, …)`) et écrit une page HTML : les 128
patterns A01…H16, banque par banque, avec en face les morceaux et leurs
parties. Statut de chaque pattern :

  - setlist : au moins un morceau de setlist.toml s'en sert ;
  - ancien  : seuls des fichiers hors setlist s'en servent ;
  - libre   : aucun fichier ne s'en sert.

Les lignes commentées (// et /* */) sont ignorées. Une partie définie mais
absente du `song(...)` est marquée « hors song ».

    python3 tools/mc_patterns.py                 # → data/mc-patterns.html
    python3 tools/mc_patterns.py -o patterns.html
"""

import argparse
import html
import os
import re
import tomllib
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
# Le dossier de données, comme tlm : celui du bundle de scène ($TONTON_BUNDLE/data), sinon data/ du dépôt.
DATA = Path(os.environ["TONTON_BUNDLE"]) / "data" if "TONTON_BUNDLE" in os.environ else ROOT / "data"
BANKS = "ABCDEFGH"
MACHINE = "MC"

PART = re.compile(r"""(?:\b(?:const|let|var)\s+([A-Za-z_$][\w$]*)\s*=\s*)?\bpart\(\s*(['"])(.*?)\2""")
# Une partie reprise avec d'autres programs : `const ChrFin = Chr.programs({ MC: 'C01' })`.
VARIANT = re.compile(r"""\b(?:const|let|var)\s+([A-Za-z_$][\w$]*)\s*=\s*([A-Za-z_$][\w$]*)\.programs\(""")
PATTERN = re.compile(r"""\b%s\s*:\s*(['"])([A-Ha-h])(\d{1,2})\1""" % MACHINE)


def strip_comments(code: str) -> str:
    """Retire /* … */ et // … (hors chaînes), en gardant les lignes."""
    out, i, n = [], 0, len(code)
    quote = None
    while i < n:
        c = code[i]
        if quote:
            out.append(c)
            if c == "\\" and i + 1 < n:
                out.append(code[i + 1])
                i += 2
                continue
            if c == quote:
                quote = None
        elif c in "'\"`":
            quote = c
            out.append(c)
        elif code.startswith("//", i):
            while i < n and code[i] != "\n":
                i += 1
            continue
        elif code.startswith("/*", i):
            end = code.find("*/", i + 2)
            end = n if end < 0 else end + 2
            out.append("\n" * code.count("\n", i, end))
            i = end
            continue
        else:
            out.append(c)
        i += 1
    return "".join(out)


def song_members(code: str) -> set[str] | None:
    """Identifiants passés à `song(...)` ; None s'il n'y a pas de song."""
    m = re.search(r"\bsong\(", code)
    if not m:
        return None
    depth, i = 1, m.end()
    while i < len(code) and depth:
        depth += {"(": 1, ")": -1}.get(code[i], 0)
        i += 1
    return set(re.findall(r"[A-Za-z_$][\w$]*", code[m.end() : i - 1]))


def scan(path: Path):
    """[(pattern, nom de partie, dans le song ?)] d'un fichier."""
    code = strip_comments(path.read_text(encoding="utf-8"))
    members = song_members(code)
    found = []
    for line in code.splitlines():
        for pm in PATTERN.finditer(line):
            pattern = f"{pm.group(2).upper()}{int(pm.group(3)):02d}"
            part, variant = PART.search(line), VARIANT.search(line)
            if part:
                name, const = part.group(3), part.group(1)
            elif variant:
                name, const = f"{variant.group(1)} ({variant.group(2)})", variant.group(1)
            else:
                name, const = "?", None
            in_song = members is None or const is None or const in members
            found.append((pattern, name, in_song))
    return found


def setlist() -> list[str]:
    path = DATA / "setlist.toml"
    if not path.exists():
        return []
    return tomllib.loads(path.read_text(encoding="utf-8")).get("songs", [])


CSS = """
:root { --bg:#fafaf8; --fg:#1d1d1b; --mute:#8a8a85; --line:#e4e4df;
  --set:#1f7a4d; --set-bg:#e3f3ea; --old:#9a6a00; --old-bg:#fbf0d6; --free-bg:#f0f0ec; }
@media (prefers-color-scheme: dark) { :root { --bg:#191918; --fg:#e8e8e3; --mute:#85857f;
  --line:#2e2e2b; --set:#6fd19c; --set-bg:#1d3327; --old:#e0b252; --old-bg:#36301d; --free-bg:#232321; } }
body { background:var(--bg); color:var(--fg); font:15px/1.45 system-ui, sans-serif;
  max-width:1100px; margin:0 auto; padding:24px 16px 64px; }
h1 { font-size:22px; margin:0 0 4px; } h2 { font-size:17px; margin:28px 0 8px; }
.sub { color:var(--mute); margin:0 0 16px; }
.summary { display:flex; gap:10px; flex-wrap:wrap; margin:12px 0 4px; }
.pill { padding:4px 10px; border-radius:999px; font-weight:600; font-size:14px; }
.s-set { background:var(--set-bg); color:var(--set); }
.s-old { background:var(--old-bg); color:var(--old); }
.s-free { background:var(--free-bg); color:var(--mute); }
.free-list { color:var(--mute); font-family:ui-monospace, monospace; font-size:13px; }
table { width:100%; border-collapse:collapse; }
td { border-top:1px solid var(--line); padding:5px 8px; vertical-align:top; }
td.pat { width:56px; font:600 14px ui-monospace, monospace; }
td.st { width:72px; } td.st span { font-size:12px; padding:1px 7px; }
tr.free td.pat, tr.free td.songs { color:var(--mute); }
.song { display:inline-block; margin:0 14px 2px 0; }
.song b { font-weight:600; } .song.old b { font-weight:400; color:var(--old); }
.parts { color:var(--mute); font-size:13px; }
.off { text-decoration:line-through; }
"""


def render(uses, playlist, files) -> str:
    order = {name: i for i, name in enumerate(playlist)}
    counts = {"set": 0, "old": 0, "free": 0}
    free = []
    sections = []
    for bank in BANKS:
        rows = []
        for num in range(1, 17):
            pattern = f"{bank}{num:02d}"
            songs = uses.get(pattern, {})
            if not songs:
                status = "free"
                free.append(pattern)
            elif any(s in order for s in songs):
                status = "set"
            else:
                status = "old"
            counts[status] += 1
            label = {"set": "setlist", "old": "ancien", "free": "libre"}[status]
            chips = []
            for song in sorted(songs, key=lambda s: (s not in order, order.get(s, 0), s.lower())):
                parts = []
                for name, in_song in songs[song]:
                    p = html.escape(name)
                    parts.append(p if in_song else f'<span class="off" title="hors song">{p}</span>')
                cls = "song" if song in order else "song old"
                chips.append(f'<span class="{cls}"><b>{html.escape(song)}</b> <span class="parts">{", ".join(parts)}</span></span>')
            rows.append(
                f'<tr class="{status}"><td class="pat">{pattern}</td>'
                f'<td class="st"><span class="pill s-{status}">{label}</span></td>'
                f'<td class="songs">{"".join(chips) or "—"}</td></tr>'
            )
        sections.append(f"<h2>Banque {bank}</h2><table>{''.join(rows)}</table>")
    return f"""<!doctype html><html lang="fr"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Patterns du Model:Cycles</title><style>{CSS}</style></head><body>
<h1>Patterns du Model:Cycles</h1>
<p class="sub">{files} fichiers Strudel lus (songs/*/*.js), anciennes versions comprises. Gras : morceau de la setlist ; orange : hors setlist ; barré : partie absente du song.</p>
<div class="summary"><span class="pill s-set">{counts['set']} setlist</span>
<span class="pill s-old">{counts['old']} anciens seulement</span>
<span class="pill s-free">{counts['free']} libres</span></div>
<p class="free-list">Libres : {' '.join(free) or '—'}</p>
{''.join(sections)}
</body></html>
"""


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("-o", "--output", type=Path, default=ROOT / "data" / "mc-patterns.html")
    ap.add_argument("--data", type=Path, default=DATA)
    args = ap.parse_args()

    # pattern → morceau → [(partie, dans le song)], parties dans l'ordre, sans doublon
    uses: dict[str, dict[str, list]] = defaultdict(dict)
    files = sorted(args.data.glob("songs/*/*.js"))
    for path in files:
        for pattern, name, in_song in scan(path):
            parts = uses[pattern].setdefault(path.stem, [])
            if (name, in_song) not in parts:
                parts.append((name, in_song))
    args.output.write_text(render(uses, setlist(), len(files)), encoding="utf-8")
    print(f"{args.output} : {sum(1 for p in uses)} patterns utilisés sur 128, {len(files)} fichiers")


if __name__ == "__main__":
    main()
