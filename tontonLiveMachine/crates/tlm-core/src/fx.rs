//! Effets d'une voix, dans l'ordre de superdough : `coarse`, `crush`,
//! `shape`, `distort`, puis panoramique, `postgain` et envois vers l'orbit
//! (délai, réverb). Les formules sont celles des worklets de superdough.

/// Algorithmes de `distort` (`distorttype`), dans l'ordre de superdough.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Distortion {
    #[default]
    SCurve,
    Soft,
    Hard,
    Cubic,
    Diode,
    Asym,
    Fold,
    SineFold,
    Chebyshev,
}

impl Distortion {
    pub const ALL: [Distortion; 9] = [
        Distortion::SCurve,
        Distortion::Soft,
        Distortion::Hard,
        Distortion::Cubic,
        Distortion::Diode,
        Distortion::Asym,
        Distortion::Fold,
        Distortion::SineFold,
        Distortion::Chebyshev,
    ];
    const NAMES: [&'static str; 9] = ["scurve", "soft", "hard", "cubic", "diode", "asym", "fold", "sinefold", "chebyshev"];

    /// Par nom ; un nom inconnu donne `scurve`, comme superdough.
    pub fn from_name(name: &str) -> Self {
        Self::NAMES.iter().position(|n| *n == name).map_or(Distortion::SCurve, |i| Self::ALL[i])
    }

    /// Par numéro, modulo le nombre d'algorithmes.
    pub fn from_index(i: usize) -> Self {
        Self::ALL[i % Self::ALL.len()]
    }

    fn apply(self, x: f32, k: f32) -> f32 {
        match self {
            Distortion::SCurve => ((1.0 + k) * x) / (1.0 + k * x.abs()),
            Distortion::Soft => soft(x, k),
            Distortion::Hard => ((1.0 + k) * x).clamp(-1.0, 1.0),
            Distortion::Cubic => {
                let t = squash(libm::log1pf(k));
                let cubic = (x - (t / 3.0) * x * x * x) / (1.0 - t / 3.0);
                soft(cubic, k)
            }
            Distortion::Diode => diode(x, k, false),
            Distortion::Asym => diode(x, k, true),
            Distortion::Fold => fold(x, k),
            Distortion::SineFold => libm::sinf(core::f32::consts::FRAC_PI_2 * fold(x, k)),
            Distortion::Chebyshev => {
                let kl = 10.0 * libm::log1pf(k);
                let (mut tnm1, mut tnm2) = (1.0f32, x);
                // i = 0 et 1 : la boucle de superdough n'ajoute que T1 (= x).
                let mut y = tnm2;
                for i in 2..64 {
                    let tn = 2.0 * x * tnm1 - tnm2;
                    tnm2 = tnm1;
                    tnm1 = tn;
                    if i % 2 == 0 {
                        y += ((1.3 * kl) / i as f32).min(2.0) * tn;
                    }
                }
                soft(y, kl / 20.0)
            }
        }
    }
}

fn squash(x: f32) -> f32 {
    x / (1.0 + x)
}

fn soft(x: f32, k: f32) -> f32 {
    libm::tanhf(x * (1.0 + k))
}

fn fold(x: f32, k: f32) -> f32 {
    let y = (1.0 + 0.5 * k) * x;
    // Modulo positif, comme `_mod` de superdough.
    let window = y + 1.0 - 4.0 * libm::floorf((y + 1.0) / 4.0);
    1.0 - (window - 2.0).abs()
}

fn diode(x: f32, k: f32, asym: bool) -> f32 {
    let g = 1.0 + 2.0 * k;
    let t = squash(libm::log1pf(k));
    let bias = 0.07 * t;
    let pos = soft(x + bias, 2.0 * k);
    let neg = soft(if asym { bias } else { -x + bias }, 2.0 * k);
    let y = pos - neg;
    let sech = 1.0 / libm::coshf(g * bias);
    let denom = ((if asym { 1.0 } else { 2.0 }) * g * sech * sech).max(1e-8);
    soft(y / denom, k)
}

/// Mise en forme d'une voix ; `None` : étage absent.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Shaping {
    /// Ne garde qu'un échantillon sur `coarse` (≥ 1).
    pub coarse: Option<f32>,
    /// Résolution en bits.
    pub crush: Option<f32>,
    /// (`shape` 0…1, `shapevol`).
    pub shape: Option<(f32, f32)>,
    /// (`distort`, `distortvol`, `distorttype`).
    pub distort: Option<(f32, f32, Distortion)>,
}

impl Shaping {
    pub fn is_empty(&self) -> bool {
        self.coarse.is_none() && self.crush.is_none() && self.shape.is_none() && self.distort.is_none()
    }
}

/// `duckorbit` : baisse le volume d'autres orbits à l'instant de la note,
/// puis le remonte (sidechain).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Duck {
    /// Orbits visés, un bit par orbit (indice d'orbit, voir [`orbit_index`]).
    pub orbits: u16,
    /// Secondes pour descendre (`duckonset`, 0).
    pub onset: f32,
    /// Secondes pour remonter (`duckattack`, 0,1).
    pub attack: f32,
    /// Profondeur 0…1 (`duckdepth`, 1).
    pub depth: f32,
}

/// Réglages de la réverb d'un orbit ; `None` garde la valeur en place.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct RoomParams {
    /// Durée de décroissance à -60 dB, en secondes (`roomsize`, 2).
    pub size: Option<f32>,
    /// Montée de la réverb en secondes (`roomfade`, 0,1).
    pub fade: Option<f32>,
    /// Coupure au début et à la fin de la décroissance (`roomlp` 15 000,
    /// `roomdim` 1 000 Hz).
    pub lp: Option<f32>,
    pub dim: Option<f32>,
}

/// Où va le son d'une voix : son orbit, et ses envois.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Sends {
    pub orbit: u8,
    /// Bus de mix du son direct (`.mixbus(…)`, voir [`crate::orbit::LANES`]) ;
    /// les retours d'effets de l'orbit vont au bus de la dernière note qui
    /// y envoie.
    pub lane: u8,
    /// Gain du son direct dans l'orbit (`dry`, 1).
    pub dry: f32,
    /// Envoi vers le délai de l'orbit (`delay`), avec ses réglages, appliqués
    /// à l'orbit au départ de la note.
    pub delay: f32,
    pub delay_time: f32,
    pub delay_feedback: f32,
    /// Envoi vers la réverb (`room`).
    pub room: f32,
    pub room_params: RoomParams,
    /// Gain de la réverb pour ces réglages (voir [`crate::orbit::room_gain`],
    /// calculé hors du callback).
    pub room_gain: f32,
    pub duck: Option<Duck>,
}

impl Default for Sends {
    fn default() -> Self {
        Self {
            orbit: 0,
            lane: 0,
            dry: 1.0,
            delay: 0.0,
            delay_time: 0.0,
            delay_feedback: 0.5,
            room: 0.0,
            room_params: RoomParams::default(),
            room_gain: 0.0,
            duck: None,
        }
    }
}

/// Orbits disponibles (bus d'effets).
pub const ORBITS: usize = 8;

/// Indice interne de l'orbit Strudel `n` : 1 → 0 (l'orbit par défaut), …,
/// 8 → 7, puis modulo.
pub fn orbit_index(n: i64) -> u8 {
    (n - 1).rem_euclid(ORBITS as i64) as u8
}

/// Panoramique de `pan` (0 gauche … 1 droite), comme le `StereoPannerNode`
/// que superdough n'insère que si `pan` est donné. Sans `pan`, le son passe
/// tel quel : une source mono sort à plein niveau sur les deux canaux.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub enum Pan {
    #[default]
    Off,
    /// Source mono : (gauche, droite) à puissance constante.
    Mono(f32, f32),
    /// Source stéréo poussée à gauche : la droite passe dans la gauche.
    /// (part de la droite versée à gauche, gain de la droite).
    Left(f32, f32),
    /// Source stéréo poussée à droite : (gain de la gauche, part de la gauche
    /// versée à droite).
    Right(f32, f32),
}

impl Pan {
    /// Les gains de Web Audio pour `pan` et une source mono ou stéréo.
    pub fn new(pan: Option<f32>, stereo: bool) -> Self {
        let Some(p) = pan else { return Self::Off };
        let p = p.clamp(0.0, 1.0);
        let gains = |x: f32| {
            let x = x * core::f32::consts::FRAC_PI_2;
            (libm::cosf(x), libm::sinf(x))
        };
        if !stereo {
            let (l, r) = gains(p);
            return Self::Mono(l, r);
        }
        // Le `pan` de Web Audio va de -1 à 1.
        let pan = 2.0 * p - 1.0;
        if pan <= 0.0 {
            let (l, r) = gains(pan + 1.0);
            Self::Left(l, r)
        } else {
            let (l, r) = gains(pan);
            Self::Right(l, r)
        }
    }

    /// (gauche, droite) d'une trame ; une source mono a `l == r`.
    #[inline]
    pub fn run(self, l: f32, r: f32) -> (f32, f32) {
        match self {
            Self::Off => (l, r),
            Self::Mono(gl, gr) => (l * gl, l * gr),
            Self::Left(gl, gr) => (l + r * gl, r * gr),
            Self::Right(gl, gr) => (l * gl, r + l * gr),
        }
    }
}

/// Effets d'une voix et destination.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Fx {
    pub shaping: Shaping,
    /// Gain final (`postgain`, 1), après la mise en forme.
    pub post: f32,
    pub sends: Sends,
}

impl Default for Fx {
    fn default() -> Self {
        Self { shaping: Shaping::default(), post: 1.0, sends: Sends::default() }
    }
}

/// Bloc de rendu des worklets Web Audio : `coarse` compte dans ce bloc.
const RENDER_QUANTUM: u64 = 128;

/// État de la mise en forme d'une voix, constantes précalculées au départ.
#[derive(Clone, Copy, Debug, Default)]
pub(crate) struct ShapingState {
    held: [f32; 2],
    /// Pas de quantification de `crush` (2^(bits-1)).
    crush_q: f32,
    /// Facteur de `shape` et son volume.
    shape_k: f32,
    shape_vol: f32,
    /// Facteur de `distort` (expm1) et son volume.
    distort_k: f32,
    distort_vol: f32,
}

impl ShapingState {
    pub(crate) fn new(s: &Shaping) -> Self {
        let mut st = Self::default();
        if let Some(crush) = s.crush {
            st.crush_q = libm::powf(2.0, crush.max(1.0) - 1.0);
        }
        if let Some((shape, vol)) = s.shape {
            let shape = if shape < 1.0 { shape } else { 1.0 - 4e-10 };
            st.shape_k = 2.0 * shape / (1.0 - shape);
            st.shape_vol = vol.clamp(0.001, 1.0);
        }
        if let Some((amount, vol, _)) = s.distort {
            st.distort_k = libm::expm1f(amount);
            st.distort_vol = vol.clamp(0.001, 1.0);
        }
        st
    }

    /// Une trame stéréo ; `t` : échantillons depuis le début de la voix.
    #[inline]
    pub(crate) fn run(&mut self, s: &Shaping, t: u64, mut x: [f32; 2]) -> [f32; 2] {
        if let Some(coarse) = s.coarse {
            let n = (t % RENDER_QUANTUM) as f32;
            if n % coarse.max(1.0) == 0.0 {
                self.held = x;
            }
            x = self.held;
        }
        if s.crush.is_some() {
            let q = self.crush_q;
            x = x.map(|v| libm::roundf(v * q) / q);
        }
        if s.shape.is_some() {
            let (k, vol) = (self.shape_k, self.shape_vol);
            x = x.map(|v| ((1.0 + k) * v) / (1.0 + k * v.abs()) * vol);
        }
        if let Some((_, _, algo)) = s.distort {
            let (k, vol) = (self.distort_k, self.distort_vol);
            x = x.map(|v| vol * algo.apply(v, k));
        }
        x
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn pan_follows_web_audio() {
        let close = |(a, b): (f32, f32), (c, d): (f32, f32)| (a - c).abs() < 1e-6 && (b - d).abs() < 1e-6;
        // Sans `pan` : tel quel.
        assert_eq!(Pan::new(None, false).run(0.5, 0.5), (0.5, 0.5));
        assert_eq!(Pan::new(None, true).run(0.5, -0.25), (0.5, -0.25));
        // Mono : puissance constante, centre à √½.
        let h = core::f32::consts::FRAC_1_SQRT_2;
        assert!(close(Pan::new(Some(0.5), false).run(1.0, 1.0), (h, h)));
        assert!(close(Pan::new(Some(0.0), false).run(1.0, 1.0), (1.0, 0.0)));
        // Stéréo : au centre, rien ne bouge ; à gauche, la droite y passe.
        assert!(close(Pan::new(Some(0.5), true).run(0.5, -0.25), (0.5, -0.25)));
        assert!(close(Pan::new(Some(0.0), true).run(0.5, -0.25), (0.25, 0.0)));
        assert!(close(Pan::new(Some(1.0), true).run(0.5, -0.25), (0.0, 0.25)));
        // À mi-chemin vers la gauche : x = 0,5, gains cos et sin de π/4.
        assert!(close(Pan::new(Some(0.25), true).run(1.0, 1.0), (1.0 + h, h)));
    }

    #[test]
    fn shaping_matches_superdough_formulas() {
        let run = |_: &mut (), s: Shaping, t: u64, v: f32| ShapingState::new(&s).run(&s, t, [v, v])[0];
        let mut st = ();
        // crush 3 bits : pas de 1/4.
        let crush = Shaping { crush: Some(3.0), ..Default::default() };
        assert_eq!(run(&mut st, crush, 0, 0.3), 0.25);
        // shape 0.5 : k = 2, x = 0.5 → 1.5 / 2 = 0.75.
        let shape = Shaping { shape: Some((0.5, 1.0)), ..Default::default() };
        assert!((run(&mut st, shape, 0, 0.5) - 0.75).abs() < 1e-6);
        // distort 1 en scurve : k = e - 1.
        let d = Shaping { distort: Some((1.0, 1.0, Distortion::SCurve)), ..Default::default() };
        let k = core::f32::consts::E - 1.0;
        assert!((run(&mut st, d, 0, 0.5) - (1.0 + k) * 0.5 / (1.0 + k * 0.5)).abs() < 1e-5);
        // coarse 4 : tient la valeur sur 4 échantillons du bloc de 128.
        let coarse = Shaping { coarse: Some(4.0), ..Default::default() };
        let mut cs = ShapingState::new(&coarse);
        let out: [f32; 6] = core::array::from_fn(|i| cs.run(&coarse, 126 + i as u64, [i as f32; 2])[0]);
        assert_eq!(out, [0.0, 0.0, 2.0, 2.0, 2.0, 2.0]);
    }

    #[test]
    fn every_distortion_is_tame_near_zero() {
        for algo in Distortion::ALL {
            let small = algo.apply(0.01, 0.5);
            assert!(small.abs() < 0.05 && small.is_finite(), "{algo:?} : {small}");
            assert!(algo.apply(0.9, 3.0).abs() <= 1.01, "{algo:?}");
        }
        assert_eq!(Distortion::from_name("fold"), Distortion::Fold);
        assert_eq!(Distortion::from_name("?"), Distortion::SCurve);
        assert_eq!(Distortion::from_index(10), Distortion::Soft);
        assert_eq!((orbit_index(1), orbit_index(8), orbit_index(9), orbit_index(0)), (0, 7, 0, 7));
    }
}
