// CHARO RF (Digitakt A01) réécrit en Strudel, piste par piste.
// tlm play examples/strudel/charo-a01.js --render data/renders/a01-strudel.wav

samples({
  kick:  'California-Drums-Studio-City/Kicks/Su-Kick9.wav',
  snare: 'CIrcle Dead 1977/JACKER_SNARE_V5_RR1.wav',
  blast: 'recorded/ATHOM BLAST.wav',
  hats:  'CIrcle Dead 1977/BOTCH_HATS_V5_RR2.wav',
  crash: 'CIrcle Dead 1977/CRASH-1_DEAD-1977_V1_RR2.wav',
}, 'samples/')

setcpm(155/4)   // 1 cycle = 1 mesure de 16 pas

// Une piste du Digitakt est monophonique : chaque piste a son groupe `cut`.
kick:  s("kick*4").gain(1.003).cut(1).lpf(200)
snare: s("<[~ ~ ~ ~ snare ~ ~ ~ ~ ~ ~ ~ snare ~ ~ ~] [snare ~]*8>").cut(2)
bass:  s("blast ~ ~ ~ ~ ~ ~ ~ blast ~ ~ ~ blast ~ ~ ~").gain(.65).cut(3)
perc:  s("hats ~ hats hats hats ~ hats ~ hats ~ hats ~ hats ~ hats ~").gain(1.14).cut(6)
lead:  s("crash").gain(1.435).cut(7)

// Vélocité par défaut des trigs du Digitakt (100/127), pour toutes les pistes.
all(x => x.velocity(100/127))
