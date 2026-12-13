# Setup live — architecture audio TLM + Patch Grid

Document de référence pour le rig live du groupe. Il est destiné à être lu par un humain comme par un agent de code (Claude Code) qui travaille sur **TLM** (Rust) ou **Patch Grid** (C++/JUCE).

Statut : architecture cible, décidée le 2026-11-02. Les points marqués **[À VÉRIFIER]** n'ont pas encore été confirmés sur le matériel.

---

## 1. Vue d'ensemble

| Élément | Rôle |
|---|---|
| **TLM** (Tonton Live Machine), en Rust | Maître de la setlist et de la structure des morceaux. Joue les stems et les samples (kicks samplés, stems de basse, percussions, snare, stems clavier). Pilote le Model:Cycles en MIDI. Additionne kick et basse. |
| **Patch Grid**, en C++/JUCE | Jeu live : clavier (VST) et chant (2 voix avec effets). Suit TLM pour les changements de morceau et le tempo. |
| **Model:Cycles** | Machine générique à **deux voies, L et R**, dont le rôle est décidé **morceau par morceau**. Usage par défaut : kick à 100 % à gauche, basse à 100 % à droite, sans envoi d'effet. Autres usages possibles : guitares générées, synthés, avec le kick qui vient alors de Strudel ou des samples de TLM. Piloté par TLM en MIDI DIN. |
| **Scarlett 4i4** | Seule carte son du système, donc seule horloge audio. |
| PC sous CachyOS, avec PipeWire | Fait tourner TLM et Patch Grid dans le même graphe audio. |

**Cible** : le Digitakt sort du setup live. La snare et le reste passent en samples dans TLM.
**Aujourd'hui** : le Digitakt est encore dans la chaîne. La transition est décrite en section 11, et la configuration de TLM qui permet de passer de l'un à l'autre en section 12.

---

## 2. Entrées / sorties de la Scarlett 4i4

### Entrées

| Entrée | Source | Consommée par |
|---|---|---|
| 1 (combo) | Voix 1 | Patch Grid |
| 2 (combo) | Voix 2 | Patch Grid |
| 3 (ligne) | Model:Cycles L (par défaut le kick, rôle choisi par morceau) | TLM |
| 4 (ligne) | Model:Cycles R (par défaut la basse, rôle choisi par morceau) | TLM |

Le clavier n'utilise pas d'entrée audio : ses sons sont des VST hébergés dans Patch Grid.

### Sorties vers la console (toutes en mono)

| Sortie | Contenu | Alimentée par |
|---|---|---|
| 1 | **Kick** : Cycles L + kicks samplés | TLM |
| 2 | **Basse** : Cycles R + stems de basse | TLM |
| 3 | **Médiums et aigus** : stems clavier, percussions, snare, clavier live | TLM + Patch Grid (additionnés par le graphe) |
| 4 | **Voix** : les deux voix additionnées, avec effets, équilibre réglé dans Patch Grid | Patch Grid |

**Variante** : si le second chanteur veut gérer sa voix lui-même, son micro va en direct à la console, sans effet. L'entrée 2 de la Scarlett se libère alors.

### Routage par morceau

Comme le Cycles passe par TLM, **le routage vers les sorties peut changer d'un morceau à l'autre**, et même d'une section à l'autre. Exemple : un son du Cycles R qui est surtout « guitare » (saturé, sans vrai grave) part sur la sortie 3 (médiums et aigus) plutôt que sur la 2 (basse).

Limite : si un son basse et un son guitare tournent en même temps sur le Cycles R, ils sont déjà mélangés et ne peuvent plus être séparés. Dans ce cas, on fait le son guitare dans TLM (sample ou stem).

### Rollback vers moins de voies

Si une salle n'offre que 2 voies, on ne touche pas aux patterns du Cycles. On change de **profil de salle dans TLM** : grave mono (kick + basse) d'un côté, tout le reste de l'autre (section 12).

---

## 3. Masse et câblage

- Le Model:Cycles est relié **uniquement en MIDI DIN** (la sortie MIDI de la Scarlett vers l'entrée MIDI du Cycles) et en audio analogique vers les entrées 3-4. Il n'y a **pas d'audio USB vers le Cycles**. Le MIDI DIN est opto-isolé par la norme, donc il n'existe qu'un seul chemin de masse et pas de boucle.
- Les sorties de la Scarlett sont symétriques, et c'est ce qui part vers la console.
- En cas de ronflette en salle : DI à transformateur passif avec ground lift sur les sorties. Si possible, l'ordi sur batterie pendant le concert.

---

## 4. Graphe audio : règles pour TLM et Patch Grid

### Règles impératives

1. **Les deux logiciels sont des clients JACK via pipewire-jack.**
   - Patch Grid : backend JACK de JUCE.
   - TLM : crate `jack`, ou `cpal` avec la feature JACK.
2. **Aucun des deux n'ouvre le périphérique ALSA `hw:` directement**, car l'accès est exclusif. Pas de passage par ALSA → pipewire-alsa non plus.
3. **Une seule carte son** dans le graphe live. Pas de seconde interface ni de Digitakt en sortie : deux horloges dérivent d'environ 100 ppm l'une par rapport à l'autre (environ 5 échantillons par seconde à 48 kHz). Il faudrait alors un rééchantillonnage, avec une latence flottante.
4. **L'addition sur une même sortie est faite par le graphe** : plusieurs ports reliés à une entrée sont additionnés automatiquement. Chaque logiciel doit garder de la marge, avec des crêtes vers −6 dBFS en somme.

### Configuration PipeWire (fréquence et quantum fixes)

```
# ~/.config/pipewire/pipewire.conf.d/live.conf
context.properties = {
  default.clock.rate          = 48000
  default.clock.allowed-rates = [ 48000 ]
  default.clock.quantum       = 128
  default.clock.min-quantum   = 128
  default.clock.max-quantum   = 128
}
```

128 frames à 48 kHz donnent un cycle de 2,67 ms.

- **Profil de carte « Pro Audio »** sur la Scarlett (avec `pavucontrol` ou `wpctl`), pour exposer les 4 canaux individuellement.
- **Routage reproductible** : chaque logiciel se connecte à des noms de ports stables au démarrage, ou un script `pw-link` tourne après le lancement des deux. Rien ne doit reposer sur un routage fait à la main.

### Contraintes temps réel (les deux logiciels)

- Le graphe attend tous les clients à chaque cycle. **Si un client est en retard, c'est un xrun pour tout le monde.** Le budget CPU est commun.
- Aucune allocation, aucun verrou bloquant, aucun accès disque ni log synchrone dans le callback audio.
- Priorités temps réel (rtkit ou groupe `realtime`), gouverneur CPU en mode `performance`.
- Mesurer la charge **des deux logiciels ensemble**, sur le morceau le plus lourd de la setlist.

---

## 5. Coordination TLM → Patch Grid et la scéno

TLM est **maître**. Patch Grid et tontonStageMapper le **suivent** en OSC, sur UDP local, avec le protocole **tontonOSC** : **[`doc/tonton-osc.md`](tonton-osc.md)**, la référence des trois projets.

En bref :
- chaque suiveur a des emplacements (une ligne du rack, la scéno), qui prennent des valeurs nommées (un état, un programme de visuels), écrites dans l'en-tête des parties ;
- tlm envoie aussi ce qu'il faut précharger et la position dans la partie ;
- il n'envoie rien sur la structure des morceaux.

Pas de tempo vers Patch Grid (ni Link, ni clock) : hors périmètre.

**Comportement si TLM plante** : Patch Grid continue (clavier et voix restent jouables) et garde ses derniers états. Au retour de TLM, le premier renvoi périodique le resynchronise.

---

## 6. Synchronisation Model:Cycles / samples

- TLM pilote le Cycles en MIDI : notes et/ou horloge et Program Change. En pratique, sur « Fuministe », aucun décalage kick/basse gênant n'est audible.
- Le kick et la basse du Cycles sortent du même convertisseur, donc ils restent cohérents en phase entre eux.
- **Décalage constant à compenser dans TLM** entre les sons du Cycles (MIDI → synthèse → convertisseurs → entrées 3-4 → buffer) et les samples de TLM. Comptez environ 3 à 5 ms. Mesure : un clic sur le Cycles et un clic dans TLM, enregistrés sur deux pistes, puis lecture de l'écart. Compensation : envoyer les notes MIDI au Cycles en avance de ce décalage.
- Pour diagnostiquer un sub qui « respire » : enregistrer kick et basse séparément et vérifier l'écart d'un coup à l'autre. À 50 Hz, 1 ms d'écart fait 18° de phase.

---

## 7. Préparation du son en studio

- Niveau intégré homogène entre les morceaux, à ±1 LU, **par sortie**.
- Crêtes vers −6 dBFS sur chaque sortie pour le morceau le plus fort. Pas de limitation forte à la source.
- HPF à 25–30 Hz sur tout ce qui ne doit pas descendre. Fondamental du kick noté par morceau.
- Tout est en mono : vérifier que les reverbs et delays stéréo (voix, stems) ne deviennent pas creux ou flangés une fois sommés.

### Basses saturées (sons entre basse et guitare)

Elles restent sur la sortie 2. Le travail se fait à la source.

- **Intermodulation** : saturer un signal grave crée des composantes à f2 − f1, souvent entre 30 et 150 Hz, qui brouillent le sub. Sur les sons saturés, éviter les intervalles et les accords dans le grave. Mettre un HPF à 30–40 Hz et vérifier au spectre que le sub reste net.
- **Saturation en parallèle (option studio)** : le Cycles joue la basse propre, et TLM fait deux branches.
  - Branche saturée : HPF à 150–250 Hz **avant** la disto.
  - Branche propre : passe-bas à 150–250 Hz.
  - On additionne : le sub est net et le grain reste sans boue. Ça suppose que la disto ne soit pas faite dans le Cycles.
- Les sons surtout « guitare » passent sur la sortie 3 grâce au routage par morceau (section 2).

### Fiche tech (à joindre aux contrats)

- Patch list : voie, source, connectique, contenu, consignes (exemples : « kick : sec, déjà compressé » ; « basse : sub voulu, pas de HPF au-dessus de 35 Hz »).
- Note pour la voie basse : **« basse saturée : le grain dans les médiums fait partie du son, ne pas creuser 1–3 kHz, compression légère »**.
- Sorties symétriques depuis l'interface. Prévoir nos propres DI à transformateur au besoin.
- Mode réduit possible à 2 voies.
- Plan de scène, retours, alimentation.

---

## 8. Plan de secours

- **PC planté** : lecture du full master de chaque morceau depuis le mobile ou un second mini-PC. Pas de risque fatal pour le concert.
- **TLM seul planté** : Patch Grid continue, puis relance de TLM et resynchronisation.
- **Faiblesse connue** : la 4i4 n'a aucune voie de rechange. Si une sortie lâche, ou si une salle exige plus de séparation, il faut basculer sur le mode réduit. Évolution possible : une interface unique à 6 ou 8 sorties ligne, jamais une seconde carte.

---

## 9. Points à vérifier

- **[À VÉRIFIER]** La sortie casque de la 4i4 : elle est probablement liée à une paire de sorties. Ne pas compter dessus comme cinquième sortie.
- **[À VÉRIFIER]** La latence aller-retour réelle des voix à 128 frames (cible : 5 à 8 ms). Acceptable en wedge ; en in-ear, un léger effet de filtre en peigne est possible.
- **[À VÉRIFIER]** La charge CPU cumulée de TLM et de Patch Grid sur le morceau le plus lourd, et l'absence de xrun sur un set complet.

---

## 10. Pistes à plus long terme (hors périmètre actuel)

- **Firmware custom du Model:Cycles** (Modded Cycles, Model-TG) : machine sampler, moteurs Syntakt, audio USB 6 canaux. Non retenu pour le live pour l'instant : OS expérimental, et l'audio USB ramènerait la boucle de masse.
- **Remplacer le Cycles par un moteur logiciel** : re-synthèse propre des machines KICK et TONE uniquement, une PM simple avec enveloppes de pitch et d'amplitude. Validation par null test contre le matériel, avec un résidu inférieur à −30 dB comme cible. L'architecture ci-dessus n'a pas besoin de changer pour ça.
- **Crossover dans TLM (mis de côté)** : séparer une basse saturée en grave (sortie 2) et grain (sortie 3) avec un Linkwitz-Riley d'ordre 4 (24 dB/oct) vers 150–200 Hz. Les deux bandes sont à −6 dB à la coupure et leur somme est plate.
  - Limite : dès que l'ingé change l'EQ ou le niveau d'une des deux voies, la somme n'est plus plate autour de la coupure.
  - Limite : le grain partage la sortie 3 avec le clavier et les percussions, donc le gain est faible avec la 4i4.
  - À reconsidérer avec une interface à 6 ou 8 sorties.
- **Strudel** : son moteur est intégré à TLM (pas de navigateur). Voir les conditions de rendu dans le callback JACK en section 12.

---

## 11. État actuel et transition vers la cible

### Aujourd'hui

- TLM pilote **le Model:Cycles et le Digitakt en MIDI**.
- TLM reçoit **une entrée mono depuis la sortie du Digitakt**, via une entrée ligne de la Scarlett. L'audio du Cycles passe par les entrées du Digitakt (confirmé), donc cette entrée mono contient tout le mix des machines.
- Les patterns du Cycles mélangent encore tous les sons. **Les réécrire pour ne garder que kick et basse est un travail long**, qui se fera morceau par morceau.

### MIDI : câblage recommandé pendant la transition

- Chaîne DIN : **sortie MIDI de la Scarlett → entrée MIDI du Digitakt → MIDI THRU du Digitakt → entrée MIDI du Cycles.**
- Pas d'USB vers le Digitakt ni vers le Cycles tant que leur audio arrive sur la Scarlett : ça recréerait une boucle de masse.
- **Les canaux ne doivent pas se chevaucher sur le câble partagé.** Exemple : Digitakt sur les canaux 1–8, Cycles sur 11–16. **[À VÉRIFIER]** Les canaux de piste réglables sur le Cycles.
- **Le débit du DIN** est de 31,25 kbit/s, soit environ 0,96 ms par message de note de 3 octets, 0,64 ms avec running status. Six notes sur le même tick s'étalent donc sur environ 4 à 6 ms. L'horloge MIDI (1 octet, 0,32 ms) s'intercale. Si ça devient audible, TLM peut trier l'envoi (kick et basse en premier), ou un appareil peut passer en USB MIDI avec un isolateur.

note maz: dans un premier temps je pense qu'on peut envoyer le midi via usb comme aujourd'hui, et récupérer l'audio via usb directement, non ?
en pratique si je branche midi DIN sur model cycles, puis audio out model cycle vers audio in du digitakt, et midi usb sur digitakt, je n'ai pas de problème de boucle
donc je ne pense pas avoir à m'inquiéter d'une boucle si je récupère la sortie audio du digi en usb ou en jack asym.
bref pas besoin de se compliquer la vie sur le midi in, on peut envoyer au model cycles via DIN et au digi via usb dans un premier temps
rappelons que le digitakt sort du setup live à terme (le plus rapidement j'espère)

### Étapes

| Étape | Câblage | Contenu |
|---|---|---|
| 0, aujourd'hui | Cycles → Digitakt → entrée mono de la Scarlett | Tous les morceaux sur les machines. TLM pilote en MIDI et reçoit le mix mono |
| 1, transition | Inchangé | Morceau par morceau : les parties du Digitakt passent en samples dans TLM, les kicks et basses samplés passent par les bus kick et basse de TLM. Le son du Cycles reste mélangé dans l'entrée mono |
| 2, cible | Cycles L/R → entrées 3-4 de la Scarlett. Digitakt retiré. MIDI DIN Scarlett → Cycles | Patterns du Cycles réécrits en kick à gauche et basse à droite. Routage complet de la section 2 |

Le passage de l'étape 0 à l'étape 2 doit se faire **par la configuration uniquement** (section 12), sans modifier le code de TLM. L'état « mixte » (certains morceaux migrés, d'autres non) doit être possible.

Variante temporaire : si une seule voix est utilisée, l'entrée 2 de la Scarlett se libère. Le Cycles peut alors entrer en direct et le Digitakt garder une entrée, à décrire comme un profil matériel à part.

---

## 12. Configuration de TLM (proposition)

### Principes

- **Rien de câblé en dur** : ports audio, appareils MIDI, canaux, routage, profils de salle et morceaux viennent de fichiers TOML, lus avec serde.
- **Trois niveaux indépendants** :
  1. **Profil matériel** : ce qui est branché (entrées, sorties, appareils MIDI). Il change aux étapes de la section 11.
  2. **Profil de salle** : comment les bus logiques sont distribués sur les sorties physiques (4 voies, 2 voies…). Il change selon le lieu.
  3. **Morceau** : les parties, leurs cibles (appareil MIDI ou sampler interne), et le routage des **sources logiques** vers les **bus logiques**, avec des variantes par section.
- **Aucun dogme dans le profil matériel.** Il déclare des sources **neutres**, qui disent d'où vient le signal et pas ce qu'il contient : `cycles.l`, `cycles.r`, `machines.mix`, `strudel`. **C'est le morceau qui décide** ce que transporte chaque source et vers quel bus elle part. Le même câblage sert donc à un morceau « kick/basse sur le Cycles » comme à un morceau « guitares et synthés sur le Cycles, kick dans Strudel ».
- **Les morceaux ne connaissent que des noms logiques** (sources et bus). Le profil matériel les résout en ports réels.
- **Simple par défaut.** Le profil matériel fournit un routage par défaut (`[default_routing]`). Un morceau qui n'a rien de particulier ne déclare que ses parties, et ne redéfinit le routage que pour ce qui change. Ça permet d'essayer une idée en trois lignes, sans réécrire tout un fichier.
- **Validation stricte au chargement, avant le concert**. TLM refuse de démarrer (ou démarre en mode dégradé explicite) si :
  - un port ne correspond pas à exactement un port PipeWire ;
  - des canaux MIDI se chevauchent sur un même port ;
  - un morceau utilise une source absente du profil matériel actif, sans repli défini ;
  - un fichier de sample est manquant ou n'est pas à 48 kHz.
- **Rechargement uniquement entre deux morceaux**, jamais pendant un morceau.

### Exemple de profil matériel, étape 0

```toml
# config/hardware/actuel.toml
name = "actuel"

[audio]
client_name = "tlm"

# Les noms de ports sont des regex, car les noms PipeWire varient.
# [À VÉRIFIER] Relever les noms réels avec `pw-link -io` (profil Pro Audio).
[audio.inputs]
machines_mix = { port = ".*Scarlett_4i4.*:capture_AUX2" }

[audio.outputs]
out1 = { port = ".*Scarlett_4i4.*:playback_AUX0" }
out2 = { port = ".*Scarlett_4i4.*:playback_AUX1" }
out3 = { port = ".*Scarlett_4i4.*:playback_AUX2" }
out4 = { port = ".*Scarlett_4i4.*:playback_AUX3" }   # réservée à Patch Grid (voix)

# Sources logiques disponibles avec ce câblage
[sources]
"machines.mix" = { input = "machines_mix" }

[midi.devices]
digitakt = { port = ".*Scarlett_4i4.*MIDI.*", channels = [1, 8],  send_ahead_ms = 0.0 }
cycles   = { port = ".*Scarlett_4i4.*MIDI.*", channels = [11, 16], send_ahead_ms = 0.0 }  # via THRU du Digitakt
```

### Exemple de profil matériel, cible

```toml
# config/hardware/cible.toml
name = "cible"

[audio.inputs]
cycles_l = { port = ".*Scarlett_4i4.*:capture_AUX2" }
cycles_r = { port = ".*Scarlett_4i4.*:capture_AUX3" }

# Sources neutres : d'où vient le signal, pas ce qu'il contient
[sources]
"cycles.l" = { input = "cycles_l" }
"cycles.r" = { input = "cycles_r" }
# Strudel est intégré à TLM : c'est une source interne, pas un port externe
"strudel"  = { internal = "strudel" }

# Routage par défaut, utilisé quand un morceau ne dit rien
[default_routing]
"cycles.l" = "bus.kick"
"cycles.r" = "bus.bass"
"strudel"  = "bus.midhigh"

[midi.devices]
cycles = { port = ".*Scarlett_4i4.*MIDI.*", channels = [11, 16], send_ahead_ms = 4.0 }  # valeur à mesurer
```

`send_ahead_ms` compense le décalage constant entre le son de l'appareil (MIDI → synthèse → convertisseurs → buffer) et les samples de TLM. Mesure : un clic de chaque côté, enregistré sur deux pistes.

### Exemple de profils de salle

```toml
# config/venue/4voies.toml
[map]
"bus.kick"    = [{ out = "out1", gain_db = 0.0 }]
"bus.bass"    = [{ out = "out2", gain_db = 0.0 }]
"bus.midhigh" = [{ out = "out3", gain_db = 0.0 }]

# config/venue/2voies.toml — grave mono d'un côté, le reste de l'autre
[map]
"bus.kick"    = [{ out = "out1", gain_db = -3.0 }]
"bus.bass"    = [{ out = "out1", gain_db = -3.0 }]
"bus.midhigh" = [{ out = "out2", gain_db = 0.0 }]
```

Le profil de salle concerne aussi Patch Grid : en mode 2 voies, la voix doit partir sur la sortie 2. Comment Patch Grid l'apprend reste ouvert (`doc/tonton-osc.md`, points ouverts). Les gains de repli sont à ajuster à l'écoute : −3 dB par bus additionné est un point de départ, pas une règle.

### Exemple de morceau

```toml
# config/songs/fuministe.toml
id = "fuministe"
tempo = 132.0

[[parts]]
name = "beat"
target = { midi = "cycles" }

[[parts]]
name = "kick_layer"
target = { sampler = "samples/fuministe/kick_layer.wav" }

[[parts]]
name = "bass_stem"
target = { stem = "stems/fuministe/bass_disto.wav" }

# Le routage par défaut du profil s'applique à cycles.l et cycles.r (kick et basse).
# On n'ajoute que ce qui est propre au morceau.
[routing]
"part.kick_layer" = "bus.kick"
"part.bass_stem"  = "bus.bass"

# Repli si le profil matériel actif n'a pas les sources du Cycles (étape 0)
[routing.fallback]
"machines.mix" = "bus.midhigh"

# Variante par section : le son du Cycles R est « guitare » dans le pont
[[sections]]
name = "pont"
routing = { "cycles.r" = "bus.midhigh" }
```

### Exemple de morceau où le Cycles ne fait ni kick ni basse

```toml
# config/songs/exemple-guitares.toml
id = "exemple-guitares"
tempo = 150.0

[[parts]]
name = "guitares"
target = { midi = "cycles" }            # guitares générées sur L, synthés sur R

[[parts]]
name = "kick"
target = { sampler = "samples/exemple/kick.wav" }

[[parts]]
name = "basse"
target = { stem = "stems/exemple/basse.wav" }

[routing]
"cycles.l"   = "bus.midhigh"
"cycles.r"   = "bus.midhigh"
"part.kick"  = "bus.kick"
"part.basse" = "bus.bass"
```

Le câblage ne change pas : seul le fichier du morceau dit que le Cycles joue ici guitares et synthés.

**Kick joué par Strudel** : le moteur Strudel est intégré à TLM, donc il n'y a pas de latence de navigateur. Un kick Strudel est aussi stable qu'un sample de TLM, à trois conditions, à vérifier dans le code :
1. **L'audio de Strudel est rendu dans le callback JACK de TLM**, pas dans un flux audio séparé. Une bibliothèque Web Audio qui ouvrirait sa propre sortie (cpal ou ALSA) aurait son propre buffer, et peut-être un autre chemin d'horloge.
2. **Les événements sont horodatés.** Le moteur de patterns calcule les événements en avance (lookahead) avec leur date musicale. TLM les convertit en position d'échantillon dans le temps JACK. Ils ne doivent pas être joués « à la réception ».
3. **Le runtime JS tourne hors du thread audio**, et le lookahead couvre ses pauses (garbage collection). Les événements passent au callback par une file sans verrou.

Si ces trois points sont respectés, le kick Strudel et la basse du Cycles ne diffèrent que du `send_ahead_ms` du Cycles, déjà compensé.

### Lancement

```
tlm --hardware config/hardware/actuel.toml --venue config/venue/4voies.toml --setlist config/setlists/2026-11-tournee.toml
```

Changer d'étape revient à changer `--hardware`. Changer de salle revient à changer `--venue`. Un morceau non migré fonctionne avec les deux profils grâce à `[routing.fallback]`.

**[À DÉCIDER]** : le schéma exact (noms des clés, structure de la setlist) sera figé dans le code de TLM. Cet exemple fixe les principes, pas la syntaxe définitive.
