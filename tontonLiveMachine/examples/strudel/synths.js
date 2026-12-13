// Synthés de base (étape 1) : formes d'onde, enveloppes, partiels.
// tlm play examples/strudel/synths.js
// tlm play examples/strudel/synths.js --render data/renders/synths.wav --cycles 8

setcpm(120/4)

kick: note("c1*4").s("sine").penv(30).pdecay(.08).decay(.25).sustain(0).gain(2.8)
  .duckorbit(2).duckattack(.18).duckdepth(.9)
  
snare: freq("~ 300 ~ 300").s("triangle").penv(2).pdecay(.08).decay(.25).sustain(0).gain(2.8)
.duckorbit(2).duckattack(.18).duckdepth(.9)

// Basse en dents de scie, courte et sèche.
bass: note("<c2 c2 eb2 g1>*8").s("sawtooth").decay(.15).sustain(0).release(.05)

// Accords en carré, attaque lente, tenus toute la mesure.
chords: note("<[c4,eb4,g4] [ab3,c4,eb4] [f3,ab3,c4] [g3,b3,d4]>")
  .s("square").attack(.3).release(.6).gain(.4)

// Arpège en triangle, qui se balade d'un côté à l'autre.
arp: note("c5 eb5 g5 c6 g5 eb5").fast(2).s("triangle")
  .decay(.1).sustain(.2).pan(sine.slow(4))

// Dent de scie à 4 partiels : plus douce que la vraie.
lead: note("<g4 ~ f4 ~>").s("sawtooth").n(4).attack(.05).release(.3).gain(.6)
