// Rendu de référence : filtres (et leurs enveloppes) et FM.
// Une chose par cycle (1,6 s à 150 BPM) :
//   cycle 0  passe-bas résonant ouvert par son enveloppe (basse acide)
//   cycle 1  passe-haut 24 dB résonant
//   cycle 2  passe-bande et son enveloppe
//   cycle 3  FM à un opérateur (cloche)
//   cycle 4  FM à deux opérateurs en chaîne
// tlm play tests/rendus/filtres-fm.js --render x.wav --data tests/rendus --cycles 5

setcpm(150/4)

acide: note("<[c2 c2 c3 c2 eb2 c2 g1 bb1] ~ ~ ~ ~>").s("sawtooth")
  .lpf(300).resonance(12).lpenv(3).lpdecay(.15).decay(.2).sustain(.3)

passehaut: note("<~ [[c3,g3]*4] ~ ~ ~>").s("square").hpf(800).hresonance(6).ftype('24db').gain(.6)

passebande: note("<~ ~ [e3*4] ~ ~>").s("sawtooth").bpf(1200).bandq(4).bpenv(2).bpdecay(.1)

cloche: note("<~ ~ ~ [g5 ~ d6 ~] ~>").s("sine").fm(6).fmh(3.5).fmdecay(.4).fmsustain(0)

chaine: note("<~ ~ ~ ~ [c3 ~ c3 eb3]>").s("sine").fm(2).fmh(1).fm2(1.5).fmh2(2).decay(.3).sustain(.2)
