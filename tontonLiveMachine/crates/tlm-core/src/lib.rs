//! Cœur temps réel de tontonLiveMachine.
//!
//! Tout ce qui tourne dans le callback audio vit ici. La crate est `no_std` :
//! elle n'alloue qu'à la construction (chargement d'une song, de la banque de
//! samples), jamais dans [`Engine::process`].
#![no_std]

extern crate alloc;
#[cfg(test)]
extern crate std;

pub mod clock;
pub mod duck;
pub mod engine;
pub mod filter;
pub mod fx;
pub mod hit;
pub mod master_fx;
pub mod midi;
pub mod orbit;
pub mod sample;
pub mod song;
pub mod synth;

pub use clock::{Tempo, Timeline};
pub use duck::{BusDuck, Ducks};
pub use engine::{Engine, Output, Position, Upcoming};
pub use hit::{Hit, Input};
pub use master_fx::{Effect, EffectEvent, STUTTERS, Stutter};
pub use sample::{Sample, SampleBank};
pub use orbit::LANES;
pub use song::{Backing, MAX_INPUTS, NO_LANE, ProgramChange, ReadySong, Section, Song, Gains};
pub use synth::{Fm, Note, Operator, Wave};
