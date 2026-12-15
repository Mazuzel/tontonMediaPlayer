# tontonOSC

Le protocole par lequel tlm mène les autres applications du rig live : le rack de VST (Patch Grid), la scéno (tontonStageMapper), et toute application à venir. Ce document est la référence pour les trois projets. Côté tlm, le code est dans `crates/tlm-app/src/tonton_osc.rs`.

Version 1, décidée le 2026-11-27. Elle remplace le contrat `/ultrapate/*` du 2026-11-11 et le protocole MIDI `song_part_pc` de Stage Mapper.

## Principes

- **tlm mène.** Il tient la setlist, la structure des morceaux, le temps, les sauts et les boucles. C'est la seule source de vérité.
- **Les suiveurs gardent leur domaine.** Chacun garde chez lui le réglage fin de ce qu'il fait : les états du rack pour Patch Grid, les calques, shaders et clips d'un programme pour Stage Mapper. tlm n'en sait rien.
- **On ne se parle qu'avec des noms.** Un suiveur a des **emplacements**, et chaque emplacement prend une **valeur**. Les deux sont des noms choisis par l'utilisateur·ice, écrits dans les morceaux tels que le suiveur les connaît. Il n'y a ni numéros ni table de correspondance.
- **Les suiveurs ne connaissent pas la structure des morceaux.** tlm ne leur envoie ni le nom du morceau, ni les parties, ni les longueurs. Il leur dit seulement où on en est (`/tonton/time`).
- **Les messages sont idempotents et répétés.** UDP peut perdre un paquet, et un suiveur peut être relancé en plein set : il se recale tout seul au renvoi suivant.

## Transport

- OSC 1.0 sur UDP, un message par datagramme, sans bundle.
- Arguments `i` (int32), `f` (float32) et `s` (chaîne).
- tlm envoie et les suiveurs écoutent, chacun sur son port. Il n'y a pas de voie retour en v1.

## Messages

| Adresse | Arguments | Quand |
|---|---|---|
| `/tonton/set` | `s` emplacement, `s` valeur | Dès que la valeur change, en avance (voir plus bas). Renvoyé toutes les 2 s |
| `/tonton/prepare` | `s` emplacement, puis `s` valeurs… (0 ou plus) | Au chargement d'un morceau, et quand le morceau suivant est choisi. Renvoyé toutes les 2 s |
| `/tonton/time` | `i` en lecture (0/1), `f` bpm, `i` partie, `f` temps dans la partie, `f` longueur de la partie, `f` début de la partie dans le morceau | À chaque temps, à chaque changement (départ, arrêt, nouvelle partie). Renvoyé toutes les 2 s |

### `/tonton/set`

« Cet emplacement prend cette valeur. »

- **Les valeurs se cumulent.** Une partie qui ne cite pas un emplacement lui laisse sa valeur. Après un saut, l'emplacement prend la valeur cumulée depuis le début du morceau jusqu'à la partie d'arrivée. Les valeurs ne passent pas d'un morceau à l'autre : celle d'un morceau qui n'est plus chargé n'est plus renvoyée.
- **Règle d'application :** un suiveur applique une valeur quand elle **diffère de la dernière reçue** pour cet emplacement. Sinon, il ne fait rien.
  - Le renvoi périodique n'écrase donc pas un réglage fait à la main entre-temps.
  - Un suiveur qui vient de démarrer n'a rien reçu, donc il applique tout.
- **Valeur inconnue :** le suiveur garde l'état courant et le signale une fois, hors de son thread temps réel.
- **La valeur est opaque pour tlm.** Le suiveur l'interprète comme il veut : un nom d'état, un nom de programme, `clip:gerard.mp4`…

### `/tonton/prepare`

« Voici toutes les valeurs que cet emplacement prendra bientôt. Tiens-les prêtes. »

- **Contenu :** les valeurs de l'emplacement dans le morceau en cours, plus celles du morceau qui enchaîne, dès qu'il est choisi dans `tlm live`. L'ordre n'a pas de sens.
- **Une liste vide** veut dire qu'il n'y a rien à préparer.
- **C'est un conseil.** Le suiveur charge ce qu'il veut, quand il veut, et libère ce qui sort de la liste.
- **Le but :** ne jamais charger au moment d'un changement de partie. C'est ce qui évite les glitchs.

### `/tonton/time`

« Voici où en est la musique. »

- **En lecture = 0** : rien ne joue (arrêt, fin du morceau, tlm quitté). Les autres arguments valent alors 0, sauf le numéro de partie, qui garde sa dernière valeur.
- **Partie** : un numéro qui augmente à **chaque début de partie**, tours de boucle et morceau enchaîné compris. Il ne sert qu'à détecter un nouveau début. Il ne désigne pas une partie du morceau.
- **Temps dans la partie** : en temps (noires) depuis le début de la partie. Entre deux messages, le suiveur extrapole avec le bpm.
- **Longueur de la partie** : en temps. 0 veut dire sans fin, quand il n'y a pas de `song(...)`. Un saut la raccourcit.
- **Début de la partie dans le morceau** : en secondes, dans le morceau joué d'un bout à l'autre dans l'ordre de `song(...)` : la somme des durées des parties d'avant (une partie sans fin compte pour 0). C'est là que les stems prennent la partie. Une boucle ou un saut le rejoue : le même endroit pour la même partie. Une copie (`Ver_2`) a le sien, celui de sa place dans `song(...)`. Le temps dans le morceau est ce début plus le temps dans la partie : c'est sur lui que se cale une vidéo faite sur l'audio du morceau.
- **tlm disparu :** sans `/tonton/time` depuis plus de 5 s, le suiveur fait comme à l'arrêt.

## Avance (latence)

Chaque suiveur a une avance `lead_ms` dans le profil matériel de tlm. Tous ses messages partent avec cette avance, et ils décrivent ce qui **sera entendu** à ce moment-là :
- `set` arrive `lead_ms` avant le début de la partie ;
- `time` donne la position qui sera entendue `lead_ms` plus tard.

**La latence se compense là, et seulement là.** Le suiveur applique tout dès réception et ne compense rien de son côté. C'est le même principe que le `program_lead_ms` des machines MIDI. Une seule place pour toutes les latences du rig, c'est aussi une seule place à régler.

## Configuration côté tlm

Dans le profil matériel (`data/hardware/<nom>.toml`) :

```toml
[followers.PatchGrid]
address = "127.0.0.1:9000"
lead_ms = 30.0                 # le temps d'un changement d'état sans clic
slots = ["ORGUES", "ALAN", "MAZ"]

[followers.StageMapper]
address = "127.0.0.1:9001"
lead_ms = 80.0                 # retard de la chaîne vidéo
slots = ["Sceno"]
```

Dans les morceaux, les emplacements s'écrivent dans l'en-tête des parties, à côté des machines MIDI :

```js
part('Verse', 8, { MC: 'D11', ORGUES: 'Legume', Sceno: 'Legume/Verse' }, …)
```

- **Un nom d'en-tête qui n'est ni une machine ni un emplacement** est ignoré, avec un avertissement au chargement. Une faute de frappe se voit avant la scène.
- **La casse ne compte pas** pour reconnaître un emplacement. tlm l'envoie sous le nom écrit dans le profil.
- **Un emplacement appartient à un seul suiveur**, et ne peut pas porter le nom d'une machine.
- **Suiveur absent** : tlm le signale (journal, en-tête et panneau RIG de `tlm live`) quand rien n'écoute à son adresse. Sa socket est connectée, donc le « port injoignable » revient en erreur. Il redevient présent après 3 s sans erreur.

## Patch Grid

- **Emplacement** : une ligne du rack, sous son nom (`ORGUES`). **Valeur** : un état de cette ligne (`Charo`).
- **Mode « à la main »** (répétition) : Patch Grid retient les `set` sans les appliquer, puis applique les dernières valeurs reçues en sortant de ce mode.
- **Pas de temps réel dans OSC** : le changement d'état passe au callback audio par une file sans verrou, avec un fondu.
- `prepare` et `time` peuvent être ignorés, puisque tous les états du rack sont déjà chargés.
- **Si tlm plante**, Patch Grid continue avec ses derniers états. Le renvoi suivant le resynchronise.

Ce qui change par rapport au contrat du 2026-11-11 :
- `/ultrapate/patch` devient `/tonton/set` ;
- `/ultrapate/state` est supprimé, avec son compteur de génération : la règle « appliquer ce qui diffère de la dernière valeur reçue » le remplace ;
- `/ultrapate/venue` est supprimé (voir les points ouverts).

## Stage Mapper

Fait le 2026-11-28 (branche `tonton-osc` de tontonStageMapper ; format détaillé dans son README).

- **Emplacement** : `Sceno` (`osc_slot` dans ses réglages, `~/MJP/data/stage_mapper.xml` du bundle, port `osc_port`). **Valeur** : le nom d'un **programme**, `<Morceau>/<nom>`.
- **Un programme** décrit tout ce que montrent les écrans : le mapping (mur de TV ou plein écran), `extend`, et une pile de calques (shaders, clips, vidéo du morceau) avec leurs `start`/`end` en temps depuis le début de la partie. C'est le contenu d'un `<songpart>` d'avant, sans la structure (`bpm`, `length`, `program`).
- **Rangement** : `~/MJP/data/songs/<Morceau>/programmes.xml`, à côté des médias du morceau (`clips/`, `clip/`). Le fichier est relu quand il a changé, au `set` ou `prepare` suivant : le programme affiché prend la modification dans les 2 s (le `set` répété).
- **Les médias se chargent par fichier**, à partir de `prepare`, une part de chaque image (moins pendant qu'un programme est affiché). Un clip partagé par plusieurs programmes ne se charge qu'une fois. Ce qui sort de la liste est libéré. Un changement de programme ne charge donc rien.
- **Un programme absent de `prepare`** se charge au `set`, et montre ce qui est prêt en attendant.
- **Le programme affiché qui sort de `prepare`** est abandonné : un morceau sans programme montre le bruit TV, pas le dernier programme du morceau d'avant. Côté tlm, une valeur qui n'est plus dans `prepare` (celle d'un morceau qui n'est plus chargé) est oubliée : plus renvoyée, `—` dans RIG.
- **La frise des calques** repart à 0 à chaque nouveau numéro de partie dans `time`, tours de boucle compris. Les uniforms `time` et `beat` des shaders comptent depuis le départ.
- **La vidéo du morceau** (`clip/clip.mp4`) est un calque `clip`. Sans `from`, elle suit le morceau : elle est au temps dans le morceau (début de la partie dans `time`, plus le temps dans la partie), décalé de l'`offset` de `<programmes>` (0 par défaut, en secondes). Une vidéo faite sur l'audio du morceau n'a donc aucun calage ; une boucle ou un saut rejoue le bon segment, comme les stems. La vidéo est recalée quand elle dérive. Passé la fin de la vidéo (morceau plus long qu'elle), le calque ne montre plus rien : la TV grésille, comme quand rien n'est affiché, au lieu du noir.
- **`from`** (en secondes dans la vidéo) fixe le début de la partie dans la vidéo, quelle que soit sa place dans le morceau : pour boucler un bout d'un mp4 plus court, ou rejouer un segment ailleurs (RayonBebe_v2 `Tension`).
- **Un passage rejoué avec d'autres visuels** est une copie de la partie dans le `.js` : `const Ver_2 = Ver.programs({ Sceno: 'Jonathan/Ver 2' })`. C'est toujours le cas pour une vidéo de morceau, qui reprend à un autre endroit.
- **À l'arrêt** (`time` avec en lecture = 0), ou sans nouvelles de tlm depuis 5 s : la TV qui grésille (`bad_tv`).
- **Mute** : sans effet sur la scéno.
- **Parti** : `setlist.xml`, `structure.xml`, les protocoles MIDI `song_part_pc` et legacy, la clock MIDI, le curseur de latence (remplacé par `lead_ms` dans tlm), les visuels pilotés par les pistes.
- **Migration** : `tools/convert_structures.py` (tontonStageMapper) a converti les `structure.xml` des morceaux de la setlist et écrit les `Sceno` des en-têtes (2026-11-28).

## Points ouverts

- **Sorties de Patch Grid selon la salle.** En salle à 2 voies, la voix doit partir sur une autre sortie (`doc/live-setup.md` §12). Ce n'est plus l'affaire de tontonOSC. Deux pistes :
  - Patch Grid a son propre réglage de sorties, choisi à son lancement ;
  - le profil de salle de tlm relie aussi les ports JACK des autres applications, et tlm devient le seul à router le graphe.

  Penchant (2026-11-27) : la seconde. Patch Grid doit rester utilisable seul, avec un routage à la main pour les essais : il ne dépend jamais de tlm pour ses sorties.
- **Voie retour (plus tard)** : un suiveur pourrait répondre avec ses emplacements et ses valeurs connues. Une commande de tlm vérifierait alors, avant le concert, que chaque valeur des morceaux existe chez le suiveur.
- **Banc d'essai** : `tlm play --render` pourrait lister les messages tontonOSC qui partiraient.
