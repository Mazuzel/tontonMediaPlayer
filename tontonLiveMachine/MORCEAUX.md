# Mettre un morceau au propre

Ce que tu peux faire à la main dans un fichier `songs/*/*.js`, avec
`Fuministe_v3.js` comme modèle. La syntaxe complète est dans
[`COMMANDES.md`](COMMANDES.md) (« Écrire en Strudel »).

Pour travailler : `tlm play ~/MJP/data/songs/<Morceau>/<Morceau>.js --clock --from Chr`
avec `Chr.loop()` dans la liste de `song(...)` ; chaque enregistrement
s'entend environ 0,3 s plus tard. Les instruments, les motifs et le jeu des
parties changent en direct ; la durée et les patterns des machines d'une
partie, `.loop()`, l'ordre de `song(...)` et le tempo demandent de relancer.

Les morceaux du set ont été écrits dans cette forme par l'export de la
migration (retiré depuis, `doc/menage.md`). Ce qui peut rester à la main :
choisir ce qui joue, nommer les motifs et les parties (`Part7`,
`fmHhClickyMia`…), fusionner les parties, les sons du pattern unique du
Cycles en MIDI (`mc(…)`). Pour expérimenter, copie le fichier sous un
nouveau nom (`Fuministe_v4.js`…).

## La forme d'un fichier

Quatre sections, dans cet ordre :

1. **Instruments** : chaque son déclaré une fois (un sample, une piste du
   Cycles, un son de synthèse), indépendamment des autres.
2. **Motifs** : les rythmes et lignes qui reviennent dans plusieurs parties,
   nommés une fois.
3. **Parties** : chacune à un seul endroit : nom, durée, patterns des
   machines, puis le jeu (`part('Chr', 16, { Digitakt: 'C01', MC: 'C02' }, …)`).
4. **Morceau** : `song(...)`, juste l'ordre des parties (et les stems).

Et une section **À faire** en fin de fichier pour ce qui reste en suspens.

## Instruments

Chacun défini une fois, indépendamment des autres, nommé d'après ce qui le
joue :

```js
// Samples, à la place du Digitakt.
const kick  = inst(x => x.s('su_kick9').gain(.72).cut(1))

// Model:Cycles en MIDI : une piste du pattern joué, son PITCH.
const mcKick = mc(1)
const mcBass = mc(5, { pitch: -24 })

// Synthèse FM (superdough).
const fmBass = inst(x => x.s('triangle').fm(.9).fmh(3).shape(.9).crush(4.8))
```

- **Un son de sample ou de synthèse** : `inst(x => …)`. La fonction habille
  le jeu reçu : tout ce qui marche sur un pattern Strudel marche là (`.s`,
  `.lpf`, `.room`…).
- **Simplifier ce que l'export a écrit** : `.gain(.91).velocity(100/127)`
  revient à `.gain(.72)` (les deux se multiplient) ; garde `velocity` pour
  des accents qui changent d'un pas à l'autre. `.cut(n)` fait qu'un coup
  coupe le précédent du même groupe (une voix, comme une piste du
  Digitakt) : le numéro ne sert qu'à séparer les instruments.
- **Une piste du Cycles** : `mc(piste)` pour une percussion qui ne joue que
  des `x` (le son à son PITCH ; `.add(note(-10))` pour l'accorder
  autrement). Pour une piste mélodique, `mc(piste, { pitch: -24 })` :
  recopie le PITCH du son (écran du Cycles), et les notes s'écrivent à leur
  vraie hauteur (`"b1 a1 bb1"`). Si tu changes le PITCH sur la machine en
  gardant les notes, tout est transposé d'autant : c'est voulu, c'est le
  potard.
- **Le nom compte** : celui de la constante devient l'id des notes de
  l'instrument (`mcBass`), que les bus de mix attraperont (par exemple
  toutes les basses avec `bass`). Nomme donc par ce que c'est et ce qui le
  joue.
- **Choisir ce qui joue** : dans les parties, une ligne par instrument ;
  commente ou décommente. Pour essayer un autre son sur le même jeu,
  duplique la ligne, change l'instrument et commente l'une des deux :

  ```js
  mcBass(riff),
  // fmBass(riff),        // la même basse en synthèse
  ```

- **Un son de synthèse à partir du Cycles** : les instruments `fm…` écrits
  par l'export de la migration (traduction FM des sons du Cycles, règles
  dans `doc/elektron-retro-ingenierie.md` §5) sont une base à retoucher à
  l'oreille.

## Écrire le jeu

| Au lieu de | Écris | Sens |
|---|---|---|
| `"kick ~ ~ ~ kick ~ ~ ~ kick ~ ~ ~ kick ~ ~ ~"` | `"x*4"` | 4 coups par cycle |
| `"x ~ x x x ~ x ~"` (16 pas, un sur deux vide) | en croches : 8 pas | même rythme, notes 2× plus longues |
| `"[a] [a] [a] [b]"` | `"<a!3 b>"` | `a` trois cycles, puis `b` |
| `"x x x x x x x ~"` | `"[x!7 ~]"` | `!` répète un pas |
| `"b5 ~ ~ ~ ~ ~ ~ ~"` | `"b5 ~@7"` | `@` allonge un pas |
| `"<A B>".fast(1/2)` | `"<A B>/2"` | chaque élément dure 2 cycles |
| `note("35 33 34")` | `"b1 a1 bb1"` | noms de notes (`#` ou `b` : `db2`, `f#1`) |

- **Durée des notes** : en MIDI, une note dure la place de son pas. Sur une
  piste du Cycles avec GATE allumé, `"x*4"` tient des noires et
  `"x ~ ~ ~"` des doubles croches : garde alors la grille d'origine (comme
  `kick2` dans Fuministe).
- **Transposer** : `bass(riff).add(note(5))`, ou par cycles :
  `.add(note("<0!8 5!8>"))` (8 cycles tels quels, puis 8 une quarte
  au-dessus). `add` n'ajoute pas de notes : il décale celles du motif, en
  demi-tons.
- **Accords sur une ligne de basse** : `chord(riff).add(note(37))`.
- **Varier une partie** : `"<a!3 fill>"` pour un break toutes les 4 mesures ;
  `sometimes`, `every(4, fast(2))`… viennent tout droit de Strudel.

## Motifs et parties

- **Nommer ce qui revient** : un même rythme dans plusieurs parties devient
  une constante (`const kickA = "…"`), utilisée partout. Une correction se
  fait alors à un seul endroit.
- **Fusionner les parties presque identiques** : deux patterns Elektron qui
  ne diffèrent que par un fill deviennent une partie avec `"<a!3 fill>"`.
- **Écarter une partie** sans la perdre : retire-la de la liste de
  `song(...)`, sa définition reste.
- **Patterns des machines** : dans l'en-tête de la partie, une entrée par
  machine ; le Digitakt et le Cycles suivent chacun leurs patterns :

  ```js
  const Chr = part('Chr', 16, { Digitakt: 'C01', MC: 'C02' },
    kick("x*4"),
    mcBass(riff),
  )
  const ChrFin = Chr.programs({ MC: 'C01' })   // le même refrain, le Cycles sur C01
  song('Fuministe_v3', Chr, Ver, Chr, ChrFin)
  ```

  Une variante d'une partie (autre pattern, `.bpm()`, `.loop()`) est une
  copie : l'originale ne change pas. Pour un refrain final vraiment
  différent, redéfinis-le en entier (`const ChrFin = part('Chr', 16, …)`).
  Un pattern du Cycles joué en MIDI doit être vide de trigs, sinon ils
  jouent en plus des notes MIDI.
- **Boucler pour travailler** : `Chr.loop()` dans la liste de `song(...)`
  boucle ce passage seulement (Entrée pour en sortir), avec `--from Chr`.

## Migrer un morceau pas à pas

Chaque étape se joue sur scène telle quelle ; on passe à la suivante
ligne par ligne, en commentant et décommentant dans les parties.

1. **Les machines jouent seules** : chaque partie nomme les patterns
   d'origine des deux machines (`{ Digitakt: 'C01', MC: 'C01' }`) et ses
   lignes de jeu sont commentées. Le fichier ne fait que lancer les patterns
   et la clock (`--clock`) ; on y écrit déjà le jeu, qui ne s'entend pas
   encore.
2. **Des samples à la place du Digitakt** : décommente les lignes des
   instruments à samples (`kick(…)`, `snare(…)`). Tant que le vrai Digitakt
   est branché et reçoit la clock, il joue encore ses trigs : coupe la piste
   correspondante sur la machine (mute), ou débranche-le quand tout est
   passé en samples.
3. **Le Cycles en MIDI** : prépare un pattern sans trigs avec les 6 sons
   (voir « Côté machines »), mets ce pattern en `MC` dans l'en-tête des
   parties, et décommente les lignes `mcKick(…)`, `mcBass(…)`… Le son se
   règle alors au potard pour tout le morceau.
4. **Synthèse** (au choix) : remplace une ligne `mcBass(…)` par la même en
   `fmBass(…)`, en gardant l'autre en commentaire.

## Côté machines

- **Model:Cycles, un seul pattern par morceau** : mets dans ce pattern les 6
  sons dont le morceau a besoin, efface les trigs, et recopie le PITCH des
  sons mélodiques dans les `mc(...)` du fichier. Canaux : piste N sur le canal N
  (SETTINGS > MIDI CONFIG > CHANNELS).
- **Samples d'usine du Digitakt** : ceux qui manquent sont listés dans
  `doc/elektron-retro-ingenierie.md` §2.6 (nom et durée). Dépose un équivalent dans
  `samples/`, déclare-le dans `samples({...})` et donne-le à un
  instrument (`inst(x => x.s('nom'))`).

## Vérifier

- `tlm play ~/MJP/data/songs/<Morceau>/<Morceau>.js --render essai.wav` : le fichier
  s'évalue, le morceau va jusqu'au bout (les notes MIDI ne s'entendent pas
  dans le rendu).
- Une erreur pendant le jeu en direct s'affiche, et l'ancien code continue de
  jouer : rien ne s'arrête sur scène pour une faute de frappe.
