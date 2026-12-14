# Notes pour Claude

Séquenceur/sampler live en Rust qui remplace elektron_player et joue le
set (avec ou à la place du Digitakt et du Model:Cycles). Syntaxe de jeu : **Strudel** (vrai Strudel 1.2.6 dans QuickJS),
son : port Rust de **superdough** (moteur Web Audio de strudel.cc).
Conception : `ARCHITECTURE.md`. Commandes : `COMMANDES.md`. Travail restant :
`TODO.md`. Mettre un morceau au propre (à la main) : `MORCEAUX.md`.
Patch Grid et la scéno (tontonStageMapper) suivent tlm en tontonOSC :
`doc/tonton-osc.md`.

## Règles de travail

- Répondre en français ; utilisateur·ice : pronoms neutres (iel / they).
- **Ne jamais modifier** `~/dev/elektron_player` : lecture seule.
  `~/MJP/data` (le bundle de scène) est modifiable depuis le
  2026-11-27, mais on n'y supprime rien sans accord.
- Compilations : `-j2` au plus et `free -h` avant. Un manque de RAM plante
  la session de l'utilisateur·ice.
- Committer **seulement à la demande**. Fin de message de commit :
  `Co-Authored-By: Claude …`.
- Tenir à jour `COMMANDES.md` (chaque commande / option / syntaxe) et
  `TODO.md` (cocher, ajouter ce qu'on repousse).
- Ne pas démarrer un chantier de `TODO.md` sans accord.
- Cœur temps réel (`tlm-core`) : `no_std` + `alloc`, **aucune allocation ni
  verrou dans le callback JACK**. Ce qui alloue (calibrations, parsing) se
  fait dans le conductor et se met en cache.
- Priorité CPU faible : vieux portable avec VST et visuels en même temps.
- Le setup réel est dans le bundle de scène `~/MJP/data` (dossier de
  données par défaut avec `TONTON_BUNDLE=~/MJP`, sinon `data/` du dépôt) :
  `setlist.toml`, `songs/<Morceau>/<Morceau>.js` et ses stems `audio/`,
  `samples/`, `hardware/`, `venue/`. `hardware/default.toml` envoie du MIDI
  au Digitakt branché. Pour les essais : `--hardware fallback` (sortie de
  l'ordinateur, aucune machine ni entrée), un dossier de données à part
  sans `hardware/`, ou `--no-audio`. Le `data/` du dépôt (gitignoré) garde
  les rendus et les prises de stems.

## Organisation

- `crates/tlm-core` : moteur RT. `engine.rs` (découpe en blocs de 128,
  déclenche, rend les voix puis les orbits), `hit.rs` (samples), `synth.rs`
  (oscillateurs polyBLEP, `Automation` = sémantique Web Audio, ADSR, FM 4
  opérateurs, pitch env, vibrato), `filter.rs` (biquads Web Audio, résonance
  en dB pour lp/hp), `fx.rs` (shape, distort ×9, crush, coarse, sends),
  `orbit.rs` (8 orbits : délai, réverb FDN, duck ; son direct par bus de
  mix, `LANES`), `song.rs` (sections, program changes, stems). `process_lanes` rend un tampon
  par bus de mix et y ajoute les entrées audio.
- `crates/tlm-host-jack` : client JACK ; ports audio du profil (regex),
  matrice de gains [bus 0 G, D, bus 1…] → sorties dans le callback.
- `crates/tlm-app` : CLI `tlm` ; `conductor.rs` interroge Strudel par
  fenêtres de 1/8 de cycle et traduit les haps en `Input::{Sample, Hit,
  Note, Midi}` (rtrb SPSC vers JACK) — c'est là que vivent les défauts de
  superdough (gain 0.8, synthé ×0.3, `s` = triangle, etc.). `live.rs` :
  `tlm live` (fil de contrôle + écran ratatui, ARCHITECTURE.md §7.2).
  `theme.rs` : couleurs par rôle et panneaux des écrans.
  `stage.rs` : `--hardware`/`--venue` → connexions JACK. `tonton_osc.rs` :
  les suiveurs (Patch Grid, scéno), `doc/tonton-osc.md`.
- `crates/tlm-strudel` : Strudel embarqué (`js/`, licence AGPL acceptée).
  `examples/haps.rs` affiche les haps d'un code.
- `crates/tlm-project` : `samples.rs` (samples et stems, WAV/FLAC,
  rééchantillonnage), `profile.rs` : profils matériel et de salle
  (`doc/live-setup.md` §12), calcul des gains. Les imports des machines
  sont retirés (tag `fin-migration`, `doc/elektron-retro-ingenierie.md`).
- `examples/strudel/*.js` : exemples sans samples (collables sur strudel.cc
  pour comparer à l'oreille).

## Vérifier

```sh
cargo test --workspace && cargo clippy --workspace --all-targets
```

La non-régression du son est dans ces tests : `crates/tlm-app/tests/rendus.rs`.
- **Ce qu'il fait :** il rend chaque petit morceau de `tests/rendus/` (synthés, filtres et FM, effets, samples, parties, stems) et le compare à sa référence `tests/rendus/reference/*.flac`, à **0 LSB** près.
- **Les morceaux :** ils sont autonomes et indépendants du set. Leurs sons viennent de `tests/rendus/sons.py`.
- **En cas d'écart :** le test donne l'instant du premier écart. Chaque morceau joue une chose par cycle ou par partie, ce qui la situe.
- **Après un changement de son voulu :** `TLM_BLESS=1 cargo test -p tlm-app --test rendus`, puis commiter les références.

Live : `tlm play examples/strudel/effets.js --no-audio` puis regarder les
xruns et la charge DSP.

xruns pendant le jeu qui ne viennent pas du code (moniteur de barre, timers,
indexeur, mémoire…) : méthode (`pw-profiler`) et constats dans
`doc/machine-live.md` ; `tools/stage-mode.sh on|off|status` prépare la
machine.

## Références hors dépôt

`.ref/` (gitignoré) :
- `sd/superdough-1.3.0`, `sd/supradough-1.2.4`, `sd/wa` : sources npm de
  référence pour porter les effets et synthés restants (worklets, défauts,
  formules). Re-téléchargeables via `npm pack superdough@1.3.0`.
- `wavdiff/` : comparateur de WAV 24 bits (écart max en LSB, zones).

## Document de design sur l'écosystème Tonton
Pour l'intéropérabilité entre Tonton Live Machine, Tonton Patch Grid (tontonPatchGrid, ex-Ultra Pate), et Tonton Stage Mapper:
consulter impérativement le document ./doc/live-setup.md


## État (2026-11-26)

Commits : moteur + import Digitakt → song mode → Strudel → archivage →
effets (`7237aec`) → Model:Cycles (`a452194`) → instruments nommés →
`tlm live` (setlist, sauts, boucles, mode auto qui enchaîne sans blanc,
chargement en tâche de fond, formes d'onde des stems) → export Strudel au
format de `MORCEAUX.md` → conditions de trig du Digitakt → … → ménage après
la migration (tag `fin-migration`, `doc/menage.md`) : les `.js` sont la
seule source de vérité, dans le bundle `~/MJP/data/songs/` depuis le
2026-11-28. Import, TOML, export et séquenceur façon
Digitakt sont retirés ; leur savoir est dans
`doc/elektron-retro-ingenierie.md`.

Fait côté superdough : oscillateurs, ADSR, filtres + enveloppes, FM,
shape/distort/crush/coarse/postgain, orbits (delay, room, duckorbit),
penv, vib. Écart volontaire : réverb FDN (même durée, assombrissement et
énergie que la convolution, calibrée par `orbit::room_gain`) au lieu d'une
convolution.

Points ouverts notables (détails dans `TODO.md`) :
- setup live (`doc/live-setup.md`) : profils matériel/salle (A, `58a2980`)
  et bus de mix dans le moteur avec `.mixbus` / `mixbuses` / `route` dans
  le `.js` (B) faits, tontonOSC fait côté tlm, Patch Grid et Stage Mapper
  (branche `tonton-osc` de tontonStageMapper, à essayer en vrai puis
  fusionner) ; restent les plages de canaux MIDI (D) ;
- `tlm live --clock` pas encore essayé avec les machines (sauts, reprise,
  Stop, enchaînement auto) ;
- coût fixe de 2 à 4 ms par requête à Strudel (fenêtres de 1/8 de cycle),
  démarrage lent des gros morceaux : pistes dans `TODO.md` « Performances » ;
- charge DSP affichée en live (9–15 %) ≫ coût hors ligne (≈ 2 %) : à
  profiler dans le callback ;
- comparer à l'oreille avec strudel.cc, surtout la réverb ;
- effets restants : tremolo, phaser, compresseur, djf, vowel, bruits,
  supersaw, ladder, LFO de filtre ;
- limiteur de sortie, traitement par bus de mix, contrôleurs MIDI,
  éditeur + visualisation façon REPL ;
- samples manquants dans `data/` : repoussé par l'utilisateur·ice.

Vision UX : syntaxe Strudel fidèle à 100 % + couche bonus (bus mix/master
qui attrapent les pistes nommées par regex, commandes custom comme les
stems, mode song au-dessus des patterns, visualisations du rythme).
