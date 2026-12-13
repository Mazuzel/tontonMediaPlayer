//! Filtres biquad de superdough (`lpf`, `hpf`, `bpf`), avec les formules du
//! `BiquadFilterNode` de Web Audio : pour le passe-bas et le passe-haut, la
//! résonance est en dB. Plus [`filter_mono`] : égalisation fixe d'un son
//! entier (stems), avec les extras de tlm (coupe-bande, cloche, plateaux).

use crate::synth::Automation;

/// Recalcul des coefficients quand la fréquence bouge : tous les 16
/// échantillons (un tiers de milliseconde), inaudible.
const COEFF_PERIOD: u32 = 16;
/// Filtres par voix : passe-bas, passe-haut, passe-bande, chacun en 12 ou
/// 24 dB/octave.
pub const MAX_FILTERS: usize = 3;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum FilterKind {
    Lowpass,
    Highpass,
    Bandpass,
}

/// Un filtre d'une voix.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Filter {
    pub kind: FilterKind,
    /// Fréquence de coupure en Hz, automatisée depuis le début de la note.
    pub frequency: Automation,
    /// Résonance : dB pour passe-bas et passe-haut, Q linéaire pour le
    /// passe-bande (comme Web Audio).
    pub q: f32,
    /// Deux biquads en série (`ftype('24db')`).
    pub steep: bool,
}

/// Les filtres d'une voix, dans l'ordre de superdough.
pub type Filters = [Option<Filter>; MAX_FILTERS];

#[derive(Clone, Copy, Debug, Default)]
struct Coeffs {
    b0: f32,
    b1: f32,
    b2: f32,
    a1: f32,
    a2: f32,
}

impl Coeffs {
    /// `q` : résonance linéaire (passe-bas et passe-haut : déjà convertie
    /// depuis les dB).
    fn new(kind: FilterKind, frequency: f32, q: f32, sample_rate: u32) -> Self {
        let nyquist = sample_rate as f32 / 2.0;
        let f = frequency.clamp(0.0, nyquist) / sample_rate as f32;
        let w0 = core::f32::consts::TAU * f;
        let (sin, cos) = (libm::sinf(w0), libm::cosf(w0));
        let (b0, b1, b2, a0, a1, a2) = match kind {
            FilterKind::Lowpass | FilterKind::Highpass => {
                let alpha = sin / (2.0 * q);
                let (b0, b1) = if kind == FilterKind::Lowpass { ((1.0 - cos) / 2.0, 1.0 - cos) } else { ((1.0 + cos) / 2.0, -(1.0 + cos)) };
                (b0, b1, b0, 1.0 + alpha, -2.0 * cos, 1.0 - alpha)
            }
            FilterKind::Bandpass => {
                let alpha = sin / (2.0 * q.max(1e-4));
                (alpha, 0.0, -alpha, 1.0 + alpha, -2.0 * cos, 1.0 - alpha)
            }
        };
        Self { b0: b0 / a0, b1: b1 / a0, b2: b2 / a0, a1: a1 / a0, a2: a2 / a0 }
    }
}

/// État d'un biquad pour un canal.
#[derive(Clone, Copy, Debug, Default)]
struct Biquad {
    x1: f32,
    x2: f32,
    y1: f32,
    y2: f32,
}

impl Biquad {
    #[inline]
    fn run(&mut self, c: &Coeffs, x: f32) -> f32 {
        let y = c.b0 * x + c.b1 * self.x1 + c.b2 * self.x2 - c.a1 * self.y1 - c.a2 * self.y2;
        self.x2 = self.x1;
        self.x1 = x;
        self.y2 = self.y1;
        self.y1 = y;
        y
    }
}

/// Un filtre en marche, stéréo.
#[derive(Clone, Copy, Debug)]
struct Running {
    filter: Filter,
    /// Résonance linéaire, calculée une fois.
    q: f32,
    coeffs: Coeffs,
    /// [étage][canal]
    state: [[Biquad; 2]; 2],
}

/// Les filtres d'une voix pendant qu'elle joue.
#[derive(Clone, Copy, Debug, Default)]
pub(crate) struct FilterChain {
    running: [Option<Running>; MAX_FILTERS],
    /// Échantillons avant le prochain recalcul des coefficients.
    countdown: u32,
}

impl FilterChain {
    pub(crate) fn new(filters: &Filters) -> Self {
        let mut chain = Self::default();
        for (slot, f) in chain.running.iter_mut().zip(filters) {
            *slot = f.map(|filter| {
                let q = match filter.kind {
                    FilterKind::Bandpass => filter.q,
                    _ => libm::powf(10.0, filter.q / 20.0),
                };
                Running { filter, q, coeffs: Coeffs::default(), state: Default::default() }
            });
        }
        chain
    }

    pub(crate) fn is_empty(&self) -> bool {
        self.running.iter().all(Option::is_none)
    }

    /// Filtre une trame stéréo à l'instant `t` (échantillons depuis le
    /// début de la note).
    #[inline]
    pub(crate) fn run(&mut self, t: f64, sample_rate: u32, mut l: f32, mut r: f32) -> (f32, f32) {
        let update = self.countdown == 0;
        self.countdown = if update { COEFF_PERIOD - 1 } else { self.countdown - 1 };
        for f in self.running.iter_mut().flatten() {
            if update {
                f.coeffs = Coeffs::new(f.filter.kind, f.filter.frequency.value(t), f.q, sample_rate);
            }
            let stages = if f.filter.steep { 2 } else { 1 };
            for stage in &mut f.state[..stages] {
                l = stage[0].run(&f.coeffs, l);
                r = stage[1].run(&f.coeffs, r);
            }
        }
        (l, r)
    }
}

impl FilterChain {
    /// Comme [`FilterChain::run`], pour une source mono (synthés).
    #[inline]
    pub(crate) fn run_mono(&mut self, t: f64, sample_rate: u32, mut x: f32) -> f32 {
        let update = self.countdown == 0;
        self.countdown = if update { COEFF_PERIOD - 1 } else { self.countdown - 1 };
        for f in self.running.iter_mut().flatten() {
            if update {
                f.coeffs = Coeffs::new(f.filter.kind, f.filter.frequency.value(t), f.q, sample_rate);
            }
            let stages = if f.filter.steep { 2 } else { 1 };
            for stage in &mut f.state[..stages] {
                x = stage[0].run(&f.coeffs, x);
            }
        }
        x
    }
}

// ── Correction fixe d'un son entier (stems) ─────────────────────────────────

/// Un filtre d'égalisation fixe, appliqué à un son entier hors du temps réel
/// (les stems, au mixage). Les trois premiers sont ceux de Strudel (`lpf`,
/// `hpf`, `bpf`), les autres des extras de tlm. Formules du
/// `BiquadFilterNode` de Web Audio (« Audio EQ Cookbook »).
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Band {
    /// Résonance en dB (`lpq`), comme Web Audio.
    Lowpass { frequency: f32, resonance: f32 },
    Highpass { frequency: f32, resonance: f32 },
    /// Q linéaire (`bpq`).
    Bandpass { frequency: f32, q: f32 },
    /// Coupe-bande : Q linéaire, plus il est grand, plus le trou est étroit.
    Notch { frequency: f32, q: f32 },
    /// Cloche : gain en dB autour de `frequency`, largeur par Q.
    Peak { frequency: f32, gain: f32, q: f32 },
    /// Plateau sous `frequency`, gain en dB (pente de Web Audio, S = 1).
    LowShelf { frequency: f32, gain: f32 },
    /// Plateau au-dessus de `frequency`, gain en dB.
    HighShelf { frequency: f32, gain: f32 },
}

/// Un étage de [`Band`], doublé (deux biquads en série) avec `steep`.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct EqBand {
    pub band: Band,
    pub steep: bool,
}

/// Coefficients normalisés [b0, b1, b2, a1, a2], en f64 (Web Audio calcule en
/// double précision : un passe-haut à 30 Hz reste propre).
fn band_coeffs(band: Band, rate: u32) -> [f64; 5] {
    let w0 = |f: f32| core::f64::consts::TAU * (f as f64).clamp(1.0, rate as f64 / 2.0 - 1.0) / rate as f64;
    let alpha = |w: f64, q: f64| libm::sin(w) / (2.0 * q.max(1e-4));
    let shelf_a = |gain: f32| libm::pow(10.0, gain as f64 / 40.0);
    let (b0, b1, b2, a0, a1, a2) = match band {
        Band::Lowpass { frequency, resonance } | Band::Highpass { frequency, resonance } => {
            let w = w0(frequency);
            let (cos, al) = (libm::cos(w), alpha(w, libm::pow(10.0, resonance as f64 / 20.0)));
            let (b0, b1) = if matches!(band, Band::Lowpass { .. }) { ((1.0 - cos) / 2.0, 1.0 - cos) } else { ((1.0 + cos) / 2.0, -(1.0 + cos)) };
            (b0, b1, b0, 1.0 + al, -2.0 * cos, 1.0 - al)
        }
        Band::Bandpass { frequency, q } => {
            let w = w0(frequency);
            let al = alpha(w, q as f64);
            (al, 0.0, -al, 1.0 + al, -2.0 * libm::cos(w), 1.0 - al)
        }
        Band::Notch { frequency, q } => {
            let w = w0(frequency);
            let (cos, al) = (libm::cos(w), alpha(w, q as f64));
            (1.0, -2.0 * cos, 1.0, 1.0 + al, -2.0 * cos, 1.0 - al)
        }
        Band::Peak { frequency, gain, q } => {
            let w = w0(frequency);
            let (cos, al, a) = (libm::cos(w), alpha(w, q as f64), shelf_a(gain));
            (1.0 + al * a, -2.0 * cos, 1.0 - al * a, 1.0 + al / a, -2.0 * cos, 1.0 - al / a)
        }
        Band::LowShelf { frequency, gain } | Band::HighShelf { frequency, gain } => {
            let w = w0(frequency);
            let (cos, a) = (libm::cos(w), shelf_a(gain));
            // Pente S = 1 : alpha = sin(w0) / 2 · √2.
            let k = 2.0 * libm::sqrt(a) * libm::sin(w) / 2.0 * core::f64::consts::SQRT_2;
            if matches!(band, Band::LowShelf { .. }) {
                (
                    a * ((a + 1.0) - (a - 1.0) * cos + k),
                    2.0 * a * ((a - 1.0) - (a + 1.0) * cos),
                    a * ((a + 1.0) - (a - 1.0) * cos - k),
                    (a + 1.0) + (a - 1.0) * cos + k,
                    -2.0 * ((a - 1.0) + (a + 1.0) * cos),
                    (a + 1.0) + (a - 1.0) * cos - k,
                )
            } else {
                (
                    a * ((a + 1.0) + (a - 1.0) * cos + k),
                    -2.0 * a * ((a - 1.0) + (a + 1.0) * cos),
                    a * ((a + 1.0) + (a - 1.0) * cos - k),
                    (a + 1.0) - (a - 1.0) * cos + k,
                    2.0 * ((a - 1.0) - (a + 1.0) * cos),
                    (a + 1.0) - (a - 1.0) * cos - k,
                )
            }
        }
    };
    [b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0]
}

/// Filtre un son mono entier à `rate` par les étages `bands`, dans l'ordre.
/// Hors temps réel (stems) : f64, aucune allocation.
pub fn filter_mono(bands: &[EqBand], rate: u32, data: &mut [f32]) {
    for eq in bands {
        let [b0, b1, b2, a1, a2] = band_coeffs(eq.band, rate);
        for _ in 0..if eq.steep { 2 } else { 1 } {
            let (mut x1, mut x2, mut y1, mut y2) = (0f64, 0f64, 0f64, 0f64);
            for v in data.iter_mut() {
                let x = *v as f64;
                let y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
                (x2, x1, y2, y1) = (x1, x, y1, y);
                *v = y as f32;
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Gain en régime établi d'un sinus à `freq` à travers le filtre.
    fn response(filter: Filter, freq: f32) -> f32 {
        let mut chain = FilterChain::new(&[Some(filter), None, None]);
        let mut peak = 0.0f32;
        for i in 0..48_000 {
            // Phase en f64 : en f32, le bruit de phase passerait le filtre.
            let x = libm::sin(core::f64::consts::TAU * freq as f64 * i as f64 / 48_000.0) as f32;
            let (y, _) = chain.run(i as f64, 48_000, x, x);
            if i > 24_000 {
                peak = peak.max(y.abs());
            }
        }
        peak
    }

    fn filter(kind: FilterKind, frequency: f32, q: f32) -> Filter {
        Filter { kind, frequency: Automation::constant(frequency), q, steep: false }
    }

    #[test]
    fn web_audio_responses() {
        // Passe-bas à 1 kHz : à la coupure, le gain vaut la résonance
        // (0 dB → 1), puis -12 dB/oct.
        let lp = filter(FilterKind::Lowpass, 1000.0, 0.0);
        assert!((response(lp, 100.0) - 1.0).abs() < 0.02);
        assert!((response(lp, 1000.0) - 1.0).abs() < 0.01);
        assert!(response(lp, 8000.0) < 0.02);
        // Résonance 12 dB : bosse de ~4 à la coupure.
        assert!((response(filter(FilterKind::Lowpass, 1000.0, 12.0), 1000.0) - 3.98).abs() < 0.1);
        // Passe-haut : l'inverse.
        let hp = filter(FilterKind::Highpass, 1000.0, 0.0);
        assert!(response(hp, 100.0) < 0.02 && (response(hp, 10_000.0) - 1.0).abs() < 0.02);
        // Passe-bande, gain 1 au centre.
        let bp = filter(FilterKind::Bandpass, 1000.0, 1.0);
        assert!((response(bp, 1000.0) - 1.0).abs() < 0.01 && response(bp, 100.0) < 0.15);
        // 24 dB : deux étages, -24 dB/oct.
        let steep = Filter { steep: true, ..lp };
        let (one, two) = (response(lp, 8000.0), response(steep, 8000.0));
        assert!(two < one * one * 1.2, "{one} {two}");
    }

    /// Gain en régime établi d'un sinus à `freq` à travers `bands`, en dB.
    fn eq_db(bands: &[EqBand], freq: f64) -> f64 {
        let mut data: alloc::vec::Vec<f32> =
            (0..48_000).map(|i| libm::sin(core::f64::consts::TAU * freq * i as f64 / 48_000.0) as f32).collect();
        filter_mono(bands, 48_000, &mut data);
        let peak = data[24_000..].iter().fold(0f32, |m, v| m.max(v.abs()));
        20.0 * libm::log10(peak as f64)
    }

    fn one(band: Band) -> [EqBand; 1] {
        [EqBand { band, steep: false }]
    }

    #[test]
    fn stem_eq_matches_web_audio() {
        // Mêmes passe-bas, passe-haut et passe-bande que les voix.
        let lp = one(Band::Lowpass { frequency: 1000.0, resonance: 12.0 });
        assert!((eq_db(&lp, 1000.0) - 12.0).abs() < 0.2);
        assert!(eq_db(&one(Band::Highpass { frequency: 1000.0, resonance: 0.0 }), 100.0) < -35.0);
        assert!(eq_db(&one(Band::Bandpass { frequency: 1000.0, q: 1.0 }), 1000.0).abs() < 0.1);
        // 24 dB : deux étages.
        let hp = Band::Highpass { frequency: 200.0, resonance: 0.0 };
        let (single, double) = (eq_db(&one(hp), 50.0), eq_db(&[EqBand { band: hp, steep: true }], 50.0));
        assert!((double - 2.0 * single).abs() < 0.5, "{single} {double}");
        // Coupe-bande : trou au centre, rien loin.
        let notch = one(Band::Notch { frequency: 1000.0, q: 4.0 });
        assert!(eq_db(&notch, 1000.0) < -30.0 && eq_db(&notch, 3000.0).abs() < 0.3);
        // Cloche : +6 dB au centre, 0 loin.
        let peak = one(Band::Peak { frequency: 1000.0, gain: 6.0, q: 1.0 });
        assert!((eq_db(&peak, 1000.0) - 6.0).abs() < 0.1 && eq_db(&peak, 10_000.0).abs() < 0.3);
        // Plateaux : gain plein loin du côté visé, rien de l'autre, moitié à la fréquence.
        let low = one(Band::LowShelf { frequency: 200.0, gain: -6.0 });
        assert!((eq_db(&low, 30.0) + 6.0).abs() < 0.2 && eq_db(&low, 5000.0).abs() < 0.1);
        assert!((eq_db(&low, 200.0) + 3.0).abs() < 0.2);
        let high = one(Band::HighShelf { frequency: 5000.0, gain: 4.0 });
        assert!((eq_db(&high, 18_000.0) - 4.0).abs() < 0.3 && eq_db(&high, 200.0).abs() < 0.1);
    }
}
