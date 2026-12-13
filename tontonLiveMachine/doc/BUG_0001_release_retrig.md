# BUG 0001 : kick du Cycles muet après un enchaînement (release_retrig)

**État :** ouvert, cause supposée, à confirmer sur la machine.
**Signalé :** 2026-12-02.

## Symptôme

En `tlm live`, mode auto (le morceau suivant enchaîne seul), la piste 1 du
Model:Cycles (le kick) ne joue plus au début du morceau suivant. Elle
revient dès qu'on joue une note à la main sur le Cycles.

- Vu sur Fuministe_v3 → Pakela_v3. Fuministe_v3 finit par sa partie Sync,
  où tlm joue le kick en MIDI : `MC_BD("x*4")`, pattern F15. Pakela_v3
  n'envoie aucune note : le kick vient du pattern D01 du Cycles.
- Vu aussi sur un enchaînement entre les 4 premiers morceaux du set
  (lequel : oublié).
- Intermittent : le même enchaînement, rejoué plusieurs fois le
  2026-12-02, n'a plus rien donné.

## Cause supposée

Le contournement `release_retrig` (`crates/tlm-core/src/engine.rs`,
`Engine::retrigger`, et `doc/elektron-retro-ingenierie.md`, « Cycles, notes
qui bourdonnent ») :

1. À la fin d'une partie, les notes encore tenues sont relâchées à
   `fin − clock_advance` (5 ms). Le Stop et le Start du morceau suivant
   partent au même instant.
2. Avec `release_retrig = true` (machine `MC` de
   `~/MJP/data/hardware/default.toml`), la dernière note relâchée de chaque
   canal est rejouée 10 ms plus tard (`RETRIG_DELAY_MS`), à vélocité 1
   (`RETRIG_VELOCITY`), pendant 100 ms (`RETRIG_LENGTH_MS`).
3. Ce retrig arrive donc **après le Start** du nouveau pattern, sur la
   piste 1, pendant que le séquenceur du Cycles y joue son propre kick.
   `Engine::retrig_due` n'annule le retrig que si **tlm** rejoue le canal :
   il ignore ce que joue le séquenceur interne.
4. Hypothèse : le défaut du Cycles qui faisait bourdonner les notes MIDI
   (seul un nouveau trig sort la piste de l'état « note MIDI tenue ») garde
   la piste sur la note du retrig, à vélocité 1. Le kick devient inaudible,
   et les trigs du séquenceur ne débloquent pas la piste, contrairement à une
   note jouée à la main.

L'hypothèse colle avec ce qu'on observe :
- la panne suit une partie où tlm jouait la piste 1 en MIDI ;
- une note jouée à la main la débloque ;
- elle est intermittente, comme le défaut d'origine.

Le point 4 reste une supposition sur le fonctionnement interne du Cycles.

## Pistes à tester

1. **Sans le contournement.** Dans `hardware/default.toml`, machine `MC` :
   `release_retrig = false`. Enchaîner plusieurs fois Fuministe_v3 →
   Pakela_v3 (sauter à la Sync de Fuministe_v3, mode auto).
   - Si le kick ne disparaît plus, la cause est le retrig.
   - Surveiller alors le retour des notes qui bourdonnent.
2. **Capture du MIDI.** Lancer `pw-mididump` pendant l'enchaînement, et
   vérifier si la panne coïncide avec la note à vélocité 1 envoyée juste
   après le Start.
3. **Retrouver l'autre enchaînement.** Chercher entre TJCLP,
   inter_police, MoinsDeMecsCis et Charo un morceau qui finit avec une note
   MIDI tenue sur une piste que le pattern suivant joue lui-même.

## Corrections possibles (si la cause est confirmée)

- **Pas de retrig au changement de morceau** (piste préférée). Le Stop puis
  Start de l'enchaînement relance tout de suite un nouveau pattern. Le
  retrig reste au vrai Stop (fin du set, arrêt à la main), là où le
  bourdonnement a été capturé le 2026-11-13. À vérifier : pas de
  bourdonnement sur les enchaînements.
- **Pas de retrig sur une piste que le nouveau pattern joue lui-même.** Plus
  fin, mais tlm ne connaît pas le contenu des patterns du Cycles : il
  faudrait le déclarer dans le profil. Trop lourd a priori.
- Le changement de partie dans un même morceau (changement de pattern) a
  le même risque. Ce n'est pas observé à ce jour : à garder en tête.
