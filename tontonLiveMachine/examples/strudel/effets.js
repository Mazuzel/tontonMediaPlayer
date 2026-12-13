// Effets (délai, réverb, sidechain, mise en forme), en synthés seulement :
// le même code se colle tel quel sur strudel.cc pour comparer.
// tlm play examples/strudel/effets.js
// tlm play examples/strudel/effets.js --render data/renders/effets.wav --cycles 8

setcpm(124/4)

// Kick synthétique en orbit 1 : il fait pomper l'orbit 2 (sidechain).
kick: note("c1*4").s("sine").penv(30).pdecay(.08).decay(.25).sustain(0).gain(1.2)
  .duckorbit(2).duckattack(.18).duckdepth(.9)

// Nappe en orbit 2 : grande réverb, pompée par le kick.
pad: note("<[c4,eb4,g4,bb4] [ab3,c4,eb4,g4]>").s("sawtooth")
  .lpf(1400).attack(.4).release(1.2).gain(.25)
  .room(.6).roomsize(5).orbit(2)

// Arpège en orbit 3 : délai pointé (3/16 de cycle par défaut).
arp: note("c5 g5 eb5 bb5").fast(2).s("square").decay(.12).sustain(0)
  .lpf(3000).gain(.4).delay(.45).delayfeedback(.55).orbit(3).pan(.65)

// Basse saturée : shape puis crush.
bass: note("<c2 c2 ab1 bb1>*2").s("triangle").decay(.2).sustain(.4)
  .shape(.6).crush(4).gain(.7)
