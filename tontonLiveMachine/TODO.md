# À faire

Liste de travail, sans ordre imposé. La feuille de route d'ensemble est dans
`ARCHITECTURE.md` §9.

## Ménage après la migration

Checklist pas à pas et état des lieux dans `doc/menage.md`. Fait le
2026-11-26, étapes 0 à 7 (la 7 : `tlm strudel` et `render-strudel`
réunis en `tlm play`, avec `--record` ou `--render`).

## Archivage

- [ ] Archiver aussi le bundle `~/MJP` (morceaux, stems, samples, profils,
  scéno, rack) : ≈ 1,5 Go, à archiver à part ou seulement quand ça change.

## Données (à la main)

- [x] Scéno d'inter_police, v1 (2026-12-15) :
  images du clip de MoinsDeMecsCis (`clips/brut_*`, `clips/xerox_*`) qui
  flashent à la croche puis à la double croche, sous le shader
  `gyrophare` (`data/shaders/`). Voir `songs/inter_police/programmes.xml`.
  Validée par l'utilisateur·ice le 2026-12-15.
- [ ] Transition MoinsDeMecsCis → Charo, v1 (2026-12-15) à essayer sur le
  projecteur : End, IntroCharo et IntroCharo2 montrent
  `clip/mosh_charo.mp4`, un datamosh (images du clip sur chaque temps,
  traînées par le mouvement de l'intro de Charo, puis le monstre, puis
  l'intro propre, et un dernier sursaut sur le roulement de caisse claire
  avant Charo_no_intro). Refait par
  `clip/mosh_charo.py`.
- [ ] Effets en direct sur le clip de Charo_no_intro, v1 (2026-12-15) à
  essayer sur le projecteur : calques `filter` de Stage Mapper (shaders
  `data/shaders/fx_*.frag`), du propre au fondu : couleurs décalées,
  négatifs sur le cutter et les yeux du monstre, déchirures sur les
  breaks, blocs sur le Pont, datamosh sur Chr 2, désagrégation sur Out ;
  flashes photocopiés (comme inter_police), vieux film sur Mia et la fin
  du Break, VHS sur Chr 2. Voir `songs/Charo_no_intro/programmes.xml`.
- [ ] Scéno de JeSuisUnTonton, v1 (2026-12-16) à essayer sur le
  projecteur : Tonton Gérard en motion capture (`GG/` des clips de
  DPALST), coupé sur les mesures avec un cadrage neuf à chaque coupe
  (`scripts/make_clip.py`, liste `SHOTS` ; gros plans qui suivent la tête,
  `scripts/track_head.py`). Fond vert gardé dans `clip/clip.mp4`, enlevé
  par Stage Mapper (`key="1"`) : le fond est le calque d'avant, un
  studio gris provisoire (`shaders/tonton_studio.frag`), puis
  `fx_oldfilm` sur tout (gardé tel quel, fond compris, le 2026-12-16).
  Aperçu : `data/renders/JeSuisUnTonton-apercu.mp4`.
- [ ] Filtres de Jonathan (2026-12-17) à essayer sur le projecteur : Ver
  et Ver 2 en vieille cassette (`fx_vhs`, `fx_rgb_split` sur l'image fixe,
  `fx_tear` en fin de phrase), Ver 2 qui fond en plus (`fx_smear` 0.8) ;
  Bridge en datamosh (`fx_smear`), un flash négatif à chaque apparition de
  l'enfant. Voir `songs/Jonathan/programmes.xml`.
- [ ] Clip de Pakela_v3 (2026-12-16) à essayer sur le projecteur :
  `clip/clip_complet.mp4` (`scripts/make_clip.py`), le dessin passé au
  filtre `fx_cartoon` (aplats, contour noir qui tremble). L'enfant de MJP
  est dans la TV : Int, l'enfant seul (fond gris) et une TV (spirale,
  chocolats) en alternance ; Ver et Chr, la scène composée (shaders des
  parts, chocolats qui volent vers lui), il sourit ; Ponts, scènes
  séparées, yeux vides, flashs du monstre de Pakefini sur la TV ; puis
  scène composée jusqu'à la fin, triste, yeux vides, flashs. Mince au
  début, il s'épaissit. Essayer aussi en mapping mono (un seul dessin,
  plein écran).
- [ ] Clip complet de RayonBebe_v2, v1 (2026-12-16) à essayer sur le
  projecteur : `clip/clip_complet.mp4` couvre tout le morceau (Élysée,
  puis la poussette coupée toutes les 4 mesures avec les dessins de bébés
  animés, `clip/scenes/` : gros plans, traits redessinés à chaque image,
  têtes et bras qui bougent, teinte rosée, le bébé au gros ventre en
  bully qui pousse les autres). Textes dessinés en calques (`clips/txt_*`)
  sur les débuts de boucle (2 mesures) : startup nation / rayon bébé
  3 fois chacun au Refrain, 3 « pas grave » puis « c'est juste des
  vieux » sur PasGrave, l'image en demi-teinte dessous ; filtres sur les
  coupes ; la poussette recadrée sans cesse (mouvements lents, jump cuts
  zoomés). Voir
  `songs/RayonBebe_v2/programmes.xml`.
- [ ] Remplacer les samples manquants du Digitakt : ce sont tous des
  **samples d'usine**, que le Digitakt n'exporte jamais (ni `.dtprj`, ni
  Elektron Transfer). Rien à récupérer : trouver un équivalent (noms et
  durées dans `doc/elektron-retro-ingenierie.md` §2.6), le déposer dans
  `samples/` et l'écrire dans `samples(...)` du `.js`. Les pistes sans
  sample sont en commentaire dans `songs/*/*.js`.
- [x] **Conditions de trig du Digitakt** (2026-11-01) : lues dans le
  `.dtprj` (`doc/elektron-retro-ingenierie.md` §2.3), réimportées (572 trigs), jouées par
  l'export Strudel (a:b dans la grille, `.first`/`.notFirst`, `degradeBy`).
- [x] **Notes par pas du Digitakt** (2026-11-06) : tableau à +128 de la
  piste, lu à l'import (`note` dans `trig = [...]`), joué par le moteur
  Digitakt, écrit en notes à l'export. 21 patterns ; `.js` mis à jour :
  Bardino, Bardino_v2 (fusion avec les retouches), Elon, Fuministe_v2,
  Legume, PoupiPou, THS_v2, UltraGigaVers_v2. Pas touchés : Fuministe_v3,
  RayonBebe_v2 (faits à la main ; RayonBebe n'a plus d'autre `.js`).
- [x] `note`/`freq` sur un sample : transposition comme superdough
  (2026-11-05 ; avant, ignorés sans avertissement).
- [x] Mise à jour depuis `~/MJP/data` (2026-11-06) : Bardino_v2,
  inter_police, Jonathan (remplace FeteForaine), intro_jonathan ajoutés ;
  stems guitare de Charo, Legume, Pakefini, PoupiPou ; MoinsDeMecsCis
  (nouveaux stems, plus d'Intro, « Refrain 2 »). Import fait à part puis
  recopié morceau par morceau : `import-songs` réécrit toutes les songs et
  `setlist.toml`.
- [x] Données dans le bundle `~/MJP/data` (2026-11-28) : `songs/<Morceau>/`
  (`.js` + stems `audio/`, les anciens stems 44,1 kHz supprimés), `samples/`,
  `setlist.toml` (les `_backup` à la fin), `hardware/`, `venue/`. tlm le
  trouve par `TONTON_BUNDLE`. Les 35 morceaux rendus à l'identique (au bit
  près) avant et après.
- [ ] Ménage après la migration (à la main) : dans le dépôt, `data/strudel/`,
  `data/songs-48k/`, `data/samples/`, `data/setlist.toml`, `data/venue/` et
  `data/hardware/{default,fallback}.toml` (copiés dans le bundle) ; dans le
  bundle, `setlist.xml` (plus lu) et les dossiers qui disparaissent
  (FeteForaine, Tex, Dog…).
- [ ] `tools/stems-48k.sh` : écrit pour l'ancien `data/songs` →
  `data/songs-48k`, à adapter aux `songs/<Morceau>/audio/` du bundle (pour
  les nouveaux stems déposés en WAV 44,1 kHz).
- [x] THS_v2 (2026-11-28) : DT_HH + DT_CY + DT_PC fusionnés en `DT_FX`,
  bruit de fond (−96 dB) coupé hors des sons (seuil +3 dB, 30 ms avant,
  400 ms après) : 28,6 → 2,0 Mo, écart de rendu −81 dB RMS (le bruit
  seul). Originaux dans `data/stems-originaux/THS_v2/`. D'autres fusions
  plus tard, à la demande (pas Charo pour l'instant).
- [x] Stems `DT_*` de THS_v2 (5) et de Charo (9) (2026-11-30) : plages de
  pur bruit du Digitakt (≥ 2 s au plancher de −96 dB, marges 100 ms,
  fondus 10 ms) mises à zéro ; ce qui est coupé reste sous −80 dBFS.
  THS_v2/audio 56 → 27 Mo, Charo/audio 105 → 75 Mo. Écart de rendu :
  −80 dB RMS (THS_v2), −92 dB RMS (Charo), le bruit seul. Les autres
  stems sont déjà à zéro numérique quand ils se taisent (< 0,25 Mo à
  gagner chacun). Originaux dans `data/stems-originaux/`.
- [-] Vidéos lofi « web 2005 » (essayé le 2026-11-28 sur DPALST_rave et
  Fuministe_v3) : abandonné, le rendu passe pour un défaut de qualité, pas
  pour un choix artistique.
- [x] Médias dans le budget de Stage Mapper (2026-11-28) : seul
  `inter_police/clip/clip.mp4` dépassait (HEVC 1168×1252, 60 i/s) → H.264
  1008×1080, 24 i/s (`tools/prepare_media.sh`), 6,9 → 1 Mo. Original dans
  `data/medias-originaux/`. Reste hors budget mais jamais chargé (cité par
  aucun programme) : `Pakefini/clips/tv_break.mkv` (+ `.mp4.log`), doublon
  de `tv_break.mp4`.
- [x] Clip de Jonathan réencodé (2026-11-28) : H.264 crf 20, GOP 24, même
  1024×1024 à 24 i/s ; 7,7 → 2,6 Mb/s, 151 → 52 Mo (SSIM 0,993). Original
  dans `data/medias-originaux/Jonathan/`.
- [x] Budget du clip principal à 1600×900 (2026-11-30, Stage Mapper) :
  le mapping n'utilise jamais toute l'image du projecteur. Réencoder les
  clips actuels en crf 20 les grossit (débit dû au contenu) : on les
  garde. Guide d'export des futurs clips dans le README de Stage Mapper
  (« Exporting a new clip »). Dépassent désormais (signalés au
  chargement) : Jonathan (1024×1024), inter_police (1008×1080).
- [x] Banque de samples en FLAC (2026-11-30) : 1187 WAV → FLAC -8 avec
  leurs blocs RIFF (`--keep-foreign-metadata` : `smpl` d'Elektron, `LIST`,
  `iXML`…), chacun vérifié en redécodant octet pour octet ; 364 → 167 Mo,
  fréquences d'origine gardées (30 en 44,1 kHz, inutilisés). 107
  références des `.js` passées en `.flac`, 19 rendus identiques au bit
  près. Validé le 2026-12-01. WAV (et `.reapeaks` de Reaper)
  dans `data/samples-wav/`, à sauver ailleurs puis supprimer. `load_audio` n'alloue
  plus par trame : 18–20 ms → 2–5 ms par sample. Mesuré ensuite sur un
  sample de 3 s : FLAC 2,4 ms, WAV 2,0 ms en mémoire ; à froid, le FLAC
  se lit 0,6 ms plus vite sur le SSD : match nul.
- [ ] **Freeze** (prochaine étape) : les rendus complets de secours
  (`standalone/` d'aujourd'hui), joués seuls si les machines lâchent. Un
  freeze du main ou un par bus : à peser. Les `_backup` en sont la forme
  actuelle.
- [ ] Vérifier le nom du port du Model:Cycles dans
  `hardware/default.toml` (`tlm ports`).
- [ ] Ajouter ORGAN, GTR et ChantLead dans `hardware/default.toml` (bus
  IAC sur le Mac d'origine).
- [ ] Sortie de tlm vers l'USB du Digitakt (`physical = 1/2` y mène) : le
  Digitakt la reçoit à −24 dB, ce qui noie les sons tenus de tlm (basse de
  Fuministe_v3) sous les machines. Régler ce niveau sur le Digitakt, écrire
  les ports en regex dans `hardware/default.toml`, puis ramener les
  gains poussés de Fuministe_v3 (snare 3.94, crash 5 : le mix écrête).

## Model:Cycles (phase B, lancée le 2026-10-27)

Format (fait, à partir de `MJP18.mcprj`, le projet live) :
`doc/elektron-retro-ingenierie.md` §3. L'import et l'export sont retirés
(ménage, 2026-11-26) ; le réglage des sons se fait dans les `.js`.

- [x] **Format** : trigs, notes, micro-timing, longueur, vitesse, tempo,
  nom, effets du pattern (délai, réverb), son de chaque piste (machine,
  pitch, decay, color, shape, sweep, contour, volume, envois, LFO, punch,
  gate), validés sur des relevés de A01 et C01.
- [x] **Import** : `tlm import-cycles` → `patterns/mc/*.toml` et
  `IMPORT-cycles.md`.
- [x] **Traduction** (première version, `cycles::controls`) : chaque
  machine → FM superdough. Pas d'émulation : une base à retoucher. Moteurs
  dédiés dans `tlm-core` seulement si la traduction sonne trop loin.
- [x] **Un instrument par morceau** : un `const nom = x => x.s(…)…` par son,
  valeurs les plus fréquentes du morceau, écarts écrits dans les parties.
- [x] **Export** : `export-strudel` fusionne Digitakt et Cycles par partie
  (`--no-cycles` pour la non-régression). Fuministe_v2 et Pakela_v3 générés
  dans `data/strudel/`.
- [x] Premier retour d'écoute (Fuministe) : basse sans saturation, kick
  sans punch → VOL/DIST et PUNCH en `shape`, kick à clic FM et chute de
  hauteur rapide, TONE sur triangle, GATE en `sustain`. Snare : un sample à
  la place (l'utilisateur·ice s'en occupe).
- [ ] **Réglage à l'oreille** de Fuministe_v2 et Pakela_v3 en A/B avec le
  vrai Cycles (`tlm play … --clock`, programs envoyés), dans les `.js`
  (l'export qui traduisait les autres morceaux est retiré).
- [ ] **Piloter le vrai Cycles en MIDI** (essai sur `Fuministe_v3.js`, le
  2026-10-28) : toutes les parties jouent sur le seul pattern C02 pour que
  les réglages tiennent tout le morceau. À valider sur la machine : canaux
  des pistes, note 60 = pitch du son, un program change vers le pattern en
  cours ne le recharge pas. Ensuite, si l'essai plaît : des CC en patterns
  pour automatiser les potards.
- [x] `.id('kick')` donnait `"[object Object]"` dans les haps (nom
  transpilé en pattern) : corrigé.
- [x] **Fichiers de morceau lisibles** : `inst` et `mc` dans la couche tlm ; `Fuministe_v3.js` réécrit à la main comme
  modèle ; ce qu'on peut faire à la main : `MORCEAUX.md`.
- [ ] Choisir dans le fichier les machines qui reçoivent la clock (ex.
  `song(…).clock('MC')`) : en migration (`MORCEAUX.md`), un Digitakt
  remplacé par des samples mais encore branché joue aussi ses trigs dès
  qu'il reçoit Start.
- [ ] Embarquer `@strudel/tonal` (comme core et mini) : `.transpose()`,
  `.scale()`, voicings d'accords. Plus lisible que `.add(note(…))` pour
  transposer, et de vrais accords pour les pistes CHORD (Fuministe :
  `chord(riff).add(note(37))`).
- [x] `export-strudel` produit ce format (2026-11-01) : instruments
  (`inst(…)` par voix et sample du Digitakt, la vélocité fondue dans le
  gain ; `fm…` par son du Cycles), motifs, parties à un seul endroit,
  mini-notation la plus courte, noms de notes, section « À faire ». Lignes
  de jeu en commentaire par défaut (les machines jouent seules),
  `--active` pour les écrire actives. Les 28 songs réexportées : mêmes haps
  que l'ancien export (gains arrondis au millième).
- [ ] Bruit pour SNARE et METAL quand les bruits de superdough seront portés
  (aujourd'hui de la FM inharmonique).
- [ ] Plus tard : `TONTN.mcprj`, nouveau morceau sur 5 patterns (à
  préciser par l'utilisateur·ice).

## Migration depuis les machines (close le 2026-11-26)

L'import des dumps et d'elektron_player, les TOML et l'export Strudel sont
retirés (`doc/menage.md`, tag `fin-migration`). Ces points restent sans
suite ; ce qu'on savait est dans `doc/elektron-retro-ingenierie.md` (§6 :
zones d'ombre) :

- [-] Conditions FILL, PRE, NEI : pas jouées (aucune dans MJP DG4). Micro-
  timing et retrigs du Digitakt : repérés dans le dump, pas lus.
- [-] **Non-régression Digitakt ↔ Strudel plus à 1 LSB** (vu le
  2026-11-06, déjà vrai avant les notes, même écart avec HEAD) : écart
  ~0,03 % dans une partie (gains arrondis au millième à l'export ?) et gros
  écarts aux changements de partie (Bardino_v2 à 12,39 s, Charo dès la fin
  d'Int). Charo était à 0 LSB avant la mise à jour MJP du jour : à chercher.
- [-] **Mode de lecture des samples du Digitakt** (Loop) pas lu, repoussé
  (2026-11-06 : ces sons, souvent des basses, passent à la main sur le
  Model:Cycles) : octet +48
  de la fiche de son, 3 = normal (297 pistes), 2 = Loop supposé (15 pistes,
  tous les samples d'un cycle : Amigo, FMsqu, Anasine, Acid Squ…), 0 sur
  2 pistes (H01, H06 : REV ?). À confirmer sur la machine. Il faudrait
  aussi `loop`/`loopBegin`/`loopEnd` de superdough (ignorés par tlm) et
  l'enveloppe AMP pour la durée des notes. Ces samples d'usine ne sont de
  toute façon pas dans le dump (Elon, Fuministe_v2, UltraGigaVers_v2).
- [-] `import-songs` par morceau (`tlm import-songs ~/MJP/data data Charo`)
  sans toucher à `setlist.toml` ni aux `.js` retouchés, pour les prochaines
  mises à jour.
- [-] Format, reste (secondaire) : swing, pan, vélocité par pas,
  conditions, p-locks (l'utilisateur·ice n'en a pas besoin), destinations et
  formes de LFO autres que PTCH et ENV. Le volume de piste n'est qu'une
  jauge sur la machine, pas de valeur à relever.
- [-] Export, reste : `mc(…)` pour le Cycles en MIDI (demande un pattern
  unique préparé sur la machine), noms de motifs et de parties plus parlants
  que `fmHhClickyMia` ou `Part7` (à la main), fusion des parties presque
  identiques.
- [-] Micro-timing des pistes du Cycles (lu, ignoré par l'export Strudel,
  comme pour le Digitakt).

## Son (superdough en Rust)

- [x] Effets : `room`, `delay`, `shape`, `distort`, `crush`, `coarse`,
  orbits, sidechain `duckorbit`. Vibrato et enveloppe de hauteur.
- [ ] Comparer à l'oreille avec strudel.cc (`examples/strudel/*.js` sans
  samples), surtout la réverb (FDN au lieu d'une convolution) ; convolution
  exacte si l'écart s'entend trop.
- [ ] Tremolo, phaser, compresseur, `djf`, `vowel`, bruits, `supersaw`,
  filtre `ladder`, LFO de filtre.
- [ ] Charge DSP affichée en direct (9 à 15 % sur `effets.js`) bien plus
  haute que le coût mesuré hors ligne (≈ 2 %) : profiler dans le callback.
- [x] Samples alignés sur superdough (2026-11-26) : gain par défaut 0,8,
  pas de panoramique sans `pan`, `pan` à la façon du `StereoPannerNode`
  (mono et stéréo). Les gains des morceaux sont compensés pour que rien ne
  change de volume (vérifié par rendu avant / après des 35 morceaux) ;
  `.pan()` des stems retiré (sans effet : backings mono).
- [ ] Limiteur de sortie : les stems seuls montent déjà à 0 dBFS (Charo,
  DPALST_v2, RayonBebe écrêtent sans `--gain -10`).

## Vérifications

- [ ] Charo : le rendu Strudel s'écarte du moteur Digitakt (jusqu'à 23 287
  LSB, 4 zones brèves : 30,2 s, 37,2–37,4 s, 81,7 s, 123,5 s), déjà au
  commit `72cb677`. Même chose sur PoupiPou (22 346 LSB à 20, 34 et 48 s).
  À expliquer (piste sans sample ? sample remplacé ?).

## Performances

Mesures du 2026-10-27 (`cargo run --release -p tlm-strudel --example bench
-- <code.js>` : 64 cycles interrogés par fenêtres de 1, 1/4 et 1/16 cycle) :

| Code | 1 cycle | 1/4 | 1/16 |
|---|---|---|---|
| `examples/strudel/charo-a01.js` | 9,1 ms/cycle | 15,1 | 40,9 |
| `examples/strudel/effets.js` | 10,8 ms/cycle | 19,7 | 68,0 |

Chaque requête à Strudel a donc un **coût fixe de 2 à 4 ms** quel que soit
le nombre de haps. Le conducteur interroge par fenêtres de 1/8 de cycle
(`HORIZON` 0,15 s dans `tlm-app/src/strudel.rs`) : le coût fixe domine, et
`JS_CallInternal` pèse environ 20 % d'un rendu hors ligne (perf).

- [ ] **Interroger plus large et garder en cache** : demander un cycle
  entier (ou plus) d'avance et distribuer les haps depuis le cache. On
  divise le coût par 3 à 6. Au rechargement du code, vider le cache après
  l'instant courant et réinterroger tout de suite, pour garder la
  réactivité d'environ 0,3 s.
- [ ] **Trouver d'où vient le coût fixe** : profiler le JS (requête vide,
  une seule piste, avec ou sans labels). Suspects : un `queryArc` par
  pattern étiqueté (le `stack` de la REPL), le `filter`/`map` sur les haps,
  `normalize`, `JSON.stringify` avec le remplaçant `plain`.
- [ ] **Sortir du JSON** : remplacer `JSON.stringify` + `serde_json` par un
  tableau plat lu directement depuis Rust, ou au moins par un format plus
  court (valeurs déjà normalisées, sans clés répétées).
- [ ] **Démarrage et rechargement** : Strudel se charge en 40 à 90 ms, mais
  un morceau entier (Charo.js) affichait « Strudel prêt en 1983 ms ». À
  mesurer : part de l'évaluation et part du chargement des samples.
  Pistes : précompiler les modules de Strudel en bytecode QuickJS
  (`rquickjs` sait compiler et charger du bytecode), charger les samples en
  parallèle, n'évaluer que ce qui a changé.
  - [x] Mesuré le 2026-12-08 : le décodage des FLAC des stems faisait
    l'essentiel (≈ 0,7 s sur 1 s pour Charo). Cache des stems mixés en
    16 bits dans `~/.cache/tlm/` : Charo 0,98 → 0,32 s, THS_v2 1,07 →
    0,20 s, MoinsDeMecsCis 1,06 → 0,12 s. Reste : Strudel et les samples.
  - [ ] Pour une machine à 2 Go : garder aussi les backings en 16 bits
    dans le moteur (la moitié de la RAM ; touche le cœur temps réel).
- [ ] **Patterns périodiques** : les morceaux convertis du Digitakt bouclent
  sur une longueur connue ; on pourrait ne les interroger qu'une fois par
  période. Attention au hasard de Strudel (graine dérivée du temps) : ne
  mettre en cache que des patterns sans aléatoire.
- [ ] Côté son : charge DSP en direct ≫ hors ligne (voir « Son »), et
  `powf`/`Automation::value` en tête du profil des synthés (tabuler ou
  recalculer moins souvent).

## Performances du setup live (plan du 2026-12-01)

Plusieurs dizaines de xruns par répétition avec Patch Grid, encore plus avec
Stage Mapper, sans rien d'audible. Le compteur de tlm compte ceux de tout le
graphe : tlm ≈ 20–25 µs par bloc, Patch Grid 400–600 µs, pics 1,1–1,6 ms
sur 2,67 ms (mesure du 2026-11-23). Une pointe prend plus de la moitié du
budget, et la moindre gêne venue d'ailleurs fait déborder.

Stage Mapper : la fenêtre de réglage ne refait pas le rendu (scène calculée
une fois, les deux fenêtres affichent le même FBO). Elle ajoute une copie
réduite, l'interface et un second affichage composé par GNOME. Les vidéos
sont petites, en h264 décodé par la puce Intel (`vah264dec`), à 24 images/s.
Liens probables avec l'audio :
- l'IRQ USB de la Scarlett est à la même priorité (50) que celle de la
  carte graphique Intel ;
- les fils d'un même cœur physique sont partagés (SMT : cpu 0/4, 1/5, 2/6,
  3/7) ;
- la puce Intel partage la RAM et l'enveloppe de 45 W, d'où un risque de
  throttling.

- [x] **Phase 0, mesurer** en répétition avec `tools/mesure_live.py`
  (COMMANDES.md, « Mesurer une répétition »). Fait le 2026-12-02 pour
  `tlm+pg` (158 s) et `tlm+pg+sm` (204 s), dans `data/mesures/`.
  - **Calcul : pas en cause.** Pire bloc 466 µs (sans Stage Mapper) et
    755 µs (avec) pour Patch Grid, ≈ 310 µs pour tlm, sur 2 667 µs. Pas de
    throttling (78 et 86 °C au plus), fréquence ≥ 3,4 GHz.
  - **Rafales de 3 ou 4 xruns en passant sur Bardino_v2** : seul cas où
    Patch Grid est en retard (ERR +1). Surge XT, suspendu sur les autres
    morceaux, charge à ce moment son patch dans le thread audio
    (`setStateInformation` met le patch en file tant que Surge se croit
    actif ; il le charge au `process` suivant). Correctif : voir « Patch
    Grid : rappel de Surge » plus bas.
  - **xruns isolés avec Stage Mapper** (4 en 204 s) : aucun client en
    retard, processeur à 10–20 %. C'est le réveil du graphe qui a pris du
    retard (latence d'interruption ou d'ordonnancement), donc la cible de
    la phase 1 (`rtirq`, cœurs séparés).
  - Reste à mesurer : `sm-reglage-reduite`, fenêtre de réglage de Stage
    Mapper réduite, et le profileur de Stage Mapper (touche `p`).
- [ ] **Patch Grid : rappel de Surge**, fait le 2026-12-02 (`applyState`,
  test `testOpaqueRecallLoadsOnlyWhatChanges`), à vérifier en répétition
  (plus de rafale en passant sur Bardino_v2). Un état opaque identique au
  dernier chargé dans le slot n'est pas rechargé, sauf si la ligne a été
  retouchée depuis. Un instrument suspendu ne charge rien, sauf au premier
  rappel (ouverture du rack). Dans le rack, Pakela, Fuministe et Bardino ont
  le même patch Surge, les autres états un second patch. Si on ouvre le rack
  sur un état qui a l'autre patch, le premier passage sur Bardino recharge
  encore une fois.
- [ ] **Phase 1, système, sans code** :
  - [x] `tools/audio-prio.sh` (2026-12-11, sans `rtirq`) : `xhci_hcd` (la
    Scarlett) à 90 sur les cœurs 2-3, `i915` et `nvidia` à 40 sur le
    cœur 0 ;
  - [x] Stage Mapper sur les cœurs 0, 1, 4 et 5 (`taskset`, dans son
    `tools/run.sh`) ;
  - [x] cœurs choisis d'après la topologie (2026-12-14), même règle dans
    les deux scripts : Stage Mapper sur la première moitié des cœurs
    physiques avec leurs hyperthreads, USB sur l'autre moitié, vidéo sur le
    CPU 0. Asus 4 cœurs / 8 threads : 0,1,4,5 et USB 2,3,6,7 ; portable de
    2011, 2 cœurs / 4 threads : 0,2 et USB 1,3 ;
  - fermer pCloud, le navigateur, Nautilus et Geany ;
  - [x] vérifier le gouverneur `performance` : fait par
    `tools/stage-mode.sh on` (2026-12-15) ;
  - [x] ajouter tout cela à « Avant de jouer » (COMMANDES.md) ;
  - [x] **craquements réguliers sur le portable de 2011 : l'extension GNOME
    Vitals** (2026-12-14, `pw-profiler`) : 8 xruns sur 9 à la même phase
    d'une grille de 5 s, son rythme de rafraîchissement ; plus aucun pic
    sans elle. Désinstallée. `tools/stage-mode.sh` (timers, indexeur,
    wifi/Bluetooth, huge pages, gouverneur, animations) et
    `doc/machine-live.md` (méthode et constats) ;
  - [ ] vérifier sur l'Asus si Vitals (ou un autre moniteur de barre) y
    tourne : les « xruns isolés avec Stage Mapper, aucun client en retard »
    ci-dessus pourraient avoir la même cause ;
  - [ ] session « Tonton Live (Xfce, X11) » (`tools/live-session.sh`,
    2026-12-15) : l'essayer sur le portable (projecteur, déchirure de
    l'image sans compositeur) et mesurer le gain face à GNOME
    (`doc/machine-live.md` §3.11) ;
  - [ ] piste : Patch Grid verrouille sa mémoire (`mlockall`) ; un xrun du
    2026-12-14 coïncide avec une rafale de défauts de page (machine à
    3,7 Go). Demande de relever `memlock`.

  Mesurer de nouveau après.
- [x] **Phase 2, Stage Mapper, mode scène** (2026-12-12) : `tools/run.sh
  --display_only` n'ouvre que la fenêtre du projecteur (réglages faits
  avant, en mode deux fenêtres) ; `--control_only` pour la seule fenêtre de
  réglage. Reste à mesurer le gain en répétition.
- [ ] **Phase 3, Patch Grid** (si des xruns restent) :
  - fermer les fenêtres de plugins sur scène (Surge XT, LSP aux courbes en
    direct) ;
  - profiler tontonMorphSound (pointes d'ORGUES ?) ;
  - [x] calculer les lignes du rack en parallèle (2026-12-13,
    `ParallelRack` de Patch Grid : un graphe par ligne, thread audio + 3
    threads de travail). Utile depuis que les deux pitch shifters tournent
    ensemble (42 % du budget le 2026-12-11) ; à mesurer en répétition
    (`pw-top`, colonne BUSY de tontonPatchGrid).
- [ ] En dernier recours : blocs de 256 (latence 2,7 → 5,3 ms).

## Live

- [ ] **Effets de scène** (essai commencé le 2026-12-07) : stutter et
  cassette stop sur toute la sortie de tlm (`crates/tlm-core/src/master_fx.rs`),
  touches `z e r t y` et `s` de `tlm live`. À essayer en vrai. Ensuite :
  - [x] plus de stutters (2026-12-08) : hauteur (suite ou rampe par
    répétition), envers, gate ; 14 presets sur `z…p` et Maj+`z…y`. À
    essayer et régler à l'oreille ;
  - ensuite : volume (fondu sur le geste) et filtre qui balaie, réglages
    d'un preset depuis le `.js` (`fx("st16").fxpitch("<0 12 7>")`) ;
  - [x] les programmer dans le `.js` : `fx("…")` (COMMANDES.md), à
    essayer sur un morceau ;
  - filtre DJ, scratch (avec un contrôleur MIDI) ;
  - le Terminator ne signale pas le relâchement des touches : bascule pour
    l'instant, « tant qu'on tient » avec un contrôleur.

- [ ] Kick du Cycles muet après un enchaînement en mode auto : le retrig à
  vélocité 1 (`release_retrig`) tomberait après le Start du pattern suivant.
  Essais et corrections possibles : `doc/BUG_0001_release_retrig.md`.

- [x] Bus de mix qui attrapent les pistes par `id` (regex) : `mixbuses(…)`
  (voir « Setup live », B). Volume par morceau, en tout et par bus :
  `song(…).gain(…)` (2026-12-11). Reste un bus master (traitement de toute
  la sortie : limiteur, EQ).
- [ ] Contrôleurs MIDI par morceau (`cc(74)` comme signal Strudel).
- [ ] Changer tempo et structure d'un morceau sans relancer.
- [ ] Volumes des stems réglables en direct.
- [ ] `mlockall` pour le thread audio.

## Setup live (`doc/live-setup.md`)

Décidé le 2026-11-02. Tempo vers Patch Grid (Link, clock) : hors périmètre
(note de l'utilisateur·ice dans le document). MIDI : USB vers le Digitakt,
DIN vers le Cycles, comme aujourd'hui.

- [x] **A. Profils de scène** (§12) : `data/hardware/<nom>.toml` (ports
  audio en regex ou `physical = n`, `gain_db` de calibration par sortie,
  sources, `[default_routing]`, machines MIDI de l'ancien `setup.toml`) et
  `data/venue/<nom>.toml` (bus → sorties, gains, `side`). `--hardware`,
  `--venue`, `tlm ports` vérifie. Entrées audio passées aux bus (étape 0 :
  `machines.mix`). Regex ambiguë : refus ; port absent : signalé.
- [x] **B. Bus dans le moteur** (2026-11-02) : jusqu'à 8 bus de mix
  rendus à part (voix, stems, retours d'orbits, entrées audio), matrice bus
  → sorties dans l'hôte. Dans le `.js` : `.mixbus('kick')` (`bus` est déjà
  pris par Strudel), `stem(…).mixbus()`, `mixbuses({ bus: /regex/ })` par
  id, `route({ source: bus })` et `Partie.route(…)` pour les entrées ; une
  source absente du profil est ignorée (repli implicite). Rendus WAV
  inchangés à 0 LSB (Charo, Pakela_v3, effets.js).
- [x] Sidechain entre bus de mix (2026-11-10) : `duck({ bass: { by:
  'kick', depth, release, threshold } })`, sur l'audio du bus écouté
  (entrées comprises), changé en direct, baisse affichée dans la vue du mix.
  Pour plus tard : `Partie.duck(...)` par partie, anticipation pour les
  kicks joués par tlm.
- [ ] Bus de mix, reste : traitement par bus (HPF à 25–30 Hz, limiteur,
  niveaux réglables en direct).
- [x] Bus dans `tlm live` (2026-11-02) : une ligne de vu-mètres (entrées
  puis sorties, crête tenue, `CLIP` jusqu'à `c`), le bus de chaque
  instrument sur la ligne des mutes, les changements de routage des
  entrées au journal. Le routage complet reste dans `tlm ports`.
- [x] Vu-mètres des bus de mix dans `tlm live` (2026-11-08), sur une
  seconde ligne. Salle `default` (home studio) : `main`, `kick`, `bass`,
  `midhigh`, tous vers `out_l`/`out_r`.
- [x] Stems modifiés en direct (2026-11-09) : `.gain()`, filtres,
  `.mixbus()`, ajout ou retrait d'un stem → remix en tâche de fond, repris
  à la même position avec un fondu de 1024 trames (`Input::Backings`).
- [x] Filtres et égalisation des stems (2026-11-11) : `.lpf/.hpf/.bpf`,
  résonances, `ftype('24db')` (Strudel), `.peak/.notch/.lowshelf/.highshelf`
  (extras), appliqués au mixage (f64, aucun coût en direct). Pour plus
  tard : filtres qui bougent (par partie, balayages) = traitement par bus
  en temps réel.
- [ ] Mettre les `.mixbus()` / `mixbuses()` dans les morceaux : sans eux,
  tout part sur `bus.main` (défaut du profil matériel).
- [ ] Essayer B sur le matériel : enregistrer chaque sortie de la Scarlett
  et vérifier la séparation.
- [x] **C. OSC vers Patch Grid** (2026-11-11) : contrat `/ultrapate/*`,
  côté tlm et côté Patch Grid (`tontonPatchGrid` `fb60abe`). Remplacé par
  tontonOSC (ci-dessous).
- [x] **tontonOSC, côté tlm** (2026-11-27, `doc/tonton-osc.md`) : un seul
  protocole pour tous les suiveurs (Patch Grid, Stage Mapper…).
  `[followers.<nom>] address, lead_ms, slots` dans le profil matériel ;
  `/tonton/set`, `/tonton/prepare`, `/tonton/time`, envoyés `lead_ms` en
  avance et renvoyés toutes les 2 s. Un nom d'en-tête qui n'est ni machine
  ni emplacement est signalé au chargement. `/venue` retiré.
- [x] **tontonOSC, côté Patch Grid** (2026-11-27, `tontonPatchGrid`) :
  `/tonton/set`, plus de `/state` ni de génération (appliquer ce qui
  diffère de la dernière valeur reçue), plus de `/venue`.
- [ ] Essai en vrai de tontonOSC avec Patch Grid et `tlm live`.
- [x] **tontonOSC, côté Stage Mapper** (2026-11-28, branche `tonton-osc`
  de tontonStageMapper) : programmes nommés
  (`~/MJP/data/songs/<Morceau>/programmes.xml`), médias par fichier
  préchargés par `prepare`, frise des calques par `time`, vidéo du morceau
  en calque `clip from=` (secondes). MIDI, `setlist.xml` et `structure.xml`
  retirés. Essayé avec `tlm live --no-audio` (saut, enchaînement auto,
  changement de mapping, morceau sans programme) et un faux tlm (boucle,
  arrêt, silence). Profil `fallback` : suit aussi Patch Grid et Stage
  Mapper.
- [ ] Stage Mapper : essai en vrai sur le portable de scène, mesurer
  `lead_ms` (80 ms au jugé dans `hardware/default.toml`), puis
  fusionner `tonton-osc` dans `main`.
- [x] Stage Mapper et `jxrlib` ≥ 1.4.4 (`libjxrglue.so.0` absent) :
  `jxrlib` 1.4.3 remis et bloqué (`IgnorePkg`) le 2026-11-30 ;
  `tools/run.sh` de Stage Mapper contourne tout seul si ça revient.
  Détails dans son README, « Troubleshooting ». Débloquer quand une
  version de `jxrlib` refournira `libjxrglue.so.0`.
- [x] Scéno, un seul calage par morceau (2026-11-28) : `/tonton/time` donne aussi le
  début de la partie dans le morceau (l'ordre de `song(…)`, comme les
  stems). Un calque `clip` sans `from` suit alors le morceau (+ `offset`
  du morceau, 0 le plus souvent) ; `from` reste pour boucler un bout d'un
  mp4 plus court.
- [ ] Scéno, clips à faire :
  - Fuministe_v3 : la v3 n'a plus les 3 parties d'intro de la v2, couper
    la vidéo. Aujourd'hui PreIntro et Intro montrent `Int pt1` et `Int pt2`
    (0 et 12,8 s). Après la coupe : `offset` de `<programmes>` (12,8
    aujourd'hui) et le `from` d'Intro dans
    `~/MJP/data/songs/Fuministe_v3/programmes.xml`.
  - RayonBebe_v2 : nouveau clip à venir (PasGrave et Fade, sans `Sceno`,
    rejouent aujourd'hui le segment de Tension).
  - TJCLP, JeSuisUnTonton et les nouveaux morceaux : clips à venir ; sans
    programme, Stage Mapper montre le bruit TV (vérifié le 2026-11-28).
  - MoinsDeMecsCis_backup : Appel sans visuels.
  - Anciens clips sans calques (Bardino_v2 Sync…) : la rotation sur les TV
    tourne dans l'autre sens qu'avant.
- [x] `~/MJP/data` (2026-11-28) : `structure.xml` et `tracks.xml` supprimés.
  `setlist.xml` ne sert plus non plus.
- [ ] Sorties de Patch Grid selon la salle (voix sur une autre sortie en 2
  voies). Penchant (2026-11-27) : le profil de salle de tlm relie aussi
  les ports JACK de Patch Grid, tlm route tout le graphe. Patch Grid doit
  rester utilisable seul, avec un routage à la main pour les essais.
- [x] Morceaux (2026-11-27) : `ORGAN` → `ORGUES`, `ChantLead` → `ALAN`,
  `GTR` retiré des en-têtes (11 morceaux).
- [x] Morceaux (2026-11-27) : `ALAN: 'clean'` → `'Base'`, `ORGUES:
  'FeteForaine'` → `'Hammond'`. `ORGUES: 'AgeIdiot'` et `'UGV'` restent :
  états à créer dans Patch Grid quand ces morceaux reviendront en live.
- [ ] **D. MIDI** : plages de canaux par appareil et refus des
  chevauchements sur un même port ; tri de l'envoi (kick et basse d'abord)
  si le DIN partagé s'entend.
- [ ] Validation stricte, reste : samples manquants ou pas à 48 kHz,
  sources absentes du profil sans repli (avec B).
- [ ] Mesurer le décalage Cycles / samples (clic des deux côtés) et régler
  `clock_advance_ms` (le `send_ahead_ms` du document).
- [ ] Charge CPU de tlm et de Patch Grid ensemble sur le morceau le plus
  lourd.
- [ ] **Niveaux : repartir propre** (décidé le 2026-11-06). On ne cherche
  pas à retrouver l'équilibre d'elektron_player : les volumes se refont à
  l'oreille dans tlm (gains des `.js`). Seule règle : le Cycles entre au
  bon niveau dans la Scarlett. Cible à terme, sans Digitakt : Scarlett
  1-2 = micros chant, 3-4 = Cycles (une sortie côté kick, une côté basse,
  selon le morceau). Les entrées 3-4 n'ont pas de gain.
  - En attendant (Cycles → Digitakt → Scarlett 3-4) : le Digitakt reste
    **à 13 (pointillés) et MASTER à midi**, réglages mesurés transparents
    pour le Cycles (kick piste 1 E07 à −24 dBFS en direct comme via le
    Digitakt). Le niveau se règle **seulement sur le volume du Cycles** :
    le jour où le Digitakt part, rien ne change. Ses propres sons arrivent
    à leur niveau, ils sont provisoires (remplacés par les samples de tlm).
  - Procédure : sur le morceau le plus fort, volume du Cycles pour une
    crête vers −6 dBFS par entrée (jamais `CLIP`) ; les morceaux calmes
    arrivent plus bas, c'est normal. Il reste environ 18 dB à gagner.
    Noter la position du potard dans `hardware/default.toml`.
  - Pour mémoire : l'ancien circuit (tlm dans l'USB du Digitakt)
    atténuait les stems de 25 dB.

## Interface : `tlm live` (ARCHITECTURE.md §7.2)

Dans le terminal (ratatui), décidé le 2026-10-30. Pas d'éditeur intégré :
le fichier s'édite à côté.

- [x] **Étape 1** (`tlm live`) : setlist (choisir, charger), frise des
  parties et tête de lecture, play/stop (reprise au début de la partie),
  saut de partie à la barre suivante, boucle `l`, ligne d'état (tempo, DSP,
  xruns, machines), journal (chargements, rechargements, erreurs).
- [ ] Essayer `tlm live --clock` avec le Digitakt et le Cycles : program
  changes et Start après un saut ou une reprise, note-off au Stop.
- [x] Charger un morceau sans bloquer le jeu : préparation dans un autre
  fil, stems décodés en parallèle et rééchantillonnés une fois (Charo
  2,2 s → 0,7 s, Legume 4,6 s → 1,1 s).
- [x] Stems déjà à 48 kHz et mono (`tools/stems-48k.sh --mono`, 2026-11-10) :
  Charo 0,69 s → 0,33 s. Bascule des `.js` vers `songs-48k/` : à la main.
- [x] Backings mono (2026-11-10) : chaque bus sort en mono sur son canal ;
  la moitié de la mémoire (≈ 46 Mo par bus pour 4 min). Stem stéréo replié,
  avec avertissement (`.pan()` des stems retiré le 2026-11-26).
- [ ] **Backings en entiers 16 bits** en mémoire, convertis à la lecture
  (une multiplication par trame dans le callback) : encore la moitié
  (≈ 23 Mo par bus pour 4 min, le suivant préparé en plus en mode auto).
  Pour le vieux matériel. Mesurer la charge du callback avant / après.
- [x] **Mode auto** (`a`) : enchaîner sans blanc sur le morceau suivant de
  la setlist, préparé pendant le jeu ; Stop + Start pour recaler les
  machines (comme `resync_on_advance` d'elektron_player).
- [x] Forme d'onde de chaque stem sous la frise, avec la tête de lecture.
- [ ] Essayer l'enchaînement avec les machines (`--clock`) : program
  changes du morceau suivant, Stop + Start à la jonction.
- [ ] `tlm play` pourrait devenir `tlm live` avec un seul morceau
  (même écran) : à voir à l'usage.
- [x] **Étape 2** : enchaîner sur le morceau choisi (`n` fin du morceau,
  `N` fin de la partie) ; mutes immédiats par instrument (`1`…`0`, note-off
  des notes MIDI tenues) ; panique (`!`).
- [x] Premières notes MIDI d'un morceau perdues par le Cycles : elles
  partaient avant le Start dans la même trame. Au même instant, le
  transport passe maintenant d'abord, puis les note-off, puis le reste
  (à confirmer sur la machine). Depuis, les note-off passent avant le
  transport (voir l'entrée suivante).
- [x] Notes du Cycles (basses, piste 5) qui bourdonnent sans fin après un
  Stop ou un changement de pattern. Les notes tenues sont relâchées à
  chaque changement de partie, à la fin du morceau et à l'arrêt, note-off
  avant le Stop et la clock du même instant. Ça ne suffit pas : capture du
  MIDI (2026-11-13), le Cycles ignore le note-off même 150 ms avant le
  Stop, et les CC 120 / 123 (sauf, inexpliqué, au premier arrêt après le
  lancement de tlm). Seul un nouveau trig coupe la note (essayé en direct) :
  `release_retrig` rejoue chaque note relâchée 100 ms à vélocité 1 après le
  Stop ou le tick. Confirmé à l'arrêt ; au changement de partie, à
  confirmer en jouant.
- [ ] Bourdonnement du Cycles entendu une fois dès le lancement de tlm,
  sans rien jouer (2026-11-13), pas reproduit : rien ne part en MIDI au
  lancement dans le code. À capturer s'il revient.
- [ ] **Étape 2**, reste : onglet matrice (tous les morceaux × leurs
  parties, lancer n'importe laquelle). Il faut les parties des morceaux
  non chargés : évaluer chaque fichier en tâche de fond au démarrage, ou
  garder un cache.
- [ ] Mutes : plus de 10 instruments (touches au-delà de `0`) ; mute qui
  coupe aussi les sons déjà partis, si le mute Elektron ne suffit pas.
- [ ] Mutes à essayer avec les machines (`--clock`).
- [x] **Vue du mix** (2026-11-09) : sous chaque bus (et son vu-mètre),
  les instruments avec la densité de leurs coups sur tout le morceau
  (balayage de Strudel en tâche de fond), les stems et les entrées audio
  routées, sur l'axe de la frise.
- [x] **Nouvel écran** (2026-11-27) : bandeau de transport (temps qui
  avancent, ce qui est armé en pastilles), panneaux SETLIST, morceau,
  RIG (valeurs des suiveurs), NIVEAUX (bus, entrées, sorties) et JOURNAL ;
  palette par rôle en truecolor (`theme.rs`, aussi pour `tlm samples`) ;
  états par couleur plutôt que pictogrammes ; vue temporelle avec un
  titre par bus et les sources dessous (MIDI → machines en dernier, pour
  les mutes) ; plus de durées ni de patterns des machines à l'écran.
- [ ] Nouvel écran à essayer en vrai, sur le portable de scène : taille
  du terminal, lisibilité de loin, couleurs du terminal (truecolor ?).
- [ ] Un suiveur « absent » se voit quand son port ne répond pas (socket
  connectée : l'ICMP « port injoignable » revient en erreur). Un suiveur
  figé qui garde son port ouvert, ou un pare-feu qui jette l'ICMP, passe
  pour présent : il faudrait la voie retour (`doc/tonton-osc.md`).
- [ ] Vue du mix, zoom `z` sur la partie en cours : forme d'onde détaillée
  des stems et grille de pas des instruments (remplace « grille du cycle
  en cours par piste »).
- [ ] Vue du mix, une ligne sélectionnée (Tab bascule setlist / mix, ↑↓) :
  mute, solo, et trim de gain en live (`+`/`−`, à recopier dans le `.js`),
  comme dans tonton media player / elektron_player.
- [ ] Vue du mix : vrai vu-mètre par instrument (crête de ses voix dans le
  callback) au lieu de la seule densité.
- [ ] **Étape 4** : les mêmes commandes depuis un contrôleur MIDI ou un
  pédalier.
- [x] Scéno (2026-11-28) : `Sceno: 'Morceau/Partie'` dans les en-têtes des
  parties des morceaux de la setlist, avec une copie
  `Ver_2 = Ver.programs({ Sceno: … })` quand un passage rejoué change de
  visuels. Profil `default.toml` : `[followers.StageMapper]` activé.
- [x] Noms de parties (2026-11-28) : plus d'étiquettes cryptiques (`~`,
  `!`, `/`, `|`…) dans `data/strudel/*.js` : `Pont`, `Break`, `Sync`,
  `Montée`, numérotées dans un morceau (`Break 2`).
