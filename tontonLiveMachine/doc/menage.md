# Ménage de la codebase (après la migration)

Ouvert le 2026-11-26. La migration des morceaux depuis les dumps des machines
vers Strudel est terminée : `data/strudel/*.js` est la source de vérité. Le
but est de recentrer le code sur l'usage réel et de retirer ce qui deviendrait
de la dette. On avance **pas à pas**, une case à la fois, avec accord avant
chaque étape.

## 1. État des lieux

Le code compte environ 16 300 lignes de Rust (sans les tests à part).

### Ce qui sert au jeu réel : à garder

- **Commandes :**
  - `tlm live` : le set ;
  - `tlm strudel` : un morceau, avec ou sans `--record` ;
  - `tlm render-strudel` : rendu hors ligne, sans les machines ;
  - `tlm samples` : navigateur de samples ;
  - `tlm ports` : vérification des ports JACK.
- **`tlm-app` :**
  - `conductor.rs` : Strudel → entrées du moteur ;
  - `live.rs` et `strudel.rs` ;
  - `stage.rs` et `ultrapate.rs` ;
  - `browse.rs`.
- **`tlm-host-jack`** en entier.
- **`tlm-strudel`** en entier : Strudel embarqué, avec `examples/haps.rs`.
- **`tlm-project` :** `profile.rs` (profils matériel et de salle) et `samples.rs` (samples et stems).
- **`tlm-core`, le moteur son :**
  - `synth`, `filter`, `fx`, `orbit`, `duck`, `hit`, `sample`, `midi`, `clock` et `rng` ;
  - `song.rs` : enchaînement des parties, program changes, stems, bus des entrées ;
  - `engine.rs`, sauf la lecture des patterns Digitakt.
- **Outils :**
  - `tools/render_setlist.py` ;
  - `tools/stems-48k.sh` ;
  - `tools/strudel/fetch.sh` (mise à jour de Strudel) ;
  - `tools/machine_stems.py` et `tools/mc_patterns.py` : outils pour les machines, à juger à l'usage.
- **`examples/strudel/*.js`** : petits morceaux sans samples, utiles pour les tests de charge.

### La chaîne de migration : à retirer

Les TOML (`data/patterns/`, `data/songs/*.toml`) sont l'étage intermédiaire
entre les dumps et le Strudel. Tout ce qui les produit, les lit ou les
convertit part avec eux.

| Où | Quoi | Rôle | Lignes |
|---|---|---|---|
| `tlm-app/main.rs` | `import-digitakt`, `import-cycles`, `import-songs` | dumps / elektron_player → TOML | ~400 en tout |
| `tlm-app/main.rs` | `export-strudel` | TOML → `.js` | (idem) |
| `tlm-app/main.rs` | `song`, `play`, `show`, `render`, `render-song`, `setlist` | jouent ou affichent les TOML | (idem) |
| `tlm-project` | `digitakt.rs`, `lz4.rs` | lecture du `.dtprj` | 600 |
| `tlm-project` | `cycles.rs` | lecture du `.mcprj`, machines → FM | 520 |
| `tlm-project` | `mjp.rs` | songs d'elektron_player | 240 |
| `tlm-project` | `pattern_file.rs`, `song_file.rs` | format TOML | 600 |
| `tlm-project` | `strudel_export.rs` | TOML → Strudel | 1 190 |
| `tlm-core` | `pattern.rs`, `sequencer.rs`, la partie patterns d'`engine.rs` | séquenceur de pas façon Digitakt, voir ci-dessous | ~500 |
| `tools/` | `dtprj/dtprj_dump.py` | relevé brut du `.dtprj` (à garder, voir étape 4c) | 150 |

Cela fait environ 4 000 lignes, un quart du code. Ce sont aussi les parties
les plus fragiles : formats rétro-ingéniérés, et un écart Digitakt ↔ Strudel
déjà ouvert dans `TODO.md`.

**Ce que fait ce « séquenceur façon Digitakt ».** Il ne reproduit pas le son
de la machine. Il ne reproduit que sa façon de placer les coups dans le temps.
- **Ce qu'il lit :** un pattern TOML (une piste par rôle, comme Kick 1 ou Snare 1), avec pour chaque piste :
  - la longueur en pas et la vitesse ;
  - le sample, le niveau, le pan et le mute ;
  - des trigs : pas, micro-timing en 1/24 de pas, vélocité, condition (`a:b`, 1st, !1st, probabilité) et transposition.
- **Ce qu'il calcule :** `sequencer.rs` (`track_events`) donne, bloc par bloc, les trigs qui tombent, passage par passage de la boucle. Cela permet aux pistes de longueurs différentes de se décaler (polymétrie) et aux conditions de dépendre du numéro de passage.
- **Ce qu'il joue :** `engine.rs` (`Engine::render`, avec `Voice::trigger` et `Voice::render`) donne une voix par piste. Chaque trig relance le sample depuis le début, en coupant le précédent comme sur la machine, avec gain × vélocité, pan à puissance constante et transposition par interpolation linéaire.
- **Ce qu'il ne fait pas :** ni filtre, ni enveloppe, ni effets, ni LFO, ni p-locks. C'est un lecteur de samples brut.
- **Qui l'utilise :** `tlm song`, `tlm play` et `tlm render[-song]` lisent les TOML et donnent `Song.patterns` au moteur. Les morceaux Strudel ne l'utilisent jamais : leurs coups passent par `Hit` et `Note` (`render_hits`), avec tout superdough.

Deux dépendances sont à défaire avant de retirer quoi que ce soit :
- **`browse.rs`** utilise `strudel_export::SampleNames`, à déplacer dans `samples.rs`.
- **`setlist.toml`** est lu par `tlm live` (à garder) et écrit par `import-songs` (à retirer). Le fichier reste ; seule son écriture disparaît.

### Le savoir sur les machines : à garder sur main

Le format du `.dtprj` du Digitakt et du `.mcprj` du Model:Cycles a été
rétro-ingéniéré. Ce savoir est aujourd'hui éparpillé :
- `ARCHITECTURE.md` §6.1 à §6.3 ;
- les commentaires de `digitakt.rs` et `cycles.rs` ;
- `tools/dtprj/dtprj_dump.py` ;
- `data/IMPORT-*.md` (gitignorés).

Il doit être rassemblé dans une doc qui reste sur main, **avant** de retirer
le code. Elle décrira ce qu'on sait et les zones d'ombre :
- conditions FILL, PRE et NEI ;
- micro-timing et retrigs ;
- mode Loop des samples (octet +48) ;
- swing, pan et vélocité par pas du Cycles ;
- samples d'usine jamais exportés ;
- etc.

### Le filet de sécurité à remplacer

La non-régression de `CLAUDE.md` compare `render-song` (patterns TOML joués par le séquenceur façon Digitakt) à
`render-strudel`. Elle disparaît avec la chaîne de migration. La remplacer
**avant** de toucher au moteur :
- **fait :** voir l'étape 2. C'est le test `rendus`, qui refait les rendus et exige 0 LSB d'écart.

### `data/` (gitignoré)

- **Legume et TJCLP :** seules des lignes en commentaire lisaient encore `songs/`. Elles pointent maintenant vers `songs-48k/`. Toute la setlist lit `songs-48k/`.
- **Les copies 48k :** tous les stems de `data/songs/` ont leur version dans `data/songs-48k/` (vérifié le 2026-11-26).
- **Les cinq `.js` hors setlist** qui lisaient `songs/` (AgeIdiot, Bardino, Consanguins, Intro_Concert, Patriarquoi) lisent maintenant `songs-48k/`. Seuls les chemins ont changé.
- **Les `.js` hors setlist** restent pour une réutilisation future : on n'y touche pas sans accord.
- **Supprimer `data/songs/`** retire aussi les `songs/*.toml`, ce qui est cohérent avec l'étape 3.

## 2. `render-strudel` et `tlm strudel --record` : unifier ?

**Ce qu'ils partagent déjà.** Les deux construisent le même `Conductor`
(Strudel → entrées) et le même `Engine`. Les deux enregistrent la **somme des
bus de mix** :
- `render-strudel` le fait par `engine.process` ;
- `--record` le fait par `record_block`, côté JACK.

`render` tient en 60 lignes. Le cœur est donc déjà unifié.

**Ce qui les sépare, et doit rester séparé.** C'est le pilote :
- **`render-strudel`** tourne hors ligne, aussi vite que possible, et il est **déterministe** : même code, même fichier au bit près. C'est ce qui en fait l'outil de non-régression et de rendu sans le Cycles.
- **`--record`** tourne en temps réel sur JACK, avec les machines, la clock, les entrées audio et la gigue de la carte son. Aucun enregistrement n'est identique à un autre.

Fusionner ces deux boucles, par exemple avec un faux JACK, ou en faisant
passer le rendu par la carte son, coûterait cher. On perdrait soit le
déterminisme, soit la vitesse, pour aucun gain.

**Où l'écart est vraiment gênant : l'interface.**
- deux commandes pour un même geste (« ce morceau → un WAV ») ;
- des options différentes :
  - `--cycles` d'un côté ;
  - `--tail`, `--from` et `--clock` de l'autre ;
- des messages de parties à des formats différents.

**Proposition, à décider plus tard :**
- garder deux pilotes ;
- n'offrir qu'une commande : `tlm strudel x.js --render out.wav`, qui tourne hors ligne, à côté de `--record out.wav`, qui tourne en temps réel ;
- mettre en commun les options qui ont un sens des deux côtés : `--from`, `--tail`, `--data`, `--hardware` et `--gain` ;
- garder `--cycles` pour le seul rendu d'un code sans `song(...)` ;
- partager le format des lignes « ▶ partie ».

Pour toi, ce serait `--render` ou `--record` sur la même commande. Rien ne
change dans le moteur.

## 3. Checklist

Chaque case se fait sur accord, avec `cargo test` et `clippy` à la fin, plus
les rendus de référence dès qu'ils existent.

- [x] **0.** Legume et TJCLP lisent `songs-48k/` (2026-11-26 ; il ne restait que des lignes en commentaire).
- [x] **0 bis.** Les cinq `.js` hors setlist lisent `songs-48k/` (2026-11-26 ; seuls les chemins des stems ont changé, rendus vérifiés sans avertissement).
- [x] **0 ter.** `data/songs/` supprimé (fait par toi, le 2026-11-26). Les suppressions de données restent toujours de ton ressort.
- [x] **1.** Tag annoté `fin-migration` sur `64c6ee6` (2026-11-26, local, pas de remote). Tout le code retiré reste récupérable : `git checkout fin-migration`, ou `git show fin-migration:<fichier>`.
- [x] **2.** Rendus de référence (2026-11-26), faits avec le code du tag `fin-migration` :
  - **Le test :** `crates/tlm-app/tests/rendus.rs`, six tests (synthés, filtres et FM, effets, samples, parties, stems), dans `cargo test --workspace`. Écart toléré : 0 LSB.
  - **Les fichiers :** morceaux autonomes dans `tests/rendus/`, sons générés par `tests/rendus/sons.py`, références en FLAC 24 bits (2,8 Mo).
  - **Vérifié :** chaque fonction testée change le rendu quand on la retire (aucune n'est ignorée en silence), et une modification d'un seul pas est vue au bon instant.
  - **Pas couverts :** bus de mix et `duck` (le rendu WAV mixe tous les bus), MIDI et program changes.
  - **Doc :** section « Rendus de référence » de `COMMANDES.md` ; `CLAUDE.md` (« Vérifier ») pointe dessus.
- [x] **3.** `doc/elektron-retro-ingenierie.md` (2026-11-26) : Digitakt et Model:Cycles.
  - **Le contenu :** formats (conteneur, plans, pistes, conditions, fiches de son, slots), validations, comportements MIDI observés, règles de traduction en Strudel, zones d'ombre, et où retrouver code et dumps.
  - **Les statuts :** chaque champ est marqué validé, supposé ou inconnu.
  - **Les sources :** `ARCHITECTURE.md` §6, commentaires et tests de `digitakt.rs`, `cycles.rs` et `strudel_export.rs`, `dtprj_dump.py`, rapports d'import, `COMMANDES.md` (MIDI).
- [x] **4.** Retirer les TOML et leur chaîne (2026-11-26) :
  - **4a.** `SampleNames` (noms courts des samples, pour `tlm samples`) est dans `samples.rs`, avec un test ; `program_of` (A01 → 0) est dans `profile.rs`.
  - **4b′.** Les outils des machines ne lisent plus les TOML :
    - `tlm strudel --machines-only` : tlm suit la structure du morceau et n'envoie que le MIDI, sans aucun son à lui ni stems (test dans `conductor.rs`) ;
    - `tools/machine_stems.py` part d'un `.js` (celui du set, ou un qui choisit les patterns du Digitakt, comme `data/digitakt-stems/*.js`). Les pistes du Digitakt viennent du `.dtprj` via `dtprj_dump.py`, qui lit maintenant aussi le volume des pistes. Pour les 4 morceaux déjà faits, il retrouve les mêmes pistes que l'ancien outil. Pour le Cycles, il liste les 6 pistes : sans lecteur `.mcprj`, ses propres trigs sont inconnus ;
    - `tools/mc_patterns.py` ne lisait déjà que `data/setlist.toml` : inchangé.
  - **4b.** Commandes retirées : `import-digitakt`, `import-cycles`, `import-songs`, `export-strudel`, `song`, `play`, `show`, `render`, `render-song`, `setlist`.
  - **4c.** Modules retirés : `digitakt`, `lz4`, `cycles`, `mjp`, `pattern_file`, `song_file` et `strudel_export`, ainsi que `find_root` et `profile::write_defaults`, qui n'avaient plus d'appelant. Dépendances retirées : `zip`, `roxmltree`, et `serde_json` dans `tlm-project`. `tools/dtprj/dtprj_dump.py` est gardé.
  - **Doc :** `COMMANDES.md`, `README.md` et `CLAUDE.md` (organisation) sont à jour. Le reste des docs attend l'étape 6.
  - **4d.** Côté `data/` (à faire par toi) : `patterns/`, `IMPORT-*.md` et `digitakt-slots.toml` ne sont plus lus par rien. **À garder :** `digitakt-stems/*.js`, qui choisissent encore les patterns du Digitakt pour `machine_stems.py`, et `setlist.toml`.
- [x] **5.** Retirer le séquenceur façon Digitakt de `tlm-core` (2026-11-26) :
  - **Retiré :** `pattern.rs`, `sequencer.rs` et `rng.rs` (qui ne servait qu'aux conditions de trig) ; `Song.patterns`, `Song::single` et `Section.pattern` ; les voix par piste d'`engine.rs` (`Voice`), les bus par rôle (`Engine.buses`) et la phase des patterns d'une section à l'autre (`Instance.origin`). `Engine::render` ne mixe plus que les stems.
  - **Tests :**
    - retirés, parce qu'ils ne testaient que les patterns : transposition par trig, bus par rôle muté, et le test de précision à l'échantillon, déjà couvert pour les hits par `hits_are_sample_accurate_whatever_the_block` ;
    - réécrits avec des hits : la clock et les program changes (avec en plus un clic après l'arrêt, que `stop` doit effacer), et le changement de tempo (clock et fin de morceau).
  - Les rendus de référence restent à 0 LSB.
- [x] **6.** Docs à jour (2026-11-26) :
  - **`ARCHITECTURE.md` :**
    - une note en tête dit ce qui a été retiré ;
    - §2 et §3 décrivent l'état actuel ;
    - §5 devient « Modèle de jeu », court ;
    - §6 est un renvoi vers `doc/elektron-retro-ingenierie.md` ;
    - §7 décrit le morceau en `.js` ;
    - la conversion de §7.1 passe en historique ;
    - la feuille de route garde l'historique, avec une note sur les commandes retirées.
  - **`TODO.md` :** les points d'import encore ouverts vont dans « Migration depuis les machines (close) », marqués `[-]` ; les autres points ne renvoient plus à l'import.
  - **`MORCEAUX.md`, `sceno_adaptation.md` :** plus de renvoi à `export-strudel`, `render-song` ou `IMPORT-digitakt.md`.
  - **`CLAUDE.md` :** l'intro et l'« État » sont à jour ; la vérification l'était depuis l'étape 2.
  - **Restent, voulus :** les mentions historiques (feuille de route, points cochés de `TODO.md`).
- [x] **7.** Une seule commande (2026-11-26) : `tlm strudel` et `render-strudel` deviennent **`tlm play <fichier.js>`**.
  - **Les modes :** le jeu en direct par défaut ; `--record x.wav` enregistre le jeu en vrai, machines comprises ; `--render x.wav` rend hors ligne, de façon déterministe (avec `--cycles` sans `song(...)`).
  - **Le code :** les deux pilotes restent séparés (§2), dans `play.rs`, l'ancien `strudel.rs`.
  - **Les options :** clap refuse avec `--render` celles du direct (`--record`, `--tail`, `--from`, `--clock`, `--no-audio`, `--seconds`, `--machines-only`, `--venue`), et `--cycles` sans `--render`.
  - **Mis à jour :** `render_setlist.py`, `machine_stems.py`, `rendus.rs`, les en-têtes des `.js` d'exemple et de test, et les docs.
