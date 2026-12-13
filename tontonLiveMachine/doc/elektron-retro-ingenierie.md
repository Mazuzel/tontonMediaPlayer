# Rétro-ingénierie des machines Elektron (Digitakt, Model:Cycles)

Ce qu'on sait des backups de projet du **Digitakt** (`.dtprj`) et du
**Model:Cycles** (`.mcprj`), et de leur comportement en MIDI, établi entre
octobre et novembre 2026 pour migrer le set vers tlm. Elektron ne documente
pas ces formats.

Ce savoir reste sur main, même une fois le code d'import retiré. Le code est
gardé au tag git `fin-migration` (voir §7).

**Légende :**
- ✅ **validé** : recoupé avec des valeurs lues sur la machine, ou avec le contenu connu des morceaux ;
- 🔸 **supposé** : déduit de la structure ou de la musique, pas vérifié sur la machine ;
- ❓ **inconnu** : repéré, pas compris.

Toutes les valeurs sur plusieurs octets sont en **big-endian**, sauf les offsets LZ4 (little-endian).

---

## 1. Le conteneur commun (Elektron Transfer)

Les deux machines exportent par Elektron Transfer un projet de même forme.

- **Le fichier est un zip** ✅. Il contient :
  - `manifest.json`, lisible :
    - `Payload` : le nom du fichier binaire ;
    - `FirmwareVersion` ;
    - `ProductType` : `["45"]` pour le Model:Cycles ;
    - `Samples` : `FileName` et `Hash`, en décimal (Digitakt) ;
  - pour le Digitakt, les samples utilisateur en WAV, avec leur vrai nom et leur dossier (`Samples/...`) ;
  - le **payload** binaire, nommé comme le projet (`MJP DG4`).
- **Le payload** ✅ est un en-tête, puis, à partir de l'octet **0x1F**, une suite de **blocs LZ4 chaînés** :
  - **un bloc :** `[u32 BE taille compressée][bloc LZ4 brut]` ;
  - **taille d'un bloc :** 32 Kio une fois décompressé ;
  - **chaînage :** un bloc peut référencer les données des blocs précédents, ce qui oblige à décoder tout le flux d'un seul tenant ;
  - **fin du flux :** une taille nulle, suivie d'une somme de contrôle ❓ (non vérifiée).
- **Le projet décompressé** ✅ commence par le magic `BE EF BA CE`, suivi du nom du projet.
- **Le décodeur** est un LZ4 brut classique : token, littéraux, offset u16 LE, longueur de match + 4, extensions par octets 255. On le trouve dans `tools/dtprj/dtprj_dump.py` (Python) et `crates/tlm-project/src/lz4.rs` (Rust, au tag).

---

## 2. Digitakt (gen 1, OS 1.52)

Établi sur `MJP DG4.dtprj` (27 Mo, dont 77 Ko de payload, soit 3,6 Mo
décompressés). Outil d'exploration : `tools/dtprj/dtprj_dump.py`. Il liste
les patterns, affiche leurs grilles et sait vider le projet décompressé.

### 2.1 Plan du projet décompressé

| Offset | Taille | Contenu | |
|---|---|---|---|
| 0 | 420 | en-tête : magic `BEEFBACE`, nom du projet | ✅ |
| 420 | 128 × 25 088 | patterns A01 … H16 | ✅ |
| 3 211 828 | 128 × 16 × 160 | fiches de son : 16 par pattern (8 pistes audio, puis 8 MIDI) | ✅ |
| fiches du pattern − 32 | 8 × u16 | volume principal des 8 pistes audio, octet fort = valeur 0–127 | ✅ |
| 3 560 666 | 16 par entrée | table des slots de samples, terminée par une entrée nulle | ✅ |

Le pattern d'indice *k* (A01 = 0 … H16 = 127) commence à `420 + k × 25 088`.
Ses fiches de son commencent à `3 211 828 + k × 16 × 160`. C'est aussi son
**numéro de program change** : A01 → 0, B01 → 16, H16 → 127 ✅.

### 2.2 Pattern (25 088 octets)

| Offset | Contenu | |
|---|---|---|
| +96 | 16 pistes de 911 octets : 8 audio, puis 8 MIDI (même structure) | ✅ (audio) |
| +25 072 | nom du pattern, 16 octets ASCII, terminé par 0 | ✅ |
| fin de la structure | sans doute p-locks, paramètres du pattern (tempo, swing…), réglages des pistes MIDI | ❓ |

### 2.3 Piste (911 octets)

Un tableau par donnée, un élément par pas (64 pas au plus) :

| Offset | Contenu | |
|---|---|---|
| +0 | 64 × u16 BE, mot de pas : **bit 0 = trig** | ✅ |
| +0, bit 15 | retrig du pas | 🔸 |
| +128 | 64 × u8 **note** : 255 = note par défaut de la piste ; 60 = hauteur d'origine du sample | ✅ |
| +192 | 64 × u8 vélocité | 🔸 (ordre des tableaux) |
| +256 | 64 × u8 longueur de note | 🔸 |
| +320 | 64 × i8 **micro-timing**, en 1/24 de pas | 🔸 (repéré, non lu) |
| +384 | 64 × u8 **condition de trig** : 255 = aucune (voir §2.4) | ✅ |
| +448 | 64 × u8 longueur du retrig | 🔸 |
| +512 | 64 × u8 vitesse du retrig | 🔸 |
| +896 | note par défaut de la piste (60) | ✅ |
| +897 | vélocité par défaut | 🔸 |
| +905 | **longueur de la piste** en pas (1–64) | ✅ |

La longueur est propre à chaque piste, ce qui permet la polymétrie (une piste de
12 pas contre une de 16). La **vitesse de piste** (×2 … ×1/8) n'a pas été
trouvée dans le dump du Digitakt ❓. Les pistes de MJP sont toutes à ×1, ou
bien la vitesse n'a pas été lue.

### 2.4 Conditions de trig (octet +384 + pas)

C'est la numérotation d'Elektron, la même que celle de l'Analog Rytm
(libanalogrytm) ✅ :

| Code | Condition |
|---|---|
| 0–20 | probabilités : 1, 3, 4, 6, 9, 13, 19, 25, 33, 41, 50, 59, 67, 75, 81, 87, 91, 94, 96, 98, 99 % |
| 21 | 100 % (= aucune condition) |
| 22–27 | FILL, !FILL, PRE, !PRE, NEI, !NEI |
| 28 / 29 | 1ST / !1ST |
| 30–64 | a:b, dans l'ordre 1:2, 2:2, 1:3, 2:3, 3:3, 1:4 … 8:8 |
| 255 | aucune |

**Recoupé sur le dump :** F12 répartit les mêmes pas sur trois pistes, en 1:4,
2:4 et 3:4. **Usage dans MJP DG4 :** 572 trigs conditionnés au total ; aucun en
FILL, PRE ou NEI.

**Sémantique** (celle que tlm a jouée, conforme à la machine à l'oreille) :
- le *passage* compte les tours de la boucle de **la piste**, à partir de 0 ;
- `a:b` joue au passage *n* si `n mod b = a − 1` ;
- 1ST joue au passage 0 seulement, et !1ST à tous les autres.

### 2.5 Fiche de son (160 octets, une par piste)

| Offset | Contenu | |
|---|---|---|
| +48 | mode de lecture : 3 sur 297 pistes, 2 sur 15 pistes (toutes des samples d'un seul cycle d'onde : Amigo, FMsqu, Anasine, Acid Squ…), 0 sur 2 pistes (H01, H06) | 🔸 3 = normal, 2 = Loop ; 0 = REV ? ❓ |
| +52 | **numéro de slot** du sample, celui qu'affiche la machine | ✅ (F10) |
| +60 | **niveau SRC**, u16 BE en virgule fixe 8.8 (101,30 → `65 4D`) | ✅ (A01, F10) |

Le reste de la fiche ❓ : filtre, enveloppe d'amplitude, drive, envois, LFO
(probablement).

### 2.6 Samples : slots et table

- **Les numéros de slot** ✅ :
  - 0 = OFF ;
  - 1 à 8 : samples d'usine, hors de la table, absents du dump ;
  - 9 et plus : la table des slots, dont la première entrée est le slot 9.
- **Une entrée de la table** (16 octets) : `[hash u32][taille u32][fichier u32][? u32]`.
  - `hash` renvoie au `Hash` du `manifest.json` ✅.
  - `taille` vaut 80 octets d'en-tête, puis du PCM 16 bits mono à 48 kHz. Durée = (taille − 80) / 96 000 s ✅.
  - `fichier` vaut 0 ⇔ sample absent du zip ✅. C'est du **contenu d'usine** (confirmé par l'utilisateur·ice le 2026-10-27) : le Digitakt ne l'exporte jamais, ni dans le `.dtprj` ni par Transfer. Inutile de le chercher dans un dump.
  - Quatrième champ ❓.
- **Les samples d'usine** n'ont pas leur nom dans le dump. Le hash les reconnaît, car le contenu d'usine est le même partout. Table relevée sur la machine :

  | Hash | Nom | | Hash | Nom |
  |---|---|---|---|---|
  | c3ea7207 | BD2_Dirty | | 8af500f5 | SD1 Buggin |
  | d457c29d | BD Natural | | 1a6af019 | Judgement |
  | dfd24c3d | Darbuka… | | 24532c3b | Acid Squ |
  | 32eeabeb | Effit | | e9f41b9d | BD1 Weird |
  | 05e5ef5f | Kitty | | d73c6c33 | Anasine |
  | 75c8f4b5 | Noice | | 2d341aff | SD2 Flange |
  | 4ab2a079 | Amigo | | 49f53ea9 | SD School |
  | cbee1981 | FMsqu | | | |

  Pour les retrouver : le pack d'usine publié par Elektron (comparer les durées), ou un remplacement à la main.

### 2.7 Niveaux

- **Le volume principal** d'une piste (0–127) est l'octet fort de l'u16 de la piste, 32 octets avant les fiches du pattern ✅. Le volume 0 est la façon de l'utilisateur·ice de **muter un essai** : l'import n'a pas gardé ces pistes.
- **Le gain retenu** est volume / 100 × SRC / 100, en linéaire 🔸. La balance entre pistes est juste, mais la vraie courbe d'Elektron n'est pas connue.

### 2.8 Validations

Ce sont les recoupements faits sur le dump, relus sur la machine ou dans les
morceaux.

| Pattern | Ce qu'on a recoupé |
|---|---|
| A01 « CHARO RF » | piste 1 : 64 pas, 16 trigs, Su-Kick9.wav, volume 99, SRC 101,30 → gain 1,003 |
| F10 « POUPI RF » | 1 = BD1 Weird (slot 25, d'usine, volume 79) ; 2 = SD1_LinnDrum (89) ; 3 = ATHOM BLAST ; 4 au volume 0 ; 7 = Effit (slot 14, d'usine) |
| E07 « BARDINO CHR » | basse : notes 57 57 255 255 57 57 56, soit la la do do la la sol#, la ligne du SY GAMBOI du Cycles |
| F12 | conditions 1:4, 2:4, 3:4 réparties sur trois pistes |
| F15 | vide, comme prévu : c'est le pattern des intros |

Correspondance avec les `structure.xml` d'elektron_player : POUPI = F09–F12,
THS = E10–E16, UGV = C05–C12, ECRAN = G13–G14.

---

## 3. Model:Cycles (OS 1.13)

Établi le 2026-10-27 sur `MJP18.mcprj` (projet live, ProductType 45), avec
des valeurs relevées sur A01 et C01. Autres projets : `TONTN.mcprj` (futur
morceau, 5 patterns) et `STRUD.mcprj`, tous deux non étudiés.

### 3.1 Plan du projet décompressé (2 163 716 octets)

| Offset | Taille | Contenu | |
|---|---|---|---|
| 0 | 516 | en-tête : magic `BEEFBACE`, nom | ✅ |
| 516 | 96 × 14 848 | patterns A01 … F16 | ✅ |
| 1 425 952 | 96 × 7 680 | blocs de sons, un par pattern | ✅ |

### 3.2 Pattern (14 848 octets)

| Offset | Contenu | |
|---|---|---|
| +0 | 6 pistes de 722 octets | ✅ |
| +4 332 | sans doute la réserve de p-locks | ❓ |
| +14 732 | nom du pattern, 16 octets (« Charo rf ») | ✅ |
| +14 750 | **tempo**, u16 = BPM × 120 (A01 : 18 600 → 155) | ✅ |

**Piste (722 octets) :**

| Offset | Contenu | |
|---|---|---|
| +0 | 64 × u16 drapeaux de pas : **bit 0 = trig** ; bits 4, 7, 9, 15 à identifier | ✅ / ❓ |
| +128 | 64 × u8 **note** : 0x3C (60) = do 4 = la hauteur du son (PITCH) ; 255 = note par défaut | ✅ |
| +192 | 64 × u16, `FFFF` partout | ❓ |
| +320 | 64 × i8 **micro-timing**, en 1/24 de pas, non nul seulement sur des trigs | ✅ (33 pistes de MJP18 en ont) |
| +384 | 64 × u16, `FFFF` partout | ❓ |
| +512 | 64 × u8, `2E` partout | ❓ (longueur de note ?) |
| +576 | 64 × u8, `09` partout | ❓ (condition ?) |
| +640 | 64 × u8, `00` partout | ❓ (vélocité par pas ?) |
| +708 | note par défaut | ✅ |
| +709 | vélocité par défaut (100) | ✅ |
| +714 | **longueur** de la piste : 16, 32 ou 64 | ✅ |
| +715 | **vitesse** : indice dans 2x, 3/2x, **1x**, 3/4x, **1/2x**, 1/4x, 1/8x (2 = 1x, 4 = 1/2x) | ✅ (C01 : basse de 64 pas à 1/2x) |

### 3.3 Bloc de sons (7 680 octets par pattern)

| Offset | Contenu | |
|---|---|---|
| +0 | 6 fiches de son de 100 octets, une par piste | ✅ |
| +600 | 80 octets d'**effets du pattern** : +6 temps de délai, +10 taille de réverb, tous deux stockés moins 1 (C01 : 15 → 16, 50 → 51) | ✅ |
| +680 | 64 fiches de 100 octets, vides dans MJP18 (sons verrouillés par pas ?) | ❓ |
| +7 080 | 600 octets | ❓ |

**Fiche de son (100 octets).** Elle commence par `BEEFBACE`, avec le **nom** en
+12 (16 octets). Chaque paramètre est l'octet fort d'un u16 ; l'octet suivant
est le réglage fin, en 1/256, quand il sert.

| Octet | Paramètre | Codage | Validé |
|---|---|---|---|
| +30 | LFO speed | 64 + valeur (112 → 48) | A01/1 |
| +32 | LFO mult | ×2^n (4 → ×16) | A01/2 |
| +36 | LFO destination | 10 = PTCH ; les autres ❓ | A01/2 |
| +38 | LFO forme | 4 = ENV ✅ ; les autres 🔸 dans l'ordre Elektron TRI, SINE, SQR, SAW, ENV, RMP, RND | A01/2 |
| +44/+45 | LFO depth | 64 + valeur, fin en /256 (75 + 76/256 → 11,3) | A01/2 |
| +46 | **machine** | 0 KICK, 1 SNARE, 2 METAL, 3 PERC, 4 TONE, 5 CHORD | préfixes des noms ; A01/2 = TONE |
| +48/+49 | **pitch** | 64 + valeur, fin en /256 (55 + 102/256 → −8,6) | A01/1, A01/2 |
| +50 | color | brut 0–127 | A01/1 |
| +52 | shape | brut | A01/1 |
| +54 | sweep | brut | A01/1 |
| +56 | contour | brut | A01/1 |
| +58 | punch | 0/1 | A01/2 |
| +60 | gate | 0/1 | A01/2 |
| +66 | decay | brut | A01/1, A01/2 |
| +68 | volume/dist | brut (100 = son neuf ; les basses et kicks saturés montent à 108–114) | A01/1 |
| +70 | envoi délai | 0 = OFF | A01/1 |
| +72 | envoi réverb | brut | A01/1 |

**À identifier** ❓ :
- les octets +34, +40, +42 et +62 (+62 vaut 64 partout : le pan ?), +74, et +92 à +95 ;
- le swing (relevé à 50 % sur A01) ;
- la vélocité par pas, les conditions et les p-locks.

### 3.4 Validations

| Pattern | Ce qu'on a recoupé |
|---|---|
| A01 « Charo rf » | tempo 155 ; délai 16, réverb 1 ; piste 1 KICK pitch −3, decay 16, color 2, shape 27, sweep 36, contour 62, volume 98, envoi réverb 14, LFO speed 48 ; piste 2 TONE pitch −8,6, decay 20, punch, LFO ENV ×16 → PTCH, depth 11,3 |
| C01 | délai 16, réverb 51 ; piste 2 envois délai 0, réverb 37 ; piste 5 (basse) 64 pas à 1/2x, notes 59 57 58 59… |

Le dump est **figé au 2026-10-27**. Depuis, C01 et C02 n'ont plus de trigs
sur la machine : ils ne servent qu'à fournir les six sons, joués en MIDI par
tlm (`mc(...)`).

---

## 4. Ce que la machine fait en MIDI (observé avec tlm)

Ces comportements restent pris en compte par le code de jeu (profil matériel
`data/hardware/*.toml`, `conductor.rs`). Les réglages sont décrits dans
`COMMANDES.md`.

- **Program changes** : la machine change de pattern à la fin du pattern en
  cours. Le program change doit donc **arriver avant cette fin**, sinon il
  ne joue qu'au tour suivant. tlm l'envoie `program_lead_ms` en avance
  (300 ms). Canal 10 pour les deux machines (réglage MJP). Un program change
  vers le pattern en cours ne le recharge pas 🔸.
- **Clock** : avance de 5 ms sur le son (`clock_advance_ms`), pour compenser
  la latence des machines.
- **Ordre au même instant** : note-off, puis Stop / Start / clock, puis le
  reste. Des notes envoyées avant le Start dans la même trame étaient
  perdues par le Cycles.
- **Cycles, notes qui bourdonnent** (OS 1.13) : une note MIDI tenue au Stop
  ou au changement de pattern peut sonner sans fin. Elle ignore son
  note-off, même 150 ms en avance, et les CC 120 / 123 (sauf, inexpliqué, au
  premier arrêt après le lancement de tlm). Seul un **nouveau trig** sur la
  piste la coupe. tlm contourne le problème avec `release_retrig` : chaque
  note relâchée est rejouée 100 ms à vélocité 1. Constaté le 2026-11-13, par
  capture du MIDI.
- **Cycles, hauteur** : la note 60 joue le son à son PITCH, et chaque
  demi-ton autour le transpose. `mc(piste, { pitch })` sert à écrire les
  notes à la hauteur entendue. La piste *n* reçoit sur le canal *n*.
- **Cycles, durée des notes** : avec GATE allumé, une note MIDI tient la
  place de son pas ; sans GATE, elle suit le DECAY 🔸 (à confirmer piste par
  piste).
- **Digitakt, entrée audio USB** : le son que tlm envoie par l'USB arrive à
  −24 dB dans le Digitakt. Ce niveau se règle sur la machine, pas dans tlm.

---

## 5. Traduction vers Strudel (ce que faisait `export-strudel`)

Ce sont les règles qui ont servi à convertir les patterns en `.js`. Elles
restent utiles pour reprendre un pattern à la main.

**Digitakt :**
- **Une piste devient un instrument à samples**, avec son propre groupe
  `cut` : une voix par piste, et chaque coup coupe le précédent, même d'un
  pattern à l'autre.
- **Gain :** le gain de §2.7, la vélocité fondue dedans.
- **Pas par cycle**, une mesure de 4 noires par cycle : ×1 = 16 pas, ×2 = 32,
  ×3/2 = 24, ×3/4 = 12, ×1/2 = 8, ×1/4 = 4, ×1/8 = 2.
- **Longueur différente de 16 pas** (polymétrie) : la boucle se répète sur le
  nombre de cycles qu'il faut.
- **Note** : 60 = hauteur d'origine = `c2` sur un sample (convention
  superdough). Une transposition de *n* demi-tons s'écrit *n* demi-tons
  au-dessus de `c2`.
- **Conditions :**
  - `a:b` s'écrit dans la grille, sur autant de tours qu'il faut
    (`"<x!3 [x ~ ~ x]>"` pour un trig en 4:4) ;
  - 1ST et !1ST s'écrivent `.first(n)` / `.notFirst(n)`, *n* étant la boucle
    de la piste en cycles ;
  - une probabilité s'écrit `.degradeBy(1 − p)`, avec le tirage de Strudel ;
  - FILL, PRE et NEI ne sont pas traduits : le trig joue à chaque tour.
- **Micro-timing** : non traduit (signalé).

**Model:Cycles :** chaque son devient un instrument FM superdough. C'est une
traduction approximative, une base à retoucher à l'oreille, pas une
émulation. Voir `cycles::controls` au tag.
- **Base de note par machine** : KICK 34, SNARE 55, METAL 84, les autres 60 ;
  plus PITCH, plus (note − 60).
- **DECAY** : 0,05 s à 0, 8 s à 127, exponentiel.
- **KICK** : sinus, clic FM bref (`fm` 1 + 4 × color, `fmdecay` court), chute
  de hauteur rapide d'au moins deux octaves (`penv` 24 + 24 × sweep).
- **SNARE** : FM inharmonique (rapport 1,47) et passe-haut. Remplacée par un
  sample en pratique.
- **METAL** : carré, FM (rapport √2 + 2 × shape), passe-haut haut.
- **PERC** : sinus, FM au rapport entier choisi par shape.
- **TONE** : triangle plutôt que sinus, sinon les basses n'ont aucun
  harmonique.
- **CHORD** : dent de scie filtrée ; accord choisi par shape / 16 parmi
  majeur, mineur, maj7, min7, 7, sus4, quinte + octave, diminué.
- **GATE** donne `sustain(.4)` (TONE, CHORD). VOL/DIST au-delà de 100, plus
  PUNCH, donnent `shape`, borné à 0,7, avec un gain compensé.
- **LFO ENV vers PTCH** : une enveloppe de hauteur de plus.
- **Effets du pattern** : `roomsize` = 0,5 + 4 × taille / 127 ;
  `delaytime` = TIME / 32 noires, car le TIME d'Elektron compte en 1/128 de
  ronde.

---

## 6. Zones d'ombre

**Digitakt :**
- Les conditions FILL, PRE et NEI ont été décodées, mais jamais jouées, et ne
  sont pas utilisées dans MJP DG4.
- Le micro-timing (+320) et les retrigs (bit 15, +448, +512) ont été repérés
  sur la structure, mais jamais lus ni vérifiés.
- La vélocité (+192), la longueur de note (+256) et la vélocité par défaut
  (+897) sont supposées d'après l'ordre des tableaux.
- La vitesse de piste n'a pas été trouvée.
- Le mode de lecture (+48) : 2 = Loop est supposé et 0 est inconnu. Les
  paramètres `loop`, `loopBegin` et `loopEnd` de superdough ne sont pas
  joués par tlm.
- Le reste de la fiche de son est inconnu : filtre, enveloppe, drive,
  envois, LFO.
- La fin du pattern est inconnue : p-locks, tempo, swing, paramètres de
  pattern.
- Les pistes MIDI 9–16 sont hors périmètre : même structure, jamais lues.
- La courbe des volumes (volume, SRC) est inconnue : un gain linéaire est
  utilisé.
- La somme de contrôle après le flux LZ4 n'est pas vérifiée.
- La vraie source du léger écart (~0,03 %) entre l'ancien moteur et le
  Strudel exporté n'a jamais été trouvée. Ce n'est pas un problème de
  format.

**Model:Cycles :**
- Les bits 4, 7, 9 et 15 des drapeaux de pas.
- Les tableaux à `FFFF`, `2E`, `09` et `00` : longueur de note, condition,
  vélocité par pas ?
- La réserve de p-locks (+4 332) et les 64 fiches vides du bloc de sons.
- Les octets +34, +40, +42, +62, +74, +92 à +95 de la fiche de son.
- Les destinations du LFO autres que PTCH, et les formes autres que ENV.
- Le swing et le pan.
- Le reste des 80 octets d'effets du pattern : feedback du délai, réverb,
  etc.
- `TONTN.mcprj` et `STRUD.mcprj` n'ont pas été étudiés.

**Comportement :**
- Le bourdonnement du Cycles entendu une fois au lancement de tlm, sans rien
  jouer, n'a pas été reproduit.
- Est-ce qu'un program change vers le pattern en cours le recharge ?
- Comment GATE et la durée des notes MIDI se comportent-ils piste par piste ?

**Idée jamais réalisée, le « learn MIDI » :** faire jouer chaque pattern par
la machine (la piste *n* émet sur le canal *n*), enregistrer le MIDI, puis le
replier modulo la longueur de piste. On en déduirait les pas, le
micro-timing et les vélocités, et les conditions à partir des passages
(présent un tour sur *b* → `a:b`). Ce serait une vérité terrain pour valider
les champs 🔸 ci-dessus. Le dump a suffi, ce n'a jamais été fait.

---

## 7. Retrouver le code et les dumps

- **Le code d'import, au tag `fin-migration`** (`git show fin-migration:<chemin>`) :
  - `crates/tlm-project/src/digitakt.rs` : lecture du `.dtprj`, rapport d'import, samples d'usine ;
  - `crates/tlm-project/src/cycles.rs` : lecture du `.mcprj`, traduction en FM (`controls`) ;
  - `crates/tlm-project/src/lz4.rs` : décodeur LZ4 chaîné ;
  - `crates/tlm-project/src/strudel_export.rs` : traduction en Strudel (§5) ;
  - `crates/tlm-project/src/mjp.rs` : lecture des songs d'elektron_player (`setlist.xml`, `structure.xml`, `tracks.xml`).
- **Les tests sur les vrais dumps** (`real_dump_if_present` dans `digitakt.rs` et `cycles.rs`) contiennent les valeurs relevées sur la machine. Ils tournent si les dumps sont à la racine du dépôt.
- **L'outil Python** est `tools/dtprj/dtprj_dump.py`. Il est autonome, sans dépendance, et peut rester utile pour explorer un nouveau dump.
- **Les dumps**, non versionnés (`*.dtprj` et `*.mcprj` sont gitignorés) :
  - `MJP DG4.dtprj` et `MJP18.mcprj` à la racine du dépôt ;
  - les projets du Cycles dans `~/Dropbox/model_cycles_dump_for_tlm/`.
