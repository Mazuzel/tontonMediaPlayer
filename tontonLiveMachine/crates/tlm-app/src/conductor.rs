//! Le conducteur : interroge le code Strudel en avance, hors du callback, et
//! traduit les haps en entrées du moteur (samples, hits, messages MIDI).
//!
//! Il suit les sections du moteur une par une. Le moteur reste maître de
//! l'enchaînement (boucles, libération, sauts) : à la fin d'une section, le
//! conducteur attend sa décision, qu'il lit avec [`Engine::position`], qui
//! dit aussi quand un saut raccourcit la section.
//!
//! Chaque partie d'un morceau compte ses cycles depuis son début ; les tours
//! d'une boucle continuent le compte (`"<a b>"` alterne d'un tour à l'autre),
//! comme une partie qui reprend le même pattern que la précédente.

use std::collections::{BTreeMap, BTreeSet, HashMap};
use std::path::{Path, PathBuf};
use std::time::{Duration, Instant};

use anyhow::{Result, bail};
use serde_json::Value;
use tlm_core::clock::PPQN;
use tlm_core::midi::Message;
use tlm_core::filter::{Band, EqBand, Filter, FilterKind, Filters};
use tlm_core::fx::{Distortion, Duck, Fx, ORBITS, RoomParams, Sends, Shaping, orbit_index};
use tlm_core::orbit::room_gain;
use tlm_core::synth::{Automation, Curve, FM_OPERATORS, adsr_values};
use tlm_core::{BusDuck, Ducks, EffectEvent, Fm, Gains, Hit, Input, LANES, STUTTERS, MAX_INPUTS, NO_LANE, Note, Position, Sample, Section, Song, Tempo, Timeline, Upcoming, Wave};
use tlm_project::samples::{Stem, StemWave, load_audio, mix_stems};
use tlm_project::profile::{Buses, Hardware, ProgramIssue};

use crate::tonton_osc::{Cues, PartCue, Values};
use tlm_strudel::{DuckDef, Hap, SongDef, StemDef, StemFilter, Strudel};

/// Les requêtes se font par huitièmes de cycle : chaque appel coûte selon la
/// structure du pattern, pas selon la longueur de la fenêtre.
const STEP_PULSES: u64 = CYCLE_PULSES / 8;
/// Une mesure de 4 noires par cycle, la convention de Strudel (`setcpm(bpm/4)`).
const CYCLE_PULSES: u64 = 4 * PPQN;
/// Vélocité MIDI par défaut, comme @strudel/midi.
const MIDI_VELOCITY: f64 = 0.9;
/// Gain par défaut de superdough (`gain`), samples et synthés.
pub(crate) const DEFAULT_GAIN: f64 = 0.8;
/// ADSR par défaut des synthés de superdough.
const SYNTH_ADSR: [f32; 4] = [0.001, 0.05, 0.6, 0.01];
/// Trames d'un cycle d'onde précalculé (partiels).
const TABLE_FRAMES: usize = 2048;

/// Les synthés de superdough (et leurs alias).
fn synth_wave(s: &str) -> Option<Wave> {
    Some(match s.to_lowercase().as_str() {
        "sine" | "sin" => Wave::Sine,
        "triangle" | "tri" => Wave::Triangle,
        "square" | "sqr" => Wave::Square,
        "sawtooth" | "saw" => Wave::Sawtooth,
        _ => return None,
    })
}

/// Partiels : un nombre (autant de partiels de poids 1) ou une liste de
/// poids. `None` (ou 0) : la forme d'onde standard.
fn partials_of(v: &Value) -> Option<Vec<f64>> {
    match v {
        Value::Number(n) => {
            let n = n.as_f64()?.max(0.0) as usize;
            (n > 0).then(|| vec![1.0; n.min(512)])
        }
        Value::Array(list) if !list.is_empty() => Some(list.iter().map(|x| x.as_f64().unwrap_or(0.0)).collect()),
        _ => None,
    }
}

/// Instruments numérotés par morceau, pour les mutes.
pub const INSTRUMENTS: usize = 127;

/// Une machine MIDI vue de Strudel : `.midi('MC')`.
pub struct MidiMachine {
    pub name: String,
    /// Avance des notes sur le son, en échantillons (comme la clock).
    pub advance: u64,
}

/// La section que le conducteur prépare.
#[derive(Clone, Copy, Debug)]
struct Placed {
    section: usize,
    /// Échantillon du début.
    start: u64,
    /// Impulsions entre le cycle 0 de la partie et le début de la section.
    offset: u64,
    /// Durée en impulsions ; `None` : sans fin.
    len: Option<u64>,
    timeline: Timeline,
}

/// Les coups d'un instrument sur tout le morceau ([`Conductor::activity`]).
#[derive(Clone, Debug)]
pub struct Activity {
    pub id: String,
    /// Bus de mix de ses sons ; `None` : des notes MIDI vers une machine.
    pub lane: Option<u8>,
    /// Densité de coups par tranche de temps, de 0 à 1 (1 : sa tranche la
    /// plus chargée).
    pub peaks: Vec<f32>,
}

/// Tempo et durée (impulsions) de chaque section ; sans `song(...)`, une
/// seule, sans fin.
fn sections_of(song: Option<&SongDef>, tempo: Tempo) -> Result<Vec<(Tempo, Option<u64>)>> {
    let Some(def) = song else { return Ok(vec![(tempo, None)]) };
    if def.parts.is_empty() {
        bail!("song('{}') sans partie", def.name);
    }
    let mut sections = Vec::new();
    for p in &def.parts {
        let beats = p.cycles * 4.0;
        if beats < 1.0 || beats.fract() != 0.0 {
            bail!("partie {} : {} cycles, il faut un nombre entier de noires (cycles × 4)", p.name, p.cycles);
        }
        let tempo = p.bpm.map_or(tempo, Tempo::from_bpm);
        sections.push((tempo, Some(beats as u64 * PPQN)));
    }
    Ok(sections)
}

/// Les coups de chaque instrument de `code` sur tout le morceau, en
/// `buckets` tranches de temps égales (pour l'écran) : une requête à
/// Strudel par partie, dans un Strudel à part (≈ 0,3 s : à faire hors du fil
/// de contrôle). Les conditions aléatoires sont celles d'un passage ; un
/// pattern sans `song(...)` (sans fin) ne donne rien.
pub fn scan_activity(code: &str, buses: &Buses, buckets: usize) -> Result<Vec<Activity>> {
    let mut strudel = Strudel::new()?;
    strudel.evaluate(code)?;
    let Some(def) = strudel.song()? else { return Ok(Vec::new()) };
    let sections = sections_of(Some(&def), Tempo::from_bpm(strudel.cps() * 240.0))?;
    let seconds: Vec<f64> = sections.iter().map(|(t, p)| p.unwrap_or(0) as f64 / PPQN as f64 * 60.0 / t.bpm()).collect();
    let total: f64 = seconds.iter().sum();
    if total <= 0.0 || buckets == 0 {
        return Ok(Vec::new());
    }
    let mut rows: Vec<Activity> = Vec::new();
    let (mut start, mut offset, mut previous) = (0.0, 0u64, None);
    for (s, part) in def.parts.iter().enumerate() {
        let len = sections[s].1.unwrap_or(0);
        // Comme [`Conductor::advance`] : le même pattern continue le compte.
        if previous != Some(part.pattern) {
            offset = 0;
        }
        let cycles = |pulses: u64| pulses as f64 / CYCLE_PULSES as f64;
        let (begin, end) = (cycles(offset), cycles(offset + len));
        for hap in &strudel.query_part(Some(s), begin, end)? {
            let v = &hap.value;
            let Some(id) = v["id"].as_str() else { continue };
            if ["-", "~", "_"].contains(&v["s"].as_str().unwrap_or("")) || !v["fx"].is_null() {
                continue;
            }
            let at = start + (hap.begin_cycles() - begin) / (end - begin) * seconds[s];
            let bucket = ((at / total * buckets as f64).max(0.0) as usize).min(buckets - 1);
            let lane = match (v["midiport"].is_null(), v["mixbus"].as_str()) {
                (false, _) => None,
                (true, Some(bus)) => Some(buses.lane(bus).unwrap_or(buses.default_lane)),
                (true, None) => Some(buses.default_lane),
            };
            let row = match rows.iter().position(|r| r.id == id) {
                Some(i) => i,
                None => {
                    rows.push(Activity { id: id.into(), lane, peaks: vec![0.0; buckets] });
                    rows.len() - 1
                }
            };
            rows[row].peaks[bucket] += 1.0;
        }
        start += seconds[s];
        offset += len;
        previous = Some(part.pattern);
    }
    for row in &mut rows {
        let most = row.peaks.iter().fold(0f32, |m, x| m.max(*x)).max(1.0);
        row.peaks.iter_mut().for_each(|p| *p /= most);
    }
    Ok(rows)
}

/// Un filtre de stem du code en étage d'égalisation.
fn stem_band(f: &StemFilter) -> Option<EqBand> {
    let frequency = f.frequency;
    let band = match f.kind.as_str() {
        "lowpass" => Band::Lowpass { frequency, resonance: f.q },
        "highpass" => Band::Highpass { frequency, resonance: f.q },
        "bandpass" => Band::Bandpass { frequency, q: f.q },
        "notch" => Band::Notch { frequency, q: f.q },
        "peak" => Band::Peak { frequency, gain: f.gain, q: f.q },
        "lowshelf" => Band::LowShelf { frequency, gain: f.gain },
        "highshelf" => Band::HighShelf { frequency, gain: f.gain },
        _ => return None,
    };
    Some(EqBand { band, steep: f.steep })
}

pub struct Conductor {
    strudel: Strudel,
    data: PathBuf,
    rate: u32,
    machines: Vec<MidiMachine>,
    /// Bus de mix du moteur (voir [`Conductor::set_buses`]).
    buses: Buses,
    /// Le morceau au chargement ; `None` : un pattern seul, sans fin.
    song: Option<SongDef>,
    /// `route(...)` au chargement : source → bus.
    routes: BTreeMap<String, String>,
    /// Tempo de `setcpm` au chargement.
    tempo: Tempo,
    /// Tempo et durée (impulsions) de chaque section.
    sections: Vec<(Tempo, Option<u64>)>,
    /// Nom de `samples(...)` → indices dans la banque du moteur.
    names: HashMap<String, Vec<usize>>,
    /// Fichiers de chaque nom tels que chargés : un chemin changé dans
    /// `samples(...)` se recharge à la réévaluation.
    sample_files: HashMap<String, Vec<String>>,
    /// Stems changés à la dernière réévaluation, pas encore remixés.
    stem_change: Option<Vec<Stem>>,
    /// `duck(...)` du code, tel que le moteur l'a (ou va l'avoir).
    ducks: BTreeMap<String, DuckDef>,
    /// Ducks changés à la dernière réévaluation, pas encore envoyés.
    duck_change: Option<Ducks>,
    /// `song(…).gain(…)` changé à la réévaluation, pour le moteur.
    gain_change: Option<Gains>,
    /// Réglages de réverb de chaque orbit, tels que le moteur les aura.
    rooms: [RoomParams; ORBITS],
    /// Gains de réverb déjà calculés, par (durée, roomlp, roomdim).
    room_gains: HashMap<[u32; 3], f32>,
    /// Cycles d'onde déjà calculés (forme et partiels) → indice dans la banque.
    tables: HashMap<String, usize>,
    /// Samples chargés, pas encore envoyés au moteur.
    new_samples: Vec<Sample>,
    /// Samples déjà donnés au moteur (ou en route).
    bank_len: usize,
    /// Numéro de la section préparée depuis le départ, comme le moteur.
    instance: u32,
    /// `None` : pas commencé, ou morceau fini.
    placed: Option<Placed>,
    /// Début de la prochaine fenêtre de requête, en impulsions depuis le
    /// cycle 0 de la partie.
    cursor: u64,
    /// Avertissements déjà donnés, pour ne pas les répéter.
    warned: BTreeSet<String>,
    /// Ceux pas encore lus ([`Conductor::take_warnings`]).
    warnings: Vec<String>,
    /// Voir [`Conductor::instruments`] et [`Conductor::set_tag_base`].
    ids: Vec<String>,
    /// Bus de mix du dernier son de chaque instrument (`None` : pas encore
    /// joué, ou du MIDI).
    id_lanes: Vec<Option<u8>>,
    /// Bus des entrées de chaque section, tels que le moteur les a.
    section_inputs: Vec<[u8; MAX_INPUTS]>,
    tag_base: u8,
    /// Voir [`Conductor::set_machines_only`].
    machines_only: bool,
    pub query_time: Duration,
    pub haps: usize,
}

impl Conductor {
    /// Charge Strudel, évalue `code` et charge ses samples.
    pub fn new(code: &str, data: &Path, rate: u32, machines: Vec<MidiMachine>) -> Result<Self> {
        Self::with_bank(code, data, rate, machines, 0)
    }

    /// Comme [`Conductor::new`], pour un moteur dont la banque a déjà
    /// `bank_len` samples (ceux des morceaux précédents).
    pub fn with_bank(code: &str, data: &Path, rate: u32, machines: Vec<MidiMachine>, bank_len: usize) -> Result<Self> {
        let mut strudel = Strudel::new()?;
        strudel.evaluate(code)?;
        let tempo = Tempo::from_bpm(strudel.cps() * 240.0);
        let song = strudel.song()?;
        let routes = strudel.routes()?;
        let ducks = strudel.ducks()?;
        let sections = sections_of(song.as_ref(), tempo)?;
        let mut c = Self {
            strudel,
            data: data.to_path_buf(),
            rate,
            machines,
            buses: Buses::default(),
            song,
            routes,
            tempo,
            sections,
            names: HashMap::new(),
            sample_files: HashMap::new(),
            stem_change: None,
            ducks,
            duck_change: None,
            gain_change: None,
            tables: HashMap::new(),
            rooms: [RoomParams::default(); ORBITS],
            room_gains: HashMap::new(),
            new_samples: Vec::new(),
            bank_len,
            instance: 0,
            placed: None,
            cursor: 0,
            warned: BTreeSet::new(),
            warnings: Vec::new(),
            ids: Vec::new(),
            id_lanes: Vec::new(),
            section_inputs: Vec::new(),
            tag_base: 0,
            machines_only: false,
            query_time: Duration::ZERO,
            haps: 0,
        };
        c.load_samples()?;
        c.add_instruments()?;
        Ok(c)
    }

    /// Ne garder que ce qui part aux machines : ni son de tlm (hits, notes),
    /// ni stems ; le MIDI et les program changes restent. Pour enregistrer
    /// les pistes d'une machine seule (`tlm play --machines-only`).
    pub fn set_machines_only(&mut self, on: bool) {
        self.machines_only = on;
    }

    /// Les bus de mix du moteur, pour traduire `.mixbus(…)` et `route(…)`.
    /// Sans (rendu en WAV) : tout dans le bus 0, sans avertissement.
    pub fn set_buses(&mut self, buses: Buses) {
        self.buses = buses;
    }

    /// Bus de mix d'un nom du morceau ; un bus inconnu de la salle tombe
    /// dans celui du son de tlm.
    fn lane(&mut self, name: &str) -> u8 {
        match self.buses.lane(name) {
            Some(lane) => lane,
            None => {
                if !self.buses.names.is_empty() {
                    self.warn(format!("bus {name:?} absent du profil de salle : son mis sur {}", self.buses.names[self.buses.default_lane as usize]));
                }
                self.buses.default_lane
            }
        }
    }

    /// Bus de chaque entrée audio : ceux du profil matériel, puis `route(...)`
    /// du code, puis `extra` (ceux d'une partie). Une source absente du
    /// profil est ignorée (le morceau sert avant et après la migration).
    fn input_lanes(&mut self, extra: &BTreeMap<String, String>) -> [u8; MAX_INPUTS] {
        let mut lanes = [NO_LANE; MAX_INPUTS];
        for (lane, default) in lanes.iter_mut().zip(&self.buses.input_lanes) {
            *lane = *default;
        }
        let routes: Vec<(String, String)> =
            self.routes.iter().chain(extra).map(|(s, b)| (s.clone(), b.clone())).collect();
        for (source, bus) in routes {
            if let Some(i) = self.buses.input(&source).filter(|i| *i < MAX_INPUTS) {
                lanes[i] = self.lane(&bus);
            }
        }
        lanes
    }

    /// `duck(...)` traduit pour le moteur. Un bus inconnu du profil de salle
    /// est signalé et son duck ignoré ; sans bus (rendu en WAV), aucun.
    pub fn engine_ducks(&mut self) -> Ducks {
        let mut ducks = Ducks::default();
        if self.buses.names.len() < 2 {
            return ducks;
        }
        for (target, d) in self.ducks.clone() {
            let (Some(lane), Some(by)) = (self.buses.lane(&target), self.buses.lane(&d.by)) else {
                let missing = if self.buses.lane(&target).is_none() { &target } else { &d.by };
                self.warn(format!("duck de {target} : bus {missing:?} absent du profil de salle, ignoré"));
                continue;
            };
            if lane == by {
                self.warn(format!("duck de {target} par lui-même : ignoré"));
                continue;
            }
            ducks[lane as usize] = Some(BusDuck {
                by,
                depth: d.depth.clamp(0.0, 1.0),
                threshold: 10f32.powf(d.threshold / 20.0),
                release: d.release.max(0.0),
            });
        }
        ducks
    }

    /// `duck(...)` en noms courts : (bus baissé, bus écouté), pour l'écran.
    /// Seulement ceux que le moteur applique.
    pub fn duck_view(&self) -> Vec<(String, String)> {
        let short = |n: &str| n.strip_prefix("bus.").unwrap_or(n).to_string();
        if self.buses.names.len() < 2 {
            return Vec::new();
        }
        self.ducks
            .iter()
            .filter_map(|(target, d)| {
                let (lane, by) = (self.buses.lane(target)?, self.buses.lane(&d.by)?);
                (lane != by).then(|| (short(&self.buses.names[lane as usize]), short(&self.buses.names[by as usize])))
            })
            .collect()
    }

    /// Ducks changés (`duck(...)`) depuis la dernière réévaluation : à
    /// envoyer au moteur ([`tlm_core::Input::Ducks`]).
    pub fn take_duck_change(&mut self) -> Option<Ducks> {
        self.duck_change.take()
    }

    /// Volumes changés (`song(…).gain(…)`) depuis la dernière réévaluation :
    /// à envoyer au moteur ([`tlm_core::Input::Gains`]).
    pub fn take_gain_change(&mut self) -> Option<Gains> {
        self.gain_change.take()
    }

    /// `song(…).gain(…)` traduit pour le moteur. Un bus absent du profil de
    /// salle est signalé et ignoré ; sans bus (rendu en WAV), seul le volume
    /// de tout le morceau compte.
    fn engine_gains(&mut self, def: &SongDef) -> Gains {
        let mut gains = Gains([def.gain; LANES]);
        for (bus, &g) in &def.bus_gains {
            if self.buses.names.is_empty() {
                continue;
            }
            match self.buses.lane(bus) {
                Some(lane) => gains.0[lane as usize] *= g,
                None => self.warn(format!("song(…).gain : bus {bus:?} absent du profil de salle, ignoré")),
            }
        }
        gains
    }

    /// Les parties vues des suiveurs tontonOSC (`doc/tonton-osc.md`) : tempo,
    /// longueur, et valeurs de leurs emplacements cumulées depuis le début du
    /// morceau. Les noms des `part(…, { … })` qui sont des emplacements d'un
    /// suiveur du profil matériel y sont, sous leur nom du profil.
    pub fn cues(&self, hardware: &Hardware) -> Cues {
        let parts = self.song.as_ref().map_or(&[][..], |d| &d.parts[..]);
        let mut values = Values::new();
        let mut start = 0.0;
        let parts = self
            .sections
            .iter()
            .enumerate()
            .map(|(i, (tempo, pulses))| {
                for (name, value) in parts.get(i).map(|p| &p.programs).into_iter().flatten() {
                    if let Some(slot) = hardware.slot(name) {
                        values.insert(slot.into(), value.clone());
                    }
                }
                let bpm = tempo.bpm();
                let beats = pulses.map(|p| p as f64 / PPQN as f64);
                let cue = PartCue { bpm, beats, start, values: values.clone() };
                start += beats.unwrap_or(0.0) * 60.0 / bpm;
                cue
            })
            .collect();
        Cues { parts }
    }

    /// Le morceau décrit par `song(...)`, s'il y en a un.
    pub fn song_def(&self) -> Option<&SongDef> {
        self.song.as_ref()
    }

    pub fn tempo(&self) -> Tempo {
        self.tempo
    }

    /// Samples dans la banque du moteur, ceux de ce morceau compris.
    pub fn bank_len(&self) -> usize {
        self.bank_len
    }

    /// La banque du moteur a grandi depuis (un autre morceau chargé) : les
    /// samples à venir de celui-ci se rangent après.
    pub fn set_bank_len(&mut self, bank_len: usize) {
        self.bank_len = self.bank_len.max(bank_len);
    }

    /// Tempo et durée (impulsions) de chaque section.
    pub fn sections(&self) -> &[(Tempo, Option<u64>)] {
        &self.sections
    }

    /// Les instruments, pour les mutes : ceux qui jouent d'après le code,
    /// puis les `id` apparus dans les haps. La liste ne fait que s'allonger.
    pub fn instruments(&self) -> &[String] {
        &self.ids
    }

    /// Bus de mix où joue le `i`-ième instrument, en nom court (`kick`) ;
    /// `None` s'il n'y a qu'un bus, ou rien d'entendu encore.
    pub fn instrument_bus(&self, i: usize) -> Option<&str> {
        if self.buses.names.len() < 2 {
            return None;
        }
        let name = &self.buses.names[(*self.id_lanes.get(i)?)? as usize];
        Some(name.strip_prefix("bus.").unwrap_or(name))
    }

    /// Pour chaque section, les entrées dont le bus change en y entrant
    /// (« cycles.r → midhigh ») ; la première se compare au profil matériel.
    pub fn route_changes(&self) -> Vec<Option<String>> {
        let mut before: Vec<u8> = self.buses.input_lanes.clone();
        self.section_inputs
            .iter()
            .map(|lanes| {
                let changes: Vec<String> = self
                    .buses
                    .sources
                    .iter()
                    .filter(|(_, i)| *i < MAX_INPUTS && before.get(*i) != Some(&lanes[*i]))
                    .map(|(source, i)| {
                        let to = self.buses.names.get(lanes[*i] as usize).map_or("coupée", |n| n.strip_prefix("bus.").unwrap_or(n));
                        format!("{source} → {to}")
                    })
                    .collect();
                before = lanes[..before.len()].to_vec();
                (!changes.is_empty()).then(|| changes.join(", "))
            })
            .collect()
    }

    /// Noms courts (`kick`) des bus de mix, dans l'ordre du moteur ; vide :
    /// un seul bus.
    pub fn bus_names(&self) -> Vec<String> {
        self.buses.names.iter().map(|n| n.strip_prefix("bus.").unwrap_or(n).to_string()).collect()
    }

    /// Bus du son de tlm quand le morceau ne dit rien.
    pub fn default_lane(&self) -> u8 {
        self.buses.default_lane
    }

    /// Bus de mix de chaque stem du morceau, dans l'ordre de `stems(...)`.
    pub fn stem_lanes(&self) -> Vec<u8> {
        let lanes = |s: &StemDef| s.mixbus.as_deref().and_then(|b| self.buses.lane(b)).unwrap_or(self.buses.default_lane);
        self.song.as_ref().map(|d| d.stems.iter().map(lanes).collect()).unwrap_or_default()
    }

    /// Sources du profil matériel (`machines.l`) et leur bus dans chaque
    /// section ([`NO_LANE`] : coupée), tels que le moteur les a.
    pub fn input_routes(&self) -> Vec<(String, Vec<u8>)> {
        self.buses
            .sources
            .iter()
            .filter(|(_, i)| *i < MAX_INPUTS)
            .map(|(source, i)| (source.clone(), self.section_inputs.iter().map(|lanes| lanes[*i]).collect()))
            .collect()
    }

    /// Les instruments vus par [`scan_activity`] rejoignent
    /// [`Conductor::instruments`], avec leur bus s'ils n'ont pas encore joué.
    pub fn know_activity(&mut self, rows: &[Activity]) {
        for row in rows {
            let i = match self.ids.iter().position(|i| *i == row.id) {
                Some(i) => i,
                None if self.ids.len() < INSTRUMENTS => {
                    self.ids.push(row.id.clone());
                    self.ids.len() - 1
                }
                None => continue,
            };
            if self.id_lanes.len() <= i {
                self.id_lanes.resize(i + 1, None);
            }
            if self.id_lanes[i].is_none() {
                self.id_lanes[i] = row.lane;
            }
        }
    }

    /// Numéro du `i`-ième instrument pour le moteur ([`tlm_core::Hit::tag`]).
    pub fn tag(&self, i: usize) -> u8 {
        self.tag_base + 1 + i as u8
    }

    /// Les numéros partent de `base + 1` (0 ou [`INSTRUMENTS`]) : le morceau
    /// qui enchaîne prend l'autre moitié, ses mutes ne touchent pas celui
    /// qui joue.
    pub fn set_tag_base(&mut self, base: u8) {
        self.tag_base = base;
    }

    pub fn tag_base(&self) -> u8 {
        self.tag_base
    }

    fn add_instruments(&mut self) -> Result<()> {
        for id in self.strudel.instruments()? {
            if !self.ids.contains(&id) && self.ids.len() < INSTRUMENTS {
                self.ids.push(id);
            }
        }
        Ok(())
    }

    /// Numéro de l'instrument d'un hap (son `id`) ; 0 : aucun.
    fn tag_of(&mut self, v: &Value) -> u8 {
        let Some(id) = v["id"].as_str() else { return 0 };
        match self.ids.iter().position(|i| i == id) {
            Some(i) => self.tag(i),
            None if self.ids.len() < INSTRUMENTS => {
                self.ids.push(id.into());
                self.tag(self.ids.len() - 1)
            }
            None => 0,
        }
    }

    /// Le morceau pour le moteur : sections, program changes des machines de
    /// `hardware` et stems mixés. Le moteur ne joue pas de pattern : tout vient
    /// des hits. Rend aussi les avertissements.
    pub fn engine_song(&mut self, name: &str, hardware: &Hardware) -> Result<(Song, Vec<String>)> {
        self.engine_song_waves(name, hardware, 0).map(|(song, warnings, _)| (song, warnings))
    }

    /// Comme [`Conductor::engine_song`], avec la forme d'onde de chaque stem
    /// en `buckets` tranches (pour l'écran).
    pub fn engine_song_waves(&mut self, name: &str, hardware: &Hardware, buckets: usize) -> Result<(Song, Vec<String>, Vec<StemWave>)> {
        let Some(def) = self.song.clone() else {
            let mut song = Song::endless(name, self.tempo);
            let inputs = self.input_lanes(&BTreeMap::new());
            self.section_inputs = vec![inputs];
            song.sections[0].inputs = Some(inputs);
            song.ducks = self.engine_ducks();
            return Ok((song, Vec::new(), Vec::new()));
        };
        let mut warnings = Vec::new();
        let mut sections = Vec::new();
        self.section_inputs.clear();
        for (part, (tempo, pulses)) in def.parts.iter().zip(self.sections.clone()) {
            let mut programs = Vec::new();
            for (machine, value) in &part.programs {
                match hardware.program_change(machine, value) {
                    Ok(pc) => programs.push(pc),
                    // Emplacement d'un suiveur : voir `Conductor::cues`.
                    Err(ProgramIssue::UnknownMachine) if hardware.slot(machine).is_some() => {}
                    Err(ProgramIssue::UnknownMachine) => {
                        let w = format!("{machine} : ni machine, ni emplacement d'un suiveur du profil matériel : ignoré");
                        if !warnings.contains(&w) {
                            warnings.push(w);
                        }
                    }
                    Err(ProgramIssue::UnknownProgram) => {
                        warnings.push(format!("partie {} : program {value:?} inconnu pour {machine}", part.name))
                    }
                }
            }
            let inputs = self.input_lanes(&part.route);
            sections.push(Section {
                name: part.name.clone(),
                tempo,
                beats: pulses.map(|p| (p / PPQN) as u32),
                looped: part.looped,
                programs,
                inputs: Some(inputs),
            });
            self.section_inputs.push(inputs);
        }
        let stems = self.stems_of(&def.stems);
        let (backings, waves, mixed) = mix_stems(&stems, self.rate, buckets)?;
        warnings.extend(mixed);
        let ducks = self.engine_ducks();
        let gains = self.engine_gains(&def);
        Ok((Song { name: def.name.clone(), sections, backings, ducks, gains }, warnings, waves))
    }

    /// Les stems à mixer : fichiers, volumes, filtres et bus du moteur.
    fn stems_of(&mut self, defs: &[StemDef]) -> Vec<Stem> {
        let mut stems = Vec::new();
        if self.machines_only {
            return stems;
        }
        for s in defs {
            let lane = match &s.mixbus {
                Some(bus) => self.lane(bus),
                None => self.buses.default_lane,
            };
            let eq = s.filters.iter().filter_map(stem_band).collect();
            stems.push(Stem { path: self.data.join(&s.file), volume: s.volume, lane, eq });
        }
        stems
    }

    /// Stems changés (volume, filtres, bus, ajout ou retrait) depuis la dernière
    /// réévaluation : à remixer ([`tlm_project::samples::mix_stems`]) puis
    /// passer au moteur ([`tlm_core::Input::Backings`]).
    pub fn take_stem_change(&mut self) -> Option<Vec<Stem>> {
        self.stem_change.take()
    }

    /// La section `from` commence à l'échantillon `start`, comme
    /// [`tlm_core::Engine::start_at`].
    pub fn start(&mut self, start: u64, from: usize) {
        self.instance = 0;
        self.placed = self.sections.get(from).map(|&(tempo, len)| Placed {
            section: from,
            start,
            offset: 0,
            len,
            timeline: Timeline::new(self.rate, tempo),
        });
        self.cursor = 0;
    }

    /// Plus rien à préparer, jusqu'au prochain [`Conductor::start`].
    pub fn stop(&mut self) {
        self.placed = None;
    }

    /// Réévalue le code : la suite des haps vient du nouveau code (ce qui est
    /// déjà parti au moteur est joué). La structure (parties, durées, tempos,
    /// routage) reste celle du chargement ; des stems changés sont à remixer
    /// ([`Conductor::take_stem_change`]). Rend les avertissements.
    pub fn evaluate(&mut self, code: &str) -> Result<Vec<String>> {
        self.strudel.evaluate(code)?;
        let mut warnings = Vec::new();
        let tempo = Tempo::from_bpm(self.strudel.cps() * 240.0);
        if self.song.is_none() && tempo != self.tempo {
            warnings.push(format!("tempo {} BPM : reste à {} BPM jusqu'au prochain lancement", tempo.bpm(), self.tempo.bpm()));
        }
        let song = self.strudel.song()?;
        let structure = |s: &Option<SongDef>| s.as_ref().map(|d| d.parts.clone());
        if structure(&song) != structure(&self.song) || self.strudel.routes()? != self.routes {
            warnings.push("structure du morceau modifiée : les patterns suivent, le reste au prochain lancement".into());
        }
        if let (Some(old), Some(new)) = (&self.song, &song)
            && old.stems != new.stems
        {
            let defs = new.stems.clone();
            self.stem_change = Some(self.stems_of(&defs));
            if let Some(def) = &mut self.song {
                def.stems = defs;
            }
        }
        if let (Some(old), Some(new)) = (&self.song, &song)
            && (old.gain, &old.bus_gains) != (new.gain, &new.bus_gains)
        {
            let new = new.clone();
            self.gain_change = Some(self.engine_gains(&new));
            if let Some(def) = &mut self.song {
                (def.gain, def.bus_gains) = (new.gain, new.bus_gains);
            }
        }
        let ducks = self.strudel.ducks()?;
        if ducks != self.ducks {
            self.ducks = ducks;
            self.duck_change = Some(self.engine_ducks());
        }
        self.load_samples()?;
        self.add_instruments()?;
        Ok(warnings)
    }

    /// Charge les samples des noms apparus dans `samples(...)`.
    /// Un nom déjà chargé avec les mêmes fichiers est gardé ; un chemin
    /// changé, ou un fichier qui manquait, est (re)chargé. L'ancien son
    /// reste dans la banque du moteur (il peut encore sonner).
    fn load_samples(&mut self) -> Result<()> {
        for (name, files) in self.strudel.samples()? {
            let loaded = self.names.get(&name).is_some_and(|i| i.len() == files.len());
            if loaded && self.sample_files.get(&name) == Some(&files) {
                continue;
            }
            let mut indices = Vec::new();
            for f in &files {
                let path = self.data.join(f);
                match load_audio(&path, self.rate) {
                    Ok(sample) => {
                        self.new_samples.push(sample);
                        indices.push(self.bank_len);
                        self.bank_len += 1;
                    }
                    Err(e) => self.warn(format!("sample {name} : {e:#}")),
                }
            }
            self.sample_files.insert(name.clone(), files);
            self.names.insert(name, indices);
        }
        Ok(())
    }

    fn warn(&mut self, message: String) {
        if self.warned.insert(message.clone()) {
            self.warnings.push(message);
        }
    }

    /// Avertissements nouveaux depuis le dernier appel (samples introuvables,
    /// sons inconnus…, et ceux de Strudel), chacun donné une fois.
    pub fn take_warnings(&mut self) -> Vec<String> {
        for w in self.strudel.take_warnings() {
            self.warn(w);
        }
        std::mem::take(&mut self.warnings)
    }

    /// Tout ce qui commence avant l'échantillon `until`, plus les samples
    /// nouvellement chargés (en tête, pour arriver avant leurs hits).
    /// `position(n)` dit où en est le moteur s'il joue la section numéro `n`
    /// depuis le lancement (`None` sinon) ; sans décision du moteur, la
    /// préparation s'arrête à la fin de la section.
    pub fn pump(&mut self, until: u64, mut position: impl FnMut(u32) -> Option<Position>) -> Result<Vec<Input>> {
        let mut out: Vec<Input> = self.new_samples.drain(..).map(Input::Sample).collect();
        while let Some(mut p) = self.placed {
            let engine = position(self.instance);
            // Un saut avance la fin de la section, toujours au-delà de ce qui
            // est déjà préparé.
            if let Some(pos) = engine
                && pos.length.is_some()
                && pos.length != p.len
            {
                p.len = pos.length;
                self.placed = Some(p);
            }
            if p.len.is_some_and(|len| self.cursor >= p.offset + len) {
                match engine.map(|pos| pos.next) {
                    Some(Upcoming::Section(next)) => self.advance(p, next),
                    Some(Upcoming::End | Upcoming::Song) => self.placed = None,
                    Some(Upcoming::Undecided) | None => break,
                }
                continue;
            }
            if p.start + p.timeline.sample_of_pulse(self.cursor - p.offset) >= until {
                break;
            }
            let cycles = |pulses: u64| pulses as f64 / CYCLE_PULSES as f64;
            let part = self.song.is_some().then_some(p.section);
            let t = Instant::now();
            let haps = self.strudel.query_part(part, cycles(self.cursor), cycles(self.cursor + STEP_PULSES))?;
            self.query_time += t.elapsed();
            self.haps += haps.len();
            for hap in &haps {
                let (tag, first) = (self.tag_of(&hap.value), out.len());
                self.translate(&p, hap, &mut out);
                let id = (tag as usize).checked_sub(self.tag_base as usize + 1);
                for input in &mut out[first..] {
                    let lane = match input {
                        Input::Hit(h) => Some(h.fx.sends.lane),
                        Input::Note(n) => Some(n.fx.sends.lane),
                        _ => None,
                    };
                    if let (Some(i), Some(lane)) = (id, lane) {
                        if self.id_lanes.len() <= i {
                            self.id_lanes.resize(i + 1, None);
                        }
                        self.id_lanes[i] = Some(lane);
                    }
                    match input {
                        Input::Hit(h) => h.tag = tag,
                        Input::Note(n) => n.tag = tag,
                        Input::Midi(.., t) => *t = tag,
                        _ => {}
                    }
                }
            }
            self.cursor += STEP_PULSES;
        }
        if self.machines_only {
            out.retain(|i| !matches!(i, Input::Hit(_) | Input::Note(_)));
        }
        Ok(out)
    }

    fn advance(&mut self, p: Placed, next: usize) {
        let len = p.len.unwrap_or(0);
        let Some(&(tempo, next_len)) = self.sections.get(next) else {
            self.placed = None;
            return;
        };
        // Un tour de boucle, ou une partie qui reprend le même pattern,
        // continue le compte des cycles ; sinon on repart du cycle 0.
        let same = |s: usize| self.song.as_ref().map_or(s, |d| d.parts[s].pattern);
        let offset = if same(next) == same(p.section) { p.offset + len } else { 0 };
        self.placed = Some(Placed {
            section: next,
            start: p.start + p.timeline.sample_of_pulse(len),
            offset,
            len: next_len,
            timeline: Timeline::new(self.rate, tempo),
        });
        self.cursor = offset;
        self.instance += 1;
    }

    fn translate(&mut self, p: &Placed, hap: &Hap, out: &mut Vec<Input>) {
        let (Ok(bn), Ok(bd), Ok(en), Ok(ed)) =
            (u128::try_from(hap.begin.0), u128::try_from(hap.begin.1), u128::try_from(hap.end.0), u128::try_from(hap.end.1))
        else {
            return;
        };
        // En impulsions rationnelles depuis le début de la section.
        let offset = p.offset as u128;
        let (b, e) = (bn * CYCLE_PULSES as u128, en * CYCLE_PULSES as u128);
        if b < offset * bd || p.len.is_some_and(|len| b >= (offset + len as u128) * bd) {
            return;
        }
        let at = p.start + p.timeline.sample_of_pulse_ratio(b - offset * bd, bd);
        let end = p.start + p.timeline.sample_of_pulse_ratio(e.saturating_sub(offset * ed), ed);
        let v = &hap.value;
        if !v.is_object() {
            return;
        }
        if !v["midiport"].is_null() {
            self.midi(v, at, end, out);
            return;
        }
        if let Some(name) = v["fx"].as_str() {
            self.effect(name, at, end, out);
            return;
        }
        // Comme superdough : sans `s`, un triangle ; les samples déclarés
        // passent avant les synthés du même nom.
        let s = v["s"].as_str().unwrap_or("triangle");
        let (Ok(dn), Ok(dd)) = (u128::try_from(hap.duration.0), u128::try_from(hap.duration.1)) else { return };
        // Fin de la durée jouée : début + durée, en impulsions rationnelles.
        let hold = p.timeline.sample_of_pulse_ratio((b - offset * bd) * dd + dn * CYCLE_PULSES as u128 * bd, bd * dd);
        let duration = (p.start + hold).saturating_sub(at);
        let filters = self.filters(v, duration);
        let fx = self.fx(v, p.timeline.tempo().bpm() / 240.0);
        if self.names.contains_key(s) {
            self.hit(v, at, end, filters, fx, out);
        } else if let Some(wave) = synth_wave(s) {
            self.synth(v, wave, at, duration, filters, fx, out);
        } else if !["-", "~", "_"].contains(&s) {
            self.warn(format!("son {s:?} inconnu : ni dans samples(...), ni un synthé"));
        }
    }

    /// Effet de scène de `fx("…")` : un stutter de [`STUTTERS`] de `at` à
    /// `end`, ou `tape`, un cassette stop sur cette durée.
    fn effect(&mut self, name: &str, at: u64, end: u64, out: &mut Vec<Input>) {
        if name == "tape" {
            out.push(Input::Effect { at, event: EffectEvent::TapeStop(end.saturating_sub(at).max(1)) });
        } else if let Some(i) = STUTTERS.iter().position(|s| s.name == name) {
            out.push(Input::Effect { at, event: EffectEvent::Stutter(i as u8) });
            out.push(Input::Effect { at: end, event: EffectEvent::Release });
        } else {
            let names: Vec<&str> = STUTTERS.iter().map(|s| s.name).chain(["tape"]).collect();
            self.warn(format!("fx {name:?} inconnu : {}", names.join(", ")));
        }
    }

    /// Note de synthé : `note` (36 par défaut, comme superdough) ou `freq`,
    /// `octave`, `gain` (0,8) × `velocity` × `postgain`, `pan`, ADSR
    /// (`attack`, `decay`, `sustain`, `release`), partiels (`partials` ou `n`).
    #[allow(clippy::too_many_arguments)]
    fn synth(&mut self, v: &Value, wave: Wave, at: u64, duration: u64, filters: Filters, fx: Fx, out: &mut Vec<Input>) {
        let num = |key: &str| v[key].as_f64();
        // `note || 36` : une note 0 compte comme absente, comme dans superdough.
        let note = num("note").filter(|n| *n != 0.0).unwrap_or(36.0);
        let freq = num("freq").filter(|f| *f != 0.0).unwrap_or_else(|| 440.0 * 2f64.powf((note - 69.0) / 12.0));
        let freq = freq * 2f64.powf(num("octave").unwrap_or(0.0));
        let gain = num("gain").unwrap_or(DEFAULT_GAIN) * num("velocity").unwrap_or(1.0);
        let env = ["attack", "decay", "sustain", "release"].map(|k| num(k).map(|x| x as f32));
        let partials = if v["partials"].is_null() { &v["n"] } else { &v["partials"] };
        let wave = match partials_of(partials) {
            Some(magnitudes) if wave != Wave::Sine => self.table(wave, &magnitudes, &v["phases"], out),
            _ => wave,
        };
        out.push(Input::Note(Note {
            gain: gain as f32,
            pan: num("pan").map(|p| p as f32),
            adsr: adsr_values(env, SYNTH_ADSR),
            filters,
            fm: self.fm(v, duration),
            fx,
            pitch: self.pitch(v, duration),
            vibrato: num("vib").filter(|r| *r > 0.0).map(|r| (r as f32, (num("vibmod").unwrap_or(0.5) * 100.0) as f32)),
            ..Note::new(at, duration, freq as f32, wave)
        }));
    }

    /// Cycle d'onde de `waveformN` (superdough) : partiels de la forme
    /// `wave` pondérés par `magnitudes`, normalisé à une crête de 1 comme
    /// une `PeriodicWave`. Calculé une fois, envoyé au moteur comme sample.
    fn table(&mut self, wave: Wave, magnitudes: &[f64], phases: &Value, out: &mut Vec<Input>) -> Wave {
        let key = format!("{wave:?} {magnitudes:?} {phases}");
        if let Some(&i) = self.tables.get(&key) {
            return Wave::Table(i);
        }
        let terms = |n: f64| match wave {
            Wave::Sawtooth => (0.0, -1.0 / n),
            Wave::Square => (0.0, if n % 2.0 == 0.0 { 0.0 } else { 1.0 / n }),
            Wave::Triangle => (if n % 2.0 == 0.0 { 0.0 } else { 1.0 / (n * n) }, 0.0),
            _ => (0.0, 1.0),
        };
        let mut coeffs = Vec::new();
        for (k, mag) in magnitudes.iter().enumerate() {
            let (r, i) = terms((k + 1) as f64);
            let (mut re, mut im) = (r * mag, i * mag);
            let phase = phases.get(k).and_then(Value::as_f64).unwrap_or(0.0);
            if phase != 0.0 {
                let (c, s) = ((std::f64::consts::TAU * phase).cos(), (std::f64::consts::TAU * phase).sin());
                // Même calcul que superdough, qui réutilise R déjà tourné.
                re = c * re - s * im;
                im = s * re + c * im;
            }
            coeffs.push((re, im));
        }
        let mut data: Vec<f32> = (0..TABLE_FRAMES)
            .map(|i| {
                let t = std::f64::consts::TAU * i as f64 / TABLE_FRAMES as f64;
                coeffs.iter().enumerate().map(|(k, (re, im))| re * (t * (k + 1) as f64).cos() + im * (t * (k + 1) as f64).sin()).sum::<f64>() as f32
            })
            .collect();
        let peak = data.iter().fold(0.0f32, |m, v| m.max(v.abs()));
        if peak > 0.0 {
            data.iter_mut().for_each(|v| *v /= peak);
        }
        out.push(Input::Sample(Sample::new(1, data)));
        let i = self.bank_len;
        self.bank_len += 1;
        self.tables.insert(key, i);
        Wave::Table(i)
    }

    /// `s`, `n` (indice, modulo), `gain` (0,8, comme superdough) × `velocity`,
    /// `pan` (0…1, absent : pas de panoramique), `speed` × transposition de
    /// `note`/`freq`, `begin`, `end`, `clip`, `cut`.
    fn hit(&mut self, v: &Value, at: u64, end: u64, filters: Filters, fx: Fx, out: &mut Vec<Input>) {
        let name = v["s"].as_str().unwrap_or_default();
        let Some(indices) = self.names.get(name).filter(|i| !i.is_empty()) else {
            self.warn(format!("sample {name:?} absent de samples(...)"));
            return;
        };
        let num = |key: &str, default: f64| v[key].as_f64().unwrap_or(default);
        let n = num("n", 0.0).max(0.0) as usize;
        // Transposition comme superdough (`getCommonSampleInfo`) : `freq` ou
        // `note`, 36 (c2) = hauteur d'origine du sample.
        let midi = match v["freq"].as_f64() {
            Some(f) => 69.0 + 12.0 * (f / 440.0).log2(),
            None => num("note", 36.0),
        };
        let speed = num("speed", 1.0) * 2f64.powf((midi - 36.0) / 12.0);
        out.push(Input::Hit(Hit {
            at,
            sample: indices[n % indices.len()],
            gain: (num("gain", DEFAULT_GAIN) * num("velocity", 1.0)) as f32,
            pan: v["pan"].as_f64().map(|p| p as f32),
            speed: speed as f32,
            begin: num("begin", 0.0) as f32,
            end: num("end", 1.0) as f32,
            length: v["clip"].as_f64().map(|c| (end.saturating_sub(at) as f64 * c).round() as u64),
            cut: num("cut", 0.0).clamp(0.0, u16::MAX as f64) as u16,
            filters,
            fx,
            tag: 0,
        }));
    }

    /// Effets de superdough : mise en forme (`coarse`, `crush`, `shape` +
    /// `shapevol`, `distort` + `distortvol` + `distorttype`), `postgain`, et
    /// orbit (`orbit`, `dry`, `delay` + `delaytime` ou `delaysync` +
    /// `delayfeedback`, `room` + `roomsize`, `roomfade`, `roomlp`,
    /// `roomdim`, `duckorbit` + `duckonset`, `duckattack`, `duckdepth`).
    fn fx(&mut self, v: &Value, cps: f64) -> Fx {
        let num = |key: &str| v[key].as_f64();
        let distort = num("distort").map(|amount| {
            let algo = match &v["distorttype"] {
                Value::String(name) => Distortion::from_name(name),
                Value::Number(n) => Distortion::from_index(n.as_f64().unwrap_or(0.0).max(0.0) as usize),
                _ => Distortion::SCurve,
            };
            (amount as f32, num("distortvol").unwrap_or(1.0) as f32, algo)
        });
        let shaping = Shaping {
            coarse: num("coarse").map(|x| x as f32),
            crush: num("crush").map(|x| x as f32),
            shape: num("shape").map(|x| (x as f32, num("shapevol").unwrap_or(1.0) as f32)),
            distort,
        };
        let orbit = orbit_index(num("orbit").unwrap_or(1.0) as i64);
        let lane = match v["mixbus"].as_str() {
            Some(bus) => self.lane(bus),
            None => self.buses.default_lane,
        };
        let mut sends = Sends {
            orbit,
            lane,
            dry: num("dry").unwrap_or(1.0) as f32,
            delay: num("delay").unwrap_or(0.0) as f32,
            delay_time: num("delaytime").unwrap_or_else(|| num("delaysync").unwrap_or(3.0 / 16.0) / cps) as f32,
            delay_feedback: num("delayfeedback").unwrap_or(0.5) as f32,
            room: num("room").unwrap_or(0.0) as f32,
            ..Sends::default()
        };
        if sends.room > 0.0 {
            // Les réglages absents gardent ceux de l'orbit, comme superdough.
            let room = &mut self.rooms[orbit as usize];
            let pick = |key: &str, current: f32| num(key).map_or(current, |x| x as f32);
            *room = RoomParams {
                size: Some(pick("roomsize", room.size.unwrap_or(2.0))),
                fade: Some(pick("roomfade", room.fade.unwrap_or(0.1))),
                lp: Some(pick("roomlp", room.lp.unwrap_or(15_000.0))),
                dim: Some(pick("roomdim", room.dim.unwrap_or(1_000.0))),
            };
            let params = *room;
            let key = [params.size, params.lp, params.dim].map(|x| x.unwrap_or(0.0).to_bits());
            let rate = self.rate;
            sends.room_params = params;
            sends.room_gain = *self.room_gains.entry(key).or_insert_with(|| room_gain(&params, rate));
        }
        let first = |x: &Value| match x {
            Value::Array(list) => list.first().and_then(Value::as_f64),
            other => other.as_f64(),
        };
        let targets: Vec<f64> = match &v["duckorbit"] {
            Value::Array(list) => list.iter().filter_map(Value::as_f64).collect(),
            other => other.as_f64().into_iter().collect(),
        };
        if !targets.is_empty() {
            sends.duck = Some(Duck {
                orbits: targets.iter().fold(0u16, |m, o| m | 1 << orbit_index(*o as i64)),
                onset: first(&v["duckonset"]).unwrap_or(0.0) as f32,
                attack: first(&v["duckattack"]).unwrap_or(0.1) as f32,
                depth: first(&v["duckdepth"]).unwrap_or(1.0) as f32,
            });
        }
        Fx { shaping, post: num("postgain").unwrap_or(1.0) as f32, sends }
    }

    /// Enveloppe de hauteur de superdough (`getPitchEnvelope`) : active dès
    /// qu'un de `pattack`, `pdecay`, `psustain`, `prelease`, `penv` est là ;
    /// `penv` en demi-tons (1), `panchor` (= `psustain`), `pcurve` (0 droite,
    /// 1 exponentielle).
    fn pitch(&self, v: &Value, hold: u64) -> Option<Automation> {
        let keys = ["pattack", "pdecay", "psustain", "prelease"];
        if keys.iter().all(|k| v[*k].is_null()) && v["penv"].is_null() {
            return None;
        }
        let num = |key: &str| v[key].as_f64();
        let curve = if num("pcurve") == Some(1.0) { Curve::Exponential } else { Curve::Linear };
        let [a, d, s, r] = adsr_values(keys.map(|k| num(k).map(|x| x as f32)), [0.2, 0.001, 1.0, 0.001]);
        let anchor = num("panchor").unwrap_or(s as f64);
        let cents = num("penv").unwrap_or(1.0) * 100.0;
        let (min, max) = (-cents * anchor, cents - cents * anchor);
        let sec = |x: f32| x as f64 * self.rate as f64;
        Some(Automation::adsr(sec(a), sec(d), s, sec(r), min as f32, max as f32, hold as f64, curve))
    }

    /// FM de superdough (`applyFM`) : `fmi` (alias `fm`) relie l'opérateur 1
    /// au porteur, `fmi2` le 2 au 1…, `fmiIJ` l'opérateur I à la cible J (0 :
    /// porteur). Par opérateur : `fmh` (rapport, 1), `fmwave` (sine),
    /// enveloppe `fmattack`…`fmrelease` en courbe `fmenv` ('exp' ou 'lin').
    fn fm(&mut self, v: &Value, hold: u64) -> Fm {
        let mut fm = Fm::default();
        let rate = self.rate as f64;
        let suffix = |i: usize| if i == 1 { String::new() } else { i.to_string() };
        let mut used = [false; FM_OPERATORS + 1];
        #[allow(clippy::needless_range_loop)]
        for i in 1..=8usize {
            for j in 0..=8usize {
                let control = if i == j + 1 { format!("fmi{}", suffix(i)) } else { format!("fmi{i}{j}") };
                let Some(amount) = v[&control].as_f64().filter(|a| *a != 0.0) else { continue };
                if i > FM_OPERATORS || j > FM_OPERATORS {
                    self.warn(format!("{control} : tlm s'arrête à {FM_OPERATORS} opérateurs FM"));
                    continue;
                }
                fm.link(i, j, amount as f32);
                used[i] = true;
            }
        }
        for i in (1..=FM_OPERATORS).filter(|&i| used[i]) {
            let s = suffix(i);
            let op = &mut fm.operators[i - 1];
            op.ratio = v[&format!("fmh{s}")].as_f64().unwrap_or(1.0) as f32;
            let wave = v[&format!("fmwave{s}")].as_str().unwrap_or("sine");
            op.wave = match synth_wave(wave) {
                Some(w) => w,
                None => {
                    self.warn(format!("fmwave{s}('{wave}') pas encore joué : sinus à la place"));
                    Wave::Sine
                }
            };
            let values = ["attack", "decay", "sustain", "release"].map(|k| v[&format!("fm{k}{s}")].as_f64().map(|x| x as f32));
            if values.iter().any(Option::is_some) {
                let [a, d, s_, r] = adsr_values(values, [0.001, 0.001, 1.0, 0.01]);
                let curve = if v[&format!("fmenv{s}")].as_str().unwrap_or("exp") == "exp" { Curve::Exponential } else { Curve::Linear };
                let sec = |x: f32| x as f64 * rate;
                op.env = Some(Automation::adsr(sec(a), sec(d), s_, sec(r), 0.0, 1.0, hold as f64, curve));
            }
        }
        fm
    }

    /// Filtres de superdough (`createFilter`) : passe-bas (`lpf` : `cutoff`,
    /// `resonance`, `lpattack`…`lprelease`, `lpenv`), passe-haut (`hpf` : `h…`)
    /// et passe-bande (`bpf` : `bandf`, `bandq`, `bp…`) ; `fanchor` ;
    /// `ftype` 0/'12db' ou 2/'24db' (le modèle 'ladder' n'est pas encore là).
    fn filters(&mut self, v: &Value, hold: u64) -> Filters {
        let steep = match &v["ftype"] {
            Value::Null => false,
            Value::Number(n) => n.as_f64().map(|n| n.rem_euclid(3.0).floor() as u8) == Some(2),
            Value::String(t) => t == "24db",
            _ => false,
        };
        if v["ftype"] == 1 || v["ftype"] == "ladder" {
            self.warn("ftype('ladder') pas encore joué : filtre 12 dB à la place".into());
        }
        let specs = [
            (FilterKind::Lowpass, "cutoff", "resonance", ["lpattack", "lpdecay", "lpsustain", "lprelease"], "lpenv"),
            (FilterKind::Highpass, "hcutoff", "hresonance", ["hpattack", "hpdecay", "hpsustain", "hprelease"], "hpenv"),
            (FilterKind::Bandpass, "bandf", "bandq", ["bpattack", "bpdecay", "bpsustain", "bprelease"], "bpenv"),
        ];
        let rate = self.rate as f64;
        let mut filters: Filters = [None; 3];
        for (slot, (kind, freq, q, adsr, env)) in filters.iter_mut().zip(specs) {
            let Some(frequency) = v[freq].as_f64() else { continue };
            let num = |key: &str| v[key].as_f64();
            let values = adsr.map(|k| num(k).map(|x| x as f32));
            let frequency = if values.iter().any(Option::is_some) || !v[env].is_null() {
                let env = num(env).unwrap_or(1.0);
                let anchor = num("fanchor").unwrap_or(0.0);
                let [a, d, s, r] = adsr_values(values, [0.005, 0.14, 0.0, 0.1]);
                let offset = env.abs() * anchor;
                let mut min = (2f64.powf(-offset) * frequency).clamp(0.0, 20_000.0) as f32;
                let mut max = (2f64.powf(env.abs() - offset) * frequency).clamp(0.0, 20_000.0) as f32;
                if env < 0.0 {
                    std::mem::swap(&mut min, &mut max);
                }
                let sec = |x: f32| x as f64 * rate;
                Automation::adsr(sec(a), sec(d), s, sec(r), min, max, hold as f64, Curve::Exponential)
            } else {
                Automation::constant(frequency as f32)
            };
            *slot = Some(Filter { kind, frequency, q: num(q).unwrap_or(1.0) as f32, steep });
        }
        filters
    }

    /// Note (`note`, sinon `n`) de `at` à `end`, `midichan` (1…16), vélocité
    /// `gain` × `velocity` ; `ccn`/`ccv` (0…1) et `progNum` au début.
    fn midi(&mut self, v: &Value, at: u64, end: u64, out: &mut Vec<Input>) {
        let port = match &v["midiport"] {
            Value::String(name) => self.machines.iter().position(|m| m.name.eq_ignore_ascii_case(name)),
            _ => (!self.machines.is_empty()).then_some(0),
        };
        let Some(port) = port else {
            self.warn(format!("machine MIDI {} absente du profil matériel", v["midiport"]));
            return;
        };
        let advance = self.machines[port].advance;
        let (at, end) = (at.saturating_sub(advance), end.saturating_sub(advance));
        let num = |key: &str| v[key].as_f64();
        let channel = (num("midichan").unwrap_or(1.0).clamp(1.0, 16.0) - 1.0) as u8;
        let port = port as u8;
        if let Some(program) = num("progNum") {
            out.push(Input::Midi(at, port, Message::program_change(channel, program.clamp(0.0, 127.0) as u8), 0));
        }
        if let (Some(cc), Some(value)) = (num("ccn"), num("ccv")) {
            let value = (value.clamp(0.0, 1.0) * 127.0).round() as u8;
            out.push(Input::Midi(at, port, Message::control_change(channel, cc.clamp(0.0, 127.0) as u8, value), 0));
        }
        if let Some(note) = num("note").or_else(|| num("n")) {
            let note = note.round().clamp(0.0, 127.0) as u8;
            let velocity = num("gain").unwrap_or(1.0) * num("velocity").unwrap_or(MIDI_VELOCITY);
            let velocity = (velocity.clamp(0.0, 1.0) * 127.0).floor() as u8;
            out.push(Input::Midi(at, port, Message::note_on(channel, note, velocity.max(1)), 0));
            out.push(Input::Midi(end.max(at + 1), port, Message::note_off(channel, note), 0));
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn machines() -> Vec<MidiMachine> {
        vec![MidiMachine { name: "Digitakt".into(), advance: 0 }, MidiMachine { name: "MC".into(), advance: 240 }]
    }

    fn midi(inputs: Vec<Input>) -> Vec<(u64, u8, Vec<u8>)> {
        inputs
            .into_iter()
            .map(|i| match i {
                Input::Midi(at, port, m, _) => (at, port, m.bytes().to_vec()),
                other => panic!("{other:?}"),
            })
            .collect()
    }

    #[test]
    fn midi_notes_are_placed_exactly_and_advanced_per_machine() {
        // 120 BPM : un cycle = 2 s = 96 000 échantillons.
        let code = r#"setcpm(30); note("c3 [e3 g3]").midi("MC").midichan(2).velocity(.5)"#;
        let mut c = Conductor::new(code, Path::new("."), 48_000, machines()).unwrap();
        c.start(1000, 0);
        let events = midi(c.pump(1000 + 96_000, |_| None).unwrap());
        let at = |s: u64| 1000 + s - 240;
        assert_eq!(
            events,
            [
                (at(0), 1, vec![0x91, 48, 63]),
                (at(48_000), 1, vec![0x81, 48, 0]),
                (at(48_000), 1, vec![0x91, 52, 63]),
                (at(72_000), 1, vec![0x81, 52, 0]),
                (at(72_000), 1, vec![0x91, 55, 63]),
                (at(96_000), 1, vec![0x81, 55, 0]),
            ]
        );
    }

    #[test]
    fn machines_only_keeps_midi_and_programs_only() {
        let code = r#"const A = part('A', 1, { Digitakt: 'A01' }, note("c e").s('sine'), s("bd"), note("c").midi("MC"))
            song('S', A).stems(stem('songs/S/a.flac'))"#;
        let mut c = Conductor::new(code, Path::new("."), 48_000, machines()).unwrap();
        c.set_machines_only(true);
        let hardware: Hardware = toml::from_str("name = 'x'\n[[machine]]\nname = 'Digitakt'\nchannel = 10\nport = 'x'").unwrap();
        let (song, warnings) = c.engine_song("S", &hardware).unwrap();
        assert!(song.backings.is_empty() && warnings.is_empty(), "{warnings:?}");
        assert_eq!(song.sections[0].programs.len(), 1);
        c.start(0, 0);
        let inputs = c.pump(96_000, |_| None).unwrap();
        assert!(!inputs.is_empty() && inputs.iter().all(|i| matches!(i, Input::Midi(..) | Input::Sample(_))), "{inputs:?}");
    }

    #[test]
    fn instruments_are_numbered_from_the_tag_base() {
        let code = r#"const lead = mc(1); const pad = mc(2); const off = mc(3)
            stack(lead("x"), pad("x"), note(1).midi("MC").id("extra"), note(2).midi("MC"))
            // off("x")"#;
        let mut c = Conductor::new(code, Path::new("."), 48_000, machines()).unwrap();
        c.set_tag_base(INSTRUMENTS as u8);
        c.start(0, 0);
        let inputs = c.pump(1000, |_| None).unwrap();
        let mut tags: Vec<u8> = inputs.iter().filter_map(|i| if let Input::Midi(.., tag) = i { Some(*tag) } else { None }).collect();
        tags.dedup();
        assert_eq!(tags, [128, 129, 130, 0]);
        assert_eq!(c.instruments(), ["lead", "pad", "extra"]);
    }

    #[test]
    fn unknown_samples_and_machines_are_skipped() {
        let code = r#"stack(s("nope"), note("c").midi("Moog"), note("d").midi())"#;
        let mut c = Conductor::new(code, Path::new("."), 48_000, machines()).unwrap();
        c.start(0, 0);
        let inputs = c.pump(1, |_| None).unwrap();
        // Seule `.midi()` sans nom passe : première machine.
        assert!(matches!(inputs.as_slice(), [Input::Midi(0, 0, ..), Input::Midi(_, 0, ..)]), "{inputs:?}");
    }

    #[test]
    fn changed_stems_are_remixed_not_postponed() {
        let code = |gain: &str, notes: &str| {
            format!("const A = part('A', 1, note(\"{notes}\").s('sine'))\nsong('S', A).stems(stem('songs/S/a.flac').gain({gain}).mixbus('bass'))")
        };
        let mut c = Conductor::new(&code(".5", "c3"), Path::new("."), 48_000, machines()).unwrap();
        assert!(c.take_stem_change().is_none());
        // Les notes seules : rien à remixer.
        assert!(c.evaluate(&code(".5", "e3")).unwrap().is_empty());
        assert!(c.take_stem_change().is_none());
        // Le volume : à remixer, sans « structure modifiée ».
        assert!(c.evaluate(&code(".8", "e3")).unwrap().is_empty());
        let stems = c.take_stem_change().expect("stems à remixer");
        assert_eq!((stems.len(), stems[0].volume), (1, 0.8));
        assert!(stems[0].path.ends_with("songs/S/a.flac"));
        // Déjà pris en compte : le même code ne redemande rien.
        c.evaluate(&code(".8", "e3")).unwrap();
        assert!(c.take_stem_change().is_none());
    }

    #[test]
    fn changed_sample_path_reloads_on_evaluate() {
        let dir = std::env::temp_dir().join(format!("tlm-reload-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        for (name, value) in [("a.wav", 0.25f32), ("b.wav", 0.5)] {
            let spec = hound::WavSpec { channels: 1, sample_rate: 48_000, bits_per_sample: 32, sample_format: hound::SampleFormat::Float };
            let mut w = hound::WavWriter::create(dir.join(name), spec).unwrap();
            (0..4).for_each(|_| w.write_sample(value).unwrap());
            w.finalize().unwrap();
        }
        let code = |file: &str| format!("samples({{ crash: '{file}' }})\ns(\"crash\")");
        let mut c = Conductor::new(&code("a.wav"), &dir, 48_000, machines()).unwrap();
        c.start(0, 0);
        let hit = |inputs: Vec<Input>| inputs.into_iter().find_map(|i| if let Input::Hit(h) = i { Some(h.sample) } else { None });
        let first = hit(c.pump(1, |_| None).unwrap()).unwrap();
        // Même code : rien de rechargé. Chemin changé : un nouveau sample.
        c.evaluate(&code("a.wav")).unwrap();
        assert_eq!(c.bank_len(), first + 1);
        c.evaluate(&code("b.wav")).unwrap();
        let inputs = c.pump(96_000 * 2, |_| None).unwrap();
        assert!(inputs.iter().any(|i| matches!(i, Input::Sample(_))));
        assert_eq!(hit(inputs), Some(first + 1));
        for name in ["a.wav", "b.wav"] {
            std::fs::remove_file(dir.join(name)).unwrap();
        }
        std::fs::remove_dir(&dir).unwrap();
    }

    #[test]
    fn fx_lines_become_timed_effects() {
        let mut c = Conductor::new("setcpm(30)\nfx(\"~ st16 tape wah\")", Path::new("."), 48_000, machines()).unwrap();
        c.start(0, 0);
        let inputs = c.pump(96_000, |_| None).unwrap();
        let effects: Vec<(u64, EffectEvent)> =
            inputs.iter().filter_map(|i| if let Input::Effect { at, event } = i { Some((*at, *event)) } else { None }).collect();
        // Un cycle = 96 000 : chaque mot dure 24 000 trames.
        assert_eq!(
            effects,
            [(24_000, EffectEvent::Stutter(2)), (48_000, EffectEvent::Release), (48_000, EffectEvent::TapeStop(24_000))]
        );
        assert!(!inputs.iter().any(|i| matches!(i, Input::Note(_))), "pas de triangle : {inputs:?}");
        let warnings = c.take_warnings();
        assert!(warnings.iter().any(|w| w.contains("\"wah\"") && w.contains("st16")), "{warnings:?}");
    }

    #[test]
    fn ducks_resolve_buses_and_follow_the_code() {
        let code = "setcpm(30)\nduck({ bass: { by: 'kick', depth: .4, threshold: -20 }, pad: 'kick', main: 'main' })\nsong('S', part('A', 1))";
        let names = ["bus.bass", "bus.kick", "bus.main"].map(String::from).to_vec();
        let buses = Buses { names, default_lane: 2, sources: Vec::new(), input_lanes: Vec::new() };
        let mut c = Conductor::new(code, Path::new("."), 48_000, machines()).unwrap();
        // Sans bus (rendu en WAV) : rien.
        assert!(c.engine_ducks().iter().all(Option::is_none));
        c.set_buses(buses);
        let (song, ..) = c.engine_song_waves("S", &Hardware::builtin(), 0).unwrap();
        let bass = song.ducks[0].expect("bass baissé par kick");
        assert_eq!((bass.by, bass.depth, bass.release), (1, 0.4, 0.12));
        assert!((bass.threshold - 0.1).abs() < 1e-6);
        assert!(song.ducks[1..].iter().all(Option::is_none));
        let warnings = c.take_warnings();
        assert!(warnings.iter().any(|w| w.contains("\"pad\"")) && warnings.iter().any(|w| w.contains("par lui-même")), "{warnings:?}");
        assert_eq!(c.duck_view(), [("bass".to_string(), "kick".to_string())]);
        // Changé en direct : à envoyer ; inchangé : rien.
        c.evaluate(code).unwrap();
        assert!(c.take_duck_change().is_none());
        c.evaluate(&code.replace(".4", ".7")).unwrap();
        assert_eq!(c.take_duck_change().unwrap()[0].unwrap().depth, 0.7);
        c.evaluate("setcpm(30)\nsong('S', part('A', 1))").unwrap();
        assert!(c.take_duck_change().unwrap().iter().all(Option::is_none));
    }

    #[test]
    fn song_gains_resolve_buses_and_follow_the_code() {
        let code = "setcpm(30)\nsong('S', part('A', 1)).gain(.9).gain({ bass: .5, pad: .1 })";
        let names = ["bus.bass", "bus.kick", "bus.main"].map(String::from).to_vec();
        let mut c = Conductor::new(code, Path::new("."), 48_000, machines()).unwrap();
        // Sans bus (rendu en WAV) : le volume de tout le morceau seulement.
        let (song, ..) = c.engine_song_waves("S", &Hardware::builtin(), 0).unwrap();
        assert!(song.gains.0.iter().all(|&g| g == 0.9));
        c.set_buses(Buses { names, default_lane: 2, sources: Vec::new(), input_lanes: Vec::new() });
        let (song, ..) = c.engine_song_waves("S", &Hardware::builtin(), 0).unwrap();
        assert_eq!(&song.gains.0[..3], &[0.45, 0.9, 0.9]);
        assert!(c.take_warnings().iter().any(|w| w.contains("\"pad\"")));
        // Changé en direct : à envoyer ; inchangé : rien.
        c.evaluate(code).unwrap();
        assert!(c.take_gain_change().is_none());
        c.evaluate("setcpm(30)\nsong('S', part('A', 1))").unwrap();
        assert!(c.take_gain_change().unwrap().0.iter().all(|&g| g == 1.0));
    }

    #[test]
    fn activity_spans_the_whole_song_with_buses() {
        // A : 2 cycles de kick, B : 2 cycles de basse seule.
        let code = r#"
            setcpm(30)
            const kick = inst(x => x.s('sine').mixbus('kick'))
            const bass = inst(x => x.s('saw').mixbus('bass'))
            const md = inst(x => x.midi('MC'))
            const A = part('A', 2, kick("x x x x"), md("c3"))
            const B = part('B', 2, bass("c2 ~ c2 c2"))
            song('S', A, B)
        "#;
        let names = ["bus.bass", "bus.kick", "bus.main"].map(String::from).to_vec();
        let buses = Buses { names, default_lane: 2, sources: Vec::new(), input_lanes: Vec::new() };
        let rows = scan_activity(code, &buses, 4).unwrap();
        let row = |id: &str| rows.iter().find(|r| r.id == id).unwrap();
        assert_eq!((row("kick").lane, row("kick").peaks.clone()), (Some(1), vec![1.0, 1.0, 0.0, 0.0]));
        assert_eq!(row("bass").lane, Some(0));
        assert_eq!(row("bass").peaks.iter().map(|p| *p > 0.0).collect::<Vec<_>>(), [false, false, true, true]);
        assert_eq!(row("md").lane, None);
        // Les instruments vus ont leur bus avant d'avoir joué.
        let mut c = Conductor::new(code, Path::new("."), 48_000, machines()).unwrap();
        c.set_buses(buses);
        c.know_activity(&rows);
        let kick = c.instruments().iter().position(|i| i == "kick").unwrap();
        assert_eq!(c.instrument_bus(kick), Some("kick"));
    }

    #[test]
    fn mix_buses_reach_hits_sections_and_instruments() {
        let code = r#"
            route({ 'cycles.r': 'midhigh', 'absente': 'kick' })
            const kick = inst(x => x.s('sine').mixbus('kick'))
            const lead = inst(x => x.s('saw').mixbus('inconnu'))
            const A = part('A', 1, kick("x"), lead("c4"))
            song('S', A, A.route({ 'cycles.r': 'bass' }), A)
        "#;
        let mut c = Conductor::new(code, Path::new("."), 48_000, machines()).unwrap();
        let names = ["bus.bass", "bus.kick", "bus.midhigh"].map(String::from).to_vec();
        c.set_buses(Buses { names, default_lane: 2, sources: vec![("cycles.r".into(), 0)], input_lanes: vec![0] });
        let (song, _) = c.engine_song("S", &Hardware::builtin()).unwrap();
        let lanes: Vec<u8> = song.sections.iter().map(|s| s.inputs.unwrap()[0]).collect();
        assert_eq!(lanes, [2, 0, 2]);
        assert_eq!(c.route_changes(), [Some("cycles.r → midhigh".into()), Some("cycles.r → bass".into()), Some("cycles.r → midhigh".into())]);
        c.start(0, 0);
        let inputs = c.pump(1000, |_| None).unwrap();
        let lanes: Vec<u8> = inputs.iter().filter_map(|i| if let Input::Note(n) = i { Some(n.fx.sends.lane) } else { None }).collect();
        assert_eq!(lanes, [1, 2]);
        assert_eq!((c.instrument_bus(0), c.instrument_bus(1)), (Some("kick"), Some("midhigh")));
        assert!(c.take_warnings().iter().any(|w| w.contains("\"inconnu\"")));
    }

    /// Le moteur à la section numéro `n`, qui a décidé `decisions[n]`.
    fn decided(decisions: &[Upcoming], n: u32) -> Option<Position> {
        decisions.get(n as usize).map(|&next| Position { instance: n, next, ..Position::default() })
    }

    /// Notes (numéro, échantillon) d'un morceau à 120 BPM : un cycle = 96 000.
    fn song_notes(decisions: &[Upcoming]) -> Vec<(u8, u64)> {
        let code = r#"
            const a = note("<60 61>").midi(), b = note("70 71 72 73").midi()
            song('T', part('A', 1, a).loop(), part('B', .5, b).bpm(60))
        "#;
        let mut c = Conductor::new(code, Path::new("."), 48_000, machines()).unwrap();
        assert_eq!(c.song_def().unwrap().parts.len(), 2);
        c.start(0, 0);
        midi(c.pump(u64::MAX, |n| decided(decisions, n)).unwrap())
            .into_iter()
            .filter(|e| e.2[0] == 0x90)
            .map(|e| (e.2[1], e.0))
            .collect()
    }

    #[test]
    fn song_follows_the_engine_decisions() {
        // Sans décision, on s'arrête à la fin de la première partie.
        assert_eq!(song_notes(&[]), [(60, 0)]);
        // Deux tours de A (le compte des cycles continue : 60 puis 61), puis
        // B à 60 BPM : un demi-cycle (2 noires = 2 s), deux notes, et fin.
        let d = [Upcoming::Section(0), Upcoming::Section(1), Upcoming::End];
        assert_eq!(song_notes(&d), [(60, 0), (61, 96_000), (70, 192_000), (71, 240_000)]);
        // Indécis : on attend.
        assert_eq!(song_notes(&[Upcoming::Section(0), Upcoming::Undecided]), [(60, 0), (61, 96_000)]);
    }

    #[test]
    fn a_jump_shortens_the_part() {
        let code = r#"song('T', part('A', 4, note("60 61").midi()), part('B', 1, note("70").midi()))"#;
        let mut c = Conductor::new(code, Path::new("."), 48_000, machines()).unwrap();
        c.start(0, 0);
        // Le moteur a avancé la fin de A à la 2e mesure, et B suit.
        let jumped = |n| {
            let next = [Upcoming::Section(1), Upcoming::End];
            decided(&next, n).map(|p| Position { length: (n == 0).then_some(2 * CYCLE_PULSES), ..p })
        };
        let notes: Vec<(u8, u64)> = midi(c.pump(u64::MAX, jumped).unwrap())
            .into_iter()
            .filter(|e| e.2[0] == 0x90)
            .map(|e| (e.2[1], e.0))
            .collect();
        assert_eq!(notes, [(60, 0), (61, 48_000), (60, 96_000), (61, 144_000), (70, 192_000)]);
    }

    #[test]
    fn a_part_with_the_same_pattern_continues_it() {
        let code = r#"
            const a = note("<60 61 62>").midi()
            song('T', part('A', 1, a), part('B', 1, a), part('C', 1, a.fast(1)))
        "#;
        let mut c = Conductor::new(code, Path::new("."), 48_000, machines()).unwrap();
        c.start(0, 0);
        let d = [Upcoming::Section(1), Upcoming::Section(2), Upcoming::End];
        let notes: Vec<u8> = midi(c.pump(u64::MAX, |n| decided(&d, n)).unwrap())
            .into_iter()
            .filter(|e| e.2[0] == 0x90)
            .map(|e| e.2[1])
            .collect();
        // B continue A ; C est un autre objet : il repart du cycle 0.
        assert_eq!(notes, [60, 61, 60]);
    }

    fn notes(code: &str, until: u64) -> (Vec<Note>, usize) {
        let mut c = Conductor::new(code, Path::new("."), 48_000, Vec::new()).unwrap();
        c.start(0, 0);
        let inputs = c.pump(until, |_| None).unwrap();
        let tables = inputs.iter().filter(|i| matches!(i, Input::Sample(_))).count();
        let notes = inputs.into_iter().filter_map(|i| if let Input::Note(n) = i { Some(n) } else { None }).collect();
        (notes, tables)
    }

    #[test]
    fn synth_notes_follow_superdough_defaults() {
        // 120 BPM : un cycle = 96 000 échantillons.
        let (n, _) = notes(r#"setcpm(30); note("a4 [c5 ~]").s("sawtooth").clip(.5)"#, 96_000);
        assert_eq!(n.len(), 2);
        assert_eq!((n[0].at, n[0].duration, n[0].wave), (0, 24_000, Wave::Sawtooth));
        assert!((n[0].freq - 440.0).abs() < 1e-3 && (n[1].freq - 523.2511).abs() < 1e-2);
        assert_eq!((n[1].at, n[1].duration), (48_000, 12_000));
        assert_eq!((n[0].gain, n[0].pan, n[0].adsr), (0.8, None, SYNTH_ADSR));
        // Sans `s` : triangle ; sans note : 36 (do 2) ; enveloppe partielle.
        let (n, _) = notes(r#"setcpm(30); s("~").n(0).decay(.2).gain(.5).velocity(.5).pan(0)"#, 96_000);
        assert!(n.is_empty());
        let (n, _) = notes(r#"setcpm(30); decay("0.2").gain(.5).velocity(.5).pan(0)"#, 96_000);
        assert_eq!(n[0].wave, Wave::Triangle);
        assert!((n[0].freq - 65.406).abs() < 1e-2);
        assert_eq!((n[0].gain, n[0].pan, n[0].adsr), (0.25, Some(0.0), [0.001, 0.2, 0.001, 0.01]));
    }

    #[test]
    fn filters_and_their_envelopes() {
        let (n, _) = notes(r#"setcpm(30); note("c2").s("saw").lpf(1000).lpenv(2).hpf(50).ftype('24db')"#, 1);
        let [Some(lp), Some(hp), None] = n[0].filters else { panic!("{:?}", n[0].filters) };
        assert_eq!((lp.kind, lp.q, lp.steep), (FilterKind::Lowpass, 1.0, true));
        // Enveloppe par défaut (0.005, 0.14, 0, 0.1) de 1000 à 4000 Hz.
        assert!((lp.frequency.value(0.0) - 1000.0).abs() < 0.1);
        assert!((lp.frequency.value(240.0) - 4000.0).abs() < 0.1);
        assert!((lp.frequency.value(240.0 + 0.14 * 48_000.0) - 1000.0).abs() < 0.1);
        assert_eq!((hp.kind, hp.frequency.value(1000.0)), (FilterKind::Highpass, 50.0));
        // Sur un sample aussi.
        let mut c = Conductor::new(r#"samples({ k: 'k.wav' }); s("k").bpf(300).bandq(4)"#, Path::new("."), 48_000, Vec::new()).unwrap();
        c.names.insert("k".into(), vec![0]);
        c.start(0, 0);
        let hit = c.pump(1, |_| None).unwrap().into_iter().find_map(|i| if let Input::Hit(h) = i { Some(h) } else { None }).unwrap();
        let bp = hit.filters[2].unwrap();
        assert_eq!((bp.kind, bp.q, bp.frequency.value(0.0)), (FilterKind::Bandpass, 4.0, 300.0));
    }

    #[test]
    fn sample_gain_and_pan_default_like_superdough() {
        let code = r#"samples({ k: 'k.wav' }); cat(s("k"), s("k").gain(.5), s("k").velocity(.5).pan(.25))"#;
        let mut c = Conductor::new(code, Path::new("."), 48_000, Vec::new()).unwrap();
        c.names.insert("k".into(), vec![0]);
        c.start(0, 0);
        // Trois cycles de 2 s.
        let hits: Vec<(f32, Option<f32>)> =
            c.pump(3 * 96_000, |_| None).unwrap().into_iter().filter_map(|i| if let Input::Hit(h) = i { Some((h.gain, h.pan)) } else { None }).collect();
        assert_eq!(hits, [(0.8, None), (0.5, None), (0.4, Some(0.25))]);
    }

    #[test]
    fn sample_notes_transpose_like_superdough() {
        let code = r#"samples({ k: 'k.wav' }); s("k*4").note("<[c2 c3 g1 ~]>").speed("<[1 1 1 -1]>")"#;
        let mut c = Conductor::new(code, Path::new("."), 48_000, Vec::new()).unwrap();
        c.names.insert("k".into(), vec![0]);
        c.start(0, 0);
        // Un cycle (2 s par défaut).
        let speeds: Vec<f32> =
            c.pump(96_000, |_| None).unwrap().into_iter().filter_map(|i| if let Input::Hit(h) = i { Some(h.speed) } else { None }).collect();
        assert_eq!(speeds.len(), 3, "{speeds:?}");
        // c2 = hauteur d'origine, c3 = une octave au-dessus, g1 = une quarte en dessous.
        assert!((speeds[0] - 1.0).abs() < 1e-6 && (speeds[1] - 2.0).abs() < 1e-6, "{speeds:?}");
        assert!((speeds[2] - 2f32.powf(-5.0 / 12.0)).abs() < 1e-6, "{speeds:?}");
    }

    #[test]
    fn fm_matrix_and_operators() {
        let code = r#"setcpm(30); note("c3").s("saw").fm(4).fmh(2).fmattack(.1).fmenv("lin").fm2(1).fmi21(3).fmwave2("square")"#;
        let (n, _) = notes(code, 1);
        // Comme superdough, le lien 2 → 1 se lit dans `fmi2` : `fmi21` est
        // ignoré.
        let mut expected = Fm::default();
        expected.link(1, 0, 4.0);
        expected.link(2, 1, 1.0);
        expected.operators = n[0].fm.operators;
        assert_eq!(n[0].fm, expected);
        assert_eq!(n[0].fm.operators[0].ratio, 2.0);
        assert_eq!(n[0].fm.operators[1].wave, Wave::Square);
        let env = n[0].fm.operators[0].env.unwrap();
        assert!((env.value(2400.0) - 0.5).abs() < 1e-3, "attaque linéaire de 0.1 s");
        assert!(n[0].fm.operators[1].env.is_none());
    }

    #[test]
    fn effects_follow_superdough_controls() {
        let code = r#"setcpm(30); note("c3").s("saw").delay(.5).delayfb(.6).room(.3).rsize(4).orbit(2)
            .duckorbit(1).duckattack(.2).shape(.4).distort("2:.5:fold").crush(4).coarse(3).postgain(1.5).dry(.5)"#;
        let (n, _) = notes(code, 1);
        let fx = n[0].fx;
        assert_eq!(fx.shaping.coarse, Some(3.0));
        assert_eq!(fx.shaping.crush, Some(4.0));
        assert_eq!(fx.shaping.shape, Some((0.4, 1.0)));
        assert_eq!(fx.shaping.distort, Some((2.0, 0.5, Distortion::Fold)));
        assert_eq!((fx.post, n[0].gain), (1.5, 0.8));
        let s = fx.sends;
        assert_eq!((s.orbit, s.dry, s.delay, s.delay_feedback), (1, 0.5, 0.5, 0.6));
        // delaysync 3/16 de cycle à 120 BPM (cps 0.5) : 0.375 s.
        assert_eq!(s.delay_time, 0.375);
        assert_eq!((s.room, s.room_params.size, s.room_params.lp), (0.3, Some(4.0), Some(15_000.0)));
        assert!(s.room_gain > 0.0);
        assert_eq!(s.duck, Some(Duck { orbits: 1, onset: 0.0, attack: 0.2, depth: 1.0 }));
        // Enveloppe de hauteur d'un kick : part 24 demi-tons au-dessus.
        let (n, _) = notes(r#"note("c1").s("sine").penv(24).pdecay(.08)"#, 1);
        let p = n[0].pitch.unwrap();
        assert!((p.value(48.0) - 2400.0).abs() < 5.0 && p.value(4800.0).abs() < 5.0);
        assert!(n[0].vibrato.is_none());
        // Sans effet : orbit 1, rien d'envoyé (le temps de délai par défaut
        // est calculé quand même, sans effet sans `delay`).
        let (n, _) = notes(r#"note("c3")"#, 1);
        let mut plain = Fx::default();
        plain.sends.delay_time = 0.375;
        assert_eq!(n[0].fx, plain);
    }

    #[test]
    fn partials_become_shared_wave_tables() {
        let (n, tables) = notes(r#"setcpm(30); note("c3*4").s("<sawtooth sine>").n("<4 4>")"#, 2 * 96_000);
        assert_eq!(tables, 1, "un seul cycle calculé pour 4 notes");
        assert_eq!(n[0].wave, Wave::Table(0));
        assert_eq!(n[4].wave, Wave::Sine, "le sinus ignore les partiels");
    }

    #[test]
    fn parts_need_whole_beats() {
        let code = r#"song('T', part('A', 1/3, s("bd")))"#;
        let e = Conductor::new(code, Path::new("."), 48_000, Vec::new()).err().unwrap();
        assert!(e.to_string().contains("nombre entier de noires"), "{e}");
    }

    #[test]
    fn cues_keep_slot_values_from_part_to_part() {
        let code = r#"setcpm(30)
            song('S',
              part('A', 1, { Digitakt: 'A01', sceno: 'S/A', MAZ: 'Clean' }),
              part('B', 2, { Sceno: 'S/B' }).bpm(90),
              part('C', 1, { Inconnu: 'x' }))"#;
        let hardware: Hardware = toml::from_str(
            "[[machine]]\nname = 'Digitakt'\nchannel = 10\nport = 'x'\n\
             [followers.Rack]\naddress = '127.0.0.1:9000'\nslots = ['MAZ']\n\
             [followers.Scene]\naddress = '127.0.0.1:9001'\nslots = ['Sceno']",
        )
        .unwrap();
        let mut c = Conductor::new(code, Path::new("."), 48_000, machines()).unwrap();
        let (_, warnings) = c.engine_song("S", &hardware).unwrap();
        assert_eq!(warnings, ["Inconnu : ni machine, ni emplacement d'un suiveur du profil matériel : ignoré"]);
        let values = |pairs: &[(&str, &str)]| pairs.iter().map(|(a, b)| (a.to_string(), b.to_string())).collect::<Values>();
        let cues = c.cues(&hardware);
        assert_eq!(
            cues.parts,
            [
                PartCue { bpm: 120.0, beats: Some(4.0), start: 0.0, values: values(&[("MAZ", "Clean"), ("Sceno", "S/A")]) },
                PartCue { bpm: 90.0, beats: Some(8.0), start: 2.0, values: values(&[("MAZ", "Clean"), ("Sceno", "S/B")]) },
                PartCue { bpm: 120.0, beats: Some(4.0), start: 2.0 + 8.0 * 60.0 / 90.0, values: values(&[("MAZ", "Clean"), ("Sceno", "S/B")]) },
            ]
        );
    }
}
