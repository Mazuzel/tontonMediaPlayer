# tontonLiveMachine — architecture et choix techniques

> Document de travail du 2026-10-25. Il fait suite à
> `../elektron_player/vision_instrument.md` (2026-10-21), qui reste la
> référence pour le contexte (puissance des Elektron, temps réel, hardware).
> elektron_player n'est **pas modifié** : on repart de zéro. On ne fait que
> **lire** ses données (`setlist.xml`, `structure.xml`) en lecture seule.
>
> **Depuis le 2026-11-26** (ménage après la migration, `doc/menage.md`) : les
> morceaux vivent en Strudel (`songs/*/*.js`), seule source de vérité.
> L'import des machines et d'elektron_player, les fichiers TOML
> intermédiaires et le séquenceur façon Digitakt du moteur sont retirés
> (tag git `fin-migration`). Ce qu'on sait des formats Elektron est dans
> `doc/elektron-retro-ingenierie.md`. Les sections qui en parlaient
> (§5, §6) sont réduites à un renvoi ; la feuille de route (§9) garde
> l'historique.

---

## 1. Ce qu'on construit

Un séquenceur-sampler logiciel, maître du tempo, qui :

1. **émule le Digitakt** dans le set live (puis le Model:Cycles, en phase B) ;
2. **remplace elektron_player** : setlist, song mode, parties qui bouclent,
   **backing tracks (stems) au niveau du morceau**, program changes vers les
   machines externes, la scéno et les VST ;
3. offre une **UI de séquenceur** : lancer chaque pattern seul, le travailler,
   jouer avec, puis enchaîner en song mode ;
4. se pilote avec de **petits contrôleurs MIDI** choisis pour servir le son en
   live, et non plus avec l'ergonomie de composition d'Elektron.

Priorités, dans l'ordre : **timing irréprochable**, **faible conso CPU**
(un portable de 2015-2018, à côté de VST et des visuels), **simplicité**,
**modularité** (pouvoir bricoler DSP et effets). Bonus : Raspberry Pi, voire
Daisy Seed.

Non-objectifs : synchro esclave sur une clock externe, hébergement de VST (ils
tournent dans un autre logiciel, piloté en MIDI), éditeur de samples.

---

## 2. Choix techniques (recommandations)

| Sujet | Choix | Pourquoi |
|---|---|---|
| Langage | **Rust** | Pas de ramasse-miettes, sûreté mémoire, continuité avec elektron_player, cible `no_std` possible pour la Daisy (Cortex-M7). |
| Bricolage DSP | Rust natif, plus **Faust** en option | Faust génère du Rust sans runtime (`faust -lang rust`) : on prototype un filtre ou une machine en quelques lignes, et ça s'intègre comme une machine native. |
| Audio et MIDI (Linux) | **API JACK, servie par PipeWire** (crate `jack`) | Audio **et MIDI dans le même callback**, avec un horodatage à l'échantillon près. Le MIDI sortant (clock, program changes) et le MIDI entrant (learn, contrôleurs) partagent la même horloge que le son. PipeWire est déjà là (`pw-jack`). |
| Autres plateformes | Trait `AudioHost` ; `cpal` plus tard si besoin (macOS) ; HAL Daisy | Le moteur ignore qui l'appelle. |
| Format audio interne | 48 kHz, f32, stéréo, buffers de 128 frames (≈ 2,7 ms) | Standard ; 64 frames possibles si la machine suit. |
| Samples | Tout est préchargé en RAM au chargement du set, rééchantillonné à 48 kHz, `mlockall` | Zéro I/O pendant le jeu. Ordre de grandeur : quelques centaines de Mo au maximum, même avec les stems. |
| Décodage | `symphonia` (WAV, FLAC, AIFF…) | Un seul crate, pur Rust. |
| Communication entre threads | Files SPSC sans verrou (`rtrb`) ; objets lourds construits hors du thread audio, échangés par pointeur et rendus au thread de contrôle pour libération | Aucune allocation ni aucun verrou dans le callback. Vérifié en debug par `assert_no_alloc`. |
| UI | **egui / eframe, backend `glow` (OpenGL)** ; ~30 fps pendant la lecture, rien à l'arrêt | Widgets custom (grilles de pas, potards) très rapides à écrire ; OpenGL passe sur les GPU de 2015 et pèse peu à côté des visuels. iced reste possible, mais il est plus lourd pour des widgets sur mesure. |
| Morceaux | **Strudel** (`songs/<Nom>/<Nom>.js`) : patterns, sons, parties, stems et programs des machines dans un seul fichier (§7.1) | Langage de patterns éprouvé, lisible, éditable en direct. Au début, des patterns TOML importés des machines ; retirés après la migration. |
| Setlist et matériel | `setlist.toml`, profils matériel et de salle en TOML (`doc/live-setup.md` §12) | Lisibles, éditables à la main. |

### Pourquoi pas…
- **C++ / DaisySP** : écosystème Daisy plus mûr, mais on perd la sûreté et la
  continuité. Le code Mutable (MIT) et DaisySP se portent bien en Rust, voire
  s'appellent tels quels via FFI si besoin.
- **cpal en premier** : il ne fait pas de MIDI, et le MIDI via `midir` n'est
  pas synchrone avec le buffer audio. C'était une source de compromis dans
  elektron_player (`clock_offset_ms`).
- **UI web / Electron** : trop gourmande à côté des visuels.
- **Moteur et UI dans deux processus** : pas pour la v1. On garde par contre
  une frontière nette (messages `Command` / `Event` uniquement), ce qui
  permettra plus tard de séparer les deux : moteur sans écran sur une Pi, UI
  sur un autre appareil.

---

## 3. Organisation du code (workspace Cargo)

```
tontonLiveMachine/
├── crates/
│   ├── tlm-core/      # no_std : horloge, sections, voix (samples, synthés), filtres,
│   │                  #   effets, orbits, mixage. Aucune allocation dans process().
│   ├── tlm-project/   # std : samples et stems (WAV, FLAC), profils matériel et de salle
│   ├── tlm-host-jack/ # std : callback JACK, ports audio/MIDI, enregistrement
│   ├── tlm-strudel/   # std : Strudel (JS) embarqué dans QuickJS, évalue et interroge
│   └── tlm-app/       # binaire `tlm` : conducteur, live, CLI
├── tests/rendus/      # rendus de référence (non-régression du son)
└── ARCHITECTURE.md
```

Prévus au départ, jamais nécessaires : `tlm-dsp` (les briques DSP vivent
dans `tlm-core`) et `tlm-learn` (le dump a suffi, §6).

Règle d'or : **tout ce qui tourne dans le callback vit dans `tlm-core`**,
qui compile en `no_std`. Ça ne coûte presque
rien si c'est imposé dès le premier jour, et c'est la seule façon de garder
le rêve Daisy ouvert.

Le cœur expose une seule fonction temps réel :

```rust
engine.process(&mut audio_out, &midi_in, &mut midi_out, n_frames);
```

C'est elle qui gère les sections, les voix et le MIDI sortant, avec une
seule horloge : le compteur d'échantillons.

---

## 4. Le temps

- **Un compteur d'échantillons `u64`** est la seule horloge. Tout en découle.
- Résolution interne : **96 PPQN** (24 sous-pas par double croche), ce qui
  donne exactement le micro-timing Elektron (±23/24 de pas). La clock MIDI
  (24 PPQN) s'obtient en prenant 1 tick sur 4.
- Positions calculées en arithmétique entière à partir du compteur (pas
  d'accumulation de flottants, donc pas de dérive), comme le mapping exact
  des ticks d'elektron_player.
- Le tempo change aux frontières de parties (`<bpm>` de `structure.xml`).
- Les événements MIDI sortants sont placés à l'**échantillon exact** dans le
  buffer JACK. La compensation de latence par appareil (avance en ms) se
  calcule une seule fois, en enregistrant un kick de chaque côté.

---

## 5. Modèle de jeu

Le jeu s'écrit en Strudel (§7.1). Le moteur ne connaît que :
- des **sections** (`Song`, `Section`) : tempo, durée, boucle, program
  changes des machines, bus des entrées audio ;
- des **entrées** placées à l'échantillon près par le conducteur :
  `Hit` (sample), `Note` (synthé), `Midi` ;
- des **stems** mixés d'avance, un tampon par bus de mix, qui suivent les
  sections (boucle, saut, enchaînement).

Le modèle du départ (dix rôles fixes Kick, Snare… avec sous-pistes, patterns
TOML de trigs façon Digitakt, joués par un séquenceur de pas interne) a servi
à importer et valider le set, puis a été retiré le 2026-11-26. Ce qui en
reste d'utile : la convention de nommer les pistes par rôle, que les bus de
mix attrapent par regex (§7.1). Le code est au tag `fin-migration`.

---

## 6. Migration des machines Elektron

Faite et close le 2026-11-26. Le format des dumps du Digitakt (`.dtprj`) et
du Model:Cycles (`.mcprj`), les validations, le comportement MIDI observé,
les règles de traduction en Strudel et les zones d'ombre sont dans
**[`doc/elektron-retro-ingenierie.md`](doc/elektron-retro-ingenierie.md)**.
L'outil d'exploration `tools/dtprj/dtprj_dump.py` reste.

---

## 7. Song mode et setlist

Un morceau est un fichier Strudel avec un `song(...)` : ses parties
(`part(...)`), leurs durées, tempos, boucles, program changes des machines,
et ses stems (§7.1). Au début, les songs d'elektron_player (`setlist.xml`,
`structure.xml`, `tracks.xml`) étaient importées en TOML ; leur structure a
été reprise dans les `.js`, et l'import retiré.

Sémantique reprise d'elektron_player :
- Chaque machine garde son program tant qu'une partie n'en donne pas
  d'autre ; le moteur ne renvoie un program change que quand il change.
- Les stems commencent avec la première partie et s'arrêtent avec la
  dernière : ce qui dépasse la structure n'est pas joué. Ils sont mixés au
  chargement (volume, égalisation figés), en mono, un tampon par bus de mix ; le
  rééchantillonnage vers 48 kHz se fait par FFT (rubato).
- Une partie en boucle se rejoue, stems compris, jusqu'à ce qu'on la libère
  (Entrée). La décision tombe quelques centaines de ms avant la fin de
  chaque tour, au moment d'envoyer les program changes : une libération
  plus tardive vaut pour le tour suivant.

Choix propres à tlm :
- Les machines sont décrites une fois pour toutes dans le profil matériel
  (`hardware/<nom>.toml`, `doc/live-setup.md` §12) :
  port JACK, canal, clock, avance de la clock, avance des program changes,
  noms de patch. Une machine absente de la scène est simplement ignorée.
- La clock MIDI est continue sur toute la song, changements de tempo et
  boucles compris : un seul Start au début, un Stop à la fin.
- `tlm play --render` rend un morceau hors ligne, sans les machines ;
  `tlm play --record` l'enregistre joué en vrai, machines comprises.

### 7.1 Vers Strudel (décidé le 2026-10-26)

La musique s'écrira en **Strudel**, fidèle à 100 % pour le langage de
patterns, avec une couche tlm par-dessus : mode song (parties, stems qui
traversent les parties, programs des machines), bus de mixage qui attrapent
les pistes nommées par regex, contrôleurs MIDI par morceau, visualisations du
rythme.

Fidélité par construction : le vrai code de Strudel (`@strudel/core`,
`@strudel/mini`, `@strudel/transpiler`, AGPL-3.0, donc tlm aussi) tourne dans
**QuickJS** (crate `rquickjs`), avec le `repl` de strudel.cc tel quel. Seules
des broutilles navigateur sont simulées (`js/tlm-shims.js`) ; escodegen est
remplacé par astring et le moteur audio kabelsalat par un module vide.
`tools/strudel/fetch.sh` récupère les paquets depuis npm, sans Node.

Ajouts tlm à Strudel (`js/tlm-boot.mjs`) :
- le nom des labels (`kick: …`) est recopié dans chaque hap (`id`) ;
- `samples({ nom: chemin }, base)` déclare les samples, chemins relatifs au
  dossier de données.

Ajouts de la couche tlm, en plus : `.midi('MC')` (notes vers une machine du
profil matériel), `.id('kick')` (nom de piste là où un label n'est pas
possible), `inst(x => x.s(…)…)` (un son défini une fois, appelé
avec son jeu dans les parties), `mc(piste, { pitch })`
(piste du Model:Cycles, notes à la hauteur entendue), et le mode
song : `part('Chr', 16, { Digitakt: 'A01', MC: 'A01' }, jeu…)` décrit une
partie à un seul endroit (`.bpm()`, `.loop()`, `.programs()` en rendent
une copie), `song('Nom', Int, Chr, Chr.loop(), …).stems(stem(...))` n'est
que leur ordre. La syntaxe
est détaillée dans `COMMANDES.md`.

**Chemin des événements.** Le JS ne tourne jamais dans le callback audio. Le
*conducteur* (`tlm-app/src/conductor.rs`, thread de contrôle) interroge le
pattern par huitièmes de cycle, en avance, et traduit les haps en entrées du
moteur (`tlm_core::Input`) :
- `Hit` : lecture de sample placée à l'échantillon près (gain, pan, speed,
  begin/end, clip, groupe `cut`), jouée par un pool de 48 voix (la plus
  ancienne est volée) ;
- `Sample` : sample chargé en cours de jeu, ajouté à la banque sans
  allocation (place réservée) ;
- `Midi` : note, CC ou program change horodaté.

En direct, elles passent par une file SPSC sans verrou (`rtrb`) vers le
callback ; hors ligne, directement au moteur. Le temps est rationnel de bout
en bout : la trame d'un hap se calcule exactement à partir de sa position en
cycles (`Timeline::sample_of_pulse_ratio`).

**Song.** Le moteur reste maître de l'enchaînement des parties (boucles,
libération par Entrée, program changes, clock, stems) : la song Strudel
devient une `Song` du moteur, et le conducteur suit ses
décisions (`Engine::upcoming`, publié par l'hôte JACK). Le moteur décide de la
partie suivante assez tôt pour que le conducteur ne l'attende jamais
(`set_min_lookahead`). Chaque partie compte ses cycles depuis son début ; une
boucle, ou une partie qui reprend le même objet pattern, continue le compte.

**Conversion (historique).** Pendant la migration, `tlm export-strudel`
écrivait chaque song TOML en Strudel. Les 28 morceaux du set, rendus par le
séquenceur façon Digitakt depuis le TOML et par Strudel depuis le code
converti, étaient **identiques à 1 LSB près** (24 bits) et à la trame près.
Les deux sont retirés depuis ; la non-régression du son passe par les
rendus de référence (`tests/rendus/`, `COMMANDES.md`). Coût des requêtes :
0 à 2,8 % d'un cœur selon le morceau (QuickJS interprète, chaque requête
coûte selon la structure du pattern).

**Son : superdough en Rust.** Les contrôles de son de Strudel sont joués par
`tlm-core`, en suivant le code de superdough (le moteur Web Audio de
strudel.cc) :
- `synth.rs` : synthés `sine`, `triangle`, `square`, `sawtooth` (polyBLEP
  contre le repliement), partiels (`n`/`partials` : un cycle précalculé par
  le conducteur et envoyé comme sample), ADSR, niveaux de superdough (gain
  0,8, ×0,3), FM à 4 opérateurs avec matrice et enveloppes. `Automation`
  reproduit les automations Web Audio (`setValueAtTime`, rampes linéaires et
  exponentielles) et `getParamADSR`, pour que les enveloppes aient la même
  forme. Vérifié par tests : formes d'onde, ADSR, raies de Bessel de la FM.
- `filter.rs` : biquads aux formules de `BiquadFilterNode` (résonance en dB
  pour passe-bas et passe-haut), 12 ou 24 dB, coupure automatisée par
  l'enveloppe exponentielle de `createFilter` ; sur les synthés comme sur les
  samples.
- Coût mesuré : environ 0,15 % d'un cœur par voix de dent de scie avec FM et
  filtre 24 dB enveloppé (18 voix : 2,6 %).
- `fx.rs` : effets par voix des worklets de superdough (`coarse`, `crush`,
  `shape`, `distort` et ses 9 algorithmes), `postgain`, envois.
- `orbit.rs` : les orbits, bus d'effets partagés (8). Délai réinjecté comme
  `createFeedbackDelay` (1 s max, au moins 128 échantillons dans la boucle),
  sidechain `duckorbit` (rampes exponentielles de `duck`), réverb. La réverb
  de superdough est une convolution par une réponse générée (bruit, -60 dB en
  `roomsize`, passe-bas glissant de `roomlp` à `roomdim`, normalisée par le
  `ConvolverNode`). Ici, un FDN (8 lignes par canal, Hadamard, amortissement
  calé pour atteindre `roomdim` en fin de décroissance) donne la même durée
  et la même énergie (gain calculé par simulation dans le conducteur, mis en
  cache) pour une fraction du coût d'une convolution de 3 s. Délai et
  réverb ne tournent que sur les orbits qui s'en servent, et un orbit
  silencieux depuis 1 s s'endort.
- Les stems ne passent pas par les orbits.
- Mesures : `examples/strudel/effets.js` (4 voix, 2 réverbs, délai,
  sidechain) coûte environ 2 % d'un cœur hors ligne ; la charge JACK affichée
  en direct est plus haute (9 à 15 %), à creuser.

Limites actuelles : le tempo et la structure d'un morceau ne changent qu'au
lancement (les patterns, eux, changent en direct) ; tremolo, phaser,
compresseur, `djf`, bruits et `supersaw` pas encore joués ; un changement de
code s'entend environ 0,3 s plus tard.

À faire : voir `TODO.md`.

### 7.2 Jouer un set : `tlm live` (décidé le 2026-10-30)

Une interface **entièrement dans le terminal** (ratatui + crossterm) pour
mener tout le set. Le but : un set fiable, avec un peu de marge pour
improviser, sans empiler de code.

Principes :
- **Peu de code, peu de CPU** : écran redessiné 20 à 30 fois par seconde au
  plus, sans GPU (le portable fait aussi tourner VST et visuels).
- **L'interface ne peut pas faire tomber le son** : elle tourne dans son
  propre fil, envoie des ordres au conductor (qui les applique au bon
  moment) et lit un instantané de l'état. Si l'affichage se fige, son et
  clock continuent.
- **Pas d'éditeur intégré** : le fichier `.js` s'édite à côté (Geany ou
  autre) ; tlm le recharge à chaque enregistrement et affiche le résultat
  ou l'erreur.
- **Les mêmes ordres pour tout** : clavier aujourd'hui, contrôleur MIDI ou
  pédalier plus tard, sans autre logique.

Écran principal (refait le 2026-11-27, détail dans `COMMANDES.md`) : un
bandeau de transport, puis quatre panneaux, SETLIST et le morceau en
haut, RIG (suiveurs tontonOSC), NIVEAUX et JOURNAL en bas.

- **Ce qui sert en live, rien d'autre** : pas de durées, de patterns des
  machines ni de compteurs ; l'état d'un morceau ou d'une partie se lit à
  sa couleur plutôt qu'à un pictogramme.
- **Une couleur, un sens** (`crates/tlm-app/src/theme.rs`, partagé avec
  `tlm samples`) : vert ce qui joue, ambre ce qui est armé, bleu le focus
  et les touches, magenta les stems, rouge les alarmes. Couleurs fixes en
  truecolor, le fond reste celui du terminal.
- **Vue temporelle** : une ligne par source (instrument, stem, entrée),
  sous le titre de son bus, sur l'axe de temps de la frise, avec la tête
  de lecture ; les instruments joués en MIDI par les machines à la fin,
  pour garder leurs mutes.
- **De l'air quand la place le permet**, et rien qui casse sur un petit
  terminal : les marges tombent d'abord, puis les touches les moins utiles.
- **Onglet matrice** : tous les morceaux du set en lignes, leurs parties en
  colonnes, pour lancer directement une partie donnée d'un morceau sans
  passer par son début.

Commandes :

| Touche | Action | Quand |
|---|---|---|
| ↑↓, Entrée | choisir et charger un morceau | à l'arrêt (deux appuis pendant le jeu) |
| Espace | play / stop | tout de suite |
| ←→, Entrée | choisir une partie et y sauter | à la barre de mesure suivante |
| `l` | boucler la partie en cours / la libérer | à la fin de la partie |
| `n` | mettre le morceau choisi en file | enchaîné à la fin du morceau, sans blanc |
| `N` | idem, enchaîné à la fin de la **partie** en cours | transition directe |
| 1…9, 0 | couper / remettre une piste (par `id`) | **tout de suite** |
| `!` | panique : all notes off, Stop | tout de suite |
| Tab | écran principal / matrice | — |
| `q` | quitter | deux appuis |

Règles :
- **Reprendre = relancer la partie depuis son début** (program change puis
  Start) : les machines ne savent pas reprendre au milieu.
- **Sauts quantifiés** à la barre de mesure ; les program changes partent en
  avance (`program_lead_ms`), comme entre deux parties.
- **Enchaînement sans blanc** : le morceau suivant est préchargé en
  arrière-plan ; sa première partie commence à l'instant où finit la
  dernière (ou la partie en cours avec `N`), la clock continue et le tempo
  change à la jonction. Un interlude est un morceau du set comme un autre.
- **Mutes immédiats** : une piste coupée ne joue plus rien dès le bloc
  audio suivant (les notes MIDI en cours reçoivent leur note-off ; les
  sons déjà partis finissent, comme un mute Elektron) ; la remettre reprend
  au prochain coup.
- La scéno (tontonStageMapper) et le rack de VST (Patch Grid) suivent le
  set en tontonOSC : `doc/tonton-osc.md`.

Mise en œuvre (étape 1, 2026-10-30) : le moteur reçoit par sa file
d'entrées, dans l'ordre, `Song` (une song préparée hors du callback,
l'ancienne revient par une seconde file pour être libérée dehors), `Start`
(numéroté), `Stop`, `Jump` et `Loop`. Un saut avance la fin de la section
en cours à la barre choisie ; le conducteur l'apprend par
`Engine::position` (publiée par l'hôte en seqlock), avant d'avoir rien
préparé au-delà. `crates/tlm-app/src/live.rs` : fil de contrôle (JACK,
Strudel) et écran ratatui dans le fil principal.

Enchaînement (2026-11-02) : `Input::Queue` met une song en attente. Quand
la section en cours finit le morceau, le moteur l'annonce
(`Upcoming::Song`), programme ses program changes en avance, Stop puis
Start au même instant (avancés comme la clock) et sa clock en avance ;
à la jonction il échange les songs sans couper les voix qui sonnent.
Les morceaux se préparent dans un fil à part (`Conductor` est `Send` :
rquickjs en mode `parallel`) ; les stems se décodent en parallèle, se
mixent à leur fréquence puis se rééchantillonnent une seule fois (Charo :
2,2 s → 0,7 s), et donnent au passage la forme d'onde (RMS) de chacun.

Étape 2 (2026-11-02) : `Input::Queue { part_end }` enchaîne à la fin de
la section en cours (`N`) au lieu de la fin du morceau ; `Input::Mute`
coupe un instrument et `Input::Panic` arrête tout (Stop, CC 123 sur les
16 canaux). Chaque hit, note et message MIDI porte le numéro de son
instrument (`tag`, d'après son `id`) ; le moteur ignore ceux d'un
instrument coupé au moment de les déclencher, et envoie tout de suite les
note-off qu'il tient en réserve pour lui. Le morceau qui enchaîne prend
l'autre moitié des numéros (1–127 / 128–254) : ses premières notes, déjà
en route avant la jonction, ne tombent pas sous les mutes de celui qui
joue.

Étapes : (1) `tlm live` avec setlist, frise, play/stop, sauts, boucle et
ligne d'état (fait) ; (2) enchaînement des morceaux, mutes, panique (faits),
matrice ; (3) grille des pistes et formes d'onde (stems faits) ;
(4) contrôleur MIDI. Détail dans
`TODO.md` « Interface ».

---

## 8. Budget CPU (estimation à mesurer)

Hypothèse : 10 rôles, ~24 voix simultanées au maximum, filtre et drive par
voix, delay et reverb en départ, compresseur master, buffers de 128 à
48 kHz. Sur un i5 de 6e/7e génération, on vise **moins de 5 % d'un cœur**.
La reverb sera le poste le plus coûteux : on prendra une reverb simple
(Freeverb ou Dattorro), pas une convolution. Un indicateur de charge DSP et
un compteur de xruns sont visibles en permanence dans l'UI.

Côté système : réglages déjà listés dans `vision_instrument.md` §3 (PREEMPT_RT
déjà présent, gouverneur `performance`, priorité RT pour PipeWire, éventuel
cœur dédié).

---

## 9. Feuille de route

| # | Étape | Livrable | Valide |
|---|---|---|---|
| 0 | ✅ **Dump** | Format `.dtprj` percé (`doc/elektron-retro-ingenierie.md`) | Import direct, sans learn |
| 1 | ✅ **Cœur** | `tlm-core` : horloge, modèle de pattern, séquenceur, voix sample ; `tlm render` hors ligne en WAV ; tests | Timing exact par construction, sans carte son |
| 2 | ✅ **Hôte JACK** | `tlm play` : blocs de 128, program change puis Start, clock et Stop au sample près vers le Digitakt. Essai avec le Digitakt concluant, `--clock-advance-ms` réglé à 5 ms à l'oreille (valeur par défaut). Reste : `mlockall` | Joue en vrai, synchronisé avec le Digitakt (début de l'A/B) |
| 3 | ✅ **Import** | `tlm import-digitakt` : trigs, longueurs, samples → TOML (91 patterns). Learn MIDI (`tlm sniff`) seulement si un pattern pose question | Migration de ton set |
| 4a | ✅ **Song mode** | `tlm import-songs`, `tlm song` (parties, tempos, boucles, backings, program changes et clock par machine via `setup.toml`), `tlm render-song`, `tlm setlist` (§7) | Un morceau entier joue comme dans elektron_player |
| 4b | ✅ **Strudel** | Strudel dans QuickJS ; `tlm strudel` (aujourd'hui `tlm play`) en direct (rechargé à chaque enregistrement), mode song (parties, boucles, stems, programs), `.midi()`, `tlm export-strudel`, `tlm render-strudel` (§7.1) | Les 28 morceaux convertis sonnent comme le moteur, à 1 LSB près |
| 4 | **UI** | `tlm live` dans le terminal : setlist, parties, sauts, boucles, enchaînements, mutes, pistes (§7.2) | Utilisable en répétition, puis sur scène |
| 5 | **Remplacement d'elektron_player** | Pistes MIDI externes avec avance par appareil (MC, scéno, VST) ; stems au niveau du morceau | Un seul logiciel sur scène |
| 6 | **Son** | Chaîne par piste, delay et reverb, compresseur, calibrés en A/B | Ça sonne comme toi |
| 7 | **Contrôleurs** | Mapping MIDI : 10 faders de rôles, macros, mutes, fills | L'angle live qui manque au Digitakt |
| 8 | **Phase B** | Format `.mcprj` (`doc/elektron-retro-ingenierie.md`), `tlm import-cycles`, machines du Cycles traduites en FM superdough dans Strudel, un instrument par morceau (`TODO.md` « Model:Cycles ») | Migration du Model:Cycles |
| 9 | **Fantasme** | Pi, puis Daisy Seed | — |

Les commandes des étapes 1 à 4a et 8 (`render`, `play`, `import-*`, `song`,
`render-song`, `setlist`, `export-strudel`) ont servi à la migration ; elles
sont retirées depuis le 2026-11-26 (tag `fin-migration`).

---

## 10. Décisions et questions

Décidé le 2026-10-25 :
- Stems intégrés, au niveau du morceau (§7).
- Digitakt : piste *n* → canal MIDI *n* ; pas de p-locks en v1.
- Patterns Digitakt et Cycles fusionnés par partie, pas par code (fait à
  l'export, retiré depuis).
- Rôle `HiHat` (« HitHat » était une coquille).
- Le dump de projet est tenté en premier ; le learn sert de validation (§6).

Questions ouvertes :
1. Digitakt gen 1, OS 1.52 ; dump `MJP DG4.dtprj` reçu et décodé (`doc/elektron-retro-ingenierie.md`).
2. Pas de dump différentiel : périmètre de l'import limité aux trigs,
   boucles et samples (`doc/elektron-retro-ingenierie.md`).
3. ~~Format de morceau propre~~ : d'abord des TOML importés (2026-10-26),
   puis Strudel (§7.1) ; les machines sont décrites dans le profil matériel
   (autrefois `setup.toml`).
4. **Contrôleurs** : à choisir plus tard, une fois l'UI en main.
