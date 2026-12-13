# Tonton Media Player

Code source du son et de l'image de Maman ! J'ai Peur en live.

Maman ! J'ai Peur est un groupe d'électro punk immature qui utilise des séquenceurs (Elektron Model:Cycles notamment)
et diffuse des clips en live. Pour synchroniser tout ce bazar, on a codé une suite logicielle qui gère toute la synchro, envoie
la clock MIDI aux machines au bon moment, et gère le mapping vidéo pour notre setup vidéoprojecteur + écrans.

## Histoire

![Tonton Media Player : la fenêtre de contrôle et la fenêtre vidéo](tontonMediaPlayer/docs/main.png)

### Le premier setup avec Reaper
Les premiers lives de Maman ! J'ai Peur tournaient avec un projet Reaper pour piloter les machines (clock MIDI), lire
les backing tracks, et sortir la vidéo. Mais cela ne permettait pas nativement de faire du mapping vidéo sur un écran,
et si chacun des morceaux n'était pas lancé exactement depuis le début de ses backing tracks, un affreux décalage se produisait
entre les backing et les machines. De même, impossible de relancer un morceau depuis n'importe quel endroit, car un Model:Cycles
redémarre toujours au début du pattern en cours. C'était jouable, mais laborieux et un peu frustrant.

### Comment Tonton Media Player a été créé
Ayant par ailleurs une petite expérience et apétence pour la création de visuels avec le framework créatif openFrameworks,
nous nous sommes posés la question d'utiliser ce dernier pour créer une appli totalement sur mesure. Principal obstacle :
comment on fait de l'audio temps réel ? Comment on synchronise les backing tracks, les machines et la vidéo ?
La réponse était déjà là sur le forum d'openFrameworks, une discussion en particulier sur l'astuce consistant à compter les samples
audio qui sortent pour mesurer le temps de façon fiable et envoyer le bon nombre de coups de clock MIDI a été particulièrement éclairante.
Nous avons écrit un court prototype. Ca a fonctionné. On a codé l'app complète en quelques mois. La synchro vidéo était un peu plus bricolée,
nous avons utilisé les outils de playback vidéo de base et nous contentions d'appliquer une petite correction de temps en temps en ralentissant
ou en accelerant la vidéo pour rattraper l'audio. Il aurait été possible de décoder la vidéo avec un peu d'avance et mettre les frames dans un
buffer pour pouvoir plus rapidement fournir la bonne frame en face de chaque sample audio, mais cela aurait demandé un effort plus
important.

Septembre 2023, après un an de concerts, Maman ! J'ai Peur a pu basculer sur Tonton Media Player, et n'est jamais revenu sur
des logiciels du commerce depuis. Utiliser un DAW du commerce tel qu'Ableton Live nous paraît inimaginable tant nous avons du 
plaisir à jouer avec nos propres outils (en plus Live ne répondait même pas nativement à notre besoin à moins de claquer 700€
dans la license la plus onéreuse fournissant Max4Live, mais cela aurait encore demandé quelques bidouilles. rencontrer quelques
musiciens frustrés par le contrôle de séquenceurs depuis Live ne nous a pas aidé non plus, mais on digresse).

### L'évolution
La suite, ça a été un boom créatif côté scéno, et la nécessité de rapidement couper l'app en deux pour ne pas mettre l'audio en
danger (si la vidéo tombe, l'audio doit continuer!). Tonton Stage Mapper est ainsi né pour reprendre le flambeau côté vidéo mapping.
Anecdotiquement, notre setup live n'a planté qu'une seule fois sur une cinquantaine de concerts : le premier où nous l'avons utilisé,
pour la release party de notre premier EP (et à cause d'une erreur bête rapidement corrigée) !

Fin 2026, les outils agentiques nous ont aidés à refondre Tonton Media Player en Rust : Tonton Live Machine, une version bien
plus optimisée, qui tourne sur des machines plus anciennes que nous gardions précieusement (hello old laptop de 2011).
Animés par un désir d'expérimentation et d'innovation, et désirant nous aventurer légèrement sur le terrain de l'algorave et du
hacking, on a troqué la description un peu fermée en XML des morceaux pour un format reprenant Strudel. L'occasion de s'amuser
à rendre nos musiques un peu plus interactives et d'hybrider un peu notre musique sous une nouvelle forme.
Tonton Live Machine fait un énorme bond en avant : il collecte l'audio des séquenceurs et le mixe lui-même avant de renvoyer
les kick, basses et medium/high dans 3 sorties séparées via notre carte son Focusrite Scarlett 4i4.
(Tonton Media Player ne faisait que pousser des stems en stéréo dans la chaîne de séquenceurs Digitakt + Model:Cycles, qui sortaient
eux-même un unique signal stéréo).
Cela nous apporte des possibilités que nous recherchions depuis longtemps en termes de mixage, compression et side-chaining.
Tonton Live Machine (TLM pour les intimes) ajoute aussi des effets de stutter bien cool en live, programmables à l'avance 
dans les morceaux ou déclenchables instantanément en live.
La philosophie de développement comprend 3 axes:
- un outil sur lequel on prend beaucoup de plaisir à jouer
- un outil qui permet de bien sonner en live
- le minimaliste et l'optimisation pour des vieilles machines

Tout le setup tourne sous Linux. Le dépôt inclut également un hôte VST minimaliste taillé sur notre besoin : Tonton Patch Grid,
ainsi que notre propre VST de sampler (Tonton Morph Sound) pour reproduire les sons de nos VST Arturia que nous
préférerions ne pas utiliser pendant le live sur de vieux laptops (utilisation de Wine + Analog Lab un peu gourmand).
Ces outils ont été précieux pour abandonner progressivement des machines Windows ou Mac et aller sur Linux (CachyOS avec noyau RT).

2026 a été une année dingue avec l'arrivée en puissance des outils agentiques. C'est un peu troublant de perdre une partie de la
maîtrise de nos outils, et de devoir rattraper a posteriori notre retard pour se former à Rust (ça vaut le coup).

Tonton Media Player, l'original, est toujours dispo sur le dépôt. Les outils continueront sans doute de s'hybrider au fil du temps,
et il est précieux de garder une trace des versions passées, lignes de code ayant fait partie intégrante du processus créatif du groupe.

## Contenu du dépôt

| Dossier | Rôle | Langage | Licence |
|---|---|---|---|
| `tontonMediaPlayer/` | la v1, son et image | C++ / openFrameworks | GPLv3 |
| `tontonLiveMachine/` | séquenceur live, morceaux en Strudel | Rust | AGPLv3 |
| `tontonStageMapper/` | vidéo et mapping | C++ / openFrameworks | AGPLv3 |
| `tontonPatchGrid/` | hôte VST | C++ / JUCE | AGPLv3 |
| `tontonMorphSound/` | VST de sampler | C++ / JUCE | AGPLv3 |
| `third_party/stftPitchShiftPlugin/` | pitch shifter des voix | C++ / JUCE | GPLv3 |

Le dépôt inclut aussi une copie du superbe VST stftPitchShiftPlugin :
- Auteur : Jürgen Hock, https://github.com/jurihock/stftPitchShiftPlugin
- Licence : GPLv3 (cf `third_party/stftPitchShiftPlugin/LICENSE`).
- Version reprise : commit 66520f9 du dépôt d'origine, importé sans modification (commit b22d21c).
- Nos modifications : commit cca0480.
  - « Low latency » est bloqué à vrai, et sa case est grisée.
  - `third_party/stftPitchShiftPlugin/BUILD_LOCAL.md` explique comment compiler avec `-DFASTMATH=ON`.

## Licences

L'ensemble est sous AGPLv3 (fichier `LICENSE`), sauf `tontonMediaPlayer/` et `third_party/stftPitchShiftPlugin/`, sous GPLv3
(leur propre `LICENSE`). Tonton Live Machine embarque Strudel (AGPLv3).

---

Ce monorepo est un peu hétérogène mais donne une vision complète de comment fonctionne Maman ! J'ai Peur en live. N'hésitez pas à vous
en inspirer et à venir discuter avec nous. Passez à nos concerts, ça nous fait plaisir.

https://www.instagram.com/mamangpeur

Mazuzel, pour Maman ! J'ai Peur.
