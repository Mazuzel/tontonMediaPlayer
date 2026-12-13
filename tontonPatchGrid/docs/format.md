# Format de fichier `rack.json`

Ce document est le **contrat d'ouverture** : la structure du fichier de
sauvegarde, pensée pour être lisible, éditable à la main et portable d'une
machine à l'autre. Tout est en clair, à une exception documentée (`opaqueState`).

Deux fichiers distincts, jamais mélangés :

- **`rack.json`** — le patrimoine, portable, indépendant de la machine (décrit ici).
- **`settings.xml`** — local à la machine (`~/.config/tontonPatchGrid/`) : périphériques
  audio d'entrée et de sortie choisis. Hors de ce document.

## Structure

```
Rack
 ├─ rows[≤5]         (Row)   : une ligne = un instrument
 │   ├─ input               : entrée MIDI ou audio (entrées physiques)
 │   ├─ output              : sortie physique en concert (mono ou paire)
 │   ├─ mix                 : volume / pan, en concert et en répétition
 │   ├─ slots[5]     (Slot)  : chaîne série figée à 5 emplacements plugin
 │   └─ states[]     (State) : états commutables (sélectionnés par Program Change)
 │       └─ slots[]  (SlotState) : ce qu'un état applique à chaque slot
 └─ rehearsal               : sortie commune du mode répétition
```

### Rack

| Champ     | Type   | Défaut             | Rôle                          |
|-----------|--------|--------------------|-------------------------------|
| `format`  | string | `"tontonPatchGrid.rack"`| Marqueur de format            |
| `version` | int    | `1`                | Version du schéma             |
| `name`    | string | `""`               | Nom du set                    |
| `rows`    | array  | `[]`               | Les lignes (**5 au plus**)    |
| `rehearsal` | object | paire 1/2        | Voir *Rehearsal*              |

### Row (ligne / instrument)

| Champ                | Type    | Défaut  | Rôle                                                        |
|----------------------|---------|---------|-------------------------------------------------------------|
| `id`                 | string  | —       | Identifiant stable de la ligne                              |
| `name`               | string  | `""`    | Nom lisible (ex. "Claviers")                                |
| `input`              | object  | midi    | Voir *Input*                                                |
| `midiChannel`        | int     | `1`     | Canal MIDI (1–16) écouté par la ligne — **le canal adresse la ligne** |
| `relayProgramChange` | bool    | `false` | Si vrai, le PC est aussi relayé aux plugins (patch interne) |
| `slots`              | array   | 5 vides | Exactement 5 slots (voir *Slot*)                            |
| `states`             | array   | `[]`    | États commutables                                           |
| `activeState`        | string  | `""`    | `id` de l'état actif                                        |
| `output`             | object  | 1/2     | Sortie physique en concert (voir *Output*)                  |
| `mix`                | object  | 0 dB, centre | `{ "live": Mix, "rehearsal": Mix }` (voir *Mix*)       |

**Modèle MIDI** : le canal désigne la ligne. Sur ce canal, les **notes,
Control Change, pitchbend, aftertouch** sont transmis aux plugins de la ligne.
Un **Program Change** ne sélectionne pas d'état (les états se choisissent au
clic, ou par tlm en OSC) : il est bloqué, sauf `relayProgramChange`.

### Input

| Champ      | Type   | Défaut   | Rôle                                   |
|------------|--------|----------|----------------------------------------|
| `type`     | string | `"midi"` | `"midi"` ou `"audio"`                  |
| `channels` | int    | `1`      | Entrées audio : `1` (mono) ou `2` (paire) |
| `channel`  | int    | `1`      | Première entrée physique (1 = entrée 1 de la carte) |

Deux lignes peuvent partager une entrée. Dans un fichier sans `channel`, les
lignes audio prennent les entrées dans l'ordre des lignes (ancien comportement).

### Slot

| Champ    | Type          | Défaut | Rôle                                    |
|----------|---------------|--------|-----------------------------------------|
| `index`  | int           | —      | Position 0–4 dans la chaîne             |
| `plugin` | object / null | `null` | Plugin chargé, ou `null` si emplacement vide |

### PluginRef (`slot.plugin`)

Référence portable, pensée pour retrouver le plugin après migration.

| Champ        | Type   | Rôle                                             |
|--------------|--------|--------------------------------------------------|
| `format`     | string | `"VST3"` ou `"LV2"`                              |
| `name`       | string | Nom lisible (ex. "Surge XT")                     |
| `uid`        | string | Identifiant stable : UID VST3 (hex) ou URI LV2   |
| `identifier` | string | Chemin fichier ou URI, pour la relocalisation    |

### State (état commutable)

| Champ     | Type   | Défaut     | Rôle                                          |
|-----------|--------|------------|-----------------------------------------------|
| `id`      | string | —          | Identifiant stable (référencé par `activeState`) |
| `name`    | string | `""`       | Nom lisible (ex. "Lead")                      |
| `recall`  | string | `"params"` | `"params"` (snapshot) ou `"opaque"` (patch complet) |
| `slots`   | array  | `[]`       | État par slot concerné (voir *SlotState*)     |

### SlotState

| Champ         | Type          | Défaut  | Rôle                                                     |
|---------------|---------------|---------|----------------------------------------------------------|
| `index`       | int           | —       | Slot visé (0–4)                                          |
| `bypassed`    | bool          | `false` | Slot bypassé dans cet état                               |
| `params`      | array         | `[]`    | Valeurs à rappeler (mode `params`)                       |
| `opaqueState` | string / null | `null`  | Blob base64 du plugin (mode `opaque`), sinon `null`      |

**`params`** : chaque entrée est `{ "index": int, "name": string, "value": double }`.
`value` est **normalisée dans [0, 1]** (comme l'automation hôte). `name` sert à
la relecture humaine et à la re-résolution si l'ordre des paramètres change.

**`opaqueState`** est le seul champ non lisible : c'est l'état binaire interne
du plugin, encodé en base64. Réservé aux plugins dont l'état vital n'est pas
exposé en paramètres (ex. sélection de wavetable Surge). Utilisé uniquement pour
le rappel `opaque`, jamais pour le switch de paramètres en direct.

### Rappel d'un état

- **`params`** : chaque valeur est appliquée au paramètre d'`index` donné — ou,
  si son nom ne correspond plus, au paramètre de même `name`. Seuls les
  paramètres automatisables sont mémorisés. Instantané, sans coupure.
- **`opaque`** : la ligne est fondue au silence (≈ 20 ms), `opaqueState` est
  rechargé dans le plugin, puis le son revient. Un `opaqueState` identique au
  dernier chargé dans le slot n'est pas rechargé, sauf si la ligne a été
  retouchée depuis ; un instrument bypassé (donc suspendu) ne charge rien,
  sauf à l'ouverture du rack. Certains plugins (Surge XT) chargent leur patch
  dans le thread audio : ces rechargements évités, ce sont des xruns évités.
- `bypassed` s'applique dans les deux modes ; un slot chargé mais absent de
  l'état est remis en service.
- `opaqueState` est encodé en base64 standard (RFC 4648).
- À l'ouverture du rack, l'`activeState` de chaque ligne est rappelé ; à
  l'enregistrement, les réglages en cours sont mémorisés dans l'état actif.

### Output

| Champ      | Type | Défaut | Rôle                                                  |
|------------|------|--------|-------------------------------------------------------|
| `channel`  | int  | `1`    | Première sortie physique (1 = sortie 1 de la carte)   |
| `channels` | int  | `2`    | `1` : sortie unique (mono) · `2` : paire              |

La largeur de la sortie de concert fixe celle de la chaîne : une ligne mono fait
travailler ses plugins en mono quand ils l'acceptent (économie de CPU). L'ancien
`{ "target": "main" }` se relit comme la paire 1/2.

### Mix

Volume et panoramique d'une ligne, **communs à tous ses états**. Deux jeux :
`live` (concert) et `rehearsal` (répétition), chacun retrouvé en changeant de mode.

| Champ      | Type   | Défaut | Rôle                                                   |
|------------|--------|--------|--------------------------------------------------------|
| `volumeDb` | double | `0`    | Gain de sortie en dB, de -60 (silence) à +12           |
| `pan`      | double | `0`    | -1 gauche … +1 droite ; ignoré sur une sortie mono     |

### Rehearsal

| Champ    | Type   | Défaut        | Rôle                                            |
|----------|--------|---------------|-------------------------------------------------|
| `output` | object | paire 1/2     | Sortie commune de toutes les lignes en répétition |

Le mode répétition lui-même n'est **pas enregistré** : un rack s'ouvre toujours
en concert. Mute et solo ne le sont pas non plus.

## Exemple

Voir [`examples/rack.example.json`](../examples/rack.example.json).

## Règles de robustesse

- Les champs absents reprennent leur valeur par défaut (chargement tolérant).
- Plus de **5 lignes** fait échouer le chargement proprement (message d'erreur).
- Une ligne a **toujours 5 slots** en mémoire : les slots absents/en trop dans
  le JSON sont normalisés à partir de leur `index`.
- Un `format` de plugin inconnu fait échouer le chargement proprement (message
  d'erreur), sans crash.
