//! Une song : des sections jouées l'une après l'autre, chacune avec son tempo
//! et les program changes à envoyer aux machines. Les notes viennent
//! d'ailleurs (Strudel, en hits et notes), les stems sont mixés d'avance.

use crate::duck::Ducks;
use crate::orbit::LANES;
use alloc::string::String;
use alloc::vec;
use alloc::vec::Vec;

use crate::clock::{PPQN, Tempo, Timeline};
use crate::sample::Sample;

/// Entrées audio au plus (Cycles L/R, mix des machines…).
pub const MAX_INPUTS: usize = 16;
/// Entrée qui ne va dans aucun bus.
pub const NO_LANE: u8 = u8::MAX;

/// Program change envoyé à l'entrée d'une section.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct ProgramChange {
    /// Indice de la sortie MIDI (voir [`crate::Output`]).
    pub output: u8,
    /// Canal, de 0 à 15.
    pub channel: u8,
    pub program: u8,
}

#[derive(Clone, Debug)]
pub struct Section {
    pub name: String,
    pub tempo: Tempo,
    /// Durée en noires. `None` : sans fin (mode pattern), seulement pour la
    /// dernière section.
    pub beats: Option<u32>,
    /// Rejouée jusqu'à ce qu'on la libère ([`crate::Engine::release`]).
    pub looped: bool,
    /// Envoyés en avance, pour arriver avant le début de la section.
    pub programs: Vec<ProgramChange>,
    /// Bus de chaque entrée audio pendant la section ([`NO_LANE`] : coupée) ;
    /// `None` : ceux du moteur ([`crate::Engine::input_lanes`]).
    pub inputs: Option<[u8; MAX_INPUTS]>,
}

/// Stems d'un même bus de mix, déjà mixés.
#[derive(Clone, Debug)]
pub struct Backing {
    pub lane: u8,
    pub sample: Sample,
}

impl Section {
    pub fn pulses(&self) -> Option<u64> {
        self.beats.map(|b| b as u64 * PPQN)
    }

    /// Durée en échantillons.
    pub fn samples(&self, sample_rate: u32) -> Option<u64> {
        self.pulses().map(|p| Timeline::new(sample_rate, self.tempo).sample_of_pulse(p))
    }
}

#[derive(Clone, Debug, Default)]
pub struct Song {
    pub name: String,
    pub sections: Vec<Section>,
    /// Backings déjà mixés (un par bus) et à la fréquence du moteur ; ils
    /// démarrent avec la première section.
    pub backings: Vec<Backing>,
    /// Bus baissés par d'autres (`duck(...)`), pendant tout le morceau.
    pub ducks: Ducks,
    /// Volume de chaque bus sur ce morceau (`song(…).gain(…)`).
    pub gains: Gains,
}

/// Volume linéaire de chaque bus de mix, entrées audio comprises (1 : tel
/// quel).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Gains(pub [f32; LANES]);

impl Default for Gains {
    fn default() -> Self {
        Self([1.0; LANES])
    }
}

impl Song {
    /// Une section sans fin : le temps (et la clock MIDI) pour des hits venus
    /// d'ailleurs, comme Strudel.
    pub fn endless(name: &str, tempo: Tempo) -> Self {
        Self {
            name: name.into(),
            sections: vec![Section {
                name: name.into(),
                tempo,
                beats: None,
                looped: false,
                programs: Vec::new(),
                inputs: None,
            }],
            backings: Vec::new(),
            ducks: Ducks::default(),
            gains: Gains::default(),
        }
    }

    /// Position de départ de chaque section dans le backing, en échantillons.
    pub fn offsets(&self, sample_rate: u32) -> Vec<u64> {
        let mut at = 0;
        self.sections
            .iter()
            .map(|s| {
                let start = at;
                at += s.samples(sample_rate).unwrap_or(0);
                start
            })
            .collect()
    }
}

/// Une song prête à passer au moteur pendant le jeu ([`crate::Input::Song`]) :
/// ce qui alloue est fait d'avance, hors du callback.
#[derive(Clone, Debug, Default)]
pub struct ReadySong {
    pub song: Song,
    /// Voir [`Song::offsets`].
    pub(crate) offsets: Vec<u64>,
}

impl ReadySong {
    pub fn new(song: Song, sample_rate: u32) -> Self {
        let offsets = song.offsets(sample_rate);
        Self { song, offsets }
    }
}
