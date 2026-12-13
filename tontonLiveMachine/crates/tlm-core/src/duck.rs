//! Ducker de bus (sidechain) : un bus baisse quand un autre joue.
//!
//! Propre à tlm (`duck({ bass: { by: 'kick' } })` dans le code) : il écoute
//! l'audio du bus source, entrées des machines comprises, et pas les notes.
//! Un suiveur de crête rapide ([`ATTACK`], [`DETECT_RELEASE`]) donne la
//! baisse voulue, `depth × min(crête / seuil, 1)` ; elle s'installe en
//! [`ATTACK`] et se relâche en `release` (95 % de remontée). Au-dessus du
//! seuil, le bus descend de toute la profondeur.

use crate::orbit::LANES;

/// Montée du suiveur d'enveloppe, en secondes : assez vite pour suivre
/// l'attaque d'un kick, assez lent pour ne pas suivre chaque période.
pub const ATTACK: f32 = 0.001;
/// Descente du suiveur de crête : courte, c'est le `release` qui fait la
/// remontée du bus.
pub const DETECT_RELEASE: f32 = 0.01;

/// Un bus baissé par un autre.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct BusDuck {
    /// Bus écouté.
    pub by: u8,
    /// 0 (rien) … 1 (silence) au plus fort.
    pub depth: f32,
    /// Niveau du bus écouté (crête, linéaire) qui donne toute la profondeur.
    pub threshold: f32,
    /// Remontée du bus après le coup, en secondes (à 95 %).
    pub release: f32,
}

/// Le ducker de chaque bus de mix (`None` : aucun), indexé par bus visé.
pub type Ducks = [Option<BusDuck>; LANES];

/// État d'un bus baissé, d'un bloc à l'autre.
#[derive(Clone, Copy, Debug)]
pub(crate) struct DuckState {
    envelope: f32,
    /// Baisse en cours (0 : aucune).
    reduction: f32,
    /// Gain le plus bas du dernier bloc (1 : rien de baissé).
    pub(crate) min_gain: f32,
}

impl Default for DuckState {
    fn default() -> Self {
        Self { envelope: 0.0, reduction: 0.0, min_gain: 1.0 }
    }
}

/// Coefficient d'un filtre à un pôle de constante de temps `seconds`.
fn coefficient(seconds: f32, rate: u32) -> f32 {
    if seconds <= 0.0 { 0.0 } else { libm::expf(-1.0 / (seconds * rate as f32)) }
}

/// Baisse les bus de `data` (`count` bus stéréo entrelacés de `frames`
/// trames, l'un après l'autre) d'après `ducks`. Un bus qui s'écoute lui-même
/// ou écoute un bus absent est laissé tel quel. Les bus sont traités dans
/// l'ordre : un bus déjà baissé est écouté baissé. N'alloue rien.
pub(crate) fn apply(ducks: &Ducks, state: &mut [DuckState; LANES], data: &mut [f32], frames: usize, count: usize, rate: u32) {
    let attack = coefficient(ATTACK, rate);
    let detect = coefficient(DETECT_RELEASE, rate);
    for (target, (duck, st)) in ducks.iter().zip(state.iter_mut()).enumerate().take(count) {
        let Some(d) = duck.filter(|d| (d.by as usize) < count && d.by as usize != target) else {
            *st = DuckState::default();
            continue;
        };
        // 95 % de remontée en `release` : trois constantes de temps.
        let release = coefficient(d.release / 3.0, rate);
        let depth = d.depth.clamp(0.0, 1.0);
        let threshold = d.threshold.max(1e-6);
        let (src, dst) = (2 * d.by as usize * frames, 2 * target * frames);
        let (mut envelope, mut reduction) = (st.envelope, st.reduction);
        let mut min_gain = 1f32;
        for i in 0..frames {
            let x = data[src + 2 * i].abs().max(data[src + 2 * i + 1].abs());
            envelope = if x > envelope { x + (envelope - x) * attack } else { envelope * detect };
            let wanted = depth * (envelope / threshold).min(1.0);
            reduction = if wanted > reduction { wanted + (reduction - wanted) * attack } else { wanted + (reduction - wanted) * release };
            let gain = 1.0 - reduction;
            min_gain = min_gain.min(gain);
            data[dst + 2 * i] *= gain;
            data[dst + 2 * i + 1] *= gain;
        }
        // Pas de dénormaux une fois le bus écouté silencieux.
        st.envelope = if envelope < 1e-9 { 0.0 } else { envelope };
        st.reduction = if reduction < 1e-9 { 0.0 } else { reduction };
        st.min_gain = min_gain;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    const RATE: u32 = 48_000;

    /// Bus 0 : un coup plein de 10 ms au début ; bus 1 : un signal constant.
    fn two_lanes(frames: usize) -> alloc::vec::Vec<f32> {
        let mut data = alloc::vec![0f32; 2 * 2 * frames];
        for i in 0..480 {
            data[2 * i] = 1.0;
            data[2 * i + 1] = -1.0;
        }
        for v in &mut data[2 * frames..] {
            *v = 0.5;
        }
        data
    }

    #[test]
    fn target_dips_under_the_source_and_recovers() {
        let frames = 48_000;
        let mut data = two_lanes(frames);
        let mut ducks: Ducks = [None; LANES];
        ducks[1] = Some(BusDuck { by: 0, depth: 0.5, threshold: 0.25, release: 0.1 });
        let mut state = [DuckState::default(); LANES];
        apply(&ducks, &mut state, &mut data, frames, 2, RATE);
        let bass = |i: usize| data[2 * frames + 2 * i];
        assert!(bass(0) > 0.45, "pas encore baissé au tout début : {}", bass(0));
        assert!((bass(240) - 0.25).abs() < 5e-3, "toute la profondeur pendant le coup : {}", bass(240));
        // Après le coup (et ~15 ms de crête au-dessus du seuil) : en route à
        // 50 ms, à 95 % vers 120 ms.
        assert!(bass(480 + 2400) > 0.3 && bass(480 + 2400) < 0.45, "{}", bass(480 + 2400));
        let back = |i: usize| (bass(i) - 0.25) / 0.25;
        assert!(back(480 + 4800 + 960) > 0.93 && back(480 + 4800 + 960) < 0.97, "{}", back(480 + 5760));
        assert!(bass(frames - 1) > 0.499);
        assert!((state[1].min_gain - 0.5).abs() < 1e-3);
        assert_eq!(data[0], 1.0, "le bus écouté ne bouge pas");
    }

    #[test]
    fn self_or_missing_source_is_ignored() {
        let frames = 1000;
        let mut data = two_lanes(frames);
        let before = data.clone();
        let mut ducks: Ducks = [None; LANES];
        ducks[1] = Some(BusDuck { by: 1, depth: 1.0, threshold: 0.1, release: 0.1 });
        ducks[0] = Some(BusDuck { by: 5, depth: 1.0, threshold: 0.1, release: 0.1 });
        let mut state = [DuckState::default(); LANES];
        apply(&ducks, &mut state, &mut data, frames, 2, RATE);
        assert_eq!(data, before);
        assert_eq!(state[1].min_gain, 1.0);
    }

    #[test]
    fn envelope_carries_over_blocks() {
        let frames = 48_000;
        let mut whole = two_lanes(frames);
        let mut ducks: Ducks = [None; LANES];
        ducks[1] = Some(BusDuck { by: 0, depth: 0.8, threshold: 0.5, release: 0.05 });
        let mut state = [DuckState::default(); LANES];
        apply(&ducks, &mut state, &mut whole, frames, 2, RATE);
        // Même signal par blocs de 128 : même résultat.
        let source = two_lanes(frames);
        let mut state = [DuckState::default(); LANES];
        let mut out = alloc::vec::Vec::new();
        for start in (0..frames).step_by(128) {
            let n = 128.min(frames - start);
            let mut block = alloc::vec![0f32; 4 * n];
            block[..2 * n].copy_from_slice(&source[2 * start..2 * (start + n)]);
            block[2 * n..].copy_from_slice(&source[2 * frames + 2 * start..2 * frames + 2 * (start + n)]);
            apply(&ducks, &mut state, &mut block, n, 2, RATE);
            out.extend_from_slice(&block[2 * n..]);
        }
        let gap = out.iter().zip(&whole[2 * frames..]).fold(0f32, |m, (a, b)| m.max((a - b).abs()));
        assert!(gap < 1e-6, "écart {gap}");
    }
}
