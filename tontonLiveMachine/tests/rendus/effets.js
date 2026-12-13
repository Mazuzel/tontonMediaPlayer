// Rendu de référence : effets d'orbit (délai, réverb, sidechain) et mise en forme.
// Une chose par cycle (1,6 s à 150 BPM), sauf la réverb qui déborde :
//   cycle 0  délai (orbit 3) sur une note seule
//   cycle 1  réverb (orbit 2) sur un accord
//   cycle 2  sidechain : un kick (duckorbit) fait pomper l'accord réverbéré
//   cycle 3  shape, puis distort (fold)
//   cycle 4  crush, puis coarse, puis postgain
// tlm play tests/rendus/effets.js --render x.wav --data tests/rendus --cycles 6

setcpm(150/4)

echo: note("<[g4 ~ ~ ~] ~ ~ ~ ~ ~>").s("triangle").decay(.1).sustain(0)
  .delay(.5).delaytime(.3).delayfeedback(.5).orbit(3)

nappe: note("<~ [c3,eb3,g3] [ab2,c3,eb3] ~ ~ ~>").s("sawtooth").lpf(1500)
  .attack(.1).sustain(.6).release(.3).room(.6).roomsize(4).orbit(2).gain(.5)

pompe: note("<~ ~ [c1*4] ~ ~ ~>").s("sine").penv(30).pdecay(.08).decay(.25).sustain(0)
  .duckorbit(2).duckattack(.18).duckdepth(.9)

forme: note("<~ ~ ~ [c3*4] ~ ~>").s("sine").decay(.2).sustain(.2)
  .shape("<0 0 0 [.6 .6 0 0] 0 0>").distort("<0 0 0 [0 0 2:.5:fold 2:.5:fold] 0 0>")

grain: note("<~ ~ ~ ~ [c3*6] ~>").s("sine").decay(.2).sustain(.2)
  .crush("<16 16 16 16 [6 6 16 16 16 16] 16>").coarse("<1 1 1 1 [1 1 4 4 1 1] 1>")
  .postgain("<1 1 1 1 [1 1 1 1 1.5 1.5] 1>")
