//! Horloge : tout le timing découle d'un compteur d'échantillons.
//!
//! Les positions musicales sont des impulsions entières. La conversion vers
//! les échantillons se fait en arithmétique entière exacte, sans accumulation :
//! aucune dérive, quelle que soit la durée de lecture.

/// Impulsions par noire. 2304 = 96 × 24 : un pas (double croche) vaut 576
/// impulsions à vitesse ×1, et toutes les vitesses Elektron (×2 … ×1/8) comme
/// le micro-timing (1/24 de pas) tombent sur des entiers.
pub const PPQN: u64 = 2304;
/// Un pas (double croche) à vitesse ×1.
pub const STEP_PULSES: u64 = PPQN / 4;
/// Intervalle entre deux messages de clock MIDI (24 PPQN).
pub const MIDI_CLOCK_PULSES: u64 = PPQN / 24;

/// Tempo au centième de BPM près.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Tempo {
    centi_bpm: u32,
}

impl Tempo {
    pub const fn from_centi_bpm(centi_bpm: u32) -> Self {
        assert!(centi_bpm > 0, "tempo nul");
        Self { centi_bpm }
    }

    pub fn from_bpm(bpm: f64) -> Self {
        Self::from_centi_bpm((bpm * 100.0 + 0.5) as u32)
    }

    pub fn bpm(self) -> f64 {
        self.centi_bpm as f64 / 100.0
    }
}

/// Correspondance impulsions ↔ échantillons à tempo constant.
///
/// L'impulsion `p` tombe sur l'échantillon `floor(p × K / D)` avec
/// `K = sample_rate × 6000` et `D = centi_bpm × PPQN`.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Timeline {
    sample_rate: u32,
    tempo: Tempo,
}

impl Timeline {
    pub const fn new(sample_rate: u32, tempo: Tempo) -> Self {
        Self { sample_rate, tempo }
    }

    pub fn sample_rate(&self) -> u32 {
        self.sample_rate
    }

    pub fn tempo(&self) -> Tempo {
        self.tempo
    }

    fn k(&self) -> u128 {
        self.sample_rate as u128 * 6000
    }

    fn d(&self) -> u128 {
        self.tempo.centi_bpm as u128 * PPQN as u128
    }

    /// Échantillon sur lequel tombe l'impulsion `pulse`.
    pub fn sample_of_pulse(&self, pulse: u64) -> u64 {
        (pulse as u128 * self.k() / self.d()) as u64
    }

    /// Échantillon d'une position fractionnaire `num / den` impulsions
    /// (`den` > 0), arrondi vers le bas comme [`Timeline::sample_of_pulse`].
    /// Sert aux temps rationnels de Strudel, qui ne tombent pas toujours sur
    /// une impulsion (quintolets, `/7`…).
    pub fn sample_of_pulse_ratio(&self, num: u128, den: u128) -> u64 {
        (num * self.k() / (den * self.d())) as u64
    }

    /// Première impulsion qui tombe sur l'échantillon `sample` ou après.
    /// Les impulsions d'un bloc `[s0, s1)` sont `[pulse_ceil(s0), pulse_ceil(s1))`.
    pub fn pulse_ceil(&self, sample: u64) -> u64 {
        (sample as u128 * self.d()).div_ceil(self.k()) as u64
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn step_at_120_bpm_is_exactly_6000_samples() {
        let t = Timeline::new(48_000, Tempo::from_bpm(120.0));
        assert_eq!(t.sample_of_pulse(STEP_PULSES), 6000);
        assert_eq!(t.sample_of_pulse(1000 * STEP_PULSES), 6_000_000);
    }

    #[test]
    fn pulse_ceil_is_inverse_of_sample_of_pulse() {
        let t = Timeline::new(48_000, Tempo::from_bpm(133.33));
        for p in (0..2_000_000).step_by(997) {
            let s = t.sample_of_pulse(p);
            assert!(t.pulse_ceil(s) <= p);
            assert!(t.sample_of_pulse(t.pulse_ceil(s)) == s);
            assert!(t.pulse_ceil(s + 1) > p);
        }
    }

    #[test]
    fn ratio_matches_whole_pulses() {
        let t = Timeline::new(48_000, Tempo::from_bpm(155.0));
        for p in (0..100_000).step_by(577) {
            assert_eq!(t.sample_of_pulse_ratio(3 * p as u128, 3), t.sample_of_pulse(p));
        }
        // Un septième de mesure à 120 BPM : 2 s / 7.
        let t = Timeline::new(48_000, Tempo::from_bpm(120.0));
        assert_eq!(t.sample_of_pulse_ratio(4 * PPQN as u128, 7), 96_000 / 7);
    }

    #[test]
    fn no_drift_after_ten_hours() {
        let t = Timeline::new(48_000, Tempo::from_bpm(145.0));
        let quarters = 145 * 60 * 10;
        assert_eq!(t.sample_of_pulse(quarters * PPQN), 48_000 * 3600 * 10);
    }
}
