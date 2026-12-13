#!/usr/bin/env python3
"""Exploration d'un backup de projet Digitakt (gen 1, OS 1.52) produit par Elektron Transfer.

Usage :
    python3 -I dtprj_dump.py "MJP DG4.dtprj"              # liste des patterns
    python3 -I dtprj_dump.py "MJP DG4.dtprj" A01 B02      # grilles de trigs
    python3 -I dtprj_dump.py "MJP DG4.dtprj" --raw out.bin  # projet décompressé

Format (rétro-ingénierie, voir doc/elektron-retro-ingenierie.md §1–2) :
- .dtprj = zip : manifest.json + Samples/... (wav nommés) + un payload binaire.
- payload : en-tête, puis à 0x1f une suite de blocs LZ4 chaînés
  [u32 BE taille compressée][bloc LZ4], 32 Kio décompressés par bloc,
  fin = taille 0 suivie d'une somme de contrôle.
- projet décompressé : en-tête de 420 octets (magic BEEFBACE, nom),
  puis 128 patterns de 25 088 octets (A01..H16).
- pattern : pistes de 911 octets à partir de l'offset 96 ;
  nom (16 octets, ASCII) à l'offset 25 072.
- 16 pistes : 8 audio puis 8 MIDI (même structure) ; seules les 8 pistes
  audio sont dans le périmètre du projet.
- piste : 64 mots u16 BE (bit 0 = trig) ; trailer à +896 :
  note par défaut, vélocité par défaut, ..., longueur de piste (+905).
- après les patterns : 128 × 16 fiches de son de 160 octets (une par piste,
  8 audio + 8 MIDI) à partir de 3 211 828 ; numéro de slot (octet) à +52.
  Slot 0 = OFF, 1 à 8 = samples factory (absents du dump), 9 et plus = table.
- volume principal des pistes d'un pattern : u16 BE par piste, 32 octets
  avant ses fiches de son ; l'octet fort (0–127) est le volume. 0 = piste
  mutée (essai écarté).
- table des slots de samples à 3 560 666 : entrées de 16 octets
  [hash u32 BE][taille u32 BE]... ; le hash correspond à manifest.json.
  Certains slots référencés n'ont pas de fichier dans le zip.
"""
import json
import struct
import sys
import zipfile

PROJECT_HEADER = 420
PATTERN_SIZE = 25088
PATTERN_NAME = 25072
TRACK0 = 96
TRACK_SIZE = 911
TRACK_LEN = 905
SOUNDS = 3211828
SOUND_SIZE = 160
SOUND_SLOT = 52
SLOT_TABLE = 3560666
FIRST_USER_SLOT = 9
LEVELS_BEFORE_SOUNDS = 32
BANKS = "ABCDEFGH"


def lz4_chained(data, pos=0x1F):
    out = bytearray()
    while pos + 4 <= len(data):
        n = struct.unpack(">I", data[pos:pos + 4])[0]
        if n == 0 or pos + 4 + n > len(data):
            break
        b, i = data[pos + 4:pos + 4 + n], 0
        while i < len(b):
            t = b[i]
            i += 1
            lit = t >> 4
            if lit == 15:
                while True:
                    x = b[i]
                    i += 1
                    lit += x
                    if x != 255:
                        break
            out += b[i:i + lit]
            i += lit
            if i >= len(b):
                break
            off = b[i] | b[i + 1] << 8
            i += 2
            ml = t & 15
            if ml == 15:
                while True:
                    x = b[i]
                    i += 1
                    ml += x
                    if x != 255:
                        break
            if off == 0 or off > len(out):
                raise ValueError(f"référence LZ4 invalide dans le bloc à {pos}")
            for _ in range(ml + 4):
                out.append(out[-off])
        pos += 4 + n
    return bytes(out)


def load(path):
    with zipfile.ZipFile(path) as z:
        manifest = json.loads(z.read("manifest.json"))
        return manifest, lz4_chained(z.read(manifest["Payload"]))


def index(code):
    return BANKS.index(code[0]) * 16 + int(code[1:]) - 1


def sample(project, code, t, files):
    slot = project[SOUNDS + (index(code) * 16 + t) * SOUND_SIZE + SOUND_SLOT]
    if slot == 0:
        return "-"
    if slot < FIRST_USER_SLOT:
        return f"<sample factory {slot}>"
    o = SLOT_TABLE + (slot - FIRST_USER_SLOT) * 16
    h = struct.unpack(">I", project[o:o + 4])[0]
    return files.get(h, f"<slot {slot}, absent du zip : hash {h:08x}>")


def volume(project, code, t):
    """Volume principal (0–127) de la piste t (0–7) du pattern."""
    return project[SOUNDS + index(code) * 16 * SOUND_SIZE - LEVELS_BEFORE_SOUNDS + 2 * t]


def pattern(project, code):
    k = index(code)
    start = PROJECT_HEADER + k * PATTERN_SIZE
    return project[start:start + PATTERN_SIZE]


def name(p):
    return p[PATTERN_NAME:PATTERN_NAME + 16].split(b"\0")[0].decode("latin1")


def track(p, t):
    o = TRACK0 + t * TRACK_SIZE
    words = [int.from_bytes(p[o + 2 * s:o + 2 * s + 2], "big") for s in range(64)]
    return words, p[o + TRACK_LEN]


def main():
    manifest, project = load(sys.argv[1])
    args = sys.argv[2:]
    if args[:1] == ["--raw"]:
        open(args[1], "wb").write(project)
        return
    files = {int(s["Hash"]): s["FileName"] for s in manifest["Samples"]}
    print(f"Firmware {manifest['FirmwareVersion']}, {len(manifest['Samples'])} samples, "
          f"{len(project)} octets décompressés")
    codes = args or [f"{b}{n:02d}" for b in BANKS for n in range(1, 17)]
    for code in codes:
        p = pattern(project, code)
        tracks = [track(p, t) for t in range(8)]
        trigs = [sum(w & 1 for w in words[:length]) for words, length in tracks]
        volumes = [volume(project, code, t) for t in range(8)]
        print(f"{code} {name(p) or '-':16s} trigs {trigs}  longueurs {[l for _, l in tracks]}  volumes {volumes}")
        if args:
            for t, (words, length) in enumerate(tracks):
                grid = "".join("x" if w & 1 else "." for w in words[:length])
                print(f"   piste {t + 1}  {sample(project, code, t, files)}")
                print("            " + " ".join(grid[i:i + 16] for i in range(0, length, 16)))


if __name__ == "__main__":
    main()
