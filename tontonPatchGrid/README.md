# Tonton Patch Grid

`tontonPatchGrid` (ex-Ultra Pate, renommé le 2026-12-01), de la suite Tonton
avec Tonton Live Machine (tlm) et Tonton Stage Mapper.

Patch grid minimaliste pour le jeu live : héberge des plugins (VST3 / LV2),
organisés en une grille où **chaque ligne est un instrument** (une entrée MIDI
ou audio) avec une chaîne de **5 slots** plugin, et des **états commutables** en
direct (au clic, ou par tlm en OSC).

Pensé pour Linux (CachyOS / PipeWire), le temps réel, le vieux hardware, et la
**portabilité des données** (sauvegarde JSON lisible).

## Principes

- **Canal MIDI = ligne.** Les CC / notes / pitchbend / aftertouch sont
  transmis aux plugins. Les états se choisissent par leur nom (clic, ou tlm en
  OSC), jamais par Program Change.
- **État = snapshot.** Les plugins restent chargés en permanence ; changer d'état
  rappelle des valeurs de paramètres (RT-safe, sans coupure) ou, au besoin, un
  patch complet (mode `opaque`, appliqué avec un court fondu).
- **Sobriété.** Look rétro, mais surtout une empreinte mémoire et CPU minimale :
  l'interface ne dessine que ce qui change et n'a aucun coût quand rien ne bouge.
- **Cœur sans framework.** `model/` + `persistence/` sont du C++ pur : le
  patrimoine de données ne dépend pas du moteur audio.

## État d'avancement

- [x] **Phase 1** — modèle de données + persistance JSON + tests (sans audio).
- [x] **Phase 2** — moteur audio (`AudioProcessorGraph`, backend JACK→PipeWire).
- [x] **Phase 3** — grille UI, instanciation par clic, ouverture des éditeurs.
- [x] **Phase 4** — états + switch MIDI (PC lock-free → état), switch manuel dans la grille.
- [x] Hors phase — vu-mètre de sortie par ligne (LUFS momentary + pic).
- [x] **Phase 5** — 5 lignes au plus, routage (entrée et sortie physiques par ligne, chaînes
  mono), mix concert / répétition, look lisible et sobre, optimisation de l'empreinte.
- [x] **Phase 6** — bouton « panic » (en bas à droite) : coupe toutes les notes
  et réinitialise les contrôleurs MIDI de toutes les lignes (son bloqué).
- [x] Hors phase — pilotage par TLM en tontonOSC (état par ligne, mode « à la main »).

## Bundle de scène

Un bundle regroupe tout un spectacle (rack, vidéos, backing tracks, instruments
samplés…). Sa racine est marquée par un fichier vide **`.tonton-bundle`** ; le
rack peut être rangé n'importe où dessous :

```
tournee-2026/
├─ .tonton-bundle
├─ configs/rack.json
├─ instruments/        ← instruments tontonMorphSound (.tms)
├─ videos/
└─ backing/
```

À l'ouverture d'un rack (et à « enregistrer sous »), tontonPatchGrid remonte depuis
le dossier du rack jusqu'au marqueur — à défaut, le dossier du rack — et exporte
cette racine dans la variable d'environnement **`TONTON_BUNDLE`**, avant
d'instancier les plugins. Les plugins qui la lisent (tontonMorphSound) y
retrouvent leurs fichiers par chemins relatifs : le bundle se copie d'une
machine à l'autre sans rien casser.

## Format de sauvegarde

Voir [`docs/format.md`](docs/format.md) et [`examples/rack.example.json`](examples/rack.example.json).

## Moteur audio

`src/engine/` traduit chaque ligne du rack en son propre
`juce::AudioProcessorGraph`, une chaîne :

```
entrée MIDI ─────────► filtre canal de la ligne ──► slots qui acceptent le MIDI
entrée(s) choisie(s) ─► slot 0 ─► … ─► slot 4 ─► mixeur de ligne ─► sortie(s) choisie(s)
```

- **Lignes rendues en parallèle** (`ParallelRack`) : à chaque bloc, le thread
  audio et 3 threads de travail (temps réel, à sa priorité) se partagent les
  lignes, puis les sorties sont additionnées. Un bloc dure donc la ligne la
  plus lourde, et non plus la somme des lignes (ORGUES, ALAN et MAZ passaient
  en série sur un seul cœur). Rien n'alloue ni ne bloque dans le rendu.
- Slot vide ou plugin introuvable = câble : la ligne continue de jouer, et le
  problème est listé dans le bilan de chargement.
- Un instrument (plugin sans entrée audio) s'ajoute au signal qui le précède :
  plusieurs synthés d'une ligne sont mixés puis traversent les effets suivants.
  Le bypass d'un synthé laisse donc jouer les autres.
- Plugins retrouvés par `identifier`, puis par `uid` / `name` aux emplacements
  standard (relocalisation après migration).
- Routage : chaque ligne audio lit l'entrée (ou la paire) choisie, et chaque
  ligne sort sur une sortie unique ou une paire. Sur une sortie unique, la
  chaîne travaille en mono : les plugins sont configurés en mono quand ils
  l'acceptent. Entre deux étages, mono → stéréo copie le signal à l'identique
  et stéréo → mono fait la moyenne des deux canaux : basculer une ligne entre
  mono et stéréo ne change pas le niveau de chaque sortie.
- Mixeur de ligne : volume, panoramique, mute / solo, fondu des rappels
  « patch complet » et mesure du niveau.
- Le device est rouvert avec plus d'entrées ou de sorties si le rack en
  réclame (jamais moins, pour ne pas couper le son à chaque édition).
- Program Change retenu par le filtre (sauf `relayProgramChange`) et sans
  effet sur les états : un pad de clavier touché par erreur en jeu ne change
  plus le son (retiré le 2026-11-30 après un basculement intempestif).

L'hôte console joue un rack via JACK (servi par PipeWire) :

```sh
build/tontonPatchGrid_host examples/rack.example.json                # jouer (Ctrl+C pour quitter)
build/tontonPatchGrid_host examples/rack.example.json --check        # valider sans device
build/tontonPatchGrid_host rack.json --backend alsa --midi "Keystation"
```

## Application (patch grid)

`tontonPatchGrid` affiche le rack en grille : une rangée par ligne (**5 lignes au
plus**), 5 cases par rangée. Look utilitaire, pensé pour la lisibilité sur
scène : gris ardoise, texte blanc, orange pour ce qui est actif, bleu clair pour
le routage, aplats ; seul ce qui change est redessiné.


- **Clic sur une case vide** : menu des plugins connus, le plugin est instancié aussitôt.
- **Clic sur un plugin** : ouvre son éditeur (éditeur générique s'il n'en a pas).
- **Clic droit sur un plugin** : bypass, décaler à gauche / à droite (s'il y a
  déjà un plugin, ils échangent leur place, sans rechargement ni coupure),
  remplacer ou retirer.
- **En-tête d'une ligne** : `MIDI 01` · `IN 3` · `OUT 2`. Un clic choisit le
  canal MIDI, l'entrée physique (lignes audio) ou la sortie de concert, unique
  ou en paire (passer de l'une à l'autre recharge les plugins de la ligne, avec
  leurs réglages). Double-clic sur le nom pour renommer.
- **Bouton « ... » d'une ligne** : type d'entrée (MIDI, audio mono/stéréo),
  relais du Program Change, suppression.
- **Témoin MIDI** : le carré devant `MIDI` s'allume quand la ligne reçoit un
  message sur son canal (notes, CC, Program Change…).
- **PANIC** (en bas à droite) : un son reste bloqué ? Coupe toutes les notes et
  réinitialise les contrôleurs MIDI de toutes les lignes (sustain, pitch bend,
  All Sound Off / All Notes Off, note-off des 128 notes).
- **Plugins…** : scanner les plugins de la machine. Le catalogue est local
  (`~/.config/tontonPatchGrid/plugins.xml`) et n'entre jamais dans le rack.
- Éditer pendant le jeu ne coupe pas le son : seul le slot touché est
  (ré)instancié, les autres plugins gardent leurs réglages.

```sh
build/tontonPatchGrid examples/rack.example.json       # JACK/PipeWire (hors ligne si indisponible)
build/tontonPatchGrid rack.json --no-audio              # édition sans son
build/tontonPatchGrid rack.json --snapshot grille.png   # rend la fenêtre dans un PNG et quitte
```

## États

Chaque ligne a son sélecteur d'état, sous son nom : il montre l'état actif
(orange, « * » si ses réglages ont changé depuis le dernier rappel) et son rang
(`2/7`). Il reste lisible même fenêtre en partie recouverte, pour vérifier que
les états suivent le morceau.

- **Clic** : la liste des états ; en choisir un le rappelle. **« + Nouvel
  état »**, en bas de la liste, crée un état avec les réglages actuels des
  plugins de la ligne ; il devient l'état actif.
- **Clic droit** : options de l'état actif — rappeler, mémoriser les réglages
  actuels, renommer, mode de rappel, suppression.
  Pour agir sur un autre état, le choisir d'abord.
- **tlm** rappelle les états par leur nom (tontonOSC, plus bas). Un Program
  Change MIDI ne change pas d'état.
- **Modes de rappel** : *Paramètres* — valeurs des paramètres, instantané et
  sans coupure ; *Patch complet* — état interne du plugin (wavetables,
  samples…), appliqué sous un court fondu de la ligne (≈ 20 ms).
- **Bypass** d'un plugin (clic droit sur sa case) : mémorisé par les états.
  Un **instrument** bypassé n'est plus calculé du tout (silence, aucun CPU) et
  repart réinitialisé ; un effet bypassé laisse passer le son. Sans cela, JUCE
  laisse le plugin faire son propre bypass, qui peut coûter plus cher que de
  jouer : Surge XT bypassé faisait un xrun toutes les ~2,5 s à 128 trames.
- Un **« * »** sur l'état actif signale des réglages changés depuis son rappel.
  **Enregistrer** les mémorise dans l'état actif (et crée un état pour une ligne
  qui a des plugins mais pas d'état actif) ; à l'ouverture, l'état actif de
  chaque ligne est rappelé : le fichier restitue ce que l'on entend.

## Pilotage par TLM (tontonOSC)

TLM (tontonLiveMachine, le séquenceur) dit à chaque ligne quel état jouer,
partie par partie, avec **tontonOSC**, le protocole commun à TLM, tontonPatchGrid
et la scéno. La spécification est dans `doc/tonton-osc.md` de
tontonLiveMachine. tontonPatchGrid écoute en UDP sur **`127.0.0.1:9000`**
(`--osc <port>` pour changer, `--osc 0` pour ne pas écouter). Côté TLM, ce
port est celui de `[followers.PatchGrid] address` dans le profil matériel,
et `slots` y liste les lignes du rack.

| Adresse | Arguments | Effet |
|---|---|---|
| `/tonton/set` | `s` ligne, `s` état | Rappelle l'état de ce nom dans la ligne de ce nom |
| `/tonton/prepare` | `s` ligne, `s` états… | Ignoré : tous les états sont déjà chargés |
| `/tonton/time` | position de la musique | Ignoré, sauf comme signe de vie |

- **Des noms, pas des numéros** : nom de la ligne et nom de l'état, **sans
  tenir compte de la casse** (`clean` trouve `Clean`). Dans les morceaux de
  TLM : `part('Int', 8, { ORGUES: 'Charo', MAZ: 'Clean' })`.
- TLM renvoie tout toutes les 2 s. Un état n'est rappelé que si la valeur
  **diffère de la dernière reçue** pour sa ligne : un état choisi à la main
  entre deux changements de partie n'est pas écrasé. À l'ouverture d'un
  rack, tout est oublié, et le renvoi suivant remet chaque ligne à la
  demande de TLM.
- **À LA MAIN** (barre d'outils) : les demandes de TLM sont retenues mais pas
  appliquées, pour régler en répétition. En le désactivant, chaque ligne
  reprend le dernier état demandé.
- Un nom inconnu ne change rien ; il est signalé une fois dans le journal.
- En bas à droite : port, liaison (`relié`, ou `muet depuis …` si plus rien
  n'arrive), `à la main`. L'infobulle montre les derniers changements.
- Rien ne passe par le thread audio : la socket est relevée toutes les 10 ms
  sur le message thread, et le rappel suit le même
  chemin qu'un clic (fondu des rappels « patch complet » compris).
- tontonPatchGrid reste utilisable **seul**, sans TLM, et ses sorties se routent
  à la main.

## Niveaux de sortie

À droite de chaque ligne, un vu-mètre aide à **aligner les volumes** des lignes :

- **Jauge et chiffre** : volume perçu en **LUFS** (sonie *momentary* EBU R128 /
  ITU BS.1770, sur 400 ms), mesuré en fin de chaîne. Contrairement au pic, cette
  mesure pondère les fréquences comme l'oreille : deux lignes au même LUFS
  sonnent aussi fort l'une que l'autre.
- **Cible commune : -18 LUFS** (repère blanc). Bleu : trop bas (< -21) ·
  vert : cible ± 3 · orange : jusqu'à -12 · rouge : au-delà, ou pic > -1 dBFS.
- **Trait fin** : pic en dBFS (échantillon le plus fort, maintenu 1,5 s),
  garde-fou contre l'écrêtage.

## Mix et répétition

À droite du vu-mètre, chaque ligne a son mix, **commun à tous ses états** :

- **VOL / PAN** : glisser vers la droite (ou vers le haut pour le volume) pour
  monter : 0,2 dB ou 1 % par pixel, cinq fois plus fin avec Maj ; le pointeur
  disparaît pendant le geste et n'est jamais arrêté par le bord de l'écran.
  Molette : 0,5 dB ou 5 % par cran (Maj : 0,1 dB ou 1 %). Double-clic : 0 dB ou
  centre. Le panoramique n'agit que sur une paire de sorties. Le changement de
  gain est lissé, sans clic. Volume et panoramique sont enregistrés dans le rack
  (`mix.live` / `mix.rehearsal` de la ligne) avec ENREGISTRER, comme le reste.
- **M / S** : mute et solo, réglages de session (non enregistrés).
- **RÉPÉTITION** (barre d'outils) : toutes les lignes sortent sur la sortie
  commune (`→ 1/2`, un clic pour la changer), avec un volume et un panoramique
  propres à la répétition. Désactivé, chaque ligne retrouve sa sortie et son mix
  de concert. Un rack s'ouvre toujours en concert.

## Carte son (PipeWire)

Les entrées et sorties d'une ligne sont numérotées sur les périphériques audio
choisis avec **CARTE SON…** (retenus sur la machine, dans
`~/.config/tontonPatchGrid/settings.xml`) ou avec `--input` / `--output`.

- PipeWire présente souvent une interface en plusieurs périphériques : une
  entrée par nœud, un nœud qui porte toutes les entrées (« Focusrite Scarlett
  2i2 0 »), une sortie casque… Le menu affiche le nombre de canaux de chacun :
  choisir celui qui les porte tous.
- Sans choix, tontonPatchGrid prend le périphérique qui a le plus d'entrées (et de
  sorties), de préférence de la même marque dans les deux sens.
- Si les sorties d'une interface sont réparties sur plusieurs périphériques
  (« Line 1-2 », « Line 3-4 »), passer l'interface en profil **Pro Audio**
  (pavucontrol → Configuration) : toutes ses sorties forment alors un seul
  périphérique.
- `build/tontonPatchGrid_host --list-devices` liste les périphériques et leurs canaux.
- **BUFFER** : taille de buffer (64 à 1024 échantillons, latence affichée),
  retenue sur la machine. Plus petite : moins de latence, plus de CPU et un
  risque de craquements ; plus grande : plus stable. Sous PipeWire, la taille
  est imposée au graphe audio tant que tontonPatchGrid tourne (petit client
  `tontonPatchGrid_buffer`), puis PipeWire reprend son réglage. Changer de taille
  redémarre le device : court silence, à faire hors morceau.

```sh
build/tontonPatchGrid rack.json --input Scarlett --output Scarlett --buffer 256
```

## Build & tests

```sh
cmake -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

Le cœur ne dépend que de `nlohmann/json`. Le moteur ajoute JUCE 8 (VST3 + LV2
intégrés). Les deux sont récupérés automatiquement au premier `cmake -B build`.
Pour ne construire que le cœur : `cmake -B build -DPATCH_GRID_BUILD_ENGINE=OFF`.

## Archivage (backup)

```sh
ARCHIVE_DIR=~/pCloudDrive/Dev ./archive.sh   # dans ~/pCloudDrive/Dev/tontonPatchGrid/
./archive.sh                                 # défaut : ~/Archives/tontonPatchGrid/
./archive.sh --help                          # options : -o DIR, --dirty, --no-build, --no-history, -f
```

Même script que tontonLiveMachine, tontonStageMapper et
tontonMorphSound. Chaque archive datée contient les sources suivies par git, le build (`tontonPatchGrid`, `tontonPatchGrid_host`
et ce README), l'historique git en un fichier (`git clone <…>_history.bundle`),
un `INFO.txt` et des sommes SHA-256. Le build passe par `cmake --build build
-j2` (réglages dans `.archive.conf`, version dans le `project()` du
`CMakeLists.txt`). Il refuse des modifications non commitées (`--dirty` pour
les inclure) et une archive du même jour et de la même version (`-f` pour
remplacer). Le rack (`~/MJP/rack.json`), ses plugins et
`~/.config/tontonPatchGrid/` ne sont pas dans le dépôt, donc pas archivés.
