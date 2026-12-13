// Rendu de référence : stems (stems/nappe.flac, fabriqué par sons.py), calés
// sur les parties, avec leurs filtres et leur égalisation.
//   stem 1  tel quel, gain
//   stem 2  le même fichier, filtré (passe-haut 24 dB) et égalisé (cloche, plateau)
//   A puis B (changement de tempo) : le stem continue d'un bout à l'autre,
//   un kick marque les temps pour voir le calage
// tlm play tests/rendus/stems.js --render x.wav --data tests/rendus

setcpm(150/4)

const kick = inst(x => x.s('sine').penv(24).pdecay(.06).decay(.2).sustain(0))

const A = part('A', 1, kick("c1*4"))
const B = part('B', 1, kick("c1*4")).bpm(120)

song('stems', A, B).stems(
  stem('stems/nappe.flac').gain(.6),
  stem('stems/nappe.flac').gain(.5).hpf(300).ftype('24db').peak(1000, -6, 2).highshelf(5000, -3),
)
