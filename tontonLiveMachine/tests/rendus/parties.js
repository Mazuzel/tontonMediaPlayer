// Rendu de référence : un morceau en parties (song, part, inst, tempo).
// Synthés seulement. Chaque partie teste une chose :
//   A  2 cycles à 150 BPM : instruments (inst) et motif qui alterne (<…>)
//   B  2 cycles : joue comme A et continue son motif (part(…, A))
//   C  2 cycles à 120 BPM : changement de tempo en cours de morceau
//   D  2 cycles : .first(1) puis .notFirst(1)
//   L  1 cycle, .loop() : en rendu, une boucle est jouée une fois
//   F  1/4 de cycle (une noire) : partie courte, puis la fin
// tlm play tests/rendus/parties.js --render x.wav --data tests/rendus

setcpm(150/4)

const kick  = inst(x => x.s('sine').penv(24).pdecay(.06).decay(.2).sustain(0))
const basse = inst(x => x.s('square').lpf(600).decay(.15).sustain(.2).gain(.6))
const cloche = inst(x => x.s('triangle').decay(.3).sustain(0))

const motif = "<[c2 c2 eb2 c2] [g1 g1 bb1 g1]>"

const A = part('A', 2, kick("c1*4"), basse(motif))
const B = part('B', 2, A)
const C = part('C', 2, kick("c1*4"), basse(motif), cloche("[~ g4]*2")).bpm(120)
const D = part('D', 2, kick("c1*4"), cloche("c5*4").first(1), cloche("[e5 g5]*2").notFirst(1))
const L = part('L', 1, kick("c1*8")).loop()
const F = part('F', 1/4, kick("c1"))

song('parties', A, B, C, D, L, F)
