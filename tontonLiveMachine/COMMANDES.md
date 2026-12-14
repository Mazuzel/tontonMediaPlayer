# Commandes

Aide-mémoire de `tlm`. Toutes les commandes se lancent depuis la racine du
dépôt ; `tlm <commande> --help` donne le détail des options.

```sh
cargo build --release      # une fois, puis après chaque mise à jour du code
```

Les exemples écrivent `tlm` pour `./target/release/tlm`.

**Les données sont dans le bundle de scène `~/MJP`**, avec celles d'Ultra
Pate et de Stage Mapper. Le dossier de données de tlm (`--data`) est par
défaut `$TONTON_BUNDLE/data`, sinon `data/` du dépôt ; à régler une fois :

```sh
set -Ux TONTON_BUNDLE ~/MJP     # fish (bash/zsh : export TONTON_BUNDLE=~/MJP dans le .rc)
```

```
~/MJP/data/
├─ setlist.toml
├─ hardware/  venue/            profils matériel et de salle
├─ samples/                     la banque de samples (FLAC)
└─ songs/<Morceau>/
   ├─ <Morceau>.js              le morceau (Strudel)
   ├─ audio/                    ses stems
   ├─ programmes.xml, clip/…    la scéno (Stage Mapper)
   └─ standalone/               rendus complets de secours (futur freeze)
```

Stage Mapper y prend aussi ses réglages (`stage_mapper.xml`, port OSC,
mappings, fenêtres) quand `TONTON_BUNDLE` est réglé ; Patch Grid trouve le
bundle depuis son rack (`~/MJP/rack.json`).

Les chemins des `.js` (`samples`, `stem`) partent de `~/MJP/data`. Les
rendus et les prises de stems restent dans le `data/` du dépôt.

## En bref

| Je veux… | Commande |
|---|---|
| mener le set (setlist, parties, sauts, boucles, enchaînements, mutes) | `tlm live` (`tlm live --clock` avec les machines) |
| jouer un morceau (rechargé à chaque enregistrement du fichier) | `tlm play ~/MJP/data/songs/Charo/Charo.js` |
| le reprendre à la 3ᵉ partie | `tlm play ~/MJP/data/songs/Charo/Charo.js --from 3` |
| le jouer avec les machines synchronisées | `tlm play ~/MJP/data/songs/Charo/Charo.js --clock` |
| un WAV hors ligne, sans les machines (rapide, au bit près) | `tlm play ~/MJP/data/songs/Charo/Charo.js --render data/renders/Charo-strudel.wav` |
| un WAV joué en vrai, avec le son du Model:Cycles | `tlm play ~/MJP/data/songs/Charo/Charo.js --record data/renders/Charo-live.wav` |
| rendre toute la setlist par la chaîne live (MP3 à partager) | `python3 tools/render_setlist.py` |
| la même chose, filmée : un seul `set.mp4`, l'image de Stage Mapper et le son | `python3 tools/render_setlist.py --video` (`--hq` : 1600x900) |
| enregistrer les pistes d'une machine en stems | `python3 tools/machine_stems.py mc Charo`, puis `STEMS.md` |
| écouter des samples pour choisir un kick, une caisse claire… | `tlm samples` (ou `tlm samples ~/MJP/samples//Drum\ Kits`) |
| vérifier que le son n'a pas bougé (non-régression) | `cargo test -p tlm-app --test rendus` |
| voir les ports audio et MIDI, vérifier un profil | `tlm ports [--hardware X --venue Y]` |
| essayer sur l'ordinateur seul, sans carte son ni machines | `tlm play ~/MJP/data/songs/Charo/Charo.js --hardware fallback` |
| archiver code, historique et build | `./archive.sh` (ou `ARCHIVE_DIR=/nas/… ./archive.sh`) |

## Jouer (via JACK / PipeWire)

### Avant de jouer (répétition, concert)

Avec Patch Grid ouvert, tout le graphe PipeWire tourne en blocs de 128
(2,7 ms) : un processeur qui ralentit ou s'endort entre deux blocs fait des
xruns audibles. Mesuré le 2026-11-23 (orgue + chant, 60 s) : 38 xruns
d'origine, 0 avec les deux réglages ci-dessous.

0. **Session « Tonton Live (Xfce, X11) »** à l'écran de connexion, plutôt
   que GNOME (moins de processeur pour le bureau ; Stage Mapper sans
   Xwayland). Une fois pour toutes :
   ```sh
   sudo pacman -S --needed xfce4-session xfwm4 xfce4-panel xfce4-settings
   sudo tools/live-session.sh --install    # --remove pour la retirer
   ```
   Détails et points à vérifier (projecteur, déchirure de l'image) :
   `doc/machine-live.md` §3.11.
1. **Mode concert** : écarte ce qui, sur la machine, prend du processeur,
   de la mémoire ou du disque par surprise (timers systemd, indexeur de
   fichiers, wifi et Bluetooth, compactage mémoire, animations, extensions
   de surveillance de la barre), met le processeur au maximum (gouverneur
   `performance`), empêche l'écran et le vidéoprojecteur de s'éteindre et la
   machine de se mettre en veille, et passe en « Ne pas déranger ». Sans
   sudo : le script le demande lui-même. Le lancer dès la connexion ; après
   un redémarrage, le relancer (il garde l'état d'origine).
   ```sh
   tools/stage-mode.sh on                  # avant la balance
   tools/stage-mode.sh on --keep-network   # en gardant wifi et Bluetooth
   tools/stage-mode.sh status              # où en est chaque réglage
   tools/stage-mode.sh off                 # après le concert : tout revient
   ```
   Il liste aussi les extensions GNOME restantes, les clients de
   synchronisation lancés (Dropbox, pCloud…) et les programmes les plus
   gourmands en mémoire : fermer ce qui ne sert pas au live (navigateur,
   Claude Code…). **Aucun moniteur système dans la barre** : l'extension
   Vitals faisait un xrun toutes les 5 s (mesuré le 2026-12-14). Tout est
   expliqué, avec la méthode pour trouver ce qui dérange sur une autre
   machine, dans `doc/machine-live.md`.

   Le gouverneur seul, sans le reste (root, jusqu'au redémarrage) :
   `sudo cpupower frequency-set -g performance`, puis `-g schedutil` (ou
   `powersave`) après. Vérifier :
   `cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor`.
2. **Veilles du processeur bloquées** : automatique. Les commandes qui jouent
   (`live`, `play`, `samples`) tiennent
   `/dev/cpu_dma_latency` à 0 tant qu'elles tournent ; le système revient
   seul au réglage normal à leur fermeture. Il faut être dans le groupe
   `audio` (sinon : un avertissement au démarrage). `--cpu-idle` les laisse
   dormir.
3. **Priorité à l'audio** (root) : l'interruption USB de la Scarlett passe
   devant tout (90, au-dessus de PipeWire), celles des cartes graphiques
   (i915, nvidia) derrière l'audio (40), et elles vont sur des cœurs
   séparés. Sans ça, toutes sont à 50 et l'USB attend la vidéo quand Stage
   Mapper affiche.
   ```sh
   sudo tools/audio-prio.sh             # jusqu'au prochain démarrage
   sudo tools/audio-prio.sh --install   # à chaque démarrage (service systemd)
   sudo tools/audio-prio.sh --remove    # retirer le service
   ```
   Les cœurs sont choisis d'après la topologie de la machine : Stage Mapper,
   lancé par son `tools/run.sh`, tourne sur la première moitié des cœurs
   physiques (avec leurs hyperthreads : 0, 1, 4 et 5 sur l'Asus, 0 et 2 sur
   le portable de 2011) et laisse l'autre moitié à l'audio et à l'USB
   (`STAGE_MAPPER_CPUS=all` pour l'en empêcher). Les deux scripts affichent
   leur choix. Sur scène, `tools/run.sh --display_only` : la seule
   fenêtre du projecteur, sans la fenêtre de réglage (le mapping se règle
   avant, sans option).
4. Si des xruns reviennent : `pw-top` pendant le jeu (colonnes `BUSY` et
   `ERR` par client) pour voir qui déborde, ou une mesure complète (plus
   bas). Des xruns réguliers (toutes les N secondes, à la même phase)
   viennent d'une tâche périodique de la machine : `pw-profiler`, voir
   `doc/machine-live.md` §2.

### Mesurer une répétition

Pour savoir qui fait les xruns (TODO.md, « Performances du setup live ») :

```sh
python3 tools/mesure_live.py tlm+pg                     # jusqu'à Ctrl-C
python3 tools/mesure_live.py tlm+pg+sm --duree 600      # 10 minutes
```

L'étiquette nomme la configuration mesurée. Le script note l'état du
système au départ :
- gouverneur, SMT, quantum ;
- priorités des interruptions (USB de la Scarlett, cartes graphiques) ;
- applis lourdes ouvertes ;
- cœurs autorisés de tlm, Patch Grid et Stage Mapper.

Pendant le jeu, il relève chaque seconde `pw-top` et, pour le
processeur, l'occupation de chaque cœur, la fréquence, la température et
les ralentissements thermiques. À la fin, il écrit un résumé :
- temps de calcul moyen et pire de chaque client, face au budget d'un bloc ;
- xruns gagnés pendant la mesure ;
- température maximale et fréquence minimale ;
- occupation des cœurs.

Tout va dans `data/mesures/<date>-<étiquette>/` (`resume.txt`,
`contexte.txt`, `pw-top.log`, `systeme.csv`). Pour Stage Mapper, noter
aussi son profileur à l'écran (touche `p`).

### Le set : `tlm live`

```sh
tlm live                       # setlist de setlist.toml, morceaux songs/<nom>/<nom>.js
tlm live --clock               # avec Start, la clock et Stop vers les machines (clock = true)
tlm live --clock --record set.wav  # joue tout le set seul (mode auto), l'enregistre et quitte ; set.tsv : débuts de parties
```

Un écran dans le terminal, en couleurs fixes (truecolor : il ne dépend pas
du thème du terminal) :

```
 tlm live  ·  salle Petit Bain               Digitakt ●   PatchGrid ●   Sceno ○   DSP 9 %   xruns 0

  ▶ JOUE    Legume  ›  Verse   mesure 3/8    ● ● ● ○    128 bpm    01:42 / 04:10   ↻ BOUCLE   ⏭ Bardino

┌─ SETLIST ───────┐ ┌─ LEGUME ──────────────────────────────────────────────────────────────────┐
│                 │ │                    Intro   Verse          Chorus ↻    Break    Outro       │
│ Intro_jonathan  │ │                   ━━━━━━━ ━━━━━━━━╋────── ─────────── ──────── ─────────   │
│ Legume          │ │                                                                            │
│ Bardino         │ │ KICK                                                                       │
│ Charo           │ │   1  kick         █▅ █▅ █▅ █▅ █▅ █│▅ █▅ █▅ █▅ █▅ █▅ █▅ █▅ █▅ █▅ █▅ █▅ █▅   │
│ …               │ │ BASS                                                                       │
│                 │ │   ≈  Basse        ⣤⣶⣿⣶⣤⣀⣤⣶⣤⣶⣿⣶⣤⣀⣤⣶⣤⣶⣿⣶⣤⣀⣤⣶⣤⣶⣿⣶⣤⣀⣤⣶⣤⣶⣿⣶⣤⣀⣤⣶⣤⣶⣿⣶⣤⣀⣤⣶⣤   │
│                 │ │ MAIN                                                                       │
│                 │ │   2  hats         ▂▂▂▂▃▂▂▂▂▂▂▂▃▂▂▂▂▂▂▂▃▂▂▂▂▂▂▂▃▂▂▂▂▂▂▂▃▂▂▂▂▂▂▂▃▂▂▂▂▂▂▂▃▂   │
│                 │ │   3  lead muet    ▄▄  ▄▄  ▄▄  ▄▄  ▄▄  ▄▄  ▄▄  ▄▄  ▄▄  ▄▄  ▄▄  ▄▄  ▄▄  ▄▄   │
│                 │ │   ⇠  cycles.r                     │      ━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━   │
│                 │ │ MIDI → machines                                                            │
│                 │ │   4  mcBass       ▄▄▄▄▄▄▄▄▄▄▄▄▄▄▄▄│▄▄▄▄▄▄▄▄▄▄▄            ▄▄▄▄▄▄▄▄▄▄▄▄   │
└─────────────────┘ └────────────────────────────────────────────────────────────────────────────┘
┌─ RIG  ⚠ Sceno absent ─┐ ┌─ NIVEAUX ───────────────────────────────────────┐ ┌─ JOURNAL ─────────┐
│                       │ │                                                 │ │                   │
│ ORGUES   Charo        │ │ bus                       entrées / sorties     │ │ 01:30 · PatchGrid │
│ ALAN     Base         │ │ kick ▮▮▮▮▮▮▯▯  -12        cycles.r ▮▮▮▮▮▯▯▯  -18 │ │ 01:41 ✓ Bardino p │
│ Sceno    Legume/Verse │ │ bass ▯▯▯▯▯▯▯▯    ○ ↓4.5   out1     ▮▮▮▮▮▮▯▯  -12 │ │                   │
│                       │ │ main ▮▮▮▮▮▮▯▯   -9                              │ │                   │
└───────────────────────┘ └─────────────────────────────────────────────────┘ └───────────────────┘

 ↑↓ morceau   ←→ partie   ⏎ charger / sauter   ␣ jouer / arrêter   1…0 muets    l boucle   q quitter
```

Une couleur, un sens : **vert** ce qui joue, **ambre** ce qui est armé
(saut, boucle, morceau suivant, mode auto), **bleu** le panneau du morceau
et les touches, **magenta** les stems, **rouge** les alarmes (`CLIP`,
muet, suiveur absent, xruns).

- **En-tête** : la salle, les machines et les suiveurs tontonOSC
  (● branché, ○ absent), la charge DSP, les xruns.
- **Bandeau de transport** : l'état, le morceau, la partie, la mesure, les
  temps de la mesure qui avancent (● ● ● ○), le tempo, le temps écoulé.
  À droite, ce qui est armé : `↻ BOUCLE`, `→ Partie` (saut demandé),
  `AUTO`, `⏭ Morceau` (le suivant, « · fin de partie » avec `N`).
- **SETLIST** : les noms seuls ; fond vert pour le morceau qui joue, ambre
  qui clignote pour le suivant (ambre éteint pendant sa préparation),
  barre de fond pour le curseur des flèches, gris pour un morceau sans
  fichier.
- **Le morceau** (cadre bleu) : la frise des parties (partie en cours sur
  fond vert, saut demandé en ambre souligné, partie choisie avec ←→ sur
  fond gris-bleu) et l'avancement, puis la vue temporelle (ci-dessous).
- **RIG** : chaque emplacement des suiveurs et la dernière valeur envoyée
  (`—` : rien encore) ; ceux d'un suiveur absent en rouge. Absent veut
  dire que rien n'écoute à son adresse (le système répond « port
  injoignable ») ; il redevient présent après 3 s sans erreur. tontonOSC
  n'a pas de voie retour : un suiveur figé mais toujours à l'écoute passe
  pour présent. Sans suiveur dans le profil, pas de panneau.
- **NIVEAUX** : les vu-mètres des bus (avant les gains de la salle, avec
  la baisse du duck en magenta quand il agit : `↓4.5`), puis ceux des
  entrées et des sorties du profil matériel.
- **JOURNAL** : chargements, rechargements du fichier, erreurs, valeurs
  envoyées aux suiveurs.
- **Pied de page** : les touches, la navigation à gauche ; sans la place,
  les moins utiles en live disparaissent (toutes sont dans le tableau
  ci-dessous). Un message bref (confirmation, erreur de touche) prend leur
  place.

Sur un terminal de moins de 30 lignes, les lignes vides entre les blocs et
les marges des panneaux disparaissent ; dans le panneau du morceau, la
ligne vide sous la frise cède aussi la place à la vue temporelle quand
elle ne tient pas.

La **vue temporelle** range les sources par bus de mix, du grave à l'aigu
(kick, bass, les autres, main, puis `MIDI → machines`) : le nom du bus
sur sa ligne, puis une ligne par source en retrait, sans ligne vide.
Même axe de temps que la frise ; ce qui est joué est
en couleur, la tête de lecture en blanc (`│` là où rien ne joue), la suite
en gris.

- `1`…`0` : un **instrument** et sa touche de mute (`muet` en rouge quand
  il est coupé), avec la **densité de ses coups** sur tout le morceau (la
  tranche la plus chargée de l'instrument monte au plein) : tlm interroge
  Strudel sur tout le morceau en tâche de fond au chargement et après
  chaque enregistrement du `.js` (≈ 0,4 s, la ligne reste vide en
  attendant). Les conditions aléatoires (`degradeBy`, `sometimes`…) sont
  celles d'un passage. Une touche sans instrument le dit en bas de l'écran
  (un morceau fait seulement de stems, comme TJCLP, n'a rien à couper) ;
- `≈` : un **stem** et sa forme d'onde, en braille ;
- `⇠` : une **entrée audio** du profil matériel, et un trait dans les
  parties où `route(...)` / `Partie.route(...)` l'envoient dans ce bus
  (elle apparaît sous chaque bus qu'elle visite) ;
- `MIDI → machines` : les instruments joués en MIDI sur les machines, pour
  garder leurs mutes sous les yeux (leur son revient par une entrée).

Seuls les bus qui servent dans le morceau apparaissent. Sans la place, les dernières lignes laissent « … n lignes
de plus ».

Les vu-mètres : crête tenue une seconde, de −48 à 0 dBFS, ambre au-dessus
de −6, rouge au-dessus de −3, `○` sous −60 (rien n'arrive : câble, mauvais
port, morceau mal routé). `CLIP` reste allumé après un passage à 0 dBFS,
jusqu'à `c`. Les bus sont ceux de la salle : `venue/default.toml`
(la scène) envoie `bass` en sortie 1, `midhigh` et `main` en 2, `kick` en
4 ; `venue/mono.toml` (celle de `--hardware fallback`, ou `--venue mono`
en secours sur scène) les envoie tous en mono sur la sortie 1, avec leurs
vu-mètres séparés. Quand une partie change le bus d'une entrée
(`Partie.route(...)`), le journal le dit (« Pont : cycles.r → midhigh »).

| Touche | Action |
|---|---|
| ↑ ↓ (ou `k` `j`) | choisir un morceau |
| ← → (ou `h`) | choisir une partie |
| Entrée | sur un autre morceau : le charger (pendant le jeu, deux appuis : arrêter et charger) ; sur le morceau chargé : sauter à la partie choisie (à la barre de mesure suivante), ou la jouer à l'arrêt |
| Espace | jouer depuis le début de la partie choisie / arrêter |
| `l` | boucler la partie en cours, ou la libérer (à la fin du tour) |
| `a` | mode auto : à la fin du morceau, enchaîner sans blanc sur le suivant de la setlist (son nom clignote en ambre), comme l'« auto advance » d'elektron_player |
| `n` | pendant le jeu : enchaîner sur le morceau choisi dans la setlist à la fin de celui-ci (passe avant le mode auto ; `n` encore : annuler) |
| `N` | pareil, mais à la fin de la partie en cours (même si elle boucle) |
| `1` … `9`, `0` | couper le 1ᵉʳ … 10ᵉ instrument, ou le rendre (en AZERTY sans Maj : `&` `é` `"` …) |
| `z` … `p`, Maj+`z` … `y` | stutters (liste ci-dessous) ; la même touche relâche, une autre change de stutter (pendant le jeu) |
| `s` | finir le morceau en cassette stop (4 temps) |
| `!` | panique : tout arrêter, couper les voix, Stop et « all notes off » (CC 123) sur les 16 canaux de chaque machine |
| `c` | éteindre les témoins `CLIP` des vu-mètres |
| `q` ou Ctrl-C | quitter (deux appuis) |

**Manette USB au format SNES** : branchée avant ou pendant le set (tlm la
cherche toutes les secondes, le journal dit « manette … branchée »), elle
double le clavier.

| Bouton | Effet |
|---|---|
| croix ↑ ↓ ← → | comme les flèches : morceau, partie |
| Start | à l'arrêt : jouer le morceau choisi depuis la partie choisie (en le chargeant d'abord s'il ne l'est pas) ; pendant le jeu : cassette stop (`s`) |
| L | boucler la partie en cours, ou la libérer (`l`) |
| R | mode auto (`a`) |
| A (rouge) | stutter st4 (`z`) |
| B (jaune) | stutter st16 (`r`) |
| Y (vert) | stutter chop (Maj+`R`) |
| X (bleu) | stutter fall (Maj+`Z`) |
| Select | comme Entrée : sauter à la partie choisie, ou charger le morceau choisi (pendant le jeu, deux appuis : arrêter et charger) |

Lue par l'interface joystick de Linux (`/dev/input/by-id/*-joystick`),
avec les numéros de boutons des manettes SNES USB génériques (`081f:e401`) ;
une autre manette peut les avoir dans un autre ordre (`src/pad.rs`).

- **Reprendre** relance toujours la partie depuis son début, program
  changes et Start compris : la sélection reste sur la partie arrêtée.
- **La sélection suit la partie jouée** tant qu'on ne la déplace pas.
- **Les sauts** tombent sur la première barre de mesure qu'on peut encore
  annoncer aux machines (program changes envoyés à l'avance) ; la partie en
  cours s'arrête là.
- **Arrêter** envoie Stop et les note-off des notes tenues ; rien d'autre
  ne part.
- Le fichier du morceau chargé est **réévalué à chaque enregistrement**,
  comme avec `tlm play` (la structure, elle, au prochain chargement).
- Un morceau sans fichier dans `songs/` est grisé.
- **Chargement en tâche de fond** (≈ 1 s avec les stems) : l'écran et le
  son ne s'arrêtent pas. En mode auto, le morceau suivant se prépare
  pendant que celui-ci joue (ambre éteint, puis ambre qui clignote dans la setlist).
- **Enchaînement** (mode auto) : le suivant démarre à l'échantillon près à
  la fin du morceau, depuis sa première partie ; ses program changes partent
  en avance, puis Stop et Start recalent les machines au même instant, la
  clock continue sans trou. Couper le mode auto annule l'enchaînement, sauf
  s'il est déjà annoncé aux machines (dernières secondes). `n` et `N`
  enchaînent de la même façon, sur le morceau choisi.
- **Stutter** (essai) : la tranche qui commence sur la grille du stutter
  (multiple de sa longueur depuis le début de la partie) passe une fois,
  puis se répète jusqu'à ce qu'on rappuie. Le roll part en 1/8 et raccourcit
  de moitié toutes les 4 répétitions, jusqu'au 1/64. Le morceau continue
  dessous : au relâchement, on retombe en place. Chaque répétition peut
  changer de hauteur (la tranche relue plus vite ou plus lentement, comme
  un vinyle, sans changer la durée de la répétition), passer à l'envers ou
  être hachée (gate) :

  | Touche | Nom | Tranche | Effet |
  |---|---|---|---|
  | `z` | `st4` | noire | répétition simple |
  | `e` | `st8` | croche | répétition simple |
  | `r` | `st16` | double | répétition simple |
  | `t` | `st32` | triple | répétition simple |
  | `y` | `roll` | 1/8 → 1/64 | raccourcit de moitié toutes les 4 répétitions |
  | `u` | `rollup` | 1/8 → 1/64 | le roll qui monte d'un demi-ton par répétition (jusqu'à +12) |
  | `i` | `oct` | double | une répétition sur deux à l'octave |
  | `o` | `rise` | double | +1 demi-ton par répétition, jusqu'à +12 (avant un drop) |
  | `p` | `rev` | croche | une répétition sur deux à l'envers (la première) |
  | Maj+`z` | `fall` | 1/8 → 1/64 | le roll qui descend d'un demi-ton par répétition (jusqu'à −12) |
  | Maj+`e` | `back` | noire | le temps à l'envers (cymbale inversée) |
  | Maj+`r` | `chop` | double | la première moitié de chaque répétition (haché) |
  | Maj+`t` | `chip` | triple | à l'octave au-dessus |
  | Maj+`y` | `slow` | noire | à l'octave du dessous (la première moitié de la tranche) |

  Les presets sont dans `STUTTERS` (`crates/tlm-core/src/master_fx.rs`) :
  tranche, roll, suite de hauteurs, rampe, envers, gate.
- **Cassette stop** (essai) : la lecture ralentit jusqu'à l'arrêt sur 4
  temps, puis Stop (comme la fin du morceau). La sortie de tlm reste muette
  jusqu'au prochain lancement.
- Stutter et cassette stop prennent **toute la sortie de tlm** (samples,
  synthés, stems, entrées comme le Cycles), pas Patch Grid. Les machines
  continuent de recevoir la clock et leurs notes : seul leur son passe par
  l'effet.
- **Mutes** : les instruments sont les constantes `inst(...)` / `mc(...)`
  dont une ligne de jeu est active (pas les lignes commentées), puis les
  autres `id` à mesure qu'ils jouent. Couper est immédiat : plus rien ne
  part de cet instrument, ses notes MIDI tenues reçoivent leur note-off ;
  les sons déjà partis finissent (comme un mute Elektron). Les mutes durent
  jusqu'au changement de morceau.
- Au même instant, le MIDI part dans cet ordre : les note-off, puis Stop /
  Start / clock, puis le reste (une machine reçoit ses premières notes après
  le Start).
- **Notes tenues relâchées** à chaque changement de partie (pas quand une
  partie boucle), à la fin du morceau et à l'arrêt : un note-off pour chaque
  note MIDI encore tenue, à l'avance de la machine, juste avant le tick qui
  la fait changer de pattern ou son Stop. Une note qui déborde sur la
  partie suivante est donc coupée à la limite.
- **Retrig** (`release_retrig = true` dans le profil matériel, pour le
  Model:Cycles) : en plus, 10 ms après ce tick ou ce Stop, chaque note
  relâchée est rejouée 100 ms à vélocité 1, à peine audible. Contournement
  d'un défaut du Cycles (OS 1.13) : une note MIDI tenue au Stop ou au
  changement de pattern peut bourdonner sans fin, malgré son note-off (même
  150 ms en avance) et les CC 120 / 123 ; seul un nouveau trig sur la piste
  la coupe. Pas de retrig sur un canal où la partie suivante joue déjà une
  note (elle a relancé la piste), et une note jouée pendant le retrig n'est
  pas coupée par lui.

Autres options : `--gain`, `--no-audio`, `--quantum`, `--data`,
`--hardware`, `--venue` (voir [Profils de scène](#profils-de-scène--sorties-entrées-gains)).
Pour essayer sans la carte son ni les machines : `--hardware fallback`
(`hardware/fallback.toml` : la sortie audio de l'ordinateur, aucune
entrée, aucune machine MIDI ; Patch Grid et Stage Mapper, s'ils sont
ouverts, suivent comme avec `default`), ou un dossier de données à part
sans `hardware/` (rien de tout ça).

### Un morceau : `tlm play <fichier.js>`

```sh
tlm play ~/MJP/data/songs/Charo/Charo.js              # un morceau
tlm play ~/MJP/data/songs/Charo/Charo.js --from Mia   # à partir d'une partie (numéro ou nom)
tlm play examples/strudel/charo-a01.js      # un pattern seul, sans fin
```

- **Chaque enregistrement du fichier est réévalué** et s'entend environ
  0,3 s plus tard. En cas d'erreur, le message s'affiche et le code
  précédent continue de jouer.
- Changer le tempo, les parties ou leurs durées demande de relancer. Les
  patterns changent en direct, et les **stems** aussi (`.gain()`,
  `.mixbus()`, ajout ou retrait) : remixés en tâche de fond (≈ 1 s), puis
  repris à la même position avec un fondu de 20 ms (aussi dans `tlm live`).
- `samples(...)` aussi : un nom nouveau, un chemin changé ou un fichier
  qui manquait se charge à l'enregistrement (aussi dans `tlm live`).
- **Entrée** : sortir d'une partie en boucle (`.loop()`). La partie
  suivante démarre à la fin du tour en cours, ou du suivant si on appuie
  dans les derniers ~350 ms.
- **Ctrl-C** : arrêter (envoie Stop aux machines). Le morceau s'arrête seul
  à la fin de sa dernière partie.
- `--record fichier.wav` : enregistre ce qui est joué, **machines
  comprises** : les notes partent vraiment vers le Model:Cycles et son son
  revient par les entrées audio, comme dans `tlm live`. Le WAV est le mix
  des bus (somme stéréo de tous les bus, après les ducks et le routage
  `route(...)`, avant les gains de la salle), 24 bits à la fréquence de
  JACK, du départ du morceau à sa fin plus `--tail` secondes (défaut 2 :
  queues de réverb). Les boucles sont jouées une fois ; Ctrl-C arrête et
  garde ce qui est enregistré. Le son sort aussi sur les haut-parleurs ;
  incompatible avec `--no-audio` (qui débranche aussi les entrées). Le
  décalage du Cycles (MIDI → son → entrées) est enregistré tel quel.
- `--clock` : envoie aussi Start, la clock et Stop aux machines du profil
  matériel qui ont `clock = true`. Sans cette option, seuls les program
  changes des parties et les notes `.midi()` partent vers les machines.
- `--machines-only` : **seules les machines jouent**. tlm suit la structure
  du morceau et n'envoie que le MIDI (program changes, clock, notes
  `.midi()` et `mc(n)`), sans aucun son à lui : ni synthés, ni samples, ni
  stems. Avec `--record` et un profil qui n'a qu'une machine, pour
  enregistrer ses pistes (voir [Stems des machines](#stems-des-machines-digitakt-modelcycles-piste-par-piste)).
- `--gain` : gain de sortie en dB (défaut -6) ; `--no-audio` : ne relier
  aucun port audio ; `--seconds N` : arrêt au bout de N s ; `--quantum 128` :
  taille de bloc ; `--data <dossier>` (défaut `data`), `--hardware`,
  `--venue`.

La syntaxe est expliquée plus bas, dans [Écrire en Strudel](#écrire-en-strudel).

### Écouter des samples : `tlm samples [dossier]`

Liste tous les `.wav` et `.flac` du dossier (`samples/` par défaut) et de
ses sous-dossiers, pour comparer vite des samples courts.

- **Taper** filtre la liste sur le chemin (dossiers compris, sans tenir
  compte de la casse) : `sd` ; `bd,kick` = l'un **ou** l'autre ; `909+bd` =
  les deux. **Retour arrière** efface, **Ctrl-U** vide le filtre.
- **Espace**, **Entrée** ou **clic** : écouter ; un nouveau sample coupe le
  précédent. **Échap** coupe le son.
- **↑ ↓ PgUp PgDn Début Fin** ou molette : choisir. **Tab** : lecture à
  chaque déplacement (on défile en écoutant).
- En bas : la ligne à coller dans `samples({ … }, 'samples/')` (nom tiré du
  fichier, comme l'export ; chemin relatif à `samples/`), la durée et la
  forme d'onde. **Ctrl-Y** la copie dans le presse-papiers du bureau (X11, ou
  Wayland via XWayland) et par OSC 52 (terminaux qui le gèrent, ssh). Sous
  X11, le texte reste disponible tant que `tlm samples` tourne : coller
  avant de quitter. Sinon Maj + glisser pour sélectionner à la souris.
- **Ctrl-C** ou **Ctrl-Q** : quitter.
- Le son passe par le moteur et le profil matériel, sur le bus par défaut,
  au niveau de `s('…')` sans `.gain()` ; rien ne part en MIDI.
- `--gain` (−6 dB par défaut, comme `tlm live`), `--no-audio`, `--quantum`,
  `--data`, `--hardware`, `--venue` : comme pour `tlm play`.

### Profils de scène : sorties, entrées, gains

Conception : `doc/live-setup.md` §12. Deux fichiers, lus au démarrage
seulement (jamais pendant le jeu) :

```sh
tlm live                                     # hardware/default.toml et venue/default.toml : la scène
tlm live --venue mono                        # la scène, tout en mono sur la sortie 1 de la Scarlett
tlm live --hardware fallback                 # sortie par défaut de l'ordinateur, salle venue/mono.toml
tlm live --hardware actuel --venue 2voies    # hardware/actuel.toml, venue/2voies.toml
tlm ports --hardware actuel --venue 2voies   # vérifie les ports sans jouer
```

Un nom cherche `hardware/<nom>.toml` (ou `venue/`), un chemin
`.toml` est pris tel quel. La salle est celle de `--venue`, sinon celle
que nomme le profil matériel (`venue = "mono"`), sinon
`venue/default.toml`. Sans `hardware/default.toml` : stéréo sur les
deux premières sorties physiques, aucune machine (pratique pour essayer).
`hardware/fallback.toml` fait la même chose sous un nom : `--hardware
fallback` joue tous les bus en mono (sa salle : `venue/mono.toml`) sur la
sortie par défaut du système (`out1 = { default = true }`), des deux
côtés : celle des réglages du son de GNOME, Scarlett ou non (vérifier :
`tlm ports --hardware fallback`). Les programs et `.midi(…)` sont signalés puis
ignorés.
Un ancien `data/setup.toml` seul est refusé : ses `[[machine]]` vont dans
le profil matériel (à recopier à la main, modèle dans `profile.rs`,
`DEFAULT_HARDWARE`).

**Profil matériel** (ce qui est branché) :

```toml
venue = "mono"                          # salle prise sans --venue (défaut : venue/default.toml)

[audio]
client_name = "tontonLiveMachine"      # nom du client JACK

[audio.inputs]                          # ports d'entrée de tlm
machines_mix = { port = "Scarlett.*:capture_AUX2" }

[audio.outputs]                         # ports de sortie de tlm (mono)
out1 = { port = "Scarlett.*:playback_AUX0" }
out2 = { port = "Scarlett.*:playback_AUX1", gain_db = -3.0 }
casque = { physical = 1 }               # 1er port physique
ordi = { default = true }               # sortie par défaut du système (ses canaux G et D)

[sources]                               # d'où vient le signal, pas ce qu'il contient
"machines.mix" = { input = "machines_mix" }   # une source par entrée

[default_routing]                       # bus de chaque source, si le morceau ne dit rien
"strudel" = "bus.midhigh"               # tout ce que joue tlm (source interne, toujours là)
"machines.mix" = "bus.midhigh"

[[machine]]                             # machines MIDI, comme l'ancien setup.toml
name = "Digitakt"
port = "digitakt"
# channel, clock, clock_advance_ms, program_lead_ms, release_retrig, patches

[followers.PatchGrid]                   # suiveur piloté en tontonOSC (facultatif, autant qu'on veut)
address = "127.0.0.1:9000"              # où il écoute (UDP)
lead_ms = 30.0                          # avance sur le son : sa latence (défaut 0)
slots = ["ORGUES", "ALAN", "MAZ"]       # ses emplacements (noms des en-têtes de parties)
```

- `port` est une regex sur les noms PipeWire (`tlm ports` les liste) : elle
  doit désigner **exactement un** port. Plusieurs : tlm refuse de démarrer.
  Aucun (appareil absent) : il joue sans, et le signale.
- `gain_db` d'une sortie : gain numérique, appliqué avant le port. Il ne
  peut pas dépasser 0 dBFS : un appareil qui atténue en aval (le Digitakt
  reçoit l'USB à −24 dB) se règle sur l'appareil, pas ici. Les entrées n'ont
  pas de gain.
- `physical = n` dépend de l'ordre de branchement (avec le Digitakt en USB,
  `physical = 1` est son entrée USB) : préférer une regex sur scène.
- `default = true` (sorties seulement) : la sortie par défaut de PipeWire,
  lue au démarrage dans `pw-dump`, reliée à ses deux premiers canaux.
- Le `--gain` des commandes reste le gain de ce que joue tlm (pas des
  entrées).

**Profil de salle** (les bus vers les sorties) :

```toml
[map]
"bus.kick"    = [{ out = "out1", gain_db = -3.0 }]
"bus.bass"    = [{ out = "out1", gain_db = -3.0 }]
"bus.midhigh" = [{ out = "out2" }]
"bus.main"    = [{ out = "l", side = "l" }, { out = "r", side = "r" }]   # au casque, en stéréo
```

- Les bus sont stéréo, les sorties mono. `side` : `"mono"` (défaut,
  (G+D)/2), `"l"` ou `"r"`. Une entrée est mono : elle est pareille des deux
  côtés.
- Plusieurs bus sur une sortie s'additionnent (et le graphe additionne
  aussi ce que Patch Grid envoie sur le même port).
- Une sortie inconnue du profil matériel est refusée ; une source sans bus,
  ou un bus sans sortie, est signalé (pas entendu). 8 bus au plus.
- Les morceaux choisissent le bus de chaque piste, stem et entrée dans le
  `.js` : voir [Bus de mix](#bus-de-mix-ajout-de-tlm).

## Rendre un WAV (sans carte son)

Stéréo, 48 kHz, 24 bits. `data/renders/` est un bon endroit (non versionné).

```sh
# Hors ligne, déterministe (même code → même fichier au bit près) : le
# morceau entier (boucles jouées une fois), ou --cycles cycles (défaut 8)
# pour un pattern seul
tlm play ~/MJP/data/songs/Charo/Charo.js --render data/renders/Charo-strudel.wav
tlm play examples/strudel/charo-a01.js --render data/renders/a01.wav --cycles 4

# En FLAC : rendre en WAV, puis convertir (--render n'écrit que du WAV)
ffmpeg -i data/renders/Charo-strudel.wav -c:a flac data/renders/Charo-strudel.flac
```

Ces rendus ne contiennent pas le son
du Model:Cycles (seulement les messages MIDI) : pour l'avoir, jouer le
morceau en vrai et l'enregistrer, `tlm play <fichier.js> --record
data/renders/X.wav` (voir « Un morceau »).

`--render` affiche aussi ce que coûtent les requêtes à Strudel (en %
du temps joué).

La dernière ligne affiche la crête en dBFS et signale l'écrêtage : baisser
alors `--gain` (défaut -6 dB).

`--render` prend les machines du profil matériel
(`--hardware`, sinon `hardware/default.toml`) ; le WAV reste le mix
stéréo de tlm, sans les profils de salle. Avec `--render`, les options du
jeu en direct (`--record`, `--clock`, `--from`, `--no-audio`, `--seconds`,
`--machines-only`, `--venue`) sont refusées.

## Consulter

```sh
tlm ports                                    # ports audio et MIDI visibles, profil vérifié
```

## Importer depuis les machines (retiré)

L'import des dumps du Digitakt (`.dtprj`) et du Model:Cycles (`.mcprj`),
celui des songs d'elektron_player et l'export vers Strudel ont servi à la
migration, finie le 2026-11-26 : `songs/*/*.js` est la source de
vérité. Ils ont été retirés du code (tag git `fin-migration` pour les
retrouver). Ce qu'on sait des formats est dans
[`doc/elektron-retro-ingenierie.md`](doc/elektron-retro-ingenierie.md).

Reste un petit outil autonome pour explorer un backup du Digitakt :

```sh
python3 -I tools/dtprj/dtprj_dump.py "MJP DG4.dtprj"           # patterns : trigs, longueurs, volumes
python3 -I tools/dtprj/dtprj_dump.py "MJP DG4.dtprj" A01 F10   # grilles de trigs et samples
python3 -I tools/dtprj/dtprj_dump.py "MJP DG4.dtprj" --raw out.bin
```

## Écrire en Strudel

Le code est du [Strudel](https://strudel.cc) : tout ce qui marche dans la
REPL de strudel.cc marche ici pour les patterns (mini-notation, `stack`,
`.fast`, `.every`, labels `kick:`, `$:`, `setcpm`, `all`…). Un cycle vaut
une mesure de 4 noires : `setcpm(155/4)` pour 155 BPM.

**Samples.** Déclarés comme dans Strudel, avec des chemins relatifs au
dossier de données (`~/MJP/data`). WAV ou FLAC ; la banque du bundle est en
FLAC (deux fois plus légère, sans perte, chargée aussi vite) :

```js
samples({ kick: 'Kicks/Su-Kick9.flac', hh: ['hh1.flac', 'hh2.flac'] }, 'samples/')
s("kick*4, hh*8")             // `n` choisit dans une liste : s("hh").n("0 1")
```

Contrôles des samples : `s`, `n`, `gain`, `velocity`, `pan`, `speed`,
`begin`, `end`, `clip`, `cut` (une voix par groupe, comme une piste du
Digitakt), et les filtres ci-dessous. Niveaux comme superdough : `gain` vaut
0,8 par défaut, et sans `pan` le sample sort tel quel (un sample mono à
plein niveau des deux côtés). `pan` suit le `StereoPannerNode` de Web Audio :
un sample mono à puissance constante (−3 dB par côté au centre), un sample
stéréo dont un canal passe dans l'autre.

`note` (ou `freq`) transpose un sample comme sur strudel.cc : **`c2` = sa
hauteur d'origine**, `c3` une octave au-dessus, `g1` une quarte en dessous
(la vitesse de lecture change, la durée aussi). Avec `speed`, les deux se
multiplient.

```js
s("bass*8").note("c2 c2 c2 eb2 c2 c2 g1 bb1")   // une mélodie avec un seul sample
```

**Synthés**, comme ceux de strudel.cc (superdough) :

```js
note("c2 eb2 g2").s("sawtooth")          // aussi "square", "triangle", "sine" (saw, sqr, tri, sin)
note("c4 e4").attack(.1).decay(.2).sustain(.5).release(.3)   // ADSR
s("sawtooth").n(4)                       // 4 partiels seulement (plus doux)
note("c2").s("saw").lpf(400).resonance(12).lpenv(3).lpdecay(.2)  // filtre et son enveloppe
note("g5").s("sine").fm(6).fmh(3.5).fmdecay(.4).fmsustain(0)     // FM
```

- Sans `s`, une note joue un **triangle** ; sans `note`, la note 36 (do 2).
- Gain par défaut 0,8 et synthés baissés de ×0,3, comme superdough.
- **Filtres** (synthés et samples) : `lpf`/`cutoff` + `resonance` (en dB),
  `hpf` + `hresonance`, `bpf` + `bandq` ; enveloppes `lpattack`…`lprelease`,
  `lpenv` (octaves), `hp…`, `bp…`, `fanchor` ; `ftype('24db')`.
- **FM** : `fm` (indice), `fmh` (rapport), `fmwave`, enveloppe
  `fmattack`…`fmrelease` (`fmenv('lin')` pour une courbe droite) ;
  `fm2`, `fmh2`… pour un 2ᵉ opérateur qui module le 1ᵉʳ ; matrice `fmiIJ`.
  4 opérateurs au plus (8 dans superdough).
- **Hauteur** : `penv` (demi-tons) + `pattack`…`prelease`, `panchor`,
  `pcurve` ; vibrato `vib` (Hz) + `vibmod` (demi-tons).

**Effets** (synthés et samples), comme superdough :

```js
.shape(.5)   .distort("2:.5:fold")   .crush(6)   .coarse(4)   .postgain(1.2)
.delay(.4).delaytime(.25).delayfeedback(.6)    // ou delaysync (cycles, 3/16 par défaut)
.room(.5).roomsize(4).roomlp(8000).roomdim(500).roomfade(.2)
.orbit(2)                                      // bus d'effets (1 par défaut, 8 en tout)
kick: s("bd*4").duckorbit(2).duckattack(.2).duckdepth(.9)   // sidechain : fait pomper l'orbit 2
```

- Délai et réverb appartiennent à l'**orbit** : tous les sons d'un orbit
  partagent les mêmes, et la dernière note qui les règle gagne (comme
  superdough). `duckorbit` baisse le volume des orbits visés à chaque note,
  puis le remonte en `duckattack` secondes.
- `distorttype` : scurve, soft, hard, cubic, diode, asym, fold, sinefold,
  chebyshev (ou leur numéro).
- **Réverb** : même durée, même assombrissement et même niveau que
  strudel.cc, mais calculée autrement (réseau de délais au lieu d'une
  convolution, trop gourmande) : le grain peut différer un peu. `ir` (réponse
  impulsionnelle chargée) n'est pas joué.
- Pas encore joués (ignorés sans message) : tremolo, phaser, compresseur,
  `djf`, `vowel`, bruits, `supersaw`, LFO de filtre, filtre `ladder`
  (remplacé par un 12 dB avec un avertissement).

Exemples : `examples/strudel/synths.js`, `examples/strudel/fm-filtres.js`,
`examples/strudel/effets.js`.

**MIDI.** `.midi('MC')` envoie les notes à la machine `MC` du profil matériel
(`.midi()` : la première). `note` (ou `n`), `midichan`, `velocity`,
`ccn`/`ccv` (0…1) et `progNum` comme dans Strudel. Les notes sont avancées
du `clock_advance_ms` de la machine.

**Instruments** (ajout de tlm) : un son défini une fois, qu'on appelle dans
les parties avec son jeu.

```js
const kick   = inst(x => x.s('su_kick9').cut(1))       // un sample
const fmBass = inst(x => x.s('triangle').fm(.9).shape(.5))  // de la synthèse
const mcBass = mc(5, { pitch: -24 })                    // piste 5 du Model:Cycles, en MIDI
kick("x*4")
mcBass("b1 ~ a1 bb1")                                   // notes à la hauteur entendue
// fmBass("b1 ~ a1 bb1")                                // commenter / décommenter pour choisir
```

- `inst(fonction)` : la fonction habille le jeu reçu (tout ce qui marche sur
  un pattern Strudel : `.s`, `.lpf`, `.room`…).
- L'instrument prend une chaîne de mini-notation ou un pattern : `x` = un
  coup sans note, un nom (`bb1`) ou un nombre = une note, ou un pattern de
  contrôles (`note(…)`, `s(…)`…). Les noms deviennent des nombres MIDI :
  `.add(note(5))` transpose après coup.
- `mc(piste, { pitch })` : piste du Cycles (canal = piste) sur la machine
  `MC`. Le Cycles joue la note 60 au PITCH du son, chaque demi-ton autour le
  transpose. Avec `pitch` (celui du son), les notes s'écrivent à la hauteur
  entendue ; sans, en notes MIDI. Un `x` envoie 60 : pour les percussions,
  `mc(1)` suffit, et `.add(note(-10))` les accorde. Vélocité 100 par défaut,
  celle d'un trig.
- La durée d'une note MIDI est la place de son pas : avec GATE allumé sur le
  Cycles, `x*4` tient une noire, `x ~ ~ ~` une double croche.
- **Nom** : `const mcBass = mc(…)` (ou `inst(…)`, avec `const`, `let` ou
  `var`) donne à ses notes l'id `mcBass`, pour les bus de mix, sans écrire
  `.id`. `.id('autre')` sur le jeu le remplace : `mcBass(riff).id('riff')`.

Exemple complet et mode d'emploi : `songs/Fuministe_v3/Fuministe_v3.js` et
[`MORCEAUX.md`](MORCEAUX.md).

**Morceau** (ajout de tlm) : chaque partie se décrit à un seul endroit
(nom, durée, patterns des machines, jeu) ; `song` n'est que leur ordre.

```js
const Int = part('Int', 8, { Digitakt: 'F15', MC: 'F15' })   // les machines seules
const Chr = part('Chr', 16, { Digitakt: 'A01', MC: 'A01' },
  s("kick*4").cut(1),
  s("~ snare").cut(7),
)
const Out = part('Out', 1/4, { Digitakt: 'A01' }, s("kick")).bpm(150)  // 1 noire à 150 BPM
const ChrFin = Chr.programs({ MC: 'A02' })   // le même refrain, le Cycles sur A02
const Mia = part('Mia', 8, { Digitakt: 'A03' }, Chr)   // une autre partie, qui joue comme Chr

song('Charo', Int, Chr.loop(), Chr, ChrFin, Out)   // .loop() : ce passage rejoué jusqu'à Entrée
  .stems(stem('songs/Charo/DRUMS.flac').gain(0.9))
```

- `part(nom, cycles, { machines }, jeu…)` : la durée est en cycles
  (mesures) et doit tomber sur des noires entières (`1/4` = une noire). Le
  jeu (un ou plusieurs patterns) est empilé ; sans jeu, la partie ne fait
  que lancer les patterns des machines. Une partie à la place du jeu
  (`part('Mia', 8, { … }, Chr)`) joue comme elle : le même pattern, que
  Mia continue si elle suit Chr. Sans `.bpm()`, la partie prend le tempo de
  `setcpm`.
- `{ Digitakt: 'A01', MC: 'A01' }` : program changes de la partie, comme
  `programs` dans les songs TOML (pattern Elektron, nom de patch ou
  numéro) ; envoyés en avance. Une entrée par machine : chacune suit ses
  patterns. Facultatif.
- Un nom qui n'est **pas une machine** est un **emplacement d'un suiveur**
  (`slots` d'un `[followers.<nom>]` du profil matériel), et sa valeur un nom
  que le suiveur connaît : l'état d'une ligne du rack de Patch Grid, un
  programme de visuels de Stage Mapper. Exemple :
  `{ MC: 'A01', ORGUES: 'Charo', Sceno: 'Charo/Intro' }`.
  - Écrire les noms tels que le suiveur les connaît : tlm n'a pas de table
    de correspondance.
  - Les valeurs **se cumulent** : une partie qui ne cite pas un emplacement
    lui laisse sa valeur. Au saut vers une partie, l'emplacement prend la
    valeur cumulée depuis le début du morceau.
  - Elles partent en tontonOSC (`doc/tonton-osc.md`) `lead_ms` avant la
    partie, avec la liste de ce qu'il faut précharger et la position dans
    la partie. Le journal de `tlm live` affiche chaque changement.
  - Un nom qui n'est ni une machine ni un emplacement est ignoré, avec un
    avertissement au chargement.
  - **Scéno** : `Sceno: '<Morceau>/<programme>'`, un programme de
    `~/MJP/data/songs/<Morceau>/programmes.xml` (format : README de Stage
    Mapper). Un passage rejoué avec d'autres visuels (la vidéo du morceau
    reprend à un autre endroit) est une copie :
    `const Ver_2 = Ver.programs({ Sceno: 'Jonathan/Ver 2' })`, écrite dans
    `song(...)` à la place de `Ver`. Le son ne change pas.
- `.bpm()`, `.loop()`, `.programs({...})` (program changes en plus ou à la
  place) rendent une **copie** de la partie : `Chr.loop()` dans `song(...)`
  ne fait boucler que ce passage, `Chr.programs({ MC: 'A02' })` est une
  autre partie.
- `song(nom, partie, …)` : l'ordre des parties. Une partie peut revenir
  plusieurs fois. L'ancienne forme `part(nom, cycles, pattern).programs({...})`
  écrite dans `song(...)` (celle de l'export) marche toujours.
- Chaque partie compte ses cycles depuis son début. Les tours d'une boucle
  continuent le compte (`"<a b>"` alterne d'un tour à l'autre), et une partie
  qui reprend **le même pattern** que la précédente le continue au lieu de le
  recommencer (comme le moteur).
- `stem(fichier)` : piste audio jouée d'un bout à l'autre du morceau ;
  `.gain()` linéaire, `.mixbus('bass')` (voir plus bas). Les stems d'un bus
  se mixent en **mono** (chaque bus sort en mono sur son canal) : un stem
  stéréo est replié en (G + D) / 2 avec un avertissement ; pas de `.pan()`.
  Convertir les stems une fois pour toutes :
  `tools/stems-48k.sh --mono`.
- **Filtres et égalisation d'un stem**, pour l'insérer dans le mix. Valeurs
  **fixes sur tout le morceau** (pas de pattern, pas de balayage) ;
  appliqués au mixage des stems, donc **aucun coût en direct**, et un
  changement s'entend ≈ 1 s après l'enregistrement, sans coupure. La forme
  d'onde de `tlm live` montre le son filtré.
  - Filtres de Strudel, mêmes formules que sur strudel.cc (Web Audio) :
    `.lpf(f)` passe-bas, `.hpf(f)` passe-haut, `.bpf(f)` passe-bande ;
    résonance `.lpq(dB)`, `.hpq(dB)`, `.bpq(Q)` (1 par défaut), ou en une
    fois `.hpf('80:6')` ; `.ftype('24db')` double la pente des trois
    (12 dB/oct par défaut). Noms longs aussi : `cutoff`, `hcutoff`,
    `bandf`, `resonance`, `hresonance`, `bandq`. Toujours appliqués dans
    l'ordre de superdough (passe-bas, passe-haut, passe-bande), quel que
    soit l'ordre écrit.
  - Égalisation, **extras de tlm** (pas dans Strudel), appliquée après,
    dans l'ordre écrit, autant de fois que voulu :
    `.peak(f, dB, Q = 1)` cloche (creuser ou bomber une zone),
    `.notch(f, Q = 1)` coupe-bande (un ronflement, une résonance ; Q
    grand = trou étroit), `.lowshelf(f, dB)` et `.highshelf(f, dB)`
    plateaux sous ou au-dessus de `f` (la moitié du gain à `f`).
  ```js
  stem('songs/Charo/audio/GTR.flac').gain(.2).mixbus('midhigh')
    .hpf(150).ftype('24db')      // laisse le bas à la basse et au kick
    .peak(2500, -3, 1.5)         // dégage la place de la voix
    .highshelf(9000, -2)
  ```
- `.id('kick')` : nomme une piste, comme un label (les bus de mix s'en
  servent).
- `.first(4)` / `.notFirst(4)` : conditions 1ST et !1ST d'Elektron. Ne joue
  que pendant les 4 premiers cycles de la partie (le premier tour d'une
  boucle de 4 cycles), ou seulement après. Une partie qui continue la
  précédente continue ce compte.
  Les instruments se nomment seuls (voir « Instruments »).
- **Noms et fichiers entre apostrophes** (`'Int'`) : entre guillemets
  doubles, Strudel en fait de la mini-notation.

### Bus de mix (ajout de tlm)

Chaque piste choisit son bus de sortie (`bus.kick`, `bus.bass`,
`bus.midhigh`… : ceux du profil de salle), comme le prévoit
`doc/live-setup.md`. Rien d'écrit : le bus du profil matériel pour
`strudel`.

```js
mixbuses({ kick: /kick|bd/, bass: /[bB]ass/ })      // bus par id (regex), pour tout le code
route({ 'cycles.l': 'kick', 'cycles.r': 'bass' })   // entrées du profil matériel vers un bus

const kick = inst(x => x.s('bd'))                    // id 'kick' → bus.kick
const lead = inst(x => x.s('saw').room(.3).mixbus('midhigh'))
const Pont = part('Pont', 8, kick("x*4"), lead("c4 e4"))
  .route({ 'cycles.r': 'midhigh' })                  // dans le pont, le Cycles R fait la guitare

song('Fuministe', Couplet, Pont)
  .stems(stem('songs/Fuministe/basse.flac').mixbus('bass'))
```

- `.mixbus('kick')` (ou `'bus.kick'`) : le son direct de la piste va sur ce
  bus. Les retours de délai et de réverb de son orbit vont sur le bus de la
  dernière note qui y envoie ; le sidechain (`duckorbit`) touche tous les bus
  de l'orbit. (`bus` est déjà un contrôle de Strudel, les bus de modulation :
  d'où ce nom.)
- `mixbuses({ bus: regex })` : bus des pistes d'après leur `id` (label,
  `.id()`, nom de l'instrument). La première règle qui attrape gagne ;
  `.mixbus()` passe avant. Les regex respectent la casse.
- `route({ source: bus })` : pour tout le morceau, les sources du profil
  matériel (`cycles.l`, `machines.mix`…) ; `Partie.route({...})` pour une
  partie (rend une copie, comme `.loop()`). Une source absente du profil
  actif est ignorée : le même fichier marche avant et après la migration
  (pas de bloc de repli à écrire).
- Un bus absent du profil de salle est signalé ; la piste part sur le bus
  de `strudel`. En rendu WAV (`--render`), tous les bus sont mixés.
- Changer `route(...)` ou les parties demande de relancer ; les
  `.mixbus()`, `mixbuses()`, `duck()` et les stems changent en direct.

#### Sidechain entre bus : `duck(...)`

```js
duck({ bass: { by: 'kick', depth: .4, release: .12, threshold: -24 } })
duck({ bass: 'kick' })                 // réglages par défaut
```

Le bus `bass` baisse quand le bus `kick` joue. Le ducker écoute l'**audio**
du bus `kick` (entrées des machines comprises, donc les kicks du Digitakt et
du Cycles) et baisse **tout** le bus `bass` : samples, synthés, stems et
entrées.

- `by` : le bus écouté (obligatoire).
- `depth` (0,5 par défaut) : la baisse au plus fort, de 0 (rien) à 1
  (silence) ; 0,4 ≈ −4,4 dB, 0,5 ≈ −6 dB.
- `threshold` (−24 dB par défaut) : niveau crête du bus écouté qui donne
  toute la profondeur ; plus bas, la baisse est proportionnelle.
- `release` (0,12 s par défaut) : la remontée, à 95 % en ce temps. À 155
  BPM, une noire dure 0,39 s : de 0,1 à 0,15 s, la basse respire sans pomper.
- La baisse s'installe en 1 ms environ, sans anticipation : l'attaque du
  kick passe avant que la basse descende, comme avec un vrai compresseur.
- Un bus inconnu du profil de salle, ou un bus qui s'écoute lui-même, est
  signalé et ignoré. Plusieurs bus peuvent écouter le même.
- Dans la vue du mix de `tlm live`, l'en-tête du bus baissé montre la
  baisse la plus forte de la dernière seconde (`↓ -4.5 dB ← kick`).
- En rendu WAV (`--render`), tous les bus sont mixés en un : pas de
  duck.
- Pour un seul son de tlm baissé par les notes d'un autre, il reste le
  `duckorbit` de Strudel (orbits seulement, sans les stems ni les entrées).

#### Volume d'un morceau : `song(…).gain(…)`

```js
song('MoinsDeMecsCis', Intro, Couplet).stems(…)
  .gain(.9)                     // toute la sortie de tlm sur ce morceau (−0,9 dB)
  .gain({ bass: .8, kick: .9 }) // bus par bus ; se multiplie au précédent
```

Pour équilibrer les morceaux du set entre eux sans retoucher le Cycles, les
stems et les patterns un par un.

- Gain **linéaire**, comme `.gain()` partout : 0,9 ≈ −0,9 dB, 0,8 ≈ −1,9 dB,
  0,7 ≈ −3,1 dB, 0,5 ≈ −6 dB.
- Touche **tout ce qui sort de tlm** sur le bus : patterns, stems, et les
  machines qui entrent par la Scarlett (Cycles, Digitakt). Pas Patch Grid,
  qui sort sans passer par tlm. Appliqué après les ducks et avant les
  effets de scène ; compris dans `--record`.
- Il change avec le morceau, y compris en enchaînement auto, et à la
  réévaluation du `.js` : un glissement sur un bloc (2,7 ms), sans clic.
  Un morceau sans `.gain()` revient à 1.
- Un bus inconnu du profil de salle est signalé et ignoré. En rendu WAV
  (`--render`), seul le volume de tout le morceau compte (les bus y sont
  mixés en un).

### Effets de scène : `fx("…")` (ajout de tlm)

Les effets des touches de `tlm live` (stutter, cassette stop), programmés
dans le morceau, sur une ligne de jeu à part :

```js
fx("<~!15 [~@3 roll]>")   // roll sur le dernier temps d'une partie de 16 cycles
fx("<~!7 [~ st16]>")      // stutter 1/16 sur la 2ᵉ moitié du 8ᵉ cycle
fx("<~!3 tape>")          // cassette stop sur tout le dernier cycle
```

- Chaque évènement lance son effet à son début, **à l'échantillon près**
  (sans recalage sur la grille, contrairement aux touches), et le relâche
  à sa fin : la durée de l'évènement est celle de l'effet.
- Les noms : ceux des stutters (`st4` `st8` `st16` `st32` `roll`
  `rollup` `oct` `rise` `rev` `fall` `back` `chop` `chip` `slow`, tableau
  de `tlm live` plus haut), et `tape` (cassette stop sur la
  durée de l'évènement). Contrairement à la touche `s`, `tape` ne stoppe
  pas la lecture : c'est un effet de style. À la fin de l'évènement, le son
  repart en direct (freinage puis retour sur la partie suivante), et en
  mode auto le morceau suivant s'enchaîne normalement. Un nom inconnu
  est signalé et ignoré.
- Dans une partie, comme les autres lignes : `part('Chr', 16, {…}, …,
  fx("<~!15 [~@3 roll]>"))`. `.first(4)`, `.notFirst(4)` et les
  transformations de Strudel marchent comme sur n'importe quel pattern.
- Comme les touches : toute la sortie de tlm, pas Patch Grid. Sur
  strudel.cc, `fx` n'existe pas.

## Fichiers à éditer à la main

Dans le dossier de données (`~/MJP/data`) :

| Fichier | Contenu |
|---|---|
| `hardware/<nom>.toml` | Profil matériel : ports audio (regex), gains de calibration, sources, routage par défaut, machines MIDI (port, canal, clock, avances, noms de patch). Lu au démarrage. |
| `venue/<nom>.toml` | Profil de salle : bus → sorties, avec gains. Lu au démarrage. |
| `setlist.toml` | Ordre du set. |
| `songs/<Nom>/<Nom>.js` | Morceaux en Strudel : la source de vérité du set. |
| `examples/strudel/*.js` | Exemples de code Strudel. |

## Rendus de référence (non-régression du son)

```sh
cargo test -p tlm-app --test rendus                 # compare (fait aussi partie de cargo test --workspace)
TLM_BLESS=1 cargo test -p tlm-app --test rendus     # regénère les références (ffmpeg requis)
```

Chaque morceau de `tests/rendus/` est rendu par `tlm play --render`, puis
comparé, échantillon par échantillon, à `tests/rendus/reference/<nom>.flac`
(24 bits, sans perte). **Aucun écart n'est toléré.**

| Morceau | Ce qu'il teste |
|---|---|
| `synthes.js` | formes d'onde, ADSR, partiels, enveloppe de hauteur, vibrato |
| `filtres-fm.js` | passe-bas, passe-haut et passe-bande, et leurs enveloppes ; FM à 1 et 2 opérateurs |
| `effets.js` | délai, réverb, `duckorbit`, shape, distort, crush, coarse, postgain |
| `samples.js` | lecture (défauts de superdough), `cut`, `note`, `speed`, `begin`/`end`, `clip`, `pan` d'un sample mono et d'un stéréo, liste et `n` |
| `parties.js` | `song`/`part`/`inst`, motif continué d'une partie à l'autre, `.bpm`, `.first`/`.notFirst`, `.loop` |
| `stems.js` | stems calés sur les parties, à travers un changement de tempo ; leurs filtres et leur égalisation |

- **Une chose par cycle ou par partie** (en tête de chaque fichier). En cas
  d'échec, le message donne l'instant du premier et du dernier écart, l'écart
  maximal en LSB et le chemin du rendu (`target/tmp/<nom>.wav`) à écouter ou à
  comparer.
- Le test échoue aussi si le rendu **avertit** : un sample introuvable
  donnerait sinon une référence silencieuse.
- **Les morceaux sont autonomes**, sans `data/` ni profil matériel. Ils ne
  dépendent d'aucun morceau du set : on peut changer le set sans toucher aux
  tests.
- **Pour en écouter un**, donner son dossier comme dossier de données (ses
  samples sont dans `tests/rendus/samples/`, et sans `hardware/` la sortie
  est stéréo sur les deux premières sorties de la carte) :
  `tlm play tests/rendus/samples.js --data tests/rendus`.
- **Les sons des tests** viennent de `tests/rendus/sons.py` (kick et note
  synthétiques, nappe en stem). Les refaire change les références.
- **Après un changement de son voulu** (un effet corrigé, un nouveau défaut),
  regénérer les références et les commiter avec le changement. Le diff des
  `.flac` signale les morceaux touchés.
- **Pas couvert** : les bus de mix et `duck(...)` (le rendu WAV mixe tous les
  bus en un), le MIDI et les program changes, les entrées des machines.

## Mettre à jour Strudel

```sh
tools/strudel/fetch.sh     # télécharge Strudel depuis npm (sans Node) dans crates/tlm-strudel/js/
```

Changer la version en tête du script.

## Patterns du Model:Cycles utilisés

```sh
python3 tools/mc_patterns.py                # → data/mc-patterns.html
python3 tools/mc_patterns.py -o pats.html   # ailleurs
```

Page HTML des 128 patterns A01…H16, banque par banque : en face de chacun,
les morceaux (tous les `songs/*/*.js`, anciennes versions comprises)
et leurs parties qui le choisissent (`{ MC: 'A05' }`, ou
`.programs({ MC: … })`). Statut : **setlist** (un morceau de
`setlist.toml` s'en sert), **ancien** (seulement des fichiers hors
setlist), **libre**. Les lignes commentées ne comptent pas ; une partie
absente du `song(...)` est barrée.

## Rendre la setlist pour la partager : `tools/render_setlist.py`

Chaque morceau de `setlist.toml` est **joué en temps réel par la
chaîne live** (`tlm play <morceau>.js --clock --record`) : Model:Cycles
par les entrées audio, profil matériel par défaut, mêmes volumes que sur
scène. Tout est rejoué à chaque fois (un réglage changé sur le Cycles ne se
voit pas dans les `.js`). Les `*_backup` sont rendus aussi, pour comparer.

```sh
python3 tools/render_setlist.py                         # toute la setlist (≈ 1 h)
python3 tools/render_setlist.py --only Jonathan DPALST_rave
python3 tools/render_setlist.py --from Charo            # reprendre après un Ctrl-C
python3 tools/render_setlist.py --step                  # Entrée avant chaque morceau
python3 tools/render_setlist.py --dry-run               # liste ce qui serait joué
```

Sortie dans `data/renders/setlist/<date>_<heure>/` :
- `NN_<Morceau>.mp3` : 320 kbit/s, tags titre / album (« Setlist <date> ») /
  numéro, prêts à déposer sur Samply ;
- `parties.txt` : début de chaque partie (mm:ss, à ±0,1 s), pour situer
  les commentaires ;
- `rendu.log` : sortie de tlm.

Options : `--pause 3` (secondes entre deux morceaux), `--tail 2` (queue de
réverb), `--hardware X`, `--venue X` (l'écoute pendant le rendu, par
exemple `mono` ; le fichier ne change pas : c'est la somme stéréo des bus,
avant la salle), `--keep-wav` (garder les WAV 24 bits). Ctrl-C arrête le morceau en cours (son enregistrement
reste incomplet) et le script. Faire la checklist « Avant de jouer » avant,
pour éviter les xruns.

### Avec l'image : `--video`

```sh
python3 tools/render_setlist.py --video --venue mono    # léger, à partager : 600x338
python3 tools/render_setlist.py --video --only Jonathan PoupiPou   # un essai court
udisksctl mount -b /dev/sdb1                            # le disque DATA (→ /run/media/mazuzel/DATA)
python3 tools/render_setlist.py --video --hq --out /run/media/mazuzel/DATA/rendus   # 1600x900
```

Le set est joué d'un trait, avec ses vraies transitions : `tlm live --record`,
le mode auto, le morceau suivant chargé d'avance. On voit l'écran de `tlm live`,
ses touches marchent (`q` deux fois : s'arrêter là, ce qui est pris est
assemblé). À la fin :

- `set.mp4` : Stage Mapper filmé et le son dedans, d'un seul tenant (48 i/s,
  AAC 320 kb/s ; image à moins de 5 ms du son, mesuré le 2026-12-17) ;
- `NN_<Morceau>.mp3` : le même son, découpé par morceau ;
- `parties.txt`, avec la place de chaque morceau dans `set.mp4`.

À savoir :

- **Fermer Stage Mapper avant** : le script lance le sien, en plein cadre
  (sans la déformation du projecteur ; `mapping_mono.xml` n'est pas modifié).
  Sa fenêtre peut être couverte, mais ni redimensionnée (donc pas de `f`), ni
  réduite, ni fermée.
- **Écouter pendant le rendu** : `--venue mono`. Sans elle, les bus sortent sur
  des voies séparées (basse en 1, midhigh en 2, kick en 4), faites pour la
  console : au casque, l'équilibre est faux. Les fichiers, eux, ne changent pas.
- Les boucles (`.loop()`) sont jouées une fois.
- Place à prévoir pour tout le set : environ 3 Go (8 en `--hq`), surtout des
  fichiers de travail ; vérifiée au départ. Le `set.mp4` fait environ 0,6 Go
  (3 en `--hq`).
- Un morceau sans programmes montre la neige de Stage Mapper.
- Le chant de Patch Grid n'y est pas, comme dans les MP3.

## Stems des machines (Digitakt, Model:Cycles), piste par piste

Pour garder le son exact d'une piste que tlm ne sait pas refaire :
l'enregistrer jouée par la machine elle-même, en stem.

```sh
python3 tools/machine_stems.py mc Charo                                  # ~/MJP/data/songs/Charo/Charo.js
python3 tools/machine_stems.py digitakt data/digitakt-stems/Charo.js     # un .js qui choisit les patterns du Digitakt
# puis suivre data/<digitakt|mc>-stems/STEMS.md, une commande après l'autre
```

- **Le morceau :** un `.js`, celui du set (un nom : `songs/<nom>/<nom>.js`)
  ou un autre. Ses parties doivent choisir les patterns de la machine
  (`{ Digitakt: 'A01' }`). Le Digitakt ne jouant plus dans le set, il faut
  pour lui un `.js` qui les choisit encore : une copie de celui du set, ou
  ceux déjà dans `data/digitakt-stems/`. `STEMS.md` le signale (⚠) sinon.
- **Le jeu :** `tlm play <morceau>.js --clock --machines-only --hardware
  <machine>-stems --record …`. tlm suit la structure du morceau et n'envoie
  que le MIDI, sans aucun son à lui ni stems.
- **Le profil** `digitakt-stems` ou `mc-stems` est écrit s'il manque :
  celui de `default.toml` avec cette machine pour seule machine pilotée.
  L'autre ne reçoit ni program change ni clock. Avec le Digitakt, arrêter
  le Cycles (il passe par l'entrée du Digitakt). Avec le Cycles, le son est
  pris directement sur son audio USB (« Elektron Model Cycles … :
  capture_FL/FR »), sans le Digitakt ni la Scarlett.
- **Les pistes :**
  - Digitakt : celles qui ont des trigs dans les patterns du morceau, hors
    pistes au volume 0 (mutées), lues dans le backup `MJP DG4.dtprj`
    (`--dtprj` pour un autre). Si le Digitakt a changé depuis ce backup,
    en refaire un, ou ajouter les pistes à la main.
  - Model:Cycles : les 6. Il peut jouer ses propres trigs en plus des notes
    de tlm, et seul le `.mcprj` les connaît. Une prise muette (crête
    affichée à la fin) se jette.
- **`STEMS.md` :** pour chaque piste, muter les autres sur la machine (à la
  main), enregistrer, convertir en FLAC 48 kHz mono 24 bits dans
  `songs/<Morceau>/audio/<machine>-T<n>-<nom>.flac`, et les lignes
  `stem(…)` à coller dans le `.js` du morceau.
- **La latence** de la machine (clock → son → entrée) reste dans les WAV :
  mesurée à ≈ 1 ms (± 0,6 ms de flottement de la clock) sur les prises du
  Digitakt de Charo, kick et snare. Négligeable, pas de recalage.

## Cache des stems mixés (`~/.cache/tlm/`)

Au premier chargement d'un morceau, tlm décode ses stems, les filtre, les
mixe par bus et écrit le mix de chaque bus en 16 bits dans
`~/.cache/tlm/` (`$XDG_CACHE_HOME/tlm`). Les chargements suivants le
relisent : Charo prêt en 0,32 s au lieu de 0,98 s. Les stems d'origine
(24 bits compris) ne changent pas.

- Un fichier, un gain, une égalisation ou un bus modifié : le mix est
  refait et réécrit tout seul. Rien à vider à la main.
- Le son est le même avec ou sans cache : le mix est toujours ramené en
  16 bits (bruit à −96 dB sous la crête du bus).
- Les rendus WAV et `tlm live` ont chacun leur entrée (les formes d'onde
  de l'écran en plus) : le premier `tlm live` d'un morceau déjà rendu
  décode encore une fois.
- Au-delà de 2 Go, les mix servis le moins récemment partent. Effacer le
  dossier est sans risque.

## Stems en 48 kHz mono

⚠ Écrit pour l'ancien `data/songs` → `data/songs-48k` du dépôt, d'avant le
bundle : à adapter aux `songs/<Morceau>/audio/` (`TODO.md`). Les stems du
bundle sont déjà en FLAC 48 kHz mono.

```sh
tools/stems-48k.sh --mono  # data/songs → data/songs-48k : 48 kHz, mono, tout en FLAC
tools/stems-48k.sh         # pareil en gardant les canaux
```

tlm tourne à 48 kHz et rééchantillonne au chargement tout stem qui n'y est
pas ; ses backings sont mono et un stem stéréo y est replié à chaque
chargement. Le script fait les deux une fois pour toutes (soxr haute
précision ; `--mono` : (G + D) / 2, comme tlm), garde l'arborescence et la
profondeur (16 → 16, 24 ou plus → 24), change les `.wav` en `.flac` et
vérifie les durées. Il ne supprime rien dans `data/songs` et saute ce qui
est déjà converti (relançable après un ajout) ; avec `--mono`, un fichier
stéréo déjà converti est refait. Charo : stems chargés en 0,33 s au lieu
de 0,69 s.
Ensuite, dans le `.js` : `stem('songs/X/a.wav')` → `stem('songs-48k/X/a.flac')`.

Pour un seul stem nouveau, une commande ffmpeg suffit : README.md,
« Ajouter un stem ».

## Archiver (backup)

```sh
./archive.sh                            # ~/Archives/tontonLiveMachine/<nom>_v<version>_<date>/
ARCHIVE_DIR=/chemin/du/nas ./archive.sh # ailleurs, par exemple sur le NAS
./archive.sh --dirty                    # avec des modifications non commitées
```

Sources suivies par git, build (`tlm` + doc), historique git
(`git clone …_history.bundle`), `INFO.txt`, `SHA256SUMS`. Refuse d'écraser
une archive du même jour et de la même version (`-f` pour forcer). Ni
`data/` ni le bundle `~/MJP` ne sont inclus.

## Tests

```sh
cargo test
cargo clippy --all-targets
```
