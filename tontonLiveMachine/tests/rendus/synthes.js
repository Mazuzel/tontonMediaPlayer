// Rendu de référence : synthés de base (oscillateurs, enveloppes, hauteur).
// Une chose par cycle (1,6 s à 150 BPM), pour situer un écart :
//   cycle 0  les quatre formes d'onde, ADSR complet
//   cycle 1  partiels limités (n) et note tenue
//   cycle 2  enveloppe de hauteur (penv) et vibrato
//   cycle 3  accord tenu, attaque et release longues
// tlm play tests/rendus/synthes.js --render x.wav --data tests/rendus --cycles 4

setcpm(150/4)

ondes: note("<[c3 e3 g3 b3] ~ ~ ~>").s("<[sawtooth square triangle sine] ~ ~ ~>")
  .attack(.01).decay(.1).sustain(.5).release(.15)

partiels: note("<~ [c2 g1] ~ ~>").s("sawtooth").n(4).sustain(.8).gain(.7)

hauteur: note("<~ ~ [c5 ~ g4 ~] ~>").s("sine").penv(12).pattack(.02).pdecay(.1).vib(6).vibmod(.3)

accord: note("<~ ~ ~ [c3,eb3,g3]>").s("triangle").attack(.3).sustain(.7).release(.6).gain(.8)
