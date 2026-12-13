//! Effets de scène sur la sortie de tlm : stutter et cassette stop.
//!
//! Ils prennent tous les bus de mix à la fois, après les ducks : samples,
//! synthés, stems et entrées audio (le Cycles). Ce qui sort ailleurs (Patch
//! Grid) n'est pas touché. Le tampon est alloué une fois, à la construction ;
//! rien n'alloue dans le callback.

use alloc::vec;
use alloc::vec::Vec;

use crate::clock::PPQN;
use crate::orbit::{LANES, Lanes};

/// Un stutter : la tranche qui commence sur la grille passe une fois, puis
/// se répète jusqu'au relâchement ; elle peut raccourcir (roll), changer de
/// hauteur, passer à l'envers, être hachée (gate), répétition après
/// répétition, comme un geste de Stutter Edit. Le morceau continue dessous :
/// au relâchement, on retombe en place.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Stutter {
    pub name: &'static str,
    /// Longueur de la tranche, en impulsions (une noire = [`PPQN`]). Le
    /// stutter part sur un multiple de cette longueur depuis le début de la
    /// partie.
    pub slice: u64,
    /// Répétitions avant de diviser la tranche par deux ; 0 : jamais.
    pub halve_every: u16,
    /// Tranche la plus courte du roll, en impulsions.
    pub min_slice: u64,
    /// Hauteur de chaque répétition en demi-tons, suite qui tourne (`[0,
    /// 12]` : une sur deux à l'octave). La tranche est relue plus vite ou
    /// plus lentement, comme un vinyle ; la répétition garde sa durée.
    pub pitch: &'static [i8],
    /// Demi-tons ajoutés à chaque répétition, jusqu'à ±`ramp_limit`.
    pub ramp: i8,
    pub ramp_limit: i8,
    /// Répétitions lues à l'envers, suite qui tourne.
    pub reverse: &'static [bool],
    /// Part jouée de chaque répétition, en % (100 : toute).
    pub gate: u8,
}

impl Stutter {
    const fn fixed(name: &'static str, slice: u64) -> Self {
        Self { name, slice, halve_every: 0, min_slice: slice, pitch: &[], ramp: 0, ramp_limit: 0, reverse: &[], gate: 100 }
    }

    /// 1/8 ×4, 1/16 ×4, 1/32 ×4, puis 1/64.
    const fn roll(name: &'static str) -> Self {
        Self { halve_every: 4, min_slice: PPQN / 16, ..Self::fixed(name, PPQN / 2) }
    }

    const fn pitch(self, pitch: &'static [i8]) -> Self {
        Self { pitch, ..self }
    }

    const fn ramp(self, ramp: i8, limit: i8) -> Self {
        Self { ramp, ramp_limit: limit, ..self }
    }

    const fn reverse(self, reverse: &'static [bool]) -> Self {
        Self { reverse, ..self }
    }

    const fn gate(self, gate: u8) -> Self {
        Self { gate, ..self }
    }
}

/// Les stutters, dans l'ordre des touches de `tlm live` (`z…p`, puis
/// Maj+`z…p`). Leur nom est aussi celui de `fx("…")` dans le `.js` : un seul
/// mot (la mini-notation lit `1/16` comme une division).
pub const STUTTERS: [Stutter; 14] = [
    Stutter::fixed("st4", PPQN),
    Stutter::fixed("st8", PPQN / 2),
    Stutter::fixed("st16", PPQN / 4),
    Stutter::fixed("st32", PPQN / 8),
    Stutter::roll("roll"),
    // Le roll qui monte pendant qu'il accélère.
    Stutter::roll("rollup").ramp(1, 12),
    Stutter::fixed("oct", PPQN / 4).pitch(&[0, 12]),
    // Montée avant un drop : +1 demi-ton par répétition.
    Stutter::fixed("rise", PPQN / 4).ramp(1, 12),
    Stutter::fixed("rev", PPQN / 2).reverse(&[true, false]),
    // Maj+z… : freinage haché, cymbale inversée, haché, aigu, ralenti.
    Stutter::roll("fall").ramp(-1, 12),
    Stutter::fixed("back", PPQN).reverse(&[true]),
    Stutter::fixed("chop", PPQN / 4).gate(50),
    Stutter::fixed("chip", PPQN / 8).pitch(&[12]),
    Stutter::fixed("slow", PPQN).pitch(&[-12]),
];

/// L'effet en cours, vu de l'extérieur.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Effect {
    #[default]
    None,
    /// Stutter n° i de [`STUTTERS`], armé ou en cours.
    Stutter(u8),
    TapeStop,
    /// Après un cassette stop : silence jusqu'au prochain lancement.
    Stopped,
}

/// Un effet programmé à un échantillon précis (`fx("…")` dans le `.js`).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum EffectEvent {
    /// Stutter n° i de [`STUTTERS`], qui part là, sans recalage sur sa grille.
    Stutter(u8),
    /// Relâche le stutter en cours.
    Release,
    /// Cassette stop de tant d'échantillons, puis le son repart en direct :
    /// effet de style, la lecture continue (le mode auto enchaîne).
    TapeStop(u64),
}

/// Durée du tampon. Une tranche de stutter y tient (une noire dure au plus
/// 1,5 s à 40 BPM) ; un cassette stop accumule un retard de la moitié de sa
/// durée, qui doit aussi y tenir.
const CAPACITY_SECONDS: u32 = 3;
/// Fondu aux bords de chaque répétition et au relâchement, en ms.
const FADE_MS: u32 = 2;
/// Part de la fin du cassette stop où le son s'éteint (la lecture presque
/// arrêtée ne donne plus qu'un continu).
const TAPE_FADE: f64 = 0.15;

#[derive(Clone, Copy, Debug)]
enum Mode {
    Off,
    Stutter(StutterState),
    /// `stop` : la lecture s'arrête à la fin (touche `s`) ; sinon le son
    /// repart en direct.
    Tape { start: u64, length: u64, stop: bool },
    Stopped,
    /// Retour au direct après un cassette stop programmé : trames restantes
    /// du fondu.
    Return(u32),
}

#[derive(Clone, Copy, Debug)]
struct StutterState {
    preset: u8,
    /// Échantillon absolu du départ (sur la grille).
    at: u64,
    /// Trames de la tranche enregistrée.
    slice: usize,
    /// Longueur de la répétition en cours, position dedans, répétitions
    /// faites depuis le dernier raccourcissement.
    len: usize,
    pos: usize,
    count: u16,
    /// Répétitions faites en tout ; vitesse de lecture, sens et trames
    /// jouées (gate) de la répétition en cours.
    n: u16,
    rate: f32,
    rev: bool,
    gated: usize,
    /// Relâché : trames restantes du fondu vers le son en direct.
    release: Option<u32>,
}

impl StutterState {
    /// Hauteur, sens et gate de la répétition qui commence, d'après le preset.
    fn begin_repeat(&mut self) {
        let Some(p) = STUTTERS.get(self.preset as usize) else { return };
        let n = self.n as usize;
        let step = if p.pitch.is_empty() { 0 } else { p.pitch[n % p.pitch.len()] as i32 };
        let limit = p.ramp_limit as i32;
        let ramp = (p.ramp as i32).saturating_mul(n as i32).clamp(-limit, limit);
        self.rate = libm::exp2f((step + ramp) as f32 / 12.0);
        self.rev = !p.reverse.is_empty() && p.reverse[n % p.reverse.len()];
        self.gated = (self.len * p.gate.min(100) as usize / 100).max(1);
    }
}

pub(crate) struct MasterFx {
    /// [`LANES`] bus de `capacity` trames stéréo, à la suite.
    buffer: Vec<f32>,
    capacity: usize,
    fade: usize,
    mode: Mode,
}

impl MasterFx {
    pub(crate) fn new(sample_rate: u32) -> Self {
        let capacity = (sample_rate * CAPACITY_SECONDS) as usize;
        Self { buffer: vec![0.0; LANES * 2 * capacity], capacity, fade: (sample_rate * FADE_MS / 1000) as usize, mode: Mode::Off }
    }

    pub(crate) fn effect(&self) -> Effect {
        match self.mode {
            Mode::Off | Mode::Return(_) => Effect::None,
            Mode::Stutter(s) if s.release.is_some() => Effect::None,
            Mode::Stutter(s) => Effect::Stutter(s.preset),
            Mode::Tape { .. } => Effect::TapeStop,
            Mode::Stopped => Effect::Stopped,
        }
    }

    /// Plus d'effet, son en direct (lancement, arrêt, panique).
    pub(crate) fn reset(&mut self) {
        self.mode = Mode::Off;
    }

    /// Stutter n° `preset`, de `slice` trames, à partir de l'échantillon
    /// `at`. Remplace un stutter en cours ; ignoré pendant un cassette stop.
    pub(crate) fn stutter(&mut self, preset: u8, at: u64, slice: u64) {
        if matches!(self.mode, Mode::Tape { .. } | Mode::Stopped) {
            return;
        }
        let slice = (slice as usize).clamp(1, self.capacity);
        let mut s = StutterState { preset, at, slice, len: slice, pos: 0, count: 0, n: 0, rate: 1.0, rev: false, gated: slice, release: None };
        s.begin_repeat();
        self.mode = Mode::Stutter(s);
    }

    /// Relâche le stutter : fondu court vers le son en direct.
    pub(crate) fn release(&mut self, now: u64) {
        if let Mode::Stutter(s) = &mut self.mode {
            if now < s.at + s.slice as u64 {
                // Pas encore en boucle : le direct passe déjà.
                self.mode = Mode::Off;
            } else if s.release.is_none() {
                s.release = Some(self.fade as u32);
            }
        }
    }

    /// Cassette stop de `length` trames à partir de `now`, puis arrêt
    /// (`stop`) ou retour au direct.
    pub(crate) fn tape_stop(&mut self, now: u64, length: u64, stop: bool) {
        if matches!(self.mode, Mode::Tape { .. } | Mode::Stopped) {
            return;
        }
        // Le retard accumulé (la moitié de la durée) doit tenir dans le tampon.
        let length = length.clamp(1, 2 * (self.capacity as u64 - 1));
        self.mode = Mode::Tape { start: now, length, stop };
    }

    /// Applique l'effet aux trames `from..to` des bus de `lanes`, un bloc
    /// qui commence à l'échantillon `now`. Vrai quand un cassette stop qui
    /// arrête la lecture vient de finir.
    pub(crate) fn process(&mut self, lanes: &mut Lanes, now: u64, from: usize, to: usize) -> bool {
        let count = lanes.count().min(LANES);
        let capacity = self.capacity;
        match self.mode {
            Mode::Off => false,
            Mode::Stopped => {
                for lane in 0..count {
                    lanes.get(lane, from, to).fill(0.0);
                }
                false
            }
            Mode::Return(mut left) => {
                for i in from..to {
                    let g = 1.0 - left as f32 / self.fade.max(1) as f32;
                    for lane in 0..count {
                        lanes.get(lane, i, i + 1).iter_mut().for_each(|x| *x *= g);
                    }
                    left = left.saturating_sub(1);
                    if left == 0 {
                        self.mode = Mode::Off;
                        return false;
                    }
                }
                self.mode = Mode::Return(left);
                false
            }
            Mode::Stutter(mut s) => {
                self.mode = Mode::Off;
                let fade = self.fade.min(s.slice / 4).max(1);
                for i in from..to {
                    let t = now + i as u64;
                    if t < s.at {
                        continue;
                    }
                    let k = (t - s.at) as usize;
                    if k < s.slice {
                        // La tranche passe et s'enregistre.
                        for lane in 0..count {
                            let frame = &lanes.get(lane, i, i + 1)[..2];
                            let base = 2 * (lane * capacity + k);
                            self.buffer[base..base + 2].copy_from_slice(frame);
                        }
                        continue;
                    }
                    // Où lire dans la tranche : plus vite ou plus lentement
                    // (elle boucle dans la répétition), à l'endroit ou à
                    // l'envers ; fondus aux bords de la répétition, du gate
                    // et de la lecture.
                    let ramp = |edge: f32| if edge < fade as f32 { edge.max(0.0) / fade as f32 } else { 1.0 };
                    let len = s.len as f32;
                    let q = (s.pos as f32 * s.rate) % len;
                    let q = if s.rev { (len - 1.0 - q).max(0.0) } else { q };
                    let (i0, frac) = (q as usize, q - libm::floorf(q));
                    let i1 = if i0 + 1 < s.len { i0 + 1 } else { 0 };
                    let mut g = if s.pos < s.gated {
                        ramp(s.pos.min(s.gated - 1 - s.pos) as f32) * ramp(q.min(len - 1.0 - q))
                    } else {
                        0.0
                    };
                    // Pendant le relâchement, le direct remonte.
                    let live = match &mut s.release {
                        Some(r) => {
                            *r = r.saturating_sub(1);
                            let x = *r as f32 / self.fade.max(1) as f32;
                            g *= x;
                            1.0 - x
                        }
                        None => 0.0,
                    };
                    for lane in 0..count {
                        let frame = lanes.get(lane, i, i + 1);
                        let (a, b) = (2 * (lane * capacity + i0), 2 * (lane * capacity + i1));
                        let (buf, f) = (&self.buffer, frac);
                        frame[0] = live * frame[0] + g * (buf[a] + f * (buf[b] - buf[a]));
                        frame[1] = live * frame[1] + g * (buf[a + 1] + f * (buf[b + 1] - buf[a + 1]));
                    }
                    s.pos += 1;
                    if s.pos == s.len {
                        s.pos = 0;
                        s.count += 1;
                        s.n = s.n.saturating_add(1);
                        let preset = STUTTERS.get(s.preset as usize);
                        if let Some(p) = preset
                            && p.halve_every > 0
                            && s.count >= p.halve_every
                        {
                            s.count = 0;
                            let min = (s.slice as u64 * p.min_slice / p.slice) as usize;
                            s.len = (s.len / 2).max(min).max(1);
                        }
                        s.begin_repeat();
                    }
                    if s.release == Some(0) {
                        return false;
                    }
                }
                self.mode = Mode::Stutter(s);
                false
            }
            Mode::Tape { start, length, stop } => {
                let l = length as f64;
                for i in from..to {
                    let e = now + i as u64 - start;
                    if e >= length {
                        if !stop {
                            self.mode = Mode::Return(self.fade as u32);
                            return self.process(lanes, now, i, to);
                        }
                        for lane in 0..count {
                            lanes.get(lane, i, to).fill(0.0);
                        }
                        self.mode = Mode::Stopped;
                        return true;
                    }
                    // Vitesse 1 → 0 linéaire : position e − e²/2L.
                    let ef = e as f64;
                    let p = ef - ef * ef / (2.0 * l);
                    let i0 = p as u64;
                    let frac = (p - i0 as f64) as f32;
                    let (r0, r1) = ((i0 % capacity as u64) as usize, ((i0 + 1) % capacity as u64) as usize);
                    let w = (e % capacity as u64) as usize;
                    let g = if ef > (1.0 - TAPE_FADE) * l { ((l - ef) / (TAPE_FADE * l)) as f32 } else { 1.0 };
                    for lane in 0..count {
                        let frame = lanes.get(lane, i, i + 1);
                        let base = 2 * lane * capacity;
                        self.buffer[base + 2 * w] = frame[0];
                        self.buffer[base + 2 * w + 1] = frame[1];
                        let (a, b) = (base + 2 * r0, base + 2 * r1);
                        frame[0] = g * (self.buffer[a] + frac * (self.buffer[b] - self.buffer[a]));
                        frame[1] = g * (self.buffer[a + 1] + frac * (self.buffer[b + 1] - self.buffer[a + 1]));
                    }
                }
                false
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Un bus stéréo dont la trame i vaut i (G) et −i (D), à partir de `t0`.
    fn ramp(t0: u64, frames: usize) -> Vec<f32> {
        (0..frames).flat_map(|i| [(t0 as usize + i) as f32, -((t0 as usize + i) as f32)]).collect()
    }

    fn run(fx: &mut MasterFx, from: u64, frames: usize, block: usize) -> (Vec<f32>, bool) {
        let mut out = Vec::new();
        let mut stopped = false;
        let mut t = from;
        while t < from + frames as u64 {
            let n = block.min((from + frames as u64 - t) as usize);
            let mut data = ramp(t, n);
            let mut lanes = Lanes::new(&mut data, n);
            stopped |= fx.process(&mut lanes, t, 0, n);
            out.extend_from_slice(&data);
            t += n as u64;
        }
        (out, stopped)
    }

    fn preset(name: &str) -> u8 {
        STUTTERS.iter().position(|s| s.name == name).unwrap() as u8
    }

    /// Le preset `name` sur une tranche de 400 trames à 1000 : la voie
    /// gauche de chaque trame.
    fn shaped(name: &str) -> impl Fn(usize) -> f32 {
        let mut fx = MasterFx::new(48_000);
        fx.stutter(preset(name), 1000, 400);
        let (out, _) = run(&mut fx, 0, 3000, 128);
        move |i| out[2 * i]
    }

    #[test]
    fn pitch_reverse_and_gate_shape_each_repeat() {
        // oct : une répétition normale, puis une à l'octave (lue deux fois
        // plus vite, deux fois dans la répétition).
        let oct = shaped("oct");
        assert_eq!(oct(1400 + 100), 1100.0);
        assert_eq!(oct(1800 + 100), 1200.0);
        assert_eq!(oct(1800 + 250), 1100.0);
        // rev : la première répétition à l'envers, la suivante à l'endroit.
        let rev = shaped("rev");
        assert_eq!(rev(1400 + 100), 1299.0);
        assert_eq!(rev(1800 + 100), 1100.0);
        // chop : la première moitié de chaque répétition, puis rien.
        let chop = shaped("chop");
        assert_eq!(chop(1400 + 100), 1100.0);
        assert_eq!(chop(1400 + 300), 0.0);
        // slow : à l'octave du dessous, la première moitié de la tranche.
        let slow = shaped("slow");
        assert_eq!(slow(1400 + 300), 1150.0);
    }

    #[test]
    fn stutter_names_are_single_words_for_the_mini_notation() {
        for (i, s) in STUTTERS.iter().enumerate() {
            assert!(s.name.chars().all(|c| c.is_ascii_alphanumeric()), "{}", s.name);
            assert!(STUTTERS[..i].iter().all(|o| o.name != s.name), "{} en double", s.name);
        }
    }

    #[test]
    fn stutter_passes_the_slice_then_repeats_it_whatever_the_block() {
        for block in [1, 7, 128] {
            let mut fx = MasterFx::new(48_000);
            fx.stutter(1, 1000, 400);
            let (out, _) = run(&mut fx, 0, 3000, block);
            let left = |i: usize| out[2 * i];
            // Avant et pendant la tranche : le direct.
            assert_eq!(left(999), 999.0);
            assert_eq!(left(1399), 1399.0);
            // Puis la tranche rejouée, hors des fondus de 96 trames.
            for rep in 0..4 {
                for k in [100, 200, 300] {
                    assert_eq!(left(1400 + rep * 400 + k), (1000 + k) as f32, "bloc {block}");
                }
            }
            // Fondu au bord : le début d'une répétition part de 0.
            assert_eq!(left(1400), 0.0);
            assert_eq!(out[2 * 1500 + 1], -1100.0);
        }
    }

    #[test]
    fn roll_halves_the_slice_after_its_repeats() {
        let mut fx = MasterFx::new(48_000);
        fx.stutter(4, 0, 800); // roll : 1/8 ×4 puis 1/16
        let (out, _) = run(&mut fx, 0, 800 + 4 * 800 + 3 * 400, 128);
        let left = |i: usize| out[2 * i];
        let halved = 800 + 4 * 800;
        assert_eq!(left(halved - 400), 400.0);
        // Répétitions de 400 trames, toujours le début de la tranche.
        assert_eq!(left(halved + 200), 200.0);
        assert_eq!(left(halved + 400 + 200), 200.0);
    }

    #[test]
    fn release_returns_to_the_live_sound() {
        let mut fx = MasterFx::new(48_000);
        fx.stutter(0, 0, 1000);
        run(&mut fx, 0, 2500, 128);
        fx.release(2500);
        assert_eq!(fx.effect(), Effect::None);
        let (out, _) = run(&mut fx, 2500, 500, 128);
        assert_eq!(out[2 * 200], 2700.0);
        assert!(matches!(fx.mode, Mode::Off));
    }

    #[test]
    fn tape_stop_slows_down_then_stops_and_stays_silent() {
        let mut fx = MasterFx::new(48_000);
        fx.tape_stop(0, 48_000, true);
        let (out, stopped) = run(&mut fx, 0, 60_000, 128);
        assert!(stopped);
        assert_eq!(fx.effect(), Effect::Stopped);
        let left = |i: usize| out[2 * i];
        // Au début, vitesse ≈ 1 ; à mi-course, position e − e²/2L = 18 000.
        assert!((left(100) - 100.0).abs() < 1.0);
        assert!((left(24_000) - 18_000.0).abs() < 1.0);
        // Le son s'éteint avant la fin, puis plus rien.
        assert!(left(47_990).abs() < 100.0);
        assert!(out[2 * 48_000..].iter().all(|v| *v == 0.0));
        fx.reset();
        let (out, _) = run(&mut fx, 60_000, 10, 128);
        assert_eq!(out[0], 60_000.0);
    }

    #[test]
    fn programmed_tape_stop_comes_back_live() {
        let mut fx = MasterFx::new(48_000);
        fx.tape_stop(0, 48_000, false);
        let (out, stopped) = run(&mut fx, 0, 60_000, 128);
        assert!(!stopped);
        assert_eq!(fx.effect(), Effect::None);
        // Fondu de 96 trames depuis le silence, puis le direct.
        assert_eq!(out[2 * 48_000], 0.0);
        assert_eq!(out[2 * 48_200], 48_200.0);
        assert!(matches!(fx.mode, Mode::Off));
    }
}
