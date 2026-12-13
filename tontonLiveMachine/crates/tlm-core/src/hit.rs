//! Déclenchements venus de l'extérieur du moteur (Strudel), déjà placés
//! à l'échantillon près par un thread qui travaille en avance : lectures de
//! samples ([`Hit`]) et notes de synthé ([`Note`]).

use crate::duck::Ducks;
use crate::filter::{FilterChain, Filters};
use crate::fx::{Fx, Pan, ShapingState};
use crate::midi::Message;
use crate::orbit::OrbitInput;
use crate::sample::{Sample, SampleBank};
use crate::song::ReadySong;
use crate::synth::Note;

/// Voix polyphoniques pour les hits. Au-delà, la plus ancienne est volée.
pub const HIT_VOICES: usize = 48;
/// Hits et notes en attente de leur échantillon.
pub const MAX_PENDING: usize = 512;

/// Lecture d'un sample à un instant donné.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Hit {
    /// Échantillon absolu du départ.
    pub at: u64,
    /// Indice dans la banque.
    pub sample: usize,
    pub gain: f32,
    /// 0 (gauche) … 1 (droite), loi de Web Audio ([`Pan`]) ; `None` : le
    /// sample sort tel quel (un sample mono à plein niveau des deux côtés).
    pub pan: Option<f32>,
    /// Vitesse de lecture ; négative : à l'envers.
    pub speed: f32,
    /// Portion lue, en fraction de la longueur (0…1).
    pub begin: f32,
    pub end: f32,
    /// Coupé au bout de ce nombre d'échantillons (`clip` de Strudel).
    pub length: Option<u64>,
    /// Groupe de coupure (`cut`) : 0 = aucun. Un hit coupe les voix de son
    /// groupe.
    pub cut: u16,
    pub filters: Filters,
    pub fx: Fx,
    /// Instrument, pour les mutes ([`Input::Mute`]) ; 0 : aucun.
    pub tag: u8,
}

impl Hit {
    pub fn new(at: u64, sample: usize) -> Self {
        Self {
            at,
            sample,
            gain: 1.0,
            pan: None,
            speed: 1.0,
            begin: 0.0,
            end: 1.0,
            length: None,
            cut: 0,
            filters: [None; 3],
            fx: Fx::default(),
            tag: 0,
        }
    }
}

/// Ce qu'un thread de contrôle passe au moteur, dans l'ordre. Copié tel
/// quel dans la file temps réel : pas de `Box`, qu'il faudrait libérer dans
/// le callback.
#[derive(Debug)]
#[allow(clippy::large_enum_variant)]
pub enum Input {
    /// Nouveau sample, ajouté en fin de banque (sans allocation si la banque a
    /// la place, voir [`SampleBank::reserve`]).
    Sample(Sample),
    /// Nouveaux ducks de bus pour la song en cours (`duck(...)` modifié).
    Ducks(Ducks),
    /// Nouveaux volumes de bus pour la song en cours (`song(…).gain(…)`
    /// modifié).
    Gains(crate::Gains),
    Hit(Hit),
    /// Note de synthé.
    Note(Note),
    /// Message MIDI à l'échantillon absolu donné, vers la sortie donnée, de
    /// l'instrument donné (comme [`Hit::tag`]).
    Midi(u64, u8, Message, u8),
    /// Remplace la song (arrête la lecture). L'ancienne attend
    /// [`crate::Engine::take_retired`], pour être libérée hors du callback.
    Song(ReadySong),
    /// Lance la song à l'échantillon `at`, à partir de la section `from`
    /// (voir [`crate::Engine::start_at`]). `run` numérote les lancements :
    /// [`crate::Engine::position`] dit lequel joue.
    Start { at: u64, from: usize, run: u32 },
    /// Arrête la song, comme [`crate::Engine::stop`].
    Stop,
    /// Passe à la section donnée à la barre de mesure suivante.
    Jump(usize),
    /// Fait boucler la section en cours (`true`) ou la libère.
    Loop(bool),
    /// Enchaîne cette song, dès sa première section, à la fin de celle en
    /// cours (sans blanc), comme un lancement numéro `run` : à la fin de la
    /// song, ou de la section en cours si `part_end`. En remplace une autre
    /// déjà en attente.
    Queue { song: ReadySong, run: u32, part_end: bool },
    /// Remplace les backings de la song en cours (stems remixés) ; la
    /// lecture continue à la même position, avec un fondu enchaîné court.
    /// Les anciens attendent [`crate::Engine::take_retired`].
    Backings(alloc::vec::Vec<crate::Backing>),
    /// Oublie la song en attente.
    Unqueue,
    /// Coupe (`true`) ou rend un instrument : ses hits, notes et messages
    /// MIDI ne partent plus, ses notes MIDI tenues reçoivent leur note-off
    /// tout de suite. Les sons déjà partis finissent, comme un mute Elektron.
    Mute(u8, bool),
    /// Arrête tout, coupe les voix et envoie Stop et « all notes off » sur
    /// tous les canaux de toutes les machines.
    Panic,
    /// Lance le stutter n° i de [`crate::STUTTERS`] sur la grille de sa
    /// tranche (en remplace un autre), ou le relâche (`None`).
    Stutter(Option<u8>),
    /// Cassette stop sur `beats` noires au tempo en cours, tout de suite,
    /// puis arrêt de la lecture.
    TapeStop { beats: u32 },
    /// Effet programmé à l'échantillon absolu `at` (`fx("…")` dans le `.js`).
    Effect { at: u64, event: crate::EffectEvent },
}

#[derive(Clone, Copy, Debug, Default)]
pub(crate) struct HitVoice {
    active: bool,
    sample: usize,
    /// Position en trames, fractionnaire pour `speed`.
    pos: f64,
    speed: f64,
    /// Bornes de lecture en trames.
    first: f64,
    last: f64,
    /// Échantillons restants avant coupure (`clip`).
    remaining: u64,
    gain: f32,
    pan: Pan,
    cut: u16,
    filters: FilterChain,
    fx: Fx,
    shaping: ShapingState,
    /// Échantillons joués depuis le départ (temps des automations).
    elapsed: u64,
    /// Ordre de déclenchement, pour voler la plus ancienne.
    age: u64,
}

impl HitVoice {
    pub(crate) fn is_active(&self) -> bool {
        self.active
    }

    pub(crate) fn cut(&self) -> u16 {
        self.cut
    }

    pub(crate) fn age(&self) -> u64 {
        self.age
    }

    pub(crate) fn stop(&mut self) {
        self.active = false;
    }

    pub(crate) fn trigger(&mut self, hit: &Hit, bank: &SampleBank, age: u64) {
        let Some(s) = bank.get(hit.sample) else {
            self.active = false;
            return;
        };
        let frames = s.frames() as f64;
        let first = libm::floor(hit.begin.clamp(0.0, 1.0) as f64 * frames);
        let last = libm::floor(hit.end.clamp(0.0, 1.0) as f64 * frames);
        *self = Self {
            active: last > first && hit.speed != 0.0,
            sample: hit.sample,
            pos: if hit.speed < 0.0 { last - 1.0 } else { first },
            speed: hit.speed as f64,
            first,
            last,
            remaining: hit.length.unwrap_or(u64::MAX),
            gain: hit.gain,
            pan: Pan::new(hit.pan, s.channels() == 2),
            cut: hit.cut,
            filters: FilterChain::new(&hit.filters),
            fx: hit.fx,
            shaping: ShapingState::new(&hit.fx.shaping),
            elapsed: 0,
            age,
        };
    }

    /// Verse les trames `from..to` du bloc dans son orbit.
    pub(crate) fn render(&mut self, bank: &SampleBank, sample_rate: u32, orbits: &mut [OrbitInput], from: usize, to: usize) {
        if !self.active {
            return;
        }
        let Some(s) = bank.get(self.sample) else {
            self.active = false;
            return;
        };
        let shaped = !self.fx.shaping.is_empty();
        let (gain, post, pan) = (self.gain, self.fx.post, self.pan);
        let input = &mut orbits[self.fx.sends.orbit as usize];
        for frame in from..to {
            if self.remaining == 0 || self.pos < self.first || self.pos >= self.last {
                self.active = false;
                return;
            }
            let i = self.pos as usize;
            let (l, r) = if self.speed == 1.0 {
                s.frame(i)
            } else {
                // Interpolation linéaire entre deux trames.
                let f = (self.pos - i as f64) as f32;
                let (l0, r0) = s.frame(i);
                let (l1, r1) = if i + 1 < self.last as usize { s.frame(i + 1) } else { (l0, r0) };
                (l0 + (l1 - l0) * f, r0 + (r1 - r0) * f)
            };
            // Ordre de superdough : gain, filtres, mise en forme, panoramique.
            let (mut l, mut r) = (l * gain, r * gain);
            if !self.filters.is_empty() {
                (l, r) = self.filters.run(self.elapsed as f64, sample_rate, l, r);
            }
            if shaped {
                [l, r] = self.shaping.run(&self.fx.shaping, self.elapsed, [l, r]);
            }
            (l, r) = pan.run(l, r);
            self.elapsed += 1;
            input.add(frame, &self.fx.sends, l * post, r * post);
            self.pos += self.speed;
            self.remaining -= 1;
        }
    }
}
