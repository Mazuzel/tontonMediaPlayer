// Filtres et FM (étapes 2 et 3).
// tlm play examples/strudel/fm-filtres.js
// tlm play examples/strudel/fm-filtres.js --render data/renders/fm-filtres.wav --cycles 8

setcpm(124/4)

// Basse acide : dent de scie, passe-bas résonant ouvert par son enveloppe.
acid: note("<c2 c2 c3 c2 eb2 c2 g1 bb1>*2").fast(2).s("sawtooth")
  .lpf(300).resonance(12).lpenv(3).lpdecay(.15).decay(.2).sustain(.3)

// Cloche FM : rapport non entier, indice qui décroît avec l'enveloppe FM.
bell: note("<[g5 ~ d6 ~] [bb5 ~ f5 ~]>").s("sine")
  .fm(6).fmh(3.5).fmdecay(.4).fmsustain(0)
  .decay(1.2).sustain(0).release(.5).gain(.5).pan(.7)

// Basse FM grave et ronde, sous l'acide.
sub: note("<c1 eb1 g0 bb0>").s("sine").fm(1.5).fmh(1).attack(.01).release(.2).gain(.9)

// Nappe : carré à 24 dB, coupure basse et lente.
pad: note("<[c4,g4,eb5] [ab3,eb4,c5]>/2").s("square")
  .lpf(900).ftype('24db').attack(.8).release(1.5).gain(.25).pan(.3)
