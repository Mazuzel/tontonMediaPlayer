# tontonMorphSound

Sampler d'imitation léger, mono, pour la scène : il « apprend » la sonorité d'un
VST gourmand (Arturia Analog Lab, Pigments…) à partir d'un enregistrement, puis la
rejoue pour quelques % de CPU.

Formats : VST3, CLAP, LV2, Standalone (et AU sur macOS). Linux, Windows, macOS.

## Utilisation

1. **Capture** : choisir un profil (Orgue vintage, Lead, Grosse disto), cocher
   éventuellement « Couche mod wheel », puis exporter le MIDI (bouton ou glisser
   la zone ambrée directement dans le DAW).
2. Poser ce MIDI sur une piste du synthé à imiter, **dès le début du projet**, et
   enregistrer (bounce) la sortie du synthé en WAV. Mono ou stéréo, peu importe :
   l'analyse réduit en mono. Éviter de saturer (crête < 0 dBFS).
   Le tempo du projet n'a pas d'importance : s'il n'est pas à 120 BPM, l'échelle
   est détectée et compensée automatiquement.
3. **Apprentissage** : choisir un emplacement de la banque (1 à 8), puis glisser
   le WAV sur le plugin (ou « Analyser un WAV… ») avec le **même profil**
   sélectionné qu'à l'export. Le `.tms` est créé dans la racine active (voir
   plus bas) et chargé dans l'emplacement.
4. **Jeu** : le paramètre automatisable **Instrument** (1 à 8) choisit
   l'emplacement qui joue. Le changement est instantané et ne coupe pas les notes
   tenues ni les queues de release, qui finissent avec l'ancien son. Autres
   réglages : Volume, Morph (fondu vers la couche mod wheel ; le CC1 la pilote
   aussi), Sensibilité vélocité, amplitude du pitch bend.

## Banque, bundle et portabilité

Les instruments de la banque restent en RAM (16 bits, environ 20 Mo pour un
orgue avec couche mod wheel ; le total est affiché). L'état du plugin ne stocke
que des **références relatives** :

- **Bundle de scène** : si la variable `TONTON_BUNDLE` est définie (ultra_pate
  l'exporte à l'ouverture d'un rack, voir son README), les instruments vivent
  dans `<bundle>/instruments/` et sont référencés `bundle:instruments/farfisa.tms`.
- **Bibliothèque** : sinon (standalone, autre DAW), dans
  `~/Documents/tontonMorphSound/`, référencés `library:farfisa.tms`.

Un `.tms` ouvert hors de la racine active y est **copié** (un fichier identique
déjà présent est réutilisé) : le bundle reste autonome. Si une référence ne
correspond plus à rien, le fichier est cherché par son nom dans le bundle, puis
dans la bibliothèque. Restaurer le même état ne recharge rien.

Pour préparer les instruments d'un bundle hors d'ultra_pate :
`TONTON_BUNDLE=~/scene/tournee-2026 tontonMorphSound` (standalone).

Avec ultra_pate : les changements d'instrument passent par le paramètre
Instrument, donc en mode `params` (sans fondu). Le panic (CC121) remet le mod
wheel, le pitch bend et le sustain au repos.

| Profil | Notes | Vélocités | Appui / release | Durée |
|---|---|---|---|---|
| Orgue vintage | C1–C6, toutes les 3 demi-tons | 100 | 5 s / 1 s | ~2 min 15 |
| Lead | C1–C6 | 64, 127 | 4 s / 2 s | ~4 min 20 |
| Grosse disto | E0–E5 | 80, 127 | 4 s / 2 s | ~4 min 20 |

La couche mod wheel double la durée (2e passe avec CC1 = 127).

## Fonctionnement

- Le MIDI commence par une **note de synchro** : elle mesure la latence et le
  décalage du WAV. La première et la dernière note mesurent l'échelle de tempo.
- Chaque note est découpée à sa position connue, le silence de tête est retiré.
- **Boucle** : recherche par corrélation dans le sustain (fenêtre de 80 ms, bonus
  aux boucles longues pour garder vibrato/chorus), fondu de 100 ms pré-calculé.
  Pas de boucle si le son décroît.
- **Release** : la partie après le relâchement (release du synthé + queue d'effets)
  est jouée en fondu enchaîné de 15 ms au note-off.
- Lecture : 16 voix, interpolation d'Hermite, transposition max ±1,5 demi-ton,
  fondu entre couches de vélocité et de morph, sustain, pitch bend.

Limites connues :
- les **distorsions appliquées après le mélange des voix** (ampli, saturation de
  bus) : un accord rejoué est la somme de notes distordues séparément, il sonne
  moins « intermodulé » que l'original ;
- patchs mono/legato avec glide, arpèges et séquences internes ;
- seuls les états captés (mod wheel 0/127) sont disponibles en temps réel.

## Compilation

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/tms_tests                     # tests du cœur
```

JUCE 9 et clap-juce-extensions sont récupérés automatiquement (FetchContent).
`-DTMS_BUILD_PLUGIN=OFF` ne construit que le cœur et ses tests (sans JUCE).

Installation Linux (utilisateur) :

```sh
A=build/TontonMorphSound_artefacts/Release
cp -r $A/VST3/tontonMorphSound.vst3 ~/.vst3/
cp    $A/CLAP/tontonMorphSound.clap ~/.clap/
cp -r $A/LV2/tontonMorphSound.lv2   ~/.lv2/
```

### Outil en ligne de commande

```sh
T=build/tms_cli_artefacts/Release/tms_cli
$T midi orgue --morph capture.mid           # fichier MIDI de capture
$T analyze orgue --morph vox.wav vox.tms    # WAV -> instrument
$T info vox.tms
$T render vox.tms controle.wav              # gamme + accord tenu, pour écoute
$T fake-capture orgue test.wav              # orgue synthétique (tests)
```

`tms_plugin_smoke <instrument.tms> <dossier de travail> [ui.png]` instancie le
processeur réel dans un bundle de test : import, changement d'instrument, panic,
sauvegarde puis restauration après déplacement du bundle, capture de l'interface.

## Structure

- `src/core` : plan de capture, écriture MIDI, analyse, moteur de lecture (sans JUCE, testé)
- `src/io` : format `.tms` v2 (JSON + FLAC 16 bits mono normalisé + gain par bloc ;
  lit aussi la v1 en 24 bits), lecture/écriture audio (JUCE)
- `src/plugin` : processeur (banque), racines bundle/bibliothèque, interface JUCE
- `src/cli` : outil en ligne de commande
- `tests` : tests du cœur et test de fumée du plugin

## Archivage (backup local)

```sh
./archive.sh            # sources + build + historique git, dans ~/Archives/tontonMorphSound/
./archive.sh --help     # options : -o DIR, --dirty, --no-build, --no-history, -f
```

Chaque archive datée contient les sources suivies par git, les plugins compilés
(VST3, CLAP, LV2, Standalone, `tms_cli`), l'historique git en un fichier
(`git clone <…>_history.bundle`), un `INFO.txt` et des sommes SHA-256. Réglages
dans `.archive.conf`. JUCE n'est pas inclus : une reconstruction le
retélécharge (FetchContent).
