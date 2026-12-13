//! Le moteur : sections, voix et mixage, cadencés par un seul compteur
//! d'échantillons.
//!
//! Il joue une [`Song`] section par section. Les positions musicales sont des
//! impulsions absolues, comptées depuis le départ et jamais remises à zéro :
//! la clock MIDI reste continue à travers les changements de tempo et les
//! sections rejouées en boucle.

use alloc::vec::Vec;

use crate::duck::{self, DuckState};
use crate::clock::{MIDI_CLOCK_PULSES, PPQN, Timeline};
use crate::hit::{HIT_VOICES, Hit, HitVoice, Input, MAX_PENDING};
use crate::master_fx::{Effect, EffectEvent, MasterFx, STUTTERS};
use crate::orbit::{CHUNK, LANES, Lanes, Orbits};
use crate::synth::{Note, SYNTH_VOICES, SynthVoice};
use crate::midi::{self, BlockEvents, Message, MidiSink, NoMidi};
use crate::sample::SampleBank;
use crate::song::{Backing, MAX_INPUTS, NO_LANE, ProgramChange, ReadySong, Song};

/// Machines MIDI pilotées.
pub const MAX_OUTPUTS: usize = 8;
/// Messages MIDI programmés à l'avance (program changes, Stop, notes venues
/// de Strudel…).
const MAX_SCHEDULED: usize = 256;
/// Pas de note-off connu pour une note tenue.
const NO_SLOT: u16 = u16::MAX;
/// Pas de note relâchée sur un canal.
const NO_NOTE: u8 = u8::MAX;
/// Étiquette des retrigs ([`Engine::retrigger`]) ; celles des instruments
/// vont de 1 à 254.
const RETRIG: u8 = u8::MAX;
/// Retrig : délai après le Stop ou le tick, puis durée, en millisecondes.
const RETRIG_DELAY_MS: u64 = 10;
const RETRIG_LENGTH_MS: u64 = 100;
/// Vélocité du retrig : à peine audible.
const RETRIG_VELOCITY: u8 = 1;
/// Une mesure de 4 noires : les sauts tombent sur une barre de mesure.
const BAR_PULSES: u64 = 4 * PPQN;

/// Une sortie MIDI, c'est-à-dire une machine (Digitakt, Model:Cycles…).
#[derive(Clone, Copy, Debug, Default)]
pub struct Output {
    /// Envoyer Start, la clock et Stop.
    pub clock: bool,
    /// Avance de la clock sur le son, en échantillons : compense la latence
    /// MIDI et audio de la machine.
    pub clock_advance: u64,
    /// Avance des program changes sur le début de la section, en
    /// échantillons : la machine doit les recevoir avant la fin de son pattern.
    pub program_lead: u64,
    /// Rejouer brièvement les notes relâchées au Stop et au changement de
    /// partie ([`Engine::retrigger`]) : contournement pour le Model:Cycles.
    pub release_retrig: bool,
}

#[derive(Clone, Copy, Debug, Default)]
struct OutputState {
    config: Output,
    /// Prochaine impulsion (absolue) pour laquelle envoyer une clock.
    next_clock_pulse: u64,
    /// Même chose pour la song qui enchaîne, déjà annoncée (clock en avance).
    chained_pulse: u64,
}

/// Une section en cours de lecture, placée dans le temps.
#[derive(Clone, Copy, Debug, Default)]
struct Instance {
    section: usize,
    /// Échantillon absolu du début.
    start: u64,
    /// Impulsion absolue du début.
    pulse: u64,
    /// Position dans le backing au début.
    backing: u64,
    end: Option<u64>,
    end_pulse: Option<u64>,
}

#[derive(Clone, Copy, Debug)]
enum Next {
    /// Pas encore décidé : une section en boucle peut encore être libérée.
    Undecided,
    Section(Instance),
    /// La song en attente ([`Input::Queue`]) enchaîne, sa première section
    /// placée ici.
    Song(Instance),
    End,
}

/// Ce qui suit la section en cours, vu de l'extérieur.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Upcoming {
    /// Pas encore décidé (une boucle peut encore être libérée).
    Undecided,
    Section(usize),
    /// La song en attente enchaîne à la fin de la section en cours.
    Song,
    /// Fin du morceau (ou rien ne joue).
    #[default]
    End,
}

/// Où en est la lecture, vu de l'extérieur ([`Engine::position`]).
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Position {
    /// Numéro du lancement ([`Input::Start`]).
    pub run: u32,
    /// Numéro de la section en cours depuis le lancement (les boucles comptent).
    pub instance: u32,
    /// Section en cours, si la song avance.
    pub section: Option<usize>,
    /// Échantillon du début de la section en cours.
    pub start: u64,
    /// Fin de la section en cours, en échantillons et en impulsions depuis son
    /// début (raccourcie par un saut) ; `None` : sans fin.
    pub end: Option<u64>,
    pub length: Option<u64>,
    pub next: Upcoming,
    pub looping: bool,
}

pub struct Engine {
    sample_rate: u32,
    bank: SampleBank,
    song: Song,
    /// Début de chaque section dans le backing.
    offsets: Vec<u64>,
    /// Compteur d'échantillons : l'horloge unique.
    now: u64,
    /// Gain linéaire du backing.
    pub backing_gain: f32,
    /// Gain linéaire de la sortie (pas des entrées audio).
    pub master_gain: f32,
    /// Bus de mix de ce qui n'en précise pas (hits sans `mixbus`…).
    pub default_lane: u8,
    /// Bus de chaque entrée audio, hors des sections qui en décident
    /// ([`crate::Section::inputs`]) ; [`NO_LANE`] : coupée.
    pub input_lanes: [u8; MAX_INPUTS],
    /// La song avance : la song n'est ni arrêtée ni finie.
    running: bool,
    /// Le backing joue. Il s'arrête avec la song, comme dans elektron_player :
    /// ce qui dépasse la structure n'est pas joué.
    backing_on: bool,
    current: Instance,
    next: Next,
    release: bool,
    outputs: Vec<OutputState>,
    /// Combien d'échantillons avant la fin d'une section décider de la suivante.
    lookahead: u64,
    /// Avance des machines (program changes, clock).
    machines_ahead: u64,
    /// Avance demandée par une source extérieure (Strudel interroge en avance).
    min_lookahead: u64,
    /// Sections commencées depuis le départ (la première compte 0).
    instances: u32,
    /// Messages MIDI programmés : échantillon, sortie, message, instrument.
    scheduled: [Option<(u64, u8, Message, u8)>; MAX_SCHEDULED],
    events: BlockEvents,
    /// Notes tenues sur chaque machine, par canal (bit = note) : ce qui est
    /// parti en note-on sans son note-off.
    held: [[u128; 16]; MAX_OUTPUTS],
    /// Pour chaque note tenue, l'indice dans `scheduled` de son note-off
    /// ([`NO_SLOT`] : inconnu).
    off_slot: [[[u16; 128]; 16]; MAX_OUTPUTS],
    /// Canaux dont la note tenue est un retrig ([`Engine::retrigger`]) :
    /// son note-off ne part que s'il n'a pas été rejoué entre-temps.
    retrig_on: [u16; MAX_OUTPUTS],
    /// Hits et notes reçus, pas encore joués ; capacité fixe, jamais
    /// réallouée.
    pending: Vec<Pending>,
    hit_voices: [HitVoice; HIT_VOICES],
    synth_voices: [SynthVoice; SYNTH_VOICES],
    /// Bus d'effets des hits et des notes (délai, réverb, sidechain).
    orbits: Orbits,
    /// Déclenchements depuis le départ : l'âge des voix.
    triggered: u64,
    /// Song remplacée par [`Input::Song`], à libérer hors du callback.
    retired: Option<ReadySong>,
    /// Backings remplacés par [`Input::Backings`] : ils s'effacent pendant
    /// `fade` trames encore, puis partent avec [`Engine::take_retired`].
    fading: Vec<Backing>,
    fade: u32,
    /// Numéro du lancement en cours.
    run: u32,
    /// La section en cours boucle sur demande ([`Input::Loop`]), même si la
    /// song ne le prévoit pas.
    hold: bool,
    /// Saut demandé ([`Input::Jump`]) ; `jump_placed` : la fin de la section
    /// est déjà avancée à la barre de mesure du saut.
    jump: Option<usize>,
    jump_placed: bool,
    /// Song qui enchaîne à la fin de celle-ci (ou de la section en cours),
    /// son numéro de lancement et [`Input::Queue::part_end`].
    queued: Option<(ReadySong, u32, bool)>,
    /// Instruments coupés ([`Input::Mute`]).
    muted: [bool; 256],
    ducking: [DuckState; LANES],
    /// Volume de chaque bus au dernier bloc : il glisse vers celui de la song.
    gains: [f32; LANES],
    /// Stutter et cassette stop sur la sortie ([`Input::Stutter`],
    /// [`Input::TapeStop`]).
    master_fx: MasterFx,
    /// Effets programmés ([`Input::Effect`]), pas encore appliqués ;
    /// capacité fixe.
    effects: Vec<(u64, EffectEvent)>,
}

/// Effets programmés en attente, au plus.
const MAX_EFFECTS: usize = 64;

#[derive(Clone, Copy, Debug)]
#[allow(clippy::large_enum_variant)]
enum Pending {
    Hit(Hit),
    Note(Note),
}

impl Pending {
    fn at(&self) -> u64 {
        match self {
            Pending::Hit(h) => h.at,
            Pending::Note(n) => n.at,
        }
    }

    fn tag(&self) -> u8 {
        match self {
            Pending::Hit(h) => h.tag,
            Pending::Note(n) => n.tag,
        }
    }
}

impl Engine {
    pub fn new(sample_rate: u32, bank: SampleBank) -> Self {
        Self {
            sample_rate,
            bank,
            song: Song::default(),
            offsets: Vec::new(),
            now: 0,
            backing_gain: 1.0,
            master_gain: 1.0,
            default_lane: 0,
            input_lanes: [NO_LANE; MAX_INPUTS],
            running: false,
            backing_on: false,
            current: Instance::default(),
            next: Next::End,
            release: false,
            outputs: Vec::new(),
            lookahead: sample_rate as u64 / 20,
            machines_ahead: 0,
            min_lookahead: 0,
            instances: 0,
            scheduled: [None; MAX_SCHEDULED],
            events: BlockEvents::new(),
            held: [[0; 16]; MAX_OUTPUTS],
            off_slot: [[[NO_SLOT; 128]; 16]; MAX_OUTPUTS],
            retrig_on: [0; MAX_OUTPUTS],
            pending: Vec::with_capacity(MAX_PENDING),
            hit_voices: [HitVoice::default(); HIT_VOICES],
            synth_voices: [SynthVoice::default(); SYNTH_VOICES],
            orbits: Orbits::new(sample_rate),
            triggered: 0,
            retired: None,
            fading: Vec::new(),
            fade: 0,
            run: 0,
            hold: false,
            jump: None,
            jump_placed: false,
            queued: None,
            muted: [false; 256],
            ducking: [DuckState::default(); LANES],
            gains: [1.0; LANES],
            master_fx: MasterFx::new(sample_rate),
            effects: Vec::with_capacity(MAX_EFFECTS),
        }
    }

    /// Reçoit ce qu'envoie un thread de contrôle. N'alloue rien. Faux si
    /// c'est perdu (file ou banque pleine).
    pub fn input(&mut self, input: Input) -> bool {
        match input {
            Input::Sample(sample) => self.bank.add_in_place(sample).is_some(),
            Input::Ducks(ducks) => {
                self.song.ducks = ducks;
                true
            }
            Input::Gains(gains) => {
                self.song.gains = gains;
                true
            }
            Input::Hit(hit) => self.push_pending(Pending::Hit(hit)),
            Input::Note(note) => self.push_pending(Pending::Note(note)),
            Input::Midi(at, output, message, tag) => self.schedule_tagged(at, output, message, tag),
            Input::Song(song) => {
                // Une song déjà en attente d'être libérée l'est ici : cas
                // extrême (deux chargements dans le même cycle).
                self.retired = Some(self.swap(song));
                self.muted = [false; 256];
                true
            }
            Input::Start { at, from, run } => {
                self.master_fx.reset();
                self.start_at(at, from);
                self.run = run;
                true
            }
            Input::Stop => {
                self.stop();
                self.master_fx.reset();
                true
            }
            Input::Jump(section) => {
                if self.running && section < self.song.sections.len() {
                    self.jump = Some(section);
                    self.jump_placed = false;
                }
                true
            }
            Input::Loop(on) => {
                if on {
                    self.hold = self.running;
                    self.release = false;
                } else {
                    self.release();
                }
                true
            }
            Input::Queue { song, run, part_end } => {
                // Trop tard si l'enchaînement est déjà annoncé : la nouvelle
                // attendra la fin de la suivante.
                if let Some((old, ..)) = self.queued.replace((song, run, part_end)) {
                    self.retired = Some(old);
                }
                true
            }
            Input::Backings(backings) => {
                let old = core::mem::replace(&mut self.song.backings, backings);
                // Un fondu encore en cours : ses backings partent tout de
                // suite (libérés ici si la place est prise, cas extrême).
                self.retire_fading();
                self.fading = old;
                self.fade = if self.backing_on { BACKING_FADE } else { 0 };
                self.backing_on = self.running && !self.song.backings.is_empty();
                self.retire_fading();
                true
            }
            Input::Unqueue => {
                if !matches!(self.next, Next::Song(_)) {
                    self.retired = self.queued.take().map(|(song, ..)| song);
                }
                true
            }
            Input::Mute(tag, on) => {
                self.mute(tag, on);
                true
            }
            Input::Panic => {
                self.panic();
                self.master_fx.reset();
                true
            }
            Input::Stutter(Some(i)) => {
                if let Some(stutter) = STUTTERS.get(i as usize) {
                    let (at, frames) = self.next_grid(stutter.slice);
                    self.master_fx.stutter(i, at, frames);
                }
                true
            }
            Input::Stutter(None) => {
                self.master_fx.release(self.now);
                true
            }
            Input::Effect { at, event } => {
                if self.effects.len() == self.effects.capacity() {
                    return false;
                }
                self.effects.push((at, event));
                true
            }
            Input::TapeStop { beats } => {
                if self.running {
                    let tempo = self.song.sections[self.current.section].tempo;
                    let length = Timeline::new(self.sample_rate, tempo).sample_of_pulse(beats as u64 * PPQN);
                    self.master_fx.tape_stop(self.now, length, true);
                }
                true
            }
        }
    }

    /// Les backings effacés partent par [`Engine::take_retired`], dans une
    /// song vide (sans allocation), quand la place est libre.
    fn retire_fading(&mut self) {
        if self.fade == 0 && !self.fading.is_empty() && self.retired.is_none() {
            let song = Song { backings: core::mem::take(&mut self.fading), ..Song::default() };
            self.retired = Some(ReadySong { song, offsets: Vec::new() });
        }
    }

    /// La song remplacée par la dernière [`Input::Song`], à libérer hors du
    /// callback.
    pub fn take_retired(&mut self) -> Option<ReadySong> {
        self.retired.take()
    }

    /// Où en est la lecture.
    pub fn position(&self) -> Position {
        let (instance, next) = self.upcoming();
        let cur = self.current;
        Position {
            run: self.run,
            instance,
            section: self.current_section(),
            start: cur.start,
            end: cur.end,
            length: cur.end_pulse.map(|e| e - cur.pulse),
            next,
            looping: self.is_looping(),
        }
    }

    /// L'effet de scène en cours ([`Input::Stutter`], [`Input::TapeStop`]).
    pub fn effect(&self) -> Effect {
        self.master_fx.effect()
    }

    /// Prochain multiple de `grid` impulsions depuis le début de la section
    /// en cours (maintenant si rien ne joue), et la durée de `grid` à partir
    /// de là, en échantillons. Au tempo de la section en cours.
    fn next_grid(&self, grid: u64) -> (u64, u64) {
        let timeline = self.timeline();
        if !self.running {
            return (self.now, timeline.sample_of_pulse(grid));
        }
        let start = self.current.start;
        let pulse = timeline.pulse_ceil(self.now.saturating_sub(start)).div_ceil(grid) * grid;
        let at = timeline.sample_of_pulse(pulse);
        (start + at, timeline.sample_of_pulse(pulse + grid) - at)
    }

    /// Le temps de la section en cours (120 BPM si rien ne joue).
    fn timeline(&self) -> Timeline {
        let tempo = self.song.sections.get(self.current.section).filter(|_| self.running).map(|s| s.tempo);
        Timeline::new(self.sample_rate, tempo.unwrap_or(crate::Tempo::from_centi_bpm(12_000)))
    }

    /// Applique à l'échantillon `at` un effet programmé.
    fn apply_effect(&mut self, at: u64, event: EffectEvent) {
        match event {
            EffectEvent::Stutter(i) => {
                if let Some(stutter) = STUTTERS.get(i as usize) {
                    let frames = self.timeline().sample_of_pulse(stutter.slice);
                    self.master_fx.stutter(i, at, frames);
                }
            }
            EffectEvent::Release => self.master_fx.release(at),
            EffectEvent::TapeStop(length) => self.master_fx.tape_stop(at, length, false),
        }
    }

    pub fn bank(&self) -> &SampleBank {
        &self.bank
    }

    fn push_pending(&mut self, p: Pending) -> bool {
        if self.pending.len() == self.pending.capacity() {
            return false;
        }
        self.pending.push(p);
        true
    }

    /// Oublie les hits et notes en attente et coupe leurs voix.
    fn clear_hits(&mut self) {
        self.pending.clear();
        self.effects.clear();
        self.hit_voices.iter_mut().for_each(HitVoice::stop);
        self.synth_voices.iter_mut().for_each(SynthVoice::stop);
        self.orbits.reset();
    }

    /// Déclare les machines MIDI ; l'indice dans `outputs` est le port des
    /// messages envoyés à [`MidiSink::send`]. Au-delà de [`MAX_OUTPUTS`], ignorées.
    pub fn set_outputs(&mut self, outputs: &[Output]) {
        let outputs = &outputs[..outputs.len().min(MAX_OUTPUTS)];
        self.outputs = outputs.iter().map(|&config| OutputState { config, next_clock_pulse: 0, chained_pulse: 0 }).collect();
        self.machines_ahead = outputs.iter().map(|o| o.program_lead.max(o.clock_advance)).max().unwrap_or(0);
        self.update_lookahead();
    }

    /// Décide de la section suivante au moins `samples` avant la fin de la
    /// section en cours, pour qui prépare ses événements en avance.
    pub fn set_min_lookahead(&mut self, samples: u64) {
        self.min_lookahead = samples;
        self.update_lookahead();
    }

    fn update_lookahead(&mut self) {
        // Une marge pour que la décision tombe un bloc avant le premier envoi.
        self.lookahead = self.machines_ahead.max(self.min_lookahead) + self.sample_rate as u64 / 20;
    }

    /// Numéro de la section en cours depuis le départ (0, 1, 2… les
    /// boucles comptent) et ce qui la suit.
    pub fn upcoming(&self) -> (u32, Upcoming) {
        let next = match self.next {
            _ if !self.running => Upcoming::End,
            Next::Undecided => Upcoming::Undecided,
            Next::Section(inst) => Upcoming::Section(inst.section),
            Next::Song(_) => Upcoming::Song,
            Next::End => Upcoming::End,
        };
        (self.instances, next)
    }

    pub fn sample_rate(&self) -> u32 {
        self.sample_rate
    }

    pub fn now(&self) -> u64 {
        self.now
    }

    pub fn song(&self) -> &Song {
        &self.song
    }

    /// La song avance (ni arrêtée, ni finie).
    pub fn is_running(&self) -> bool {
        self.running
    }

    /// Il reste quelque chose à entendre : la song, le backing ou des voix.
    pub fn is_sounding(&self) -> bool {
        self.running
            || self.backing_on
            || !self.pending.is_empty()
            || self.hit_voices.iter().any(HitVoice::is_active)
            || self.synth_voices.iter().any(SynthVoice::is_active)
    }

    /// Section en cours, si la song avance.
    pub fn current_section(&self) -> Option<usize> {
        self.running.then_some(self.current.section)
    }

    /// Vrai si la section en cours boucle et qu'on ne l'a pas libérée.
    pub fn is_looping(&self) -> bool {
        self.running && (self.hold || self.song.sections.get(self.current.section).is_some_and(|s| s.looped)) && !self.release
    }

    /// Libère la section en boucle : la song continue après le tour en cours,
    /// ou le suivant si la décision est déjà prise (program changes envoyés).
    pub fn release(&mut self) {
        if self.is_looping() {
            self.release = true;
        }
    }

    /// Remplace la song (arrête la lecture). Alloue : à appeler hors du
    /// callback audio, sinon passer par [`Input::Song`].
    pub fn load(&mut self, song: Song) -> Song {
        self.swap(ReadySong::new(song, self.sample_rate)).song
    }

    /// Remplace la song sans allouer ; rend l'ancienne.
    fn swap(&mut self, ready: ReadySong) -> ReadySong {
        self.stop();
        self.fade = 0;
        self.current = Instance::default();
        let offsets = core::mem::replace(&mut self.offsets, ready.offsets);
        ReadySong { song: core::mem::replace(&mut self.song, ready.song), offsets }
    }

    /// Charge `song` et la joue tout de suite depuis le début.
    pub fn play(&mut self, song: Song) {
        self.load(song);
        self.start_at(self.now, 0);
    }

    /// Lance la song à l'échantillon absolu `start` (≥ maintenant), à partir
    /// de la section `from`. Les program changes en vigueur à cette section
    /// partent en avance, d'où l'intérêt de laisser un peu de silence avant.
    pub fn start_at(&mut self, start: u64, from: usize) {
        if from >= self.song.sections.len() {
            return;
        }
        let start = start.max(self.now);
        self.current = self.instance(from, start, 0);
        self.instances = 0;
        self.next = Next::Undecided;
        self.release = false;
        self.hold = false;
        self.jump = None;
        self.running = true;
        self.backing_on = !self.song.backings.is_empty();
        for o in &mut self.outputs {
            o.next_clock_pulse = 0;
        }
        // Le dernier program change de chaque sortie jusqu'à la section `from`.
        let mut programs: [Option<ProgramChange>; MAX_OUTPUTS] = [None; MAX_OUTPUTS];
        for section in &self.song.sections[..=from] {
            for pc in &section.programs {
                if let Some(slot) = programs.get_mut(pc.output as usize) {
                    *slot = Some(*pc);
                }
            }
        }
        for pc in programs.into_iter().flatten() {
            self.schedule_program(start, pc);
        }
    }

    /// Arrête tout et envoie un Stop MIDI aux machines qui reçoivent la clock.
    /// Des messages programmés, seuls les note-off restent, envoyés tout de
    /// suite : rien ne reste tenu sur les machines.
    pub fn stop(&mut self) {
        for slot in &mut self.scheduled {
            if let Some((_, output, message, tag)) = *slot {
                *slot = message.is_note_off().then_some((self.now, output, message, tag));
            }
        }
        let running = self.running;
        if running {
            self.schedule_stop(self.now, false);
        }
        for output in 0..self.outputs.len() {
            let released = self.release_held(output, 0);
            if running && self.outputs[output].config.release_retrig {
                self.retrigger(output, released, self.now);
            }
        }
        self.jump = None;
        self.hold = false;
        self.running = false;
        self.backing_on = false;
        self.next = Next::End;
        self.clear_hits();
    }

    /// Programme un message MIDI à l'échantillon absolu `sample` (envoyé dès que
    /// possible s'il est déjà passé). Faux si la file est pleine.
    pub fn schedule(&mut self, sample: u64, output: u8, message: Message) -> bool {
        self.schedule_tagged(sample, output, message, 0)
    }

    fn schedule_tagged(&mut self, sample: u64, output: u8, message: Message, tag: u8) -> bool {
        match self.scheduled.iter_mut().find(|s| s.is_none()) {
            Some(slot) => {
                *slot = Some((sample, output, message, tag));
                true
            }
            None => false,
        }
    }

    /// Voir [`Input::Mute`].
    fn mute(&mut self, tag: u8, on: bool) {
        if tag == 0 {
            return;
        }
        self.muted[tag as usize] = on;
        if on {
            for (sample, _, message, t) in self.scheduled.iter_mut().flatten() {
                if *t == tag && message.is_note_off() {
                    *sample = self.now;
                }
            }
        }
    }

    /// Fin de la section en cours si une autre partie suit (autre section,
    /// fin de la song ou song qui enchaîne) ; pas pour une section qui boucle.
    fn part_end(&self) -> Option<u64> {
        let end = self.current.end.filter(|_| self.running)?;
        match self.next {
            Next::Section(next) if next.section == self.current.section => None,
            Next::Undecided => None,
            _ => Some(end),
        }
    }

    /// Envoie les messages programmés que `due(sortie, échantillon)` désigne,
    /// et tient le compte des notes tenues.
    fn drain_scheduled(&mut self, due: impl Fn(u8, u64) -> bool) {
        let now = self.now;
        for i in 0..self.scheduled.len() {
            let Some((sample, output, message, tag)) = self.scheduled[i] else { continue };
            if !due(output, sample) {
                continue;
            }
            self.scheduled[i] = None;
            if !self.retrig_due(output, tag, &message) {
                continue;
            }
            if !self.muted[tag as usize] || message.is_note_off() {
                self.events.push(sample.saturating_sub(now) as u32, output, message);
                self.track(output, sample, &message);
            }
        }
    }

    /// Décide si un message programmé part, du point de vue des retrigs : le
    /// retrig ne part que si rien ne joue sur son canal (une note de la
    /// partie suivante a déjà relancé la piste), et son note-off que si
    /// aucune vraie note n'est partie sur ce canal depuis (il la couperait).
    /// Les autres messages partent toujours.
    fn retrig_due(&mut self, output: u8, tag: u8, message: &Message) -> bool {
        let o = output as usize;
        if o >= MAX_OUTPUTS {
            return true;
        }
        let key = message.note_on_key().or_else(|| message.note_off_key());
        let Some((channel, _)) = key else { return true };
        let bit = 1u16 << channel;
        if tag != RETRIG {
            if message.note_on_key().is_some() {
                self.retrig_on[o] &= !bit;
            }
            return true;
        }
        if message.note_on_key().is_some() {
            if self.held[o][channel as usize] != 0 {
                return false;
            }
            self.retrig_on[o] |= bit;
            true
        } else {
            let due = self.retrig_on[o] & bit != 0;
            self.retrig_on[o] &= !bit;
            due
        }
    }

    /// Tient le compte des notes tenues. Le note-off d'une note qui part est
    /// le premier programmé pour elle ensuite.
    fn track(&mut self, output: u8, at: u64, message: &Message) {
        let o = output as usize;
        if o >= MAX_OUTPUTS {
            return;
        }
        if let Some((channel, note)) = message.note_on_key() {
            self.held[o][channel as usize] |= 1 << note;
            let key = Some((channel, note));
            let off = (0..self.scheduled.len())
                .filter(|&i| self.scheduled[i].is_some_and(|(t, out, m, _)| out == output && t >= at && m.note_off_key() == key))
                .min_by_key(|&i| self.scheduled[i].map_or(u64::MAX, |(t, ..)| t));
            self.off_slot[o][channel as usize][note as usize] = off.map_or(NO_SLOT, |i| i as u16);
        } else if let Some((channel, note)) = message.note_off_key() {
            self.held[o][channel as usize] &= !(1 << note);
            self.off_slot[o][channel as usize][note as usize] = NO_SLOT;
        }
    }

    /// Note-off à la trame `frame` du bloc pour chaque note tenue sur
    /// `output`. Le note-off programmé de chacune est retiré : plus tard, il
    /// couperait la même note rejouée entre-temps. Rend, par canal, la
    /// dernière note relâchée ([`NO_NOTE`] : aucune).
    fn release_held(&mut self, output: usize, frame: u32) -> [u8; 16] {
        let mut released = [NO_NOTE; 16];
        if output >= MAX_OUTPUTS {
            return released;
        }
        for channel in 0..16u8 {
            let mut notes = self.held[output][channel as usize];
            while notes != 0 {
                let note = notes.trailing_zeros() as u8;
                notes &= notes - 1;
                let slot = core::mem::replace(&mut self.off_slot[output][channel as usize][note as usize], NO_SLOT);
                if let Some(s) = self.scheduled.get_mut(slot as usize)
                    && s.is_some_and(|(_, o, m, _)| o as usize == output && m.note_off_key() == Some((channel, note)))
                {
                    *s = None;
                }
                self.events.push(frame, output as u8, Message::note_off(channel, note));
                released[channel as usize] = note;
            }
            self.held[output][channel as usize] = 0;
        }
        self.retrig_on[output] = 0;
        released
    }

    /// Contournement d'un défaut du Model:Cycles (OS 1.13) : une note reçue
    /// en MIDI et encore tenue au Stop ou au changement de pattern peut
    /// bourdonner sans fin, malgré son note-off envoyé avant le Stop ou le
    /// tick (même 150 ms plus tôt) et malgré les CC 120 (All Sound Off) et
    /// 123 (All Notes Off). Seul un nouveau trig sur la piste la coupe : la
    /// note relâchée de chaque canal est donc rejouée `RETRIG_DELAY_MS` après
    /// le Stop ou le tick (`at`), pendant `RETRIG_LENGTH_MS`, à peine audible.
    ///
    /// Le retrig ne doit pas gêner la partie qui suit : voir
    /// [`Engine::retrig_due`].
    fn retrigger(&mut self, output: usize, released: [u8; 16], at: u64) {
        let ms = |ms: u64| ms * u64::from(self.sample_rate) / 1000;
        let on = at + ms(RETRIG_DELAY_MS);
        let off = on + ms(RETRIG_LENGTH_MS);
        for (channel, &note) in released.iter().enumerate() {
            if note != NO_NOTE {
                let channel = channel as u8;
                self.schedule_tagged(on, output as u8, Message::note_on(channel, note, RETRIG_VELOCITY), RETRIG);
                self.schedule_tagged(off, output as u8, Message::note_off(channel, note), RETRIG);
            }
        }
    }

    /// Voir [`Input::Panic`].
    fn panic(&mut self) {
        let running = self.running;
        self.stop();
        if !running {
            self.schedule_stop(self.now, false);
        }
        self.held = [[0; 16]; MAX_OUTPUTS];
        self.off_slot = [[[NO_SLOT; 128]; 16]; MAX_OUTPUTS];
        self.retrig_on = [0; MAX_OUTPUTS];
        for output in 0..self.outputs.len() as u8 {
            for channel in 0..16 {
                self.schedule(self.now, output, Message::control_change(channel, midi::ALL_NOTES_OFF, 0));
            }
        }
    }

    fn schedule_program(&mut self, section_start: u64, pc: ProgramChange) {
        let Some(o) = self.outputs.get(pc.output as usize) else {
            return;
        };
        let at = section_start.saturating_sub(o.config.program_lead);
        self.schedule(at, pc.output, Message::program_change(pc.channel, pc.program));
    }

    /// Stop à `sample`, avancé comme la clock de chaque machine si `advance`.
    fn schedule_stop(&mut self, sample: u64, advance: bool) {
        for i in 0..self.outputs.len() {
            let o = self.outputs[i].config;
            if o.clock {
                let at = if advance { sample.saturating_sub(o.clock_advance) } else { sample };
                self.schedule(at, i as u8, Message::realtime(midi::STOP));
            }
        }
    }

    fn instance(&self, section: usize, start: u64, pulse: u64) -> Instance {
        let s = &self.song.sections[section];
        Instance {
            section,
            start,
            pulse,
            backing: self.offsets[section],
            end: s.samples(self.sample_rate).map(|d| start + d),
            end_pulse: s.pulses().map(|p| pulse + p),
        }
    }

    /// Choisit la section qui suit celle en cours et programme ses program
    /// changes.
    fn decide_next(&mut self) {
        let cur = self.current;
        let (Some(end), Some(end_pulse)) = (cur.end, cur.end_pulse) else {
            return;
        };
        let section = &self.song.sections[cur.section];
        let next = if self.queued.as_ref().is_some_and(|(.., part_end)| *part_end) {
            (self.release, self.hold, self.jump) = (false, false, None);
            None
        } else if let Some(to) = self.jump.take() {
            (self.release, self.hold) = (false, false);
            Some(to)
        } else if (section.looped || self.hold) && !self.release {
            Some(cur.section)
        } else {
            (self.release, self.hold) = (false, false);
            Some(cur.section + 1).filter(|i| *i < self.song.sections.len())
        };
        let Some(i) = next else {
            self.next = Next::End;
            // Stop, puis Start de la song qui enchaîne : les machines se
            // recalent, comme le `resync_on_advance` d'elektron_player.
            self.schedule_stop(end, true);
            self.chain(end);
            return;
        };
        let inst = self.instance(i, end, end_pulse);
        self.next = Next::Section(inst);
        if i != cur.section {
            for k in 0..self.song.sections[i].programs.len() {
                let pc = self.song.sections[i].programs[k];
                self.schedule_program(inst.start, pc);
            }
        }
    }

    /// Annonce la song en attente à `end` : sa première section et ses
    /// program changes.
    fn chain(&mut self, end: u64) {
        let Some((ready, ..)) = &self.queued else { return };
        let Some(first) = ready.song.sections.first() else { return };
        let inst = Instance {
            section: 0,
            start: end,
            pulse: 0,
            backing: ready.offsets[0],
            end: first.samples(self.sample_rate).map(|d| end + d),
            end_pulse: first.pulses(),
        };
        for k in 0..first.programs.len() {
            let pc = self.queued.as_ref().map(|(r, ..)| r.song.sections[0].programs[k]);
            if let Some(pc) = pc {
                self.schedule_program(end, pc);
            }
        }
        for o in &mut self.outputs {
            o.chained_pulse = 0;
        }
        self.next = Next::Song(inst);
    }

    /// Avance la fin de la section en cours à la première barre de mesure
    /// qu'on peut encore annoncer à temps (program changes compris) ; si la
    /// section finit avant, le saut se fait à sa fin.
    fn place_jump(&mut self, block_end: u64) {
        self.jump_placed = true;
        let cur = &mut self.current;
        let tempo = self.song.sections[cur.section].tempo;
        let timeline = Timeline::new(self.sample_rate, tempo);
        let earliest = timeline.pulse_ceil((block_end + self.lookahead).saturating_sub(cur.start));
        let bar = earliest.div_ceil(BAR_PULSES) * BAR_PULSES;
        if cur.end_pulse.is_none_or(|e| cur.pulse + bar < e) {
            cur.end_pulse = Some(cur.pulse + bar);
            cur.end = Some(cur.start + timeline.sample_of_pulse(bar));
        }
    }

    /// Passe à la section suivante, ou finit la song.
    fn advance(&mut self) {
        if matches!(self.next, Next::Undecided) {
            self.decide_next();
        }
        match self.next {
            Next::Section(inst) => {
                self.current = inst;
                self.instances += 1;
                self.next = Next::Undecided;
            }
            Next::Song(inst) => {
                let Some((ready, run, _)) = self.queued.take() else {
                    self.next = Next::End;
                    return self.advance();
                };
                // Les voix de l'ancienne finissent de sonner ; sa song attend
                // d'être libérée hors du callback.
                let offsets = core::mem::replace(&mut self.offsets, ready.offsets);
                let song = core::mem::replace(&mut self.song, ready.song);
                self.retired = Some(ReadySong { song, offsets });
                self.fade = 0;
                self.current = inst;
                (self.instances, self.run, self.next) = (0, run, Next::Undecided);
                (self.release, self.hold, self.jump) = (false, false, None);
                self.backing_on = !self.song.backings.is_empty();
                for o in &mut self.outputs {
                    o.next_clock_pulse = o.chained_pulse;
                }
            }
            Next::End | Next::Undecided => {
                self.running = false;
                self.backing_on = false;
                self.next = Next::End;
            }
        }
    }

    /// Échantillon absolu de l'impulsion absolue `pulse`, si elle tombe dans la
    /// section en cours ou dans la suivante déjà décidée.
    fn sample_of_pulse(&self, pulse: u64) -> Option<u64> {
        let next = match self.next {
            Next::Section(inst) => Some(inst),
            _ => None,
        };
        [Some(self.current), next].into_iter().flatten().find_map(|inst| {
            if pulse < inst.pulse || inst.end_pulse.is_some_and(|e| pulse >= e) {
                return None;
            }
            let tempo = self.song.sections[inst.section].tempo;
            Some(inst.start + Timeline::new(self.sample_rate, tempo).sample_of_pulse(pulse - inst.pulse))
        })
    }

    /// Calcule un bloc sans sortie MIDI.
    pub fn process(&mut self, out: &mut [f32]) {
        self.process_with_midi(out, &mut NoMidi);
    }

    /// Calcule un bloc, tous bus de mix confondus. `out` est stéréo
    /// entrelacé ; il est écrasé. Les messages MIDI du bloc partent vers
    /// `midi`, horodatés. N'alloue rien.
    pub fn process_with_midi(&mut self, out: &mut [f32], midi: &mut impl MidiSink) {
        let frames = out.len() / 2;
        self.process_lanes(out, frames, &[], midi);
    }

    /// Calcule un bloc de `frames` trames dans `out` : un tampon stéréo
    /// entrelacé par bus de mix, à la suite (un bus de plus que ceux de
    /// `out` tombe dans le premier) ; il est écrasé. Les `inputs` (mono, au
    /// moins `frames` trames chacune) s'ajoutent à leur bus, sans
    /// `master_gain`. N'alloue rien.
    pub fn process_lanes(&mut self, out: &mut [f32], frames: usize, inputs: &[&[f32]], midi: &mut impl MidiSink) {
        out.fill(0.0);
        let mut lanes = Lanes::new(out, frames);
        let end = self.now + frames as u64;
        self.collect_midi(end);
        self.events.flush(midi);

        // Bus des entrées à partir de chaque trame (les sections en décident).
        let mut routes = [(0usize, [NO_LANE; MAX_INPUTS]); 4];
        let mut changes = 1;
        routes[0].1 = self.input_routes();

        // La song peut démarrer, changer de section ou finir au milieu du bloc.
        let mut t = self.now.max(self.current.start);
        while t < end {
            if self.running && self.current.end == Some(t) {
                self.advance();
                let r = self.input_routes();
                if r != routes[changes - 1].1 && changes < routes.len() {
                    routes[changes] = ((t - self.now) as usize, r);
                    changes += 1;
                }
                continue;
            }
            let segment_end = match (self.running, self.current.end) {
                (true, Some(e)) => e.min(end),
                _ => end,
            };
            self.render(t, segment_end, &mut lanes);
            t = segment_end;
        }
        self.render_hits(end, &mut lanes);
        self.retire_fading();
        if self.master_gain != 1.0 {
            lanes.all().iter_mut().for_each(|v| *v *= self.master_gain);
        }
        for (k, (from, route)) in routes[..changes].iter().enumerate() {
            let to = routes.get(k + 1).filter(|_| k + 1 < changes).map_or(frames, |r| r.0);
            for (input, &lane) in inputs.iter().zip(route) {
                if lane == NO_LANE {
                    continue;
                }
                for (frame, x) in lanes.get(lane as usize, *from, to).as_chunks_mut::<2>().0.iter_mut().zip(&input[*from..to]) {
                    frame[0] += x;
                    frame[1] += x;
                }
            }
        }
        let count = lanes.count();
        duck::apply(&self.song.ducks, &mut self.ducking, lanes.all(), frames, count, self.sample_rate);
        self.apply_gains(&mut lanes, frames, count);
        // Les effets programmés coupent le bloc là où ils tombent.
        let mut from = 0;
        loop {
            let due = self.effects.iter().enumerate().filter(|(_, e)| e.0 < end).min_by_key(|(_, e)| e.0).map(|(i, _)| i);
            let to = due.map_or(frames, |i| (self.effects[i].0.saturating_sub(self.now) as usize).max(from));
            let stopped = self.master_fx.process(&mut lanes, self.now, from, to);
            from = to;
            if stopped && self.running {
                // Fin du cassette stop : la lecture s'arrête (Stop aux
                // machines) et les effets programmés partent avec.
                self.stop();
                continue;
            }
            let Some(i) = due else { break };
            let (_, event) = self.effects.remove(i);
            self.apply_effect(self.now + from as u64, event);
        }
        self.now = end;
    }

    /// Volume de chaque bus (`song(…).gain(…)`). Un changement (autre
    /// morceau, réévaluation) glisse sur le bloc : pas de clic.
    fn apply_gains(&mut self, lanes: &mut Lanes, frames: usize, count: usize) {
        for (lane, now) in self.gains.iter_mut().enumerate().take(count) {
            let target = self.song.gains.0[lane];
            if *now == 1.0 && target == 1.0 {
                continue;
            }
            let step = (target - *now) / frames as f32;
            for (i, frame) in lanes.get(lane, 0, frames).as_chunks_mut::<2>().0.iter_mut().enumerate() {
                let g = *now + step * (i + 1) as f32;
                frame[0] *= g;
                frame[1] *= g;
            }
            *now = target;
        }
    }

    /// Gain appliqué à chaque bus par son duck au dernier bloc, au plus
    /// bas (1 : rien de baissé).
    pub fn duck_gains(&self) -> [f32; LANES] {
        core::array::from_fn(|i| self.ducking[i].min_gain)
    }

    /// Bus de chaque entrée audio maintenant.
    fn input_routes(&self) -> [u8; MAX_INPUTS] {
        let section = self.song.sections.get(self.current.section).filter(|_| self.running);
        section.and_then(|s| s.inputs).unwrap_or(self.input_lanes)
    }

    /// Ajoute dans les bus les stems des échantillons `[t0, t1)`, tous dans la
    /// même section.
    fn render(&mut self, t0: u64, t1: u64, lanes: &mut Lanes) {
        let (from, to) = ((t0 - self.now) as usize, (t1 - self.now) as usize);
        let Engine { song, current, backing_on, backing_gain, fading, fade, .. } = self;
        let inst = *current;
        if song.sections.get(inst.section).is_none() {
            return;
        }
        if *backing_on {
            let pos = (inst.backing + (t0 - inst.start)) as usize;
            for backing in &song.backings {
                add_backing(lanes.get(backing.lane as usize, from, to), backing, pos, *backing_gain, *fade, true);
            }
            if *fade > 0 {
                for backing in fading.iter() {
                    add_backing(lanes.get(backing.lane as usize, from, to), backing, pos, *backing_gain, *fade, false);
                }
                *fade = fade.saturating_sub((to - from) as u32);
            }
        }
    }

    /// Joue les hits et notes qui tombent avant `end` et fait sonner leurs
    /// voix sur tout le bloc, à travers les orbits, par tranches de
    /// [`CHUNK`] trames.
    fn render_hits(&mut self, end: u64, lanes: &mut Lanes) {
        let frames = (end - self.now) as usize;
        let mut chunk = 0;
        while chunk < frames {
            let chunk_end = (chunk + CHUNK).min(frames);
            let abs_end = self.now + chunk_end as u64;
            let mut cursor = chunk;
            loop {
                // Le plus tôt d'abord ; à égalité, l'ordre d'arrivée.
                let due = self
                    .pending
                    .iter()
                    .enumerate()
                    .filter(|(_, p)| p.at() < abs_end.min(end))
                    .min_by_key(|(_, p)| p.at())
                    .map(|(i, _)| i);
                let Some(i) = due else { break };
                let p = self.pending.remove(i);
                if self.muted[p.tag() as usize] {
                    continue;
                }
                let frame = (p.at().saturating_sub(self.now) as usize).max(cursor);
                self.render_voices(cursor - chunk, frame - chunk);
                cursor = frame;
                self.triggered += 1;
                let at = self.now + frame as u64;
                match p {
                    Pending::Hit(hit) => self.trigger_hit(&hit, at),
                    Pending::Note(note) => self.trigger_note(&note, at),
                }
            }
            self.render_voices(cursor - chunk, chunk_end - chunk);
            let t0 = self.now + chunk as u64;
            let Orbits { orbits, inputs } = &mut self.orbits;
            for (orbit, input) in orbits.iter_mut().zip(inputs.iter_mut()) {
                orbit.render(input, t0, lanes, chunk, chunk_end - chunk);
            }
            chunk = chunk_end;
        }
    }

    /// Fait sonner toutes les voix sur les trames `from..to` de la tranche.
    fn render_voices(&mut self, from: usize, to: usize) {
        if from == to {
            return;
        }
        let inputs = &mut self.orbits.inputs;
        for v in &mut self.hit_voices {
            v.render(&self.bank, self.sample_rate, inputs, from, to);
        }
        for v in &mut self.synth_voices {
            v.render(&self.bank, self.sample_rate, inputs, from, to);
        }
    }

    /// Ce qu'une voix qui part change dans les orbits : réglages de délai et
    /// de réverb du sien, sidechain des autres.
    fn apply_sends(&mut self, fx: &crate::fx::Fx, at: u64) {
        let sends = &fx.sends;
        self.orbits.orbits[sends.orbit as usize].configure(sends, self.sample_rate);
        if let Some(duck) = &sends.duck {
            for (i, orbit) in self.orbits.orbits.iter_mut().enumerate() {
                if duck.orbits & (1 << i) != 0 {
                    orbit.duck(at, duck, self.sample_rate);
                }
            }
        }
    }

    fn trigger_hit(&mut self, hit: &Hit, at: u64) {
        self.apply_sends(&hit.fx, at);
        if hit.cut != 0 {
            self.hit_voices.iter_mut().filter(|v| v.cut() == hit.cut).for_each(HitVoice::stop);
        }
        let voices = &mut self.hit_voices;
        let i = voices.iter().position(|v| !v.is_active()).unwrap_or_else(|| {
            // Toutes occupées : la plus ancienne laisse sa place.
            (0..voices.len()).min_by_key(|&i| voices[i].age()).unwrap_or(0)
        });
        voices[i].trigger(hit, &self.bank, self.triggered);
    }

    fn trigger_note(&mut self, note: &Note, at: u64) {
        self.apply_sends(&note.fx, at);
        let voices = &mut self.synth_voices;
        let i = voices
            .iter()
            .position(|v| !v.is_active())
            .unwrap_or_else(|| (0..voices.len()).min_by_key(|&i| voices[i].age()).unwrap_or(0));
        voices[i].trigger(note, self.sample_rate, self.triggered);
    }

    /// Messages programmés et clock qui tombent avant `end`.
    fn collect_midi(&mut self, end: u64) {
        if self.running && self.jump.is_some() && !self.jump_placed && matches!(self.next, Next::Undecided) {
            self.place_jump(end);
        }
        // Décide de la suite assez tôt pour envoyer les program changes à temps.
        if self.running
            && matches!(self.next, Next::Undecided)
            && self.current.end.is_some_and(|e| end + self.lookahead >= e)
        {
            self.decide_next();
        }
        let now = self.now;
        let frame = |sample: u64| sample.saturating_sub(now) as u32;
        // Fin de partie dans ce bloc : les notes encore tenues sur chaque
        // machine sont relâchées à son avance, au même instant que son Stop
        // ou le tick où elle change de pattern mais avant eux (voir
        // `Message::rank`), et avant les notes de la suite.
        let mut release = [None; MAX_OUTPUTS];
        if let Some(boundary) = self.part_end() {
            for (i, o) in self.outputs.iter().enumerate() {
                let at = boundary.saturating_sub(o.config.clock_advance);
                if (now..end).contains(&at) {
                    release[i] = Some(at);
                }
            }
        }
        self.drain_scheduled(|output, sample| sample < release[output as usize].unwrap_or(end).min(end));
        for (i, at) in release.iter().enumerate() {
            if let Some(at) = *at {
                let released = self.release_held(i, frame(at));
                if self.outputs[i].config.release_retrig {
                    self.retrigger(i, released, at);
                }
            }
        }
        self.drain_scheduled(|_, sample| sample < end);
        if !self.running {
            return;
        }
        for i in 0..self.outputs.len() {
            let o = self.outputs[i];
            if !o.config.clock {
                continue;
            }
            let mut pulse = o.next_clock_pulse;
            while let Some(sample) = self.sample_of_pulse(pulse) {
                let sample = sample.saturating_sub(o.config.clock_advance);
                if sample >= end {
                    break;
                }
                if pulse == 0 {
                    self.events.push(frame(sample), i as u8, Message::realtime(midi::START));
                }
                self.events.push(frame(sample), i as u8, Message::realtime(midi::CLOCK));
                pulse += MIDI_CLOCK_PULSES;
            }
            self.outputs[i].next_clock_pulse = pulse;
            // La song qui enchaîne : sa clock part en avance, comme le son.
            if let (Next::Song(inst), Some((ready, ..))) = (self.next, &self.queued) {
                let timeline = Timeline::new(self.sample_rate, ready.song.sections[0].tempo);
                let mut pulse = self.outputs[i].chained_pulse;
                while inst.end_pulse.is_none_or(|e| pulse < e) {
                    let sample = (inst.start + timeline.sample_of_pulse(pulse)).saturating_sub(o.config.clock_advance);
                    if sample >= end {
                        break;
                    }
                    if pulse == 0 {
                        self.events.push(frame(sample), i as u8, Message::realtime(midi::START));
                    }
                    self.events.push(frame(sample), i as u8, Message::realtime(midi::CLOCK));
                    pulse += MIDI_CLOCK_PULSES;
                }
                self.outputs[i].chained_pulse = pulse;
            }
        }
    }
}


/// Fondu enchaîné des backings remixés ([`Input::Backings`]), en trames.
const BACKING_FADE: u32 = 1024;

/// Ajoute un backing à `out` à partir de la trame `pos`. Pendant un fondu
/// (`fade` trames restantes), le nouveau (`incoming`) monte, l'ancien descend.
fn add_backing(out: &mut [f32], backing: &Backing, pos: usize, gain: f32, fade: u32, incoming: bool) {
    let n = (out.len() / 2).min(backing.sample.frames().saturating_sub(pos));
    for (i, frame) in out.as_chunks_mut::<2>().0.iter_mut().take(n).enumerate() {
        let old = fade.saturating_sub(i as u32) as f32 / BACKING_FADE as f32;
        let g = gain * if incoming { 1.0 - old } else { old };
        let (l, r) = backing.sample.frame(pos + i);
        frame[0] += l * g;
        frame[1] += r * g;
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::clock::Tempo;
    use crate::fx::{Fx, Sends};
    use crate::sample::Sample;
    use crate::song::Section;
    use crate::duck::Ducks;
    use alloc::string::String;
    use alloc::vec;

    const BPM120: Tempo = Tempo::from_centi_bpm(12_000);

    fn bank() -> SampleBank {
        let mut bank = SampleBank::default();
        // Un « clic » de 3 trames, facile à repérer.
        bank.add(Sample::new(1, vec![1.0, 0.5, 0.25]));
        bank
    }

    fn render(e: &mut Engine, block: usize, frames: usize) -> Vec<f32> {
        let mut out = vec![0.0; 2 * frames];
        for chunk in out.chunks_mut(2 * block) {
            e.process(chunk);
        }
        out
    }

    /// Message reçu : (échantillon absolu, port, octets).
    type Event = (u64, u8, Vec<u8>);

    struct Log {
        block_start: u64,
        events: Vec<Event>,
    }

    impl MidiSink for Log {
        fn send(&mut self, port: u8, frame: u32, message: &Message) {
            self.events.push((self.block_start + frame as u64, port, message.bytes().to_vec()));
        }
    }

    fn run(e: &mut Engine, block: usize, frames: usize, mut each: impl FnMut(&mut Engine)) -> (Log, Vec<f32>) {
        let mut log = Log { block_start: 0, events: Vec::new() };
        let mut audio = vec![0.0; 2 * frames];
        for chunk in audio.chunks_mut(2 * block) {
            each(e);
            log.block_start = e.now();
            e.process_with_midi(chunk, &mut log);
        }
        (log, audio)
    }

    /// Démarrage à 4800 (0,1 s), program change 4800 échantillons avant,
    /// arrêt à 30 000. Un clic à 4800, un à 28 800, et un à 31 000 que
    /// l'arrêt efface.
    fn run_with_clock(block: usize, advance: u64) -> (Vec<Event>, Vec<f32>) {
        let mut e = Engine::new(48_000, bank());
        e.set_outputs(&[Output { clock: true, clock_advance: advance, program_lead: 4800, ..Output::default() }]);
        let pc = ProgramChange { output: 0, channel: 9, program: 105 };
        let mut song = Song::endless("t", BPM120);
        song.sections[0].programs.push(pc);
        e.load(song);
        e.start_at(4800, 0);
        for at in [4800, 28_800, 31_000] {
            e.input(Input::Hit(Hit::new(at, 0)));
        }
        let (log, audio) = run(&mut e, block, 32_000, |e| {
            if e.now() >= 30_000 && e.is_running() {
                e.stop();
            }
        });
        (log.events, audio)
    }

    #[test]
    fn clock_start_and_program_change_are_sample_accurate() {
        let (events, audio) = run_with_clock(128, 0);
        assert_eq!(events[0], (0, 0, vec![0xC9, 105]));
        assert_eq!(events[1], (4800, 0, vec![0xFA]));
        // 120 BPM, 24 PPQN : une clock toutes les 1000 échantillons.
        let clocks: Vec<u64> = events.iter().filter(|e| e.2 == [0xF8]).map(|e| e.0).collect();
        assert_eq!(clocks[..3], [4800, 5800, 6800]);
        assert_eq!(*clocks.last().unwrap(), 29_800);
        let stop = events.iter().find(|e| e.2 == [0xFC]).unwrap().0;
        assert!((30_000..30_128).contains(&stop));
        // Le premier clic tombe avec le Start, au milieu d'un bloc ; rien
        // après l'arrêt.
        let first = audio.iter().step_by(2).position(|v| *v != 0.0).unwrap();
        assert_eq!(first, 4800);
        assert_eq!(audio.iter().step_by(2).skip(28_800 + 3).find(|v| **v != 0.0), None);
    }

    #[test]
    fn clock_does_not_depend_on_block_size_and_honours_advance() {
        let reference = run_with_clock(32_000, 300);
        assert_eq!(reference.0[1], (4500, 0, vec![0xFA]));
        for block in [1, 64, 100, 256] {
            let (events, audio) = run_with_clock(block, 300);
            // La référence, en un seul bloc, ne passe jamais par l'arrêt.
            let clocks = |ev: &Vec<Event>| ev.iter().filter(|e| e.0 < 30_000 && e.2 != [0xFC]).cloned().collect::<Vec<_>>();
            assert_eq!(clocks(&events), clocks(&reference.0), "bloc {block}");
            assert_eq!(audio[..2 * 28_000], reference.1[..2 * 28_000], "bloc {block}");
        }
    }

    fn section(tempo: Tempo, beats: u32, programs: Vec<ProgramChange>) -> Section {
        Section { name: String::new(), tempo, beats: Some(beats), looped: false, programs, inputs: None }
    }

    #[test]
    fn tempo_change_keeps_clock_then_song_ends() {
        let pc = ProgramChange { output: 1, channel: 9, program: 7 };
        // 2 noires à 120 BPM (48 000 éch.), puis 2 noires à 60 BPM (96 000).
        let song = Song {
            name: "test".into(),
            sections: vec![section(BPM120, 2, vec![]), section(Tempo::from_bpm(60.0), 2, vec![pc])],
            backings: Vec::new(),
            ducks: Default::default(),
            gains: Default::default(),
        };
        for block in [128, 1000] {
            let mut e = Engine::new(48_000, bank());
            e.set_outputs(&[Output { clock: true, ..Output::default() }, Output { program_lead: 1000, ..Output::default() }]);
            e.play(song.clone());
            let (log, _) = run(&mut e, block, 160_000, |_| {});
            assert!(log.events.contains(&(47_000, 1, vec![0xC9, 7])));
            let clocks: Vec<u64> = log.events.iter().filter(|e| e.2 == [0xF8]).map(|e| e.0).collect();
            assert_eq!(clocks.len(), 4 * 24);
            assert_eq!(clocks[47..50], [47_000, 48_000, 50_000]);
            assert!(log.events.contains(&(144_000, 0, vec![0xFC])));
            assert!(!e.is_running() && !e.is_sounding());
        }
    }

    #[test]
    fn upcoming_follows_decisions_and_min_lookahead() {
        let mut e = Engine::new(48_000, bank());
        e.set_min_lookahead(10_000);
        let mut first = section(BPM120, 1, vec![]);
        first.looped = true;
        e.play(Song { name: "t".into(), sections: vec![first, section(BPM120, 1, vec![])], backings: Vec::new(), ducks: Default::default(), gains: Default::default() });
        let mut seen = Vec::new();
        run(&mut e, 1000, 80_000, |e| {
            if e.now() == 30_000 {
                e.release();
            }
            if seen.last().map(|s: &(u64, _)| s.1) != Some(e.upcoming()) {
                seen.push((e.now(), e.upcoming()));
            }
        });
        // Vu avant chaque bloc de 1000. Décision 10 000 + 2 400 échantillons
        // avant la fin d'une section de 24 000.
        assert_eq!(
            seen,
            [
                (0, (0, Upcoming::Undecided)),
                (12_000, (0, Upcoming::Section(0))),
                (25_000, (1, Upcoming::Undecided)),
                (36_000, (1, Upcoming::Section(1))),
                (49_000, (2, Upcoming::Undecided)),
                (60_000, (2, Upcoming::End)),
            ]
        );
    }

    #[test]
    fn looped_section_repeats_backing_until_released() {
        let mut e = Engine::new(48_000, bank());
        let mut first = section(BPM120, 1, vec![]);
        first.looped = true;
        // Le backing vaut sa propre position : on lit où en est la lecture.
        let ramp: Vec<f32> = (0..100_000).map(|i| i as f32).collect();
        e.play(Song {
            name: "test".into(),
            sections: vec![first, section(BPM120, 1, vec![])],
            backings: vec![crate::Backing { lane: 0, sample: Sample::new(1, ramp) }],
            ducks: Default::default(),
            gains: Default::default(),
        });
        let (_, audio) = run(&mut e, 1000, 100_000, |e| {
            if e.now() == 60_000 {
                e.release();
            }
        });
        let at = |i: usize| audio[2 * i];
        assert_eq!(at(10_000), 10_000.0);
        // Deuxième et troisième tours de la section en boucle.
        assert_eq!(at(30_000), 6_000.0);
        assert_eq!(at(50_000), 2_000.0);
        // Libérée pendant le troisième tour : la section 2 suit, puis la fin,
        // qui arrête aussi le backing.
        assert_eq!(at(72_000), 24_000.0);
        assert_eq!(at(95_999), 47_999.0);
        assert_eq!(at(96_000), 0.0);
        assert!(!e.is_running() && !e.is_sounding());
    }

    #[test]
    fn remixed_backings_crossfade_at_the_same_position() {
        let mut e = Engine::new(48_000, bank());
        // Ancien mix : la position ; nouveau : la position × 2.
        let ramp = |k: f32| Sample::new(1, (0..100_000).map(|i| i as f32 * k).collect());
        e.play(Song {
            name: "test".into(),
            sections: vec![section(BPM120, 4, vec![])],
            backings: vec![crate::Backing { lane: 0, sample: ramp(1.0) }],
            ducks: Default::default(),
            gains: Default::default(),
        });
        let mut new = Some(vec![crate::Backing { lane: 0, sample: ramp(2.0) }]);
        let (_, audio) = run(&mut e, 1000, 20_000, |e| {
            if e.now() == 10_000 {
                e.input(Input::Backings(new.take().unwrap()));
            }
        });
        let at = |i: usize| audio[2 * i];
        assert_eq!(at(9_999), 9_999.0);
        // Au milieu du fondu, moitié de chaque ; ensuite, le nouveau seul.
        let mid = 10_000 + BACKING_FADE as usize / 2;
        assert!((at(mid) - mid as f32 * 1.5).abs() < 1.0, "{}", at(mid));
        assert_eq!(at(15_000), 30_000.0);
        let retired = e.take_retired().expect("anciens backings à libérer");
        assert_eq!(retired.song.backings.len(), 1);
    }

    /// Trois sections de 8 noires (4 s à 120 BPM), sans pattern, chacune avec
    /// son program change.
    fn three_parts() -> Song {
        let pc = |program| vec![ProgramChange { output: 0, channel: 0, program }];
        Song {
            name: "t".into(),
            sections: (0..3).map(|i| section(BPM120, 8, pc(i as u8))).collect(),
            backings: Vec::new(),
            ducks: Default::default(),
            gains: Default::default(),
        }
    }

    #[test]
    fn queued_song_chains_without_gap_and_resyncs_the_machines() {
        let mut e = Engine::new(48_000, bank());
        e.set_outputs(&[Output { clock: true, clock_advance: 300, program_lead: 4800, ..Output::default() }]);
        let pc = vec![ProgramChange { output: 0, channel: 0, program: 50 }];
        // 8 noires à 120 BPM : 4 s.
        e.load(Song { name: "a".into(), sections: vec![section(BPM120, 8, pc)], backings: Vec::new(), ducks: Default::default(), gains: Default::default() });
        e.start_at(0, 0);
        e.input(Input::Queue { song: ReadySong::new(three_parts(), 48_000), run: 7, part_end: false });
        let mut runs = Vec::new();
        let (log, _) = run(&mut e, 1000, 220_000, |e| runs.push((e.now(), e.position().run, e.current_section())));
        // Vu avant chaque bloc : le changement à 192 000 apparaît au suivant.
        assert!(runs.contains(&(192_000, 0, Some(0))) && runs.contains(&(193_000, 7, Some(0))), "{runs:?}");
        assert!(e.take_retired().is_some_and(|r| r.song.name == "a"));
        let at = |bytes: &[u8]| log.events.iter().filter(|ev| ev.2 == bytes).map(|ev| ev.0).collect::<Vec<_>>();
        // Program change de la première partie de la suivante, en avance.
        assert_eq!(at(&[0xC0, 0]), [192_000 - 4800]);
        // Stop puis Start au même instant, avancés comme la clock.
        assert_eq!((at(&[0xFC]), at(&[0xFA])), (vec![191_700], vec![0, 191_700]));
        let stop = log.events.iter().position(|ev| ev.2 == [0xFC]).unwrap();
        assert_eq!(log.events[stop + 1].2, [0xFA]);
        // La clock ne saute aucun pas : une toutes les 1000 trames.
        let clocks = at(&[0xF8]);
        assert!(clocks.windows(2).all(|w| w[1] - w[0] == 1000 || w == [0, 700]), "{clocks:?}");
        assert!(clocks.contains(&191_700) && clocks.contains(&192_700));
    }

    #[test]
    fn queued_at_part_end_leaves_the_part_even_looped() {
        let mut e = Engine::new(48_000, bank());
        let mut song = three_parts();
        song.sections[0].looped = true;
        e.play(song);
        e.input(Input::Queue { song: ReadySong::new(three_parts(), 48_000), run: 7, part_end: true });
        let mut runs = Vec::new();
        run(&mut e, 1000, 200_000, |e| runs.push((e.now(), e.position().run, e.current_section())));
        assert!(runs.contains(&(192_000, 0, Some(0))) && runs.contains(&(193_000, 7, Some(0))), "{runs:?}");
    }

    #[test]
    fn unqueue_lets_the_song_end() {
        let mut e = Engine::new(48_000, bank());
        e.load(Song { name: "a".into(), sections: vec![section(BPM120, 8, vec![])], backings: Vec::new(), ducks: Default::default(), gains: Default::default() });
        e.start_at(0, 0);
        e.input(Input::Queue { song: ReadySong::new(three_parts(), 48_000), run: 7, part_end: false });
        e.input(Input::Unqueue);
        assert!(e.take_retired().is_some());
        run(&mut e, 1000, 200_000, |_| {});
        assert!(!e.is_running());
        assert_eq!(e.position().run, 0);
    }

    /// Changements de section, vus avant chaque bloc de 1000 : un
    /// changement à t apparaît à t + 1000.
    fn starts(e: &mut Engine, frames: usize, mut each: impl FnMut(&mut Engine)) -> Vec<(u64, Option<usize>)> {
        let mut seen = Vec::new();
        run(e, 1000, frames, |e| {
            each(e);
            if seen.last().map(|s: &(u64, Option<usize>)| s.1) != Some(e.current_section()) {
                seen.push((e.now(), e.current_section()));
            }
        });
        seen
    }

    #[test]
    fn jump_waits_for_the_next_bar_it_can_announce() {
        let mut e = Engine::new(48_000, bank());
        e.set_outputs(&[Output { program_lead: 4800, ..Output::default() }]);
        e.input(Input::Song(ReadySong::new(three_parts(), 48_000)));
        assert!(e.take_retired().is_some());
        e.input(Input::Start { at: 0, from: 0, run: 7 });
        // Une mesure = 96 000 échantillons. Demandé à 90 000 : trop tard pour la
        // barre de 96 000 (program change 4800 avant, plus la marge), donc
        // celle de 192 000 = la fin de la section, qui part vers la 3e.
        let mut log = Vec::new();
        let seen = starts(&mut e, 300_000, |e| {
            if e.now() == 90_000 {
                e.input(Input::Jump(2));
            }
            log.push(e.position());
        });
        assert_eq!(seen, [(0, Some(0)), (193_000, Some(2))]);
        assert!(log.iter().all(|p| p.run == 7));

        // Demandé à 20 000 dans la 1re : saut à la barre de 96 000, la section
        // raccourcie à une mesure.
        let mut e = Engine::new(48_000, bank());
        e.play(three_parts());
        let mut length = None;
        let seen = starts(&mut e, 200_000, |e| {
            if e.now() == 20_000 {
                e.input(Input::Jump(1));
            }
            if e.now() == 50_000 {
                length = e.position().length;
            }
        });
        assert_eq!(seen[..2], [(0, Some(0)), (97_000, Some(1))]);
        assert_eq!(length, Some(BAR_PULSES));
    }

    #[test]
    fn loop_on_demand_then_release() {
        let mut e = Engine::new(48_000, bank());
        e.play(three_parts());
        let seen = starts(&mut e, 700_000, |e| {
            match e.now() {
                10_000 => {
                    e.input(Input::Loop(true));
                }
                400_000 => {
                    assert!(e.is_looping());
                    e.input(Input::Loop(false));
                }
                _ => {}
            }
        });
        // La 1re rejouée (0, 192 000, 384 000), libérée pendant le 3e tour.
        assert_eq!(seen, [(0, Some(0)), (577_000, Some(1))]);
    }

    #[test]
    fn stop_releases_held_notes_and_drops_the_rest() {
        let mut e = Engine::new(48_000, bank());
        e.set_outputs(&[Output { clock: true, release_retrig: true, ..Output::default() }]);
        e.play(three_parts());
        e.input(Input::Midi(100, 0, Message::note_on(0, 60, 100), 0));
        e.input(Input::Midi(50_000, 0, Message::note_off(0, 60), 0));
        e.input(Input::Midi(40_000, 0, Message::note_on(0, 62, 100), 0));
        e.input(Input::Midi(60_000, 0, Message::note_off(0, 62), 0));
        let (log, _) = run(&mut e, 1000, 80_000, |e| {
            if e.now() == 20_000 {
                e.input(Input::Stop);
            }
        });
        let notes: Vec<&Event> = log.events.iter().filter(|e| e.2.len() == 3).collect();
        assert_eq!(
            notes,
            [
                &(100, 0, vec![0x90, 60, 100]),
                &(20_000, 0, vec![0x80, 60, 0]),
                &(20_000, 0, vec![0x80, 62, 0]),
                // Retrig de la note tenue : 10 ms après le Stop, 100 ms.
                &(20_480, 0, vec![0x90, 60, 1]),
                &(25_280, 0, vec![0x80, 60, 0]),
            ]
        );
        // Les note-off avant le Stop.
        let at = |m: &[u8]| log.events.iter().position(|ev| ev.0 == 20_000 && ev.2 == m).unwrap();
        assert!(at(&[0x80, 60, 0]) < at(&[0xFC]));
        assert!(!e.is_running());
    }

    #[test]
    fn notes_held_across_a_part_change_or_the_end_are_released_and_retriggered() {
        let mut e = Engine::new(48_000, bank());
        e.set_outputs(&[Output { clock: true, clock_advance: 300, program_lead: 0, release_retrig: true }]);
        // Parties de 192 000 échantillons : fins à 192 000 et 576 000, vues
        // par la machine 300 échantillons plus tôt.
        e.play(three_parts());
        // Tenue au-delà de la 1re partie, puis la même note rejouée au début
        // de la 2e, plus longue que la fin prévue de la première.
        e.input(Input::Midi(1_000, 0, Message::note_on(0, 40, 100), 0));
        e.input(Input::Midi(200_000, 0, Message::note_off(0, 40), 0));
        e.input(Input::Midi(191_700, 0, Message::note_on(0, 40, 100), 0));
        e.input(Input::Midi(210_000, 0, Message::note_off(0, 40), 0));
        // Finie avant la limite : rien de plus.
        e.input(Input::Midi(1_000, 0, Message::note_on(1, 52, 100), 0));
        e.input(Input::Midi(150_000, 0, Message::note_off(1, 52), 0));
        // Basse qui s'arrête avec la 1re partie : retrig après le tick.
        e.input(Input::Midi(100_000, 0, Message::note_on(3, 33, 100), 0));
        e.input(Input::Midi(195_000, 0, Message::note_off(3, 33), 0));
        // La partie suivante la rejoue pendant le retrig : son note-off à
        // elle seule la coupe.
        e.input(Input::Midi(100_000, 0, Message::note_on(4, 34, 100), 0));
        e.input(Input::Midi(150_000, 0, Message::note_off(4, 34), 0));
        e.input(Input::Midi(180_000, 0, Message::note_on(4, 34, 100), 0));
        e.input(Input::Midi(194_000, 0, Message::note_off(4, 34), 0));
        e.input(Input::Midi(193_000, 0, Message::note_on(4, 34, 100), 0));
        e.input(Input::Midi(200_000, 0, Message::note_off(4, 34), 0));
        // Tenue au-delà de la fin du morceau.
        e.input(Input::Midi(500_000, 0, Message::note_on(2, 45, 100), 0));
        e.input(Input::Midi(590_000, 0, Message::note_off(2, 45), 0));
        let (log, _) = run(&mut e, 1000, 600_000, |_| {});
        let notes: Vec<&Event> = log.events.iter().filter(|ev| ev.2.len() == 3 && ev.2[0] & 0xE0 == 0x80).collect();
        assert_eq!(
            notes,
            [
                &(1_000, 0, vec![0x90, 40, 100]),
                &(1_000, 0, vec![0x91, 52, 100]),
                &(100_000, 0, vec![0x93, 33, 100]),
                &(100_000, 0, vec![0x94, 34, 100]),
                &(150_000, 0, vec![0x81, 52, 0]),
                &(150_000, 0, vec![0x84, 34, 0]),
                &(180_000, 0, vec![0x94, 34, 100]),
                &(191_700, 0, vec![0x80, 40, 0]),
                &(191_700, 0, vec![0x83, 33, 0]),
                &(191_700, 0, vec![0x84, 34, 0]),
                // La même note rejouée au début de la 2e : pas de retrig.
                &(191_700, 0, vec![0x90, 40, 100]),
                &(192_180, 0, vec![0x93, 33, 1]),
                &(192_180, 0, vec![0x94, 34, 1]),
                &(193_000, 0, vec![0x94, 34, 100]),
                &(196_980, 0, vec![0x83, 33, 0]),
                &(200_000, 0, vec![0x84, 34, 0]),
                &(210_000, 0, vec![0x80, 40, 0]),
                &(500_000, 0, vec![0x92, 45, 100]),
                &(575_700, 0, vec![0x82, 45, 0]),
                // Fin du morceau : retrig 10 ms après le Stop.
                &(576_180, 0, vec![0x92, 45, 1]),
                &(580_980, 0, vec![0x82, 45, 0]),
            ]
        );
        // Avant le tick où la machine change de pattern, avant son Stop.
        let at = |t: u64, m: &[u8]| log.events.iter().position(|ev| ev.0 == t && ev.2 == m).unwrap();
        assert!(at(191_700, &[0x83, 33, 0]) < at(191_700, &[0xF8]));
        assert!(at(575_700, &[0x82, 45, 0]) < at(575_700, &[0xFC]));
    }

    #[test]
    fn muted_instrument_is_silent_and_released_at_once() {
        let mut e = Engine::new(48_000, bank());
        e.set_outputs(&[Output::default()]);
        e.play(three_parts());
        e.input(Input::Midi(100, 0, Message::note_on(0, 60, 100), 3));
        e.input(Input::Midi(50_000, 0, Message::note_off(0, 60), 3));
        e.input(Input::Midi(40_000, 0, Message::note_on(0, 62, 100), 3));
        e.input(Input::Midi(40_000, 0, Message::note_on(1, 64, 100), 4));
        let (log, _) = run(&mut e, 1000, 80_000, |e| {
            if e.now() == 20_000 {
                e.input(Input::Mute(3, true));
            }
            if e.now() == 60_000 {
                e.input(Input::Midi(70_000, 0, Message::note_on(0, 65, 100), 3));
                e.input(Input::Mute(3, false));
            }
        });
        let notes: Vec<&Event> = log.events.iter().filter(|e| e.2.len() == 3).collect();
        assert_eq!(
            notes,
            [
                &(100, 0, vec![0x90, 60, 100]),
                &(20_000, 0, vec![0x80, 60, 0]),
                &(40_000, 0, vec![0x91, 64, 100]),
                &(70_000, 0, vec![0x90, 65, 100])
            ]
        );
    }

    #[test]
    fn panic_stops_and_silences_every_channel() {
        let mut e = Engine::new(48_000, bank());
        e.set_outputs(&[Output { clock: true, ..Output::default() }, Output::default()]);
        e.play(three_parts());
        e.input(Input::Midi(30_000, 1, Message::note_on(0, 60, 100), 0));
        let (log, _) = run(&mut e, 1000, 40_000, |e| {
            if e.now() == 20_000 {
                e.input(Input::Panic);
            }
        });
        let at_panic: Vec<&Event> = log.events.iter().filter(|ev| ev.0 == 20_000).collect();
        assert_eq!(at_panic[0], &(20_000, 0, vec![0xFC]));
        assert_eq!(at_panic.iter().filter(|ev| ev.2[0] & 0xF0 == 0xB0 && ev.2[1] == 123).count(), 32);
        assert!(log.events.iter().all(|ev| ev.2.len() != 3 || ev.2[0] & 0xF0 == 0xB0));
        assert!(!e.is_running());
    }

    fn hit_engine() -> Engine {
        let mut bank = bank();
        // Rampe de 8 trames pour suivre la lecture.
        bank.add(Sample::new(1, (1..=8).map(|i| i as f32).collect()));
        bank.reserve(1);
        Engine::new(48_000, bank)
    }

    /// Voie gauche. Sans `pan`, un sample mono sort tel quel des deux côtés.
    fn left(audio: &[f32]) -> Vec<f32> {
        audio.iter().step_by(2).copied().collect()
    }

    #[test]
    fn hits_are_sample_accurate_whatever_the_block() {
        let reference = {
            let mut e = hit_engine();
            for at in [3, 130, 131] {
                e.input(Input::Hit(Hit::new(at, 0)));
            }
            render(&mut e, 1000, 300)
        };
        let l = left(&reference);
        assert!((l[3] - 1.0).abs() < 1e-6 && (l[4] - 0.5).abs() < 1e-6);
        // Deux clics superposés sans groupe de coupure.
        assert!((l[131] - 1.5).abs() < 1e-6 && (l[132] - 0.75).abs() < 1e-6);
        for block in [1, 7, 128] {
            let mut e = hit_engine();
            for at in [131, 3, 130] {
                e.input(Input::Hit(Hit::new(at, 0)));
            }
            assert_eq!(render(&mut e, block, 300), reference, "bloc {block}");
        }
    }

    #[test]
    fn cut_speed_slice_and_clip() {
        let mut e = hit_engine();
        e.input(Input::Hit(Hit { cut: 1, ..Hit::new(0, 1) }));
        e.input(Input::Hit(Hit { cut: 1, speed: -1.0, ..Hit::new(2, 1) }));
        e.input(Input::Hit(Hit { speed: 0.5, begin: 0.5, length: Some(3), ..Hit::new(20, 1) }));
        let l = left(&render(&mut e, 64, 40));
        let expected = [1.0, 2.0, 8.0, 7.0, 6.0, 5.0, 4.0, 3.0, 2.0, 1.0, 0.0];
        for (i, v) in expected.iter().enumerate() {
            assert!((l[i] - v).abs() < 1e-5, "trame {i} : {} au lieu de {v}", l[i]);
        }
        assert!((l[20] - 5.0).abs() < 1e-5 && (l[21] - 5.5).abs() < 1e-5 && (l[22] - 6.0).abs() < 1e-5);
        assert_eq!(l[23], 0.0);
    }

    #[test]
    fn muted_hits_are_not_played() {
        let mut e = hit_engine();
        e.input(Input::Mute(2, true));
        e.input(Input::Hit(Hit { tag: 2, ..Hit::new(3, 0) }));
        e.input(Input::Hit(Hit { tag: 1, ..Hit::new(10, 0) }));
        let l = left(&render(&mut e, 64, 20));
        assert_eq!((l[3], l[10]), (0.0, 1.0));
    }

    #[test]
    fn samples_and_midi_arrive_through_inputs() {
        let mut e = hit_engine();
        // Ajouts acceptés jusqu'à la capacité réservée, jamais au-delà.
        let added = (0..10).take_while(|_| e.input(Input::Sample(Sample::new(1, vec![0.25])))).count();
        assert!((1..10).contains(&added), "{added}");
        e.set_outputs(&[Output::default()]);
        e.input(Input::Hit(Hit::new(5, 2)));
        e.input(Input::Midi(10, 0, Message::program_change(0, 3), 0));
        let (log, audio) = run(&mut e, 4, 16, |_| {});
        assert!((left(&audio)[5] - 0.25).abs() < 1e-6);
        assert_eq!(log.events, [(10, 0, vec![0xC0, 3])]);
        assert!(!e.is_sounding());
    }

    /// Bloc de `frames` trames en `lanes` bus ; rend la voie gauche de chacun.
    fn lanes_of(e: &mut Engine, lanes: usize, frames: usize, inputs: &[&[f32]]) -> Vec<Vec<f32>> {
        let mut out = vec![0.0; 2 * lanes * frames];
        e.process_lanes(&mut out, frames, inputs, &mut NoMidi);
        out.chunks(2 * frames).map(|lane| lane.iter().step_by(2).copied().collect()).collect()
    }

    #[test]
    fn hits_and_effect_returns_go_to_their_lane() {
        let mut e = hit_engine();
        let on = |lane: u8| Fx { sends: Sends { lane, ..Default::default() }, ..Fx::default() };
        e.input(Input::Hit(Hit { fx: on(1), ..Hit::new(2, 0) }));
        e.input(Input::Hit(Hit { fx: on(2), ..Hit::new(5, 0) }));
        // Bus absent : le premier.
        e.input(Input::Hit(Hit { fx: on(7), ..Hit::new(8, 0) }));
        let l = lanes_of(&mut e, 3, 16, &[]);
        let at = |lane: usize| (0..16).filter(|&i| l[lane][i] != 0.0).collect::<Vec<_>>();
        assert_eq!((at(0), at(1), at(2)), (vec![8, 9, 10], vec![2, 3, 4], vec![5, 6, 7]));

        // Délai sans son direct sur le bus 2 : l'écho sort sur le bus 2.
        let mut e = hit_engine();
        let sends = Sends { lane: 2, dry: 0.0, delay: 1.0, delay_time: 0.01, ..Default::default() };
        e.input(Input::Hit(Hit { fx: Fx { sends, ..Fx::default() }, ..Hit::new(0, 0) }));
        let l = lanes_of(&mut e, 3, 600, &[]);
        assert!(l[0].iter().chain(&l[1]).all(|v| *v == 0.0));
        assert!(l[2][480] > 0.5 && l[2][..480].iter().all(|v| *v == 0.0));
    }

    #[test]
    fn a_lane_ducks_under_another_with_inputs_included() {
        let mut e = Engine::new(48_000, bank());
        // Entrée 0 (le kick d'une machine) sur le bus 0, entrée 1 (la basse) sur le bus 1.
        e.input_lanes[0] = 0;
        e.input_lanes[1] = 1;
        let mut ducks = Ducks::default();
        ducks[1] = Some(crate::BusDuck { by: 0, depth: 0.5, threshold: 0.5, release: 0.05 });
        e.input(Input::Ducks(ducks));
        let mut kick = vec![0.0; 4800];
        kick[..480].fill(1.0);
        let bass = vec![0.4; 4800];
        let l = lanes_of(&mut e, 2, 4800, &[&kick, &bass]);
        assert_eq!(l[0][100], 1.0, "le kick ne bouge pas");
        assert!((l[1][300] - 0.2).abs() < 2e-3, "basse baissée de moitié : {}", l[1][300]);
        assert!(l[1][4799] > 0.39, "basse revenue : {}", l[1][4799]);
        assert!((e.duck_gains()[1] - 0.5).abs() < 1e-3 && e.duck_gains()[0] == 1.0);
        // Ducks retirés : plus rien ne bouge.
        e.input(Input::Ducks(Ducks::default()));
        let l = lanes_of(&mut e, 2, 4800, &[&kick, &bass]);
        assert_eq!(l[1][300], 0.4);
    }

    #[test]
    fn inputs_follow_the_section_routing_without_master_gain() {
        let mut e = Engine::new(48_000, bank());
        e.master_gain = 0.5;
        e.input_lanes[0] = 1;
        let mut inputs = [NO_LANE; MAX_INPUTS];
        inputs[0] = 2;
        // 1 noire à 120 BPM (24 000 trames), puis la même avec l'entrée sur le bus 2.
        let mut second = section(BPM120, 1, vec![]);
        second.inputs = Some(inputs);
        e.play(Song { name: "t".into(), sections: vec![section(BPM120, 1, vec![]), second], backings: Vec::new(), ducks: Default::default(), gains: Default::default() });
        let input = vec![0.25; 24_100];
        let mut out = vec![0.0; 2 * 3 * 24_100];
        e.process_lanes(&mut out, 24_100, &[&input], &mut NoMidi);
        let lane = |l: usize, i: usize| out[2 * (l * 24_100 + i)];
        assert_eq!((lane(1, 23_999), lane(2, 23_999)), (0.25, 0.0));
        assert_eq!((lane(1, 24_000), lane(2, 24_000)), (0.0, 0.25));
        // Song finie (à 48 000) : les bus du moteur.
        lanes_of(&mut e, 3, 24_000, &[&input[..24_000]]);
        let l = lanes_of(&mut e, 3, 100, &[&input[..100]]);
        assert_eq!((l[1][0], l[2][0]), (0.25, 0.0));
    }

    #[test]
    fn song_gains_scale_each_lane_inputs_included_and_glide() {
        let mut e = Engine::new(48_000, bank());
        e.input_lanes[0] = 1;
        let mut gains = crate::Gains::default();
        gains.0[1] = 0.5;
        e.play(Song { sections: vec![section(BPM120, 8, vec![])], gains, ..Song::default() });
        let input = vec![0.8; 128];
        // Premier bloc : de 1 à 0,5 sans saut, puis 0,5.
        let l = lanes_of(&mut e, 2, 128, &[&input]);
        assert!(l[1][0] < 0.8 && l[1][0] > 0.79 && (l[1][127] - 0.4).abs() < 1e-6);
        assert!(l[1].windows(2).all(|w| w[1] <= w[0]));
        assert_eq!(lanes_of(&mut e, 2, 128, &[&input])[1][0], 0.4);
        // Réévalué : le nouveau volume glisse à son tour.
        e.input(Input::Gains(crate::Gains::default()));
        let l = lanes_of(&mut e, 2, 128, &[&input]);
        assert!(l[1][0] > 0.4 && (l[1][127] - 0.8).abs() < 1e-6);
    }

    /// Une entrée audio qui vaut le numéro de sa trame (bus 0, voie G).
    fn counting_input(e: &mut Engine, frames: usize, block: usize, mut each: impl FnMut(&mut Engine)) -> (Log, Vec<f32>) {
        let mut log = Log { block_start: 0, events: Vec::new() };
        let mut left = Vec::new();
        for _ in 0..frames / block {
            each(e);
            let t0 = e.now();
            log.block_start = t0;
            let input: Vec<f32> = (0..block).map(|i| (t0 + i as u64) as f32).collect();
            let mut out = vec![0.0; 2 * block];
            e.process_lanes(&mut out, block, &[&input], &mut log);
            left.extend(out.iter().step_by(2));
        }
        (log, left)
    }

    #[test]
    fn stutter_starts_on_its_grid_and_repeats_the_input() {
        let mut e = Engine::new(48_000, bank());
        e.input_lanes[0] = 0;
        e.play(Song::endless("t", BPM120));
        // Demandé à 10 000 : le 1/16 suivant (6000 trames à 120 BPM) est à 12 000.
        let (_, left) = counting_input(&mut e, 30_000, 1000, |e| {
            if e.now() == 10_000 {
                e.input(Input::Stutter(Some(2)));
            }
        });
        assert_eq!(e.effect(), Effect::Stutter(2));
        assert_eq!(left[17_999], 17_999.0);
        assert_eq!(left[18_000 + 3000], 15_000.0);
        assert_eq!(left[24_000 + 3000], 15_000.0);
    }

    #[test]
    fn programmed_effects_fall_on_their_exact_sample() {
        let mut e = Engine::new(48_000, bank());
        e.input_lanes[0] = 0;
        e.play(Song::endless("t", BPM120));
        e.input(Input::Effect { at: 12_345, event: EffectEvent::Stutter(2) });
        e.input(Input::Effect { at: 30_000, event: EffectEvent::Release });
        let (_, left) = counting_input(&mut e, 40_000, 1000, |_| {});
        // Sans recalage : la tranche de 1/16 (6000 trames) part à 12 345.
        assert_eq!(left[18_344], 18_344.0);
        assert_eq!(left[18_345 + 3000], 15_345.0);
        assert_eq!(left[24_345 + 3000], 15_345.0);
        // Relâché à 30 000 (fondu de 96 trames) : le direct.
        assert_eq!(left[30_200], 30_200.0);
        assert_eq!(e.effect(), Effect::None);
    }

    #[test]
    fn a_programmed_tape_stop_does_not_stop_the_playback() {
        let mut e = Engine::new(48_000, bank());
        e.set_outputs(&[Output { clock: true, ..Output::default() }]);
        e.input_lanes[0] = 0;
        e.play(Song::endless("t", BPM120));
        e.input(Input::Effect { at: 10_000, event: EffectEvent::TapeStop(24_000) });
        let (log, left) = counting_input(&mut e, 40_000, 1000, |_| {});
        assert!(!log.events.iter().any(|ev| ev.2 == [0xFC]), "pas de Stop");
        assert!(e.is_running());
        assert_eq!(e.effect(), Effect::None);
        // Ralenti, puis le direct dès la fin (fondu de 96 trames).
        assert!((left[22_000] - 19_000.0).abs() < 1.0);
        assert_eq!(left[34_200], 34_200.0);
    }

    #[test]
    fn tape_stop_ends_with_a_midi_stop_and_stays_silent_until_the_next_start() {
        let mut e = Engine::new(48_000, bank());
        e.set_outputs(&[Output { clock: true, ..Output::default() }]);
        e.input_lanes[0] = 0;
        e.play(Song::endless("t", BPM120));
        // 1 noire à 120 BPM : 24 000 trames.
        let (log, left) = counting_input(&mut e, 40_000, 1000, |e| {
            if e.now() == 10_000 {
                e.input(Input::TapeStop { beats: 1 });
            }
        });
        let stop = log.events.iter().find(|ev| ev.2 == [0xFC]).unwrap().0;
        // Fin à 34 000 ; le Stop part au bloc suivant (MIDI du bloc déjà envoyé).
        assert!((34_000..=35_000).contains(&stop), "Stop à {stop}");
        assert!(!e.is_running());
        assert_eq!(e.effect(), Effect::Stopped);
        // À mi-course (12 000 après le départ), la lecture en est à 9000.
        assert!((left[22_000] - 19_000.0).abs() < 1.0);
        assert!(left[34_000..].iter().all(|v| *v == 0.0));
        e.input(Input::Start { at: 40_000, from: 0, run: 1 });
        assert_eq!(e.effect(), Effect::None);
    }
}
