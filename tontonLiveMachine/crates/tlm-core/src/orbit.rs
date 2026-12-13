//! Orbits : les bus d'effets de superdough. Chaque voix y verse son son
//! direct et ses envois ; l'orbit ajoute son délai et sa réverb, puis passe
//! par son gain de sidechain (`duckorbit`) avant la sortie.
//!
//! En sortie, tlm sépare des bus de mix ([`LANES`], kick, basse…, voir
//! `doc/live-setup.md`) : le son direct de chaque voix garde le sien, les
//! retours d'effets vont à celui de la dernière note qui y envoie. Le
//! sidechain d'un orbit touche tous ses bus.
//!
//! - Délai : `DelayNode` réinjecté, comme `createFeedbackDelay` (1 s au plus,
//!   au moins un bloc de 128 dans la boucle, interpolation linéaire).
//! - Réverb : superdough convolue avec une réponse générée (bruit qui
//!   décroît de 60 dB en `roomsize` secondes en s'assombrissant de `roomlp` à
//!   `roomdim`). Une convolution de 3 s coûterait trop cher ici : un réseau de
//!   délais réinjectés (FDN, 8 lignes par canal) reproduit la durée, la
//!   pente d'assombrissement et l'énergie (voir [`room_gain`]).

use alloc::vec;
use alloc::vec::Vec;

use crate::fx::{Duck, ORBITS, RoomParams, Sends};
use crate::synth::{Automation, Curve};

/// Trames traitées d'un coup par les orbits.
pub(crate) const CHUNK: usize = 128;
/// Bus de mix en sortie du moteur.
pub const LANES: usize = 8;
/// Bloc de rendu Web Audio : délai minimal dans une boucle.
const RENDER_QUANTUM: f32 = 128.0;
/// Délai maximal d'un `DelayNode` créé sans maximum.
const MAX_DELAY_SECONDS: f32 = 1.0;
/// Longueurs des lignes de la réverb à 48 kHz (nombres premiers, 21 à 66 ms).
const LINES: [[usize; 8]; 2] =
    [[1031, 1327, 1523, 1801, 2053, 2381, 2713, 3061], [1103, 1409, 1597, 1879, 2131, 2459, 2797, 3163]];
/// Réglages par défaut de la réverb (`generate` de superdough).
const ROOM_DEFAULTS: (f32, f32, f32, f32) = (2.0, 0.1, 15_000.0, 1_000.0);

/// Ce que les voix versent dans un orbit pendant un bloc.
#[derive(Clone, Copy, Debug)]
pub(crate) struct OrbitInput {
    /// Son direct, par bus de mix.
    pub dry: [[[f32; 2]; CHUNK]; LANES],
    pub delay: [[f32; 2]; CHUNK],
    pub room: [[f32; 2]; CHUNK],
    /// Quelque chose a été versé dans ce bloc.
    pub used: bool,
    /// Bus de `dry` qui ont servi, un bit par bus.
    pub lanes: u8,
}

impl Default for OrbitInput {
    fn default() -> Self {
        Self { dry: [[[0.0; 2]; CHUNK]; LANES], delay: [[0.0; 2]; CHUNK], room: [[0.0; 2]; CHUNK], used: false, lanes: 0 }
    }
}

impl OrbitInput {
    /// Verse une trame (après panoramique et `postgain`) selon les envois.
    #[inline]
    pub(crate) fn add(&mut self, i: usize, sends: &Sends, l: f32, r: f32) {
        self.used = true;
        let lane = (sends.lane as usize).min(LANES - 1);
        self.lanes |= 1 << lane;
        let dry = &mut self.dry[lane];
        dry[i][0] += l * sends.dry;
        dry[i][1] += r * sends.dry;
        if sends.delay > 0.0 {
            self.delay[i][0] += l * sends.delay;
            self.delay[i][1] += r * sends.delay;
        }
        if sends.room > 0.0 {
            self.room[i][0] += l * sends.room;
            self.room[i][1] += r * sends.room;
        }
    }

    fn clear(&mut self) {
        if self.used {
            self.delay = [[0.0; 2]; CHUNK];
            self.room = [[0.0; 2]; CHUNK];
            self.used = false;
        }
        let mut lanes = self.lanes;
        while lanes != 0 {
            self.dry[lanes.trailing_zeros() as usize] = [[0.0; 2]; CHUNK];
            lanes &= lanes - 1;
        }
        self.lanes = 0;
    }
}

/// Ligne à retard réinjectée, stéréo.
struct Delay {
    buf: Vec<[f32; 2]>,
    write: usize,
    /// Retard en trames.
    time: f32,
    feedback: f32,
}

impl Delay {
    fn new(sample_rate: u32) -> Self {
        let len = (MAX_DELAY_SECONDS * sample_rate as f32) as usize + 2;
        Self { buf: vec![[0.0; 2]; len], write: 0, time: RENDER_QUANTUM, feedback: 0.5 }
    }

    #[inline]
    fn run(&mut self, x: [f32; 2]) -> [f32; 2] {
        let n = self.buf.len();
        let pos = self.write as f32 + n as f32 - self.time;
        let i = pos as usize;
        let f = pos - i as f32;
        let (a, b) = (self.buf[i % n], self.buf[(i + 1) % n]);
        let y = [a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f];
        self.buf[self.write] = [x[0] + y[0] * self.feedback, x[1] + y[1] * self.feedback];
        self.write += 1;
        if self.write == n {
            self.write = 0;
        }
        y
    }
}

/// Un canal de la réverb : 8 lignes, matrice de Hadamard, amortissement par
/// ligne.
struct Fdn {
    lines: [Vec<f32>; 8],
    pos: [usize; 8],
    gain: [f32; 8],
    /// Passe-bas à un pôle dans chaque ligne, et son état.
    damp: f32,
    state: [f32; 8],
    /// Passe-bas d'entrée (`roomlp`).
    input_coef: f32,
    input_state: f32,
}

fn one_pole(cutoff: f32, sample_rate: u32) -> f32 {
    libm::expf(-core::f32::consts::TAU * cutoff.clamp(10.0, sample_rate as f32 * 0.49) / sample_rate as f32)
}

impl Fdn {
    fn new(lengths: [usize; 8], sample_rate: u32) -> Self {
        let lines = lengths.map(|l| vec![0.0; (l * sample_rate as usize / 48_000).max(1)]);
        Self { lines, pos: [0; 8], gain: [0.0; 8], damp: 0.0, state: [0.0; 8], input_coef: 0.0, input_state: 0.0 }
    }

    /// Décroissance de 60 dB en `size` secondes, aigus ramenés vers `dim` Hz
    /// au bout de cette durée.
    fn configure(&mut self, size: f32, lp: f32, dim: f32, sample_rate: u32) {
        let sr = sample_rate as f32;
        let mut mean = 0.0;
        for (g, line) in self.gain.iter_mut().zip(&self.lines) {
            *g = libm::powf(10.0, -3.0 * line.len() as f32 / (size.max(0.01) * sr));
            mean += line.len() as f32 / 8.0;
        }
        // Après k passages dans un passe-bas à un pôle de coupure fc, la
        // coupure tombe vers fc·√(ln 2 / k) : on vise `dim` à la fin.
        let passes = (size.max(0.01) * sr / mean).max(1.0);
        let loop_cutoff = dim / libm::sqrtf(core::f32::consts::LN_2 / passes);
        self.damp = one_pole(loop_cutoff.min(lp.max(dim)), sample_rate);
        self.input_coef = one_pole(lp, sample_rate);
    }

    #[inline]
    fn run(&mut self, x: f32) -> f32 {
        self.input_state = x + (self.input_state - x) * self.input_coef;
        let input = self.input_state;
        let mut v = [0.0f32; 8];
        for (k, out) in v.iter_mut().enumerate() {
            let line = &self.lines[k];
            let y = line[self.pos[k]];
            // Amortissement : y' = y + (état − y)·a.
            self.state[k] = y + (self.state[k] - y) * self.damp;
            *out = self.state[k] * self.gain[k];
        }
        // Hadamard 8 rapide, normalisé.
        let mut h = 1;
        while h < 8 {
            for i in (0..8).step_by(h * 2) {
                for j in i..i + h {
                    let (a, b) = (v[j], v[j + h]);
                    v[j] = a + b;
                    v[j + h] = a - b;
                }
            }
            h *= 2;
        }
        let norm = core::f32::consts::FRAC_1_SQRT_2 / 2.0;
        let mut out = 0.0;
        for k in 0..8 {
            let line = &mut self.lines[k];
            out += line[self.pos[k]] * if k % 2 == 0 { 1.0 } else { -1.0 };
            line[self.pos[k]] = v[k] * norm + input;
            self.pos[k] += 1;
            if self.pos[k] == line.len() {
                self.pos[k] = 0;
            }
        }
        out * 0.25
    }
}

/// Réverb stéréo : un FDN par canal, comme la réponse stéréo de superdough
/// (deux bruits indépendants, gauche → gauche, droite → droite).
struct Reverb {
    fdn: [Fdn; 2],
    params: (f32, f32, f32, f32),
    gain: f32,
}

impl Reverb {
    fn new(sample_rate: u32) -> Self {
        let mut r = Self { fdn: [Fdn::new(LINES[0], sample_rate), Fdn::new(LINES[1], sample_rate)], params: ROOM_DEFAULTS, gain: 0.0 };
        r.apply(sample_rate);
        r
    }

    fn apply(&mut self, sample_rate: u32) {
        let (size, _, lp, dim) = self.params;
        for f in &mut self.fdn {
            f.configure(size, lp, dim, sample_rate);
        }
    }

    /// Règle la réverb (seuls les paramètres donnés changent) et son gain.
    fn set(&mut self, p: &RoomParams, gain: f32, sample_rate: u32) {
        let (size, fade, lp, dim) = self.params;
        let new = (p.size.unwrap_or(size), p.fade.unwrap_or(fade), p.lp.unwrap_or(lp), p.dim.unwrap_or(dim));
        if new != self.params {
            self.params = new;
            self.apply(sample_rate);
        }
        self.gain = gain;
    }

    #[inline]
    fn run(&mut self, x: [f32; 2]) -> [f32; 2] {
        [self.fdn[0].run(x[0]) * self.gain, self.fdn[1].run(x[1]) * self.gain]
    }
}

/// Gain de réverb qui donne la même énergie que la convolution normalisée
/// de superdough (`ConvolverNode`, `normalize = true`) : pour un bruit blanc
/// en entrée, énergie = (0,00125 × 44 100 / fs)² × longueur de la réponse
/// (1,5 × `roomsize`). Alloue et simule : à appeler hors du callback, et à
/// garder en cache.
pub fn room_gain(p: &RoomParams, sample_rate: u32) -> f32 {
    let (size, _, lp, dim) = (
        p.size.unwrap_or(ROOM_DEFAULTS.0),
        0.0,
        p.lp.unwrap_or(ROOM_DEFAULTS.2),
        p.dim.unwrap_or(ROOM_DEFAULTS.3),
    );
    let sr = sample_rate as f32;
    let ir_len = libm::roundf(1.5 * size * sr);
    let target = libm::powf(0.00125 * 44_100.0 / sr, 2.0) * ir_len;
    let mut fdn = Fdn::new(LINES[0], sample_rate);
    fdn.configure(size, lp, dim, sample_rate);
    let mut energy = 0.0f64;
    for i in 0..ir_len as usize {
        let y = fdn.run(if i == 0 { 1.0 } else { 0.0 });
        energy += (y * y) as f64;
    }
    if energy <= 0.0 { 0.0 } else { libm::sqrt(target as f64 / energy) as f32 }
}

/// Un orbit en marche.
pub(crate) struct Orbit {
    delay: Delay,
    reverb: Reverb,
    /// Sidechain : gain automatisé depuis un échantillon absolu.
    duck: Option<(u64, Automation)>,
    /// Trames de silence d'affilée en sortie : au-delà d'une seconde sans
    /// entrée, l'orbit dort (délai et réverb éteints).
    quiet: u32,
    awake: bool,
    /// Délai et réverb tournent seulement après un premier envoi (jusqu'à ce
    /// que l'orbit s'endorme).
    delay_on: bool,
    room_on: bool,
    /// Bus de mix des retours de délai et de réverb.
    wet_lane: u8,
}

impl Orbit {
    pub(crate) fn new(sample_rate: u32) -> Self {
        Self {
            delay: Delay::new(sample_rate),
            reverb: Reverb::new(sample_rate),
            duck: None,
            quiet: 0,
            awake: false,
            delay_on: false,
            room_on: false,
            wet_lane: 0,
        }
    }

    /// Réglages apportés par une note qui part : délai et réverb de cet
    /// orbit (comme `getDelay` / `getReverb`, la dernière note gagne).
    pub(crate) fn configure(&mut self, sends: &Sends, sample_rate: u32) {
        if sends.delay > 0.0 || sends.room > 0.0 {
            self.wet_lane = (sends.lane as usize).min(LANES - 1) as u8;
        }
        if sends.delay > 0.0 && sends.delay_time > 0.0 && sends.delay_feedback > 0.0 {
            let sr = sample_rate as f32;
            self.delay.time = (sends.delay_time * sr).clamp(RENDER_QUANTUM, MAX_DELAY_SECONDS * sr);
            self.delay.feedback = sends.delay_feedback.clamp(0.0, 0.98);
            self.delay_on = true;
        }
        if sends.room > 0.0 {
            self.reverb.set(&sends.room_params, sends.room_gain, sample_rate);
            self.room_on = true;
        }
    }

    /// Gain de sidechain à l'échantillon absolu `t`.
    fn duck_gain(&self, t: u64) -> f32 {
        match &self.duck {
            Some((start, a)) if t >= *start => a.value((t - start) as f64),
            _ => 1.0,
        }
    }

    /// `duck` de superdough : du gain actuel vers `1 - √depth` en `onset`,
    /// puis retour à 1 en `attack`, en rampes exponentielles.
    pub(crate) fn duck(&mut self, at: u64, d: &Duck, sample_rate: u32) {
        let sr = sample_rate as f64;
        let current = self.duck_gain(at);
        let ducked = (1.0 - libm::sqrtf(d.depth)).clamp(0.01, current.max(0.01));
        let onset = d.onset.max(0.0) as f64 * sr;
        let attack = d.attack.max(0.002) as f64 * sr;
        let mut a = Automation::constant(current);
        a.ramp(onset, ducked, Curve::Exponential);
        a.ramp(onset + attack, 1.0, Curve::Exponential);
        self.duck = Some((at, a));
    }

    /// Ajoute la sortie de l'orbit pour les trames `from..from + n` du bloc
    /// (`n` ≤ [`CHUNK`]) dans chacun de ses bus ; `t0` : échantillon absolu
    /// de la trame `from`.
    pub(crate) fn render(&mut self, input: &mut OrbitInput, t0: u64, out: &mut Lanes, from: usize, n: usize) {
        let fresh = input.used;
        if fresh {
            self.awake = true;
            self.quiet = 0;
        }
        if !self.awake {
            return;
        }
        // Somme dans le `dry` de leur bus : direct, puis délai et réverb
        // s'ils servent.
        if self.delay_on || self.room_on {
            input.lanes |= 1 << self.wet_lane;
        }
        let sum = &mut input.dry[self.wet_lane as usize];
        if self.delay_on {
            for (s, x) in sum.iter_mut().zip(&input.delay).take(n) {
                let d = self.delay.run(*x);
                s[0] += d[0];
                s[1] += d[1];
            }
        }
        if self.room_on {
            for (s, x) in sum.iter_mut().zip(&input.room).take(n) {
                let r = self.reverb.run(*x);
                s[0] += r[0];
                s[1] += r[1];
            }
        }
        let mut loud = false;
        let ducking = self.duck.is_some();
        let mut lanes = input.lanes;
        while lanes != 0 {
            let lane = lanes.trailing_zeros() as usize;
            lanes &= lanes - 1;
            let sum = &input.dry[lane];
            for (i, frame) in out.get(lane, from, from + n).as_chunks_mut::<2>().0.iter_mut().enumerate() {
                let [mut l, mut r] = sum[i];
                if ducking {
                    let g = self.duck_gain(t0 + i as u64);
                    l *= g;
                    r *= g;
                }
                loud |= l.abs() > 1e-6 || r.abs() > 1e-6;
                frame[0] += l;
                frame[1] += r;
            }
        }
        if !fresh && !loud {
            self.quiet += n as u32;
            if self.quiet > 48_000 {
                self.awake = false;
                self.delay_on = false;
                self.room_on = false;
            }
        } else {
            self.quiet = 0;
        }
        if let Some((start, _)) = self.duck
            && t0 + n as u64 > start + 10 * 48_000
        {
            // Rampe finie depuis longtemps : gain revenu à 1.
            self.duck = None;
        }
        input.clear();
    }
}

/// Le bloc en cours : un tampon stéréo entrelacé par bus de mix, à la suite.
pub(crate) struct Lanes<'a> {
    data: &'a mut [f32],
    frames: usize,
    count: usize,
}

impl<'a> Lanes<'a> {
    /// `data` : `count` bus de `frames` trames.
    pub(crate) fn new(data: &'a mut [f32], frames: usize) -> Self {
        let count = (data.len() / (2 * frames.max(1))).max(1);
        Self { data, frames, count }
    }

    /// Trames `from..to` du bus `lane` ; un bus absent tombe sur le premier.
    #[inline]
    pub(crate) fn get(&mut self, lane: usize, from: usize, to: usize) -> &mut [f32] {
        let lane = if lane < self.count { lane } else { 0 };
        let base = 2 * lane * self.frames;
        &mut self.data[base + 2 * from..base + 2 * to]
    }

    /// Nombre de bus.
    pub(crate) fn count(&self) -> usize {
        self.count
    }

    /// Tous les bus.
    pub(crate) fn all(&mut self) -> &mut [f32] {
        &mut self.data[..2 * self.count * self.frames]
    }
}

/// Les orbits du moteur et ce qu'on y verse pendant le bloc en cours.
pub(crate) struct Orbits {
    pub orbits: Vec<Orbit>,
    pub inputs: Vec<OrbitInput>,
}

impl Orbits {
    pub(crate) fn new(sample_rate: u32) -> Self {
        Self {
            orbits: (0..ORBITS).map(|_| Orbit::new(sample_rate)).collect(),
            inputs: vec![OrbitInput::default(); ORBITS],
        }
    }

    pub(crate) fn reset(&mut self) {
        for i in &mut self.inputs {
            i.clear();
        }
        for o in &mut self.orbits {
            o.duck = None;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn sends(f: impl FnOnce(&mut Sends)) -> Sends {
        let mut s = Sends::default();
        f(&mut s);
        s
    }

    #[test]
    fn delay_repeats_with_feedback() {
        let mut o = Orbit::new(48_000);
        let s = sends(|s| {
            s.dry = 0.0;
            s.delay = 1.0;
            s.delay_time = 0.01;
            s.delay_feedback = 0.5;
        });
        o.configure(&s, 48_000);
        let mut input = OrbitInput::default();
        let mut out = vec![0.0f32; 2 * 2000];
        input.add(0, &s, 1.0, 1.0);
        for (k, chunk) in out.chunks_mut(2 * CHUNK).enumerate() {
            let n = chunk.len() / 2;
            o.render(&mut input, (k * CHUNK) as u64, &mut Lanes::new(chunk, n), 0, n);
        }
        // Échos à 480, 960, 1440 : 1, 0.5, 0.25.
        assert!((out[2 * 480] - 1.0).abs() < 1e-6 && (out[2 * 960] - 0.5).abs() < 1e-6 && (out[2 * 1440] - 0.25).abs() < 1e-6);
        assert_eq!(out[2 * 481], 0.0);
    }

    #[test]
    fn reverb_decays_like_roomsize_with_superdough_energy() {
        let sr = 48_000;
        for size in [1.0f32, 2.0, 4.0] {
            let p = RoomParams { size: Some(size), ..Default::default() };
            let gain = room_gain(&p, sr);
            let mut r = Reverb::new(sr);
            r.set(&p, gain, sr);
            // Réponse impulsionnelle : énergie totale et décroissance.
            let n = (1.5 * size * sr as f32) as usize;
            let ir: Vec<f32> = (0..n).map(|i| r.run([if i == 0 { 1.0 } else { 0.0 }; 2])[0]).collect();
            let energy: f32 = ir.iter().map(|v| v * v).sum();
            let target = libm::powf(0.00125 * 44_100.0 / 48_000.0, 2.0) * n as f32;
            assert!((energy / target - 1.0).abs() < 0.01, "{size} : {energy} / {target}");
            // Énergie sur 50 ms au début et à `size` : environ -60 dB.
            let w = sr as usize / 20;
            let e = |at: usize| ir[at..at + w].iter().map(|v| v * v).sum::<f32>();
            let db = 10.0 * libm::log10f(e(sr as usize / 10) / e((size * sr as f32) as usize));
            assert!((50.0..70.0).contains(&db), "{size} : {db} dB");
        }
    }

    #[test]
    fn duck_dips_then_recovers() {
        let mut o = Orbit::new(48_000);
        let d = Duck { orbits: 1, onset: 0.0, attack: 0.1, depth: 1.0 };
        o.duck(1000, &d, 48_000);
        assert_eq!(o.duck_gain(999), 1.0);
        assert!((o.duck_gain(1000) - 0.01).abs() < 1e-6);
        // Remontée exponentielle : à mi-chemin, √(0.01 × 1) = 0.1.
        assert!((o.duck_gain(1000 + 2400) - 0.1).abs() < 1e-3);
        assert!((o.duck_gain(1000 + 4800) - 1.0).abs() < 1e-6);
    }
}
