# tontonLiveMachine

Séquenceur-sampler live, maître du tempo, qui émule le Digitakt et remplacera
elektron_player. Conception : [ARCHITECTURE.md](ARCHITECTURE.md).

## Organisation

| Crate | Rôle |
|---|---|
| `tlm-core` | `no_std` : horloge, sections, voix (samples, synthés), effets, mixage. N'alloue rien dans `Engine::process`. |
| `tlm-project` | Samples et stems (WAV/FLAC), profils matériel et de salle. |
| `tlm-host-jack` | Hôte JACK (via PipeWire) : le moteur tourne dans le callback, audio et MIDI dans le même cycle. |
| `tlm-app` | La commande `tlm`. |

Ce qu'on sait des formats du Digitakt et du Model:Cycles :
[doc/elektron-retro-ingenierie.md](doc/elektron-retro-ingenierie.md).
`tools/dtprj/dtprj_dump.py` est l'outil d'exploration qui a servi à percer le
format `.dtprj`.

## Commandes

**Toutes les commandes, avec exemples : [COMMANDES.md](COMMANDES.md).**

```sh
cargo build --release
./target/release/tlm live --clock                                         # le set
./target/release/tlm play ~/MJP/data/songs/Charo/Charo.js                 # un morceau
./target/release/tlm play ~/MJP/data/songs/Charo/Charo.js --render a.wav  # un WAV
```

Les morceaux, stems, samples et profils sont dans le bundle de scène
`~/MJP/data`, partagé avec Patch Grid et Stage Mapper (`TONTON_BUNDLE`,
voir COMMANDES.md). Le `data/` du dépôt (rendus, prises) et les `.dtprj` ne
sont pas versionnés.

## Ajouter un stem

tlm tourne à 48 kHz et ses stems sont mono : un WAV exporté du DAW se
convertit une fois pour toutes en FLAC 48 kHz mono, rangé dans
`songs/<Morceau>/audio/` du bundle :

```sh
ffmpeg -i "piste.wav" -ac 1 -ar 48000 -resampler soxr ~/MJP/data/songs/<Morceau>/audio/NOM.flac
```

- `-ac 1` : mono, (G + D) / 2, comme le fait tlm ;
- `-ar 48000 -resampler soxr` : 48 kHz, avec le rééchantillonneur de
  meilleure qualité (celui par défaut s'écarte de −60 dBFS, soxr de −91) ;
- le FLAC garde la profondeur du WAV (24 bits reste 24 bits), sans perte.

Si le stem doit commencer plus tard dans le WAV que le début de
l'export, pour tomber sur les autres stems du morceau, ajouter `-ss <secondes>`
**après** `-i` (coupe exacte) : les pistes de l'EP de RayonBB commencent
3,988 s avant les stems de RayonBebe_v2.

```sh
ffmpeg -i "Hardbass.wav" -ss 3.988 -ac 1 -ar 48000 -resampler soxr HARDBASS.flac
```

Puis dans le `.js` du morceau :
`stem('songs/<Morceau>/audio/NOM.flac').gain(.6).mixbus('…')`.

## Archivage (backup)

```sh
./archive.sh                          # dans ~/Archives/tontonLiveMachine/
ARCHIVE_DIR=/chemin/du/nas ./archive.sh
./archive.sh --help                   # options : -o DIR, --dirty, --no-build, --no-history, -f
```

Même script que tontonPatchGrid, tontonStageMapper et tontonMorphSound.
Chaque archive datée contient les sources suivies par git, le build (`tlm`,
avec `README.md`, `COMMANDES.md` et la licence de Strudel), l'historique git
en un fichier (`git clone <…>_history.bundle`), un `INFO.txt` et des sommes
SHA-256. Réglages dans `.archive.conf`. Le bundle `~/MJP` (morceaux, stems,
samples) n'est pas dans le dépôt, donc pas archivé ici.
