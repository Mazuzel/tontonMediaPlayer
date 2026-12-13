//! Voix de synthèse, calquées sur les synthés de superdough (le moteur son de
//! strudel.cc) : mêmes formes d'onde, mêmes enveloppes, mêmes niveaux.
//!
//! Les enveloppes de superdough sont des automations Web Audio
//! (`setValueAtTime`, `linearRampToValueAtTime`,
//! `exponentialRampToValueAtTime`) : [`Automation`] en reproduit la
//! sémantique, et [`Automation::adsr`] la construction de `getParamADSR`.

use crate::filter::{FilterChain, Filters};
use crate::fx::{Fx, Pan, ShapingState};
use crate::orbit::OrbitInput;
use crate::sample::SampleBank;

/// Voix de synthé simultanées ; au-delà, la plus ancienne est volée.
pub const SYNTH_VOICES: usize = 32;
/// Les synthés de superdough sont baissés de ce facteur (« turn down »).
const SYNTH_LEVEL: f32 = 0.3;
/// Marge après le relâchement avant d'arrêter la voix, comme superdough.
const STOP_MARGIN_SECONDS: f64 = 0.01;

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Wave {
    Sine,
    Triangle,
    Square,
    Sawtooth,
    /// Un cycle d'onde précalculé (partiels), indice dans la banque.
    Table(usize),
}

/// Forme d'une rampe d'automation.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Curve {
    Linear,
    Exponential,
}

/// Temps en échantillons, en `f32` pour que les notes restent petites :
/// exact jusqu'à 2²⁴ échantillons (près de 6 minutes à 48 kHz).
#[derive(Clone, Copy, Debug, PartialEq)]
enum Event {
    /// `setValueAtTime`
    Set(f32, f32),
    /// Rampe qui arrive à la valeur à l'instant donné.
    Ramp(f32, f32, Curve),
}

impl Event {
    fn time(&self) -> f64 {
        match *self {
            Event::Set(t, _) | Event::Ramp(t, _, _) => t as f64,
        }
    }

    fn value(&self) -> f32 {
        match *self {
            Event::Set(_, v) | Event::Ramp(_, v, _) => v,
        }
    }
}

/// Un paramètre automatisé, en échantillons depuis le début de la note.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Automation {
    events: [Event; 6],
    len: u8,
}

impl Automation {
    pub fn constant(value: f32) -> Self {
        let mut a = Self { events: [Event::Set(0.0, value); 6], len: 0 };
        a.push(Event::Set(0.0, value));
        a
    }

    /// Ajoute une rampe qui arrive à `value` à l'instant `t` (échantillons).
    pub fn ramp(&mut self, t: f64, value: f32, curve: Curve) {
        self.push(Event::Ramp(t as f32, value, curve));
    }

    fn push(&mut self, e: Event) {
        if (self.len as usize) < self.events.len() {
            self.events[self.len as usize] = e;
            self.len += 1;
        }
    }

    /// `getParamADSR` de superdough : attaque de `min` vers `max`, déclin
    /// vers le sustain, maintien jusqu'à `hold`, relâchement vers `min`.
    /// Durées en échantillons, `sustain` de 0 à 1.
    #[allow(clippy::too_many_arguments)]
    pub fn adsr(attack: f64, decay: f64, sustain: f32, release: f64, min: f32, max: f32, hold: f64, curve: Curve) -> Self {
        let (min, max) = match curve {
            Curve::Exponential => (if min == 0.0 { 0.001 } else { min }, if max == 0.0 { 0.001 } else { max }),
            Curve::Linear => (min, max),
        };
        let range = max - min;
        let sustain_val = min + sustain * range;
        let slope = |y1: f32, y2: f32, dx: f64| if dx == 0.0 { 0.0 } else { (y2 - y1) as f64 / dx };
        // Valeur de l'enveloppe à l'instant t, droite même en exponentiel
        // (comme `envValAtTime`).
        let at = |t: f64| {
            let v = if attack > t {
                t * slope(min, max, attack) + min as f64
            } else {
                (t - attack) * slope(max, sustain_val, decay) + max as f64
            } as f32;
            if curve == Curve::Exponential && v == 0.0 { 0.001 } else { v }
        };
        let mut a = Self { events: [Event::Set(0.0, min); 6], len: 0 };
        let ramp = |t: f64, v: f32| Event::Ramp(t as f32, v, curve);
        a.push(Event::Set(0.0, min));
        if attack > hold {
            a.push(ramp(hold, at(hold)));
        } else if attack + decay > hold {
            a.push(ramp(attack, at(attack)));
            a.push(ramp(hold, at(hold)));
        } else {
            a.push(ramp(attack, at(attack)));
            a.push(ramp(attack + decay, at(attack + decay)));
            a.push(Event::Set(hold as f32, sustain_val));
        }
        a.push(ramp(hold + release, min));
        a
    }

    /// Valeur à l'instant `t` (échantillons), selon les règles de Web Audio.
    pub fn value(&self, t: f64) -> f32 {
        let events = &self.events[..self.len as usize];
        // Dernier événement passé.
        let Some(i) = events.iter().rposition(|e| e.time() <= t) else {
            return events.first().map_or(0.0, Event::value);
        };
        let (t0, v0) = (events[i].time(), events[i].value());
        match events.get(i + 1) {
            Some(&Event::Ramp(t1, v1, curve)) if t1 as f64 > t0 => {
                let t1 = t1 as f64;
                let k = (t - t0) / (t1 - t0);
                match curve {
                    Curve::Linear => v0 + (v1 - v0) * k as f32,
                    // Web Audio garde V0 si les signes diffèrent ou si V0 est nul.
                    Curve::Exponential if v0 == 0.0 || (v0 < 0.0) != (v1 < 0.0) => v0,
                    Curve::Exponential => v0 * libm::powf(v1 / v0, k as f32),
                }
            }
            _ => v0,
        }
    }
}

/// `getADSRValues` de superdough : complète une enveloppe partielle de
/// façon intuitive (`.decay(.2)` seul donne une enveloppe sans sustain…).
pub fn adsr_values(params: [Option<f32>; 4], defaults: [f32; 4]) -> [f32; 4] {
    const ENV_MIN: f32 = 0.001;
    const RELEASE_MIN: f32 = 0.01;
    let [a, d, s, r] = params;
    if params.iter().all(Option::is_none) {
        return defaults;
    }
    let sustain = s.unwrap_or(if (a.is_some() && d.is_none()) || (a.is_none() && d.is_none()) { 1.0 } else { ENV_MIN });
    [a.unwrap_or(0.0).max(ENV_MIN), d.unwrap_or(0.0).max(ENV_MIN), sustain.min(1.0), r.unwrap_or(0.0).max(RELEASE_MIN)]
}

/// Note de synthé à jouer.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Note {
    /// Échantillon absolu du départ.
    pub at: u64,
    /// Durée tenue, en échantillons (le relâchement vient après).
    pub duration: u64,
    pub freq: f32,
    pub wave: Wave,
    /// Gain final (gain × velocity × postgain).
    pub gain: f32,
    /// 0 (gauche) … 1 (droite), loi de Web Audio ([`Pan`]) ; `None` : la
    /// source mono sort telle quelle sur les deux canaux.
    pub pan: Option<f32>,
    /// Attaque, déclin, sustain (0…1), relâchement, en secondes.
    pub adsr: [f32; 4],
    pub filters: Filters,
    pub fm: Fm,
    pub fx: Fx,
    /// Enveloppe de hauteur en cents (`penv`, `pattack`…), ajoutée au
    /// `detune` de l'oscillateur.
    pub pitch: Option<Automation>,
    /// Vibrato : (fréquence en Hz `vib`, profondeur en cents `vibmod` × 100).
    pub vibrato: Option<(f32, f32)>,
    /// Instrument, pour les mutes ([`crate::Input::Mute`]) ; 0 : aucun.
    pub tag: u8,
}

impl Note {
    pub fn new(at: u64, duration: u64, freq: f32, wave: Wave) -> Self {
        Self {
            at,
            duration,
            freq,
            wave,
            gain: 0.8,
            pan: None,
            adsr: [0.001, 0.05, 0.6, 0.01],
            filters: [None; 3],
            fm: Fm::default(),
            fx: Fx::default(),
            pitch: None,
            vibrato: None,
            tag: 0,
        }
    }
}

/// Opérateurs FM par note (superdough en permet 8).
pub const FM_OPERATORS: usize = 4;
const FM_LINKS: usize = 8;

/// Un modulateur FM (`fmh`, `fmwave`, `fmattack`…).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Operator {
    /// Rapport de fréquence au porteur (`fmh`).
    pub ratio: f32,
    pub wave: Wave,
    /// Enveloppe de 0 à 1, si elle est définie.
    pub env: Option<Automation>,
}

/// La FM d'une note, comme `applyFM` de superdough : chaque lien ajoute
/// `sortie × quantité × fréquence du modulateur` (en Hz) à la fréquence de
/// sa cible. Opérateur 0 : le porteur ; 1 à [`FM_OPERATORS`] : modulateurs.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Fm {
    pub operators: [Operator; FM_OPERATORS],
    /// (source 1…, cible 0…, quantité `fmi`).
    links: [(u8, u8, f32); FM_LINKS],
    len: u8,
}

impl Default for Fm {
    fn default() -> Self {
        let op = Operator { ratio: 1.0, wave: Wave::Sine, env: None };
        Self { operators: [op; FM_OPERATORS], links: [(0, 0, 0.0); FM_LINKS], len: 0 }
    }
}

impl Fm {
    /// Ajoute un lien ; faux si les opérateurs sont hors limites ou la
    /// table pleine.
    pub fn link(&mut self, source: usize, target: usize, amount: f32) -> bool {
        if !(1..=FM_OPERATORS).contains(&source) || target > FM_OPERATORS || self.len as usize == FM_LINKS {
            return false;
        }
        self.links[self.len as usize] = (source as u8, target as u8, amount);
        self.len += 1;
        true
    }

    pub fn is_empty(&self) -> bool {
        self.len == 0
    }

    fn links(&self) -> &[(u8, u8, f32)] {
        &self.links[..self.len as usize]
    }
}

/// Partie fractionnaire (sans `std`).
fn fract(x: f64) -> f64 {
    x - libm::floor(x)
}

/// Correction polyBLEP d'une discontinuité de +2 vers 0 à la phase 0.
fn poly_blep(t: f64, dt: f64) -> f64 {
    if t < dt {
        let t = t / dt;
        t + t - t * t - 1.0
    } else if t > 1.0 - dt {
        let t = (t - 1.0) / dt;
        t * t + t + t + 1.0
    } else {
        0.0
    }
}

/// Valeur d'une forme d'onde à la phase `p` (0…1), pour un pas de phase
/// `dt` (anti-repliement polyBLEP).
fn wave_value(wave: Wave, p: f64, dt: f64, bank: &SampleBank) -> f64 {
    let dt = dt.abs().min(0.5);
    match wave {
        Wave::Sine => libm::sin(core::f64::consts::TAU * p),
        Wave::Triangle => {
            // 0 → 1 → 0 → -1 → 0
            let q = fract(p + 0.25);
            1.0 - 4.0 * (q - 0.5).abs()
        }
        Wave::Sawtooth => {
            // Dent de scie qui passe par 0 en montant à la phase 0.
            let q = fract(p + 0.5);
            2.0 * q - 1.0 - poly_blep(q, dt)
        }
        Wave::Square => {
            let up = if p < 0.5 { 1.0 } else { -1.0 };
            up + poly_blep(p, dt) - poly_blep(fract(p + 0.5), dt)
        }
        Wave::Table(i) => match bank.get(i) {
            Some(table) if table.frames() > 0 => {
                // Interpolation linéaire dans le cycle précalculé.
                let n = table.frames();
                let x = p * n as f64;
                let i0 = x as usize % n;
                let (a, _) = table.frame(i0);
                let (b, _) = table.frame((i0 + 1) % n);
                a as f64 + (b - a) as f64 * fract(x)
            }
            _ => 0.0,
        },
    }
}

#[derive(Clone, Copy, Debug)]
pub(crate) struct SynthVoice {
    active: bool,
    note: Note,
    env: Automation,
    /// Échantillons écoulés depuis le départ.
    elapsed: u64,
    stop: u64,
    /// Phase de 0 à 1. Toutes les formes partent de 0 en montant, comme les
    /// oscillateurs Web Audio.
    phase: f64,
    filters: FilterChain,
    /// Phases et dernières sorties des modulateurs (indice 0 inutilisé).
    fm_phase: [f64; FM_OPERATORS + 1],
    fm_out: [f64; FM_OPERATORS + 1],
    shaping: ShapingState,
    age: u64,
}

impl Default for SynthVoice {
    fn default() -> Self {
        Self {
            active: false,
            note: Note::new(0, 0, 0.0, Wave::Sine),
            env: Automation::constant(0.0),
            elapsed: 0,
            stop: 0,
            phase: 0.0,
            filters: FilterChain::default(),
            fm_phase: [0.0; FM_OPERATORS + 1],
            fm_out: [0.0; FM_OPERATORS + 1],
            shaping: ShapingState::default(),
            age: 0,
        }
    }
}

impl SynthVoice {
    pub(crate) fn is_active(&self) -> bool {
        self.active
    }

    pub(crate) fn age(&self) -> u64 {
        self.age
    }

    pub(crate) fn stop(&mut self) {
        self.active = false;
    }

    pub(crate) fn trigger(&mut self, note: &Note, sample_rate: u32, age: u64) {
        let sr = sample_rate as f64;
        let [a, d, s, r] = note.adsr;
        let hold = note.duration as f64;
        *self = Self {
            active: true,
            note: *note,
            env: Automation::adsr(a as f64 * sr, d as f64 * sr, s, r as f64 * sr, 0.0, 1.0, hold, Curve::Linear),
            elapsed: 0,
            stop: libm::ceil(hold + (r as f64 + STOP_MARGIN_SECONDS) * sr) as u64,
            phase: 0.0,
            filters: FilterChain::new(&note.filters),
            fm_phase: [0.0; FM_OPERATORS + 1],
            fm_out: [0.0; FM_OPERATORS + 1],
            shaping: ShapingState::new(&note.fx.shaping),
            age,
        };
    }

    /// Fait avancer les modulateurs d'un échantillon et rend la fréquence
    /// du porteur. Les modulateurs sont calculés du dernier au premier : un
    /// lien vers un opérateur de numéro plus petit (fm2 → fm1 → porteur)
    /// prend la sortie de cet échantillon, les autres celle du précédent.
    fn fm(&mut self, bank: &SampleBank, base: f64, t: f64, isr: f64) -> f64 {
        let fm = self.note.fm;
        let input = |target: usize, out: &[f64; FM_OPERATORS + 1]| -> f64 {
            fm.links()
                .iter()
                .filter(|l| l.1 as usize == target)
                .map(|&(src, _, amount)| out[src as usize] * amount as f64 * base * fm.operators[src as usize - 1].ratio as f64)
                .sum()
        };
        for i in (1..=FM_OPERATORS).rev() {
            if !fm.links().iter().any(|l| l.0 as usize == i) {
                continue;
            }
            let op = &fm.operators[i - 1];
            let freq = base * op.ratio as f64 + input(i, &self.fm_out);
            let dt = freq * isr;
            let env = op.env.map_or(1.0, |e| e.value(t) as f64);
            self.fm_out[i] = wave_value(op.wave, self.fm_phase[i], dt, bank) * env;
            self.fm_phase[i] = fract(self.fm_phase[i] + dt);
        }
        base + input(0, &self.fm_out)
    }

    /// Ajoute la voix dans `out` (stéréo entrelacé).
    /// Verse les trames `from..to` du bloc dans son orbit.
    pub(crate) fn render(&mut self, bank: &SampleBank, sample_rate: u32, orbits: &mut [OrbitInput], from: usize, to: usize) {
        if !self.active {
            return;
        }
        let isr = 1.0 / sample_rate as f64;
        let base = self.note.freq as f64;
        let pan = Pan::new(self.note.pan, false);
        let gain = SYNTH_LEVEL * self.note.gain;
        let fx = self.note.fx;
        let shaped = !fx.shaping.is_empty();
        let input = &mut orbits[fx.sends.orbit as usize];
        for i in from..to {
            if self.elapsed >= self.stop {
                self.active = false;
                return;
            }
            let t = self.elapsed as f64;
            let mut freq = if self.note.fm.is_empty() { base } else { self.fm(bank, base, t, isr) };
            // `detune` en cents : enveloppe de hauteur et vibrato.
            let mut cents = self.note.pitch.map_or(0.0, |p| p.value(t) as f64);
            if let Some((rate, depth)) = self.note.vibrato {
                cents += depth as f64 * libm::sin(core::f64::consts::TAU * rate as f64 * t * isr);
            }
            if cents != 0.0 {
                freq *= libm::exp2(cents / 1200.0);
            }
            let dt = freq * isr;
            let osc = wave_value(self.note.wave, self.phase, dt, bank);
            self.phase = fract(self.phase + dt);
            // Ordre de superdough : enveloppe, puis gain et filtres.
            let mut v = osc as f32 * self.env.value(t) * gain;
            if !self.filters.is_empty() {
                v = self.filters.run_mono(t, sample_rate, v);
            }
            if shaped {
                v = self.shaping.run(&fx.shaping, self.elapsed, [v, v])[0];
            }
            let (l, r) = pan.run(v, v);
            input.add(i, &fx.sends, l * fx.post, r * fx.post);
            self.elapsed += 1;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use alloc::vec::Vec;

    #[test]
    fn adsr_follows_web_audio_ramps() {
        // a = 10, d = 10, s = 0.5, r = 20, tenue 50.
        let e = Automation::adsr(10.0, 10.0, 0.5, 20.0, 0.0, 1.0, 50.0, Curve::Linear);
        let v = |t: f64| e.value(t);
        assert_eq!((v(0.0), v(5.0), v(10.0), v(15.0), v(20.0), v(49.0)), (0.0, 0.5, 1.0, 0.75, 0.5, 0.5));
        assert_eq!((v(50.0), v(60.0), v(70.0), v(1000.0)), (0.5, 0.25, 0.0, 0.0));
        // Note plus courte que l'attaque : la rampe s'arrête à mi-chemin et
        // le relâchement repart de là.
        let e = Automation::adsr(10.0, 10.0, 0.5, 20.0, 0.0, 1.0, 4.0, Curve::Linear);
        assert!((e.value(4.0) - 0.4).abs() < 1e-6 && (e.value(14.0) - 0.2).abs() < 1e-6);
        // Pendant le déclin.
        let e = Automation::adsr(10.0, 10.0, 0.5, 20.0, 0.0, 1.0, 15.0, Curve::Linear);
        assert!((e.value(15.0) - 0.75).abs() < 1e-6 && (e.value(25.0) - 0.375).abs() < 1e-6);
    }

    #[test]
    fn exponential_ramps_double_each_step() {
        let e = Automation::adsr(4.0, 0.0, 1.0, 4.0, 100.0, 1600.0, 10.0, Curve::Exponential);
        for (t, v) in [(0.0, 100.0), (1.0, 200.0), (2.0, 400.0), (4.0, 1600.0), (10.0, 1600.0), (12.0, 400.0)] {
            assert!((e.value(t) - v).abs() < 0.01, "{t} : {}", e.value(t));
        }
    }

    #[test]
    fn adsr_values_fill_in_like_superdough() {
        let d = [0.001, 0.05, 0.6, 0.01];
        assert_eq!(adsr_values([None; 4], d), d);
        assert_eq!(adsr_values([None, Some(0.2), None, None], d), [0.001, 0.2, 0.001, 0.01]);
        assert_eq!(adsr_values([Some(0.1), None, None, None], d), [0.1, 0.001, 1.0, 0.01]);
        assert_eq!(adsr_values([None, None, Some(2.0), Some(0.0)], d), [0.001, 0.001, 1.0, 0.01]);
    }

    /// Rend une voix seule ; rend (gauche, droite).
    fn render_lr(note: Note, frames: usize) -> (Vec<f32>, Vec<f32>) {
        let bank = SampleBank::default();
        let mut v = SynthVoice::default();
        v.trigger(&note, 48_000, 1);
        let mut orbits = alloc::vec![OrbitInput::default(); crate::fx::ORBITS];
        let (mut l, mut r) = (Vec::new(), Vec::new());
        for start in (0..frames).step_by(crate::orbit::CHUNK) {
            let n = crate::orbit::CHUNK.min(frames - start);
            v.render(&bank, 48_000, &mut orbits, 0, n);
            l.extend(orbits[0].dry[0][..n].iter().map(|f| f[0]));
            r.extend(orbits[0].dry[0][..n].iter().map(|f| f[1]));
            orbits[0] = OrbitInput::default();
        }
        (l, r)
    }

    fn render(note: Note, frames: usize) -> Vec<f32> {
        render_lr(note, frames).0
    }

    #[test]
    fn waves_start_at_zero_rising_with_unit_peak() {
        // Sustain plein, 1000 Hz : 48 échantillons par période.
        for wave in [Wave::Sine, Wave::Triangle, Wave::Square, Wave::Sawtooth] {
            let note = Note { gain: 1.0 / SYNTH_LEVEL, adsr: [0.0, 0.0, 1.0, 0.01], ..Note::new(0, 4800, 1000.0, wave) };
            let l = render(note, 4800);
            let period = &l[480..528];
            let peak = period.iter().fold(0.0f32, |m, v| m.max(v.abs()));
            assert!((0.95..1.1).contains(&peak), "{wave:?} : crête {peak}");
            // Premier quart de période positif.
            assert!(period[2..10].iter().all(|v| *v > 0.0), "{wave:?} : {:?}", &period[..12]);
            let mean = period.iter().sum::<f32>() / 48.0;
            assert!(mean.abs() < 0.02, "{wave:?} : moyenne {mean}");
        }
    }

    #[test]
    fn fm_shifts_energy_into_sidebands() {
        // Porteur 1000 Hz, modulateur 100 Hz (fmh 0.1), quantité 2 :
        // déviation 200 Hz, indice 2. Raies de Bessel : J0(2) ≈ 0.224 à
        // 1000 Hz, J1(2) ≈ 0.577 à 1100 Hz.
        let level = |note: Note, f: f64| {
            let l = render(note, 48_000);
            let (mut c, mut s) = (0.0, 0.0);
            for (i, v) in l[24_000..].iter().enumerate() {
                let a = core::f64::consts::TAU * f * (24_000 + i) as f64 / 48_000.0;
                c += *v as f64 * libm::cos(a);
                s += *v as f64 * libm::sin(a);
            }
            2.0 * libm::sqrt(c * c + s * s) / 24_000.0
        };
        let plain = Note { gain: 1.0 / SYNTH_LEVEL, adsr: [0.0, 0.0, 1.0, 0.01], ..Note::new(0, 48_000, 1000.0, Wave::Sine) };
        let mut fm = plain;
        fm.fm.operators[0].ratio = 0.1;
        assert!(fm.fm.link(1, 0, 2.0));
        assert!((level(plain, 1000.0) - 1.0).abs() < 0.01);
        assert!(level(plain, 1100.0) < 0.01);
        assert!((level(fm, 1000.0) - 0.224).abs() < 0.01, "{}", level(fm, 1000.0));
        assert!((level(fm, 1100.0) - 0.577).abs() < 0.01, "{}", level(fm, 1100.0));
        assert!(!fm.fm.link(5, 0, 1.0) && !fm.fm.link(0, 1, 1.0));
    }

    #[test]
    fn pitch_envelope_and_vibrato_bend_the_frequency() {
        // Compte les passages par zéro en montant sur une fenêtre.
        let crossings = |l: &[f32]| l.windows(2).filter(|w| w[0] <= 0.0 && w[1] > 0.0).count();
        let base = Note { adsr: [0.0, 0.0, 1.0, 0.01], ..Note::new(0, 48_000, 100.0, Wave::Sine) };
        // +12 demi-tons tenus : 200 Hz.
        let octave = Note { pitch: Some(Automation::constant(1200.0)), ..base };
        assert_eq!(crossings(&render(octave, 48_000)[..48_000]), 200);
        // Vibrato : la fréquence moyenne reste 100 Hz.
        let vib = Note { vibrato: Some((5.0, 100.0)), ..base };
        let n = crossings(&render(vib, 48_000));
        assert!((99..=101).contains(&n), "{n}");
    }

    #[test]
    fn level_pan_and_end() {
        // Défauts de superdough : gain 0.8, ×0.3, sustain 0.6, relâchement 10 ms.
        let note = Note::new(0, 4800, 1000.0, Wave::Square);
        let l = render(note, 6000);
        let peak = l[2000..4000].iter().fold(0.0f32, |m, v| m.max(v.abs()));
        assert!((peak - 0.8 * 0.3 * 0.6).abs() < 0.02, "{peak}");
        // Fin : tenue + relâchement + 10 ms.
        assert!(l[4800 + 480 + 480..].iter().all(|v| *v == 0.0));
        // Panoramique : puissance constante.
        let (_, r) = render_lr(Note { pan: Some(0.0), ..note }, 1000);
        assert!(r.iter().all(|r| r.abs() < 1e-6));
    }
}
