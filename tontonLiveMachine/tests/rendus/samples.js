// Rendu de référence : lecture des samples (samples/kick.wav, pluck.wav et
// stereo.wav, fabriqués par sons.py), avec les défauts de superdough (gain
// 0,8, pas de panoramique sans pan). Une chose par cycle (1,6 s à 150 BPM) :
//   cycle 0  lecture simple, gain, velocity (cycles 2 à 4 : gain par défaut)
//   cycle 1  cut : chaque coup coupe le précédent du même groupe
//   cycle 2  note : transposition (c2 = hauteur d'origine)
//   cycle 3  speed (multiplie la transposition)
//   cycle 4  begin / end, puis clip
//   cycle 5  pan d'un sample mono, et choix dans une liste (n)
//   cycle 6  sample stéréo : tel quel, puis pan à gauche, au centre, à droite
// tlm play tests/rendus/samples.js --render x.wav --data tests/rendus --cycles 7

samples({
  kick:   'kick.wav',
  pluck:  'pluck.wav',
  stereo: 'stereo.wav',
  duo:    ['kick.wav', 'pluck.wav'],
}, 'samples/')

setcpm(150/4)

simple: s("<[kick ~ kick kick] ~ ~ ~ ~ ~ ~>").gain("<[1 .5 1 1] 1 1 1 1 1 1>").velocity("<[1 1 .5 1] 1 1 1 1 1 1>")

coupe: s("<~ [pluck*8] ~ ~ ~ ~ ~>").cut(1).gain(.8)

melodie: s("<~ ~ [pluck*4] ~ ~ ~ ~>").note("<c2 c2 [c2 eb2 g2 c3] c2 c2 c2 c2>").cut(2)

vitesse: s("<~ ~ ~ [pluck*4] ~ ~ ~>").speed("<1 1 1 [1 .5 1.5 2] 1 1 1>").note("<c2 c2 c2 [c2 c2 c2 g1] c2 c2 c2>").cut(3)

morceau: s("<~ ~ ~ ~ [pluck*4] ~ ~>").begin("<0 0 0 0 [.2 .2 0 0] 0 0>").end("<1 1 1 1 [.6 .6 1 1] 1 1>")
  .clip("<1 1 1 1 [1 1 .3 .3] 1 1>")

pan: s("<~ ~ ~ ~ ~ [duo*4] ~>").n("<0 0 0 0 0 [0 1 0 1] 0>").pan("<.5 .5 .5 .5 .5 [0 0 1 1] .5>")

large: s("<~ ~ ~ ~ ~ ~ [stereo ~ ~ ~]>")
large_pan: s("<~ ~ ~ ~ ~ ~ [~ stereo stereo stereo]>").pan("<.5 .5 .5 .5 .5 .5 [.5 0 .5 1]>")
