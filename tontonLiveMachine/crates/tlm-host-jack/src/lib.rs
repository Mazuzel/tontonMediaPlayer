//! Hôte JACK : le moteur tourne dans le callback, l'audio et le MIDI sortent
//! dans le même cycle, horodatés à l'échantillon près.
//!
//! Sous PipeWire, l'API JACK est fournie par `pipewire-jack` ; les ports MIDI
//! matériels (Digitakt…) y apparaissent comme des ports JACK.

use std::sync::atomic::{AtomicBool, AtomicU32, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};

use tlm_core::engine::MAX_OUTPUTS;
use tlm_core::{LANES, MAX_INPUTS};

use anyhow::{Context, Result, bail};
use jack::{AudioIn, AudioOut, Client, ClientOptions, Control, MidiOut, PortFlags, ProcessScope, RawMidi};
use tlm_core::{Effect, Engine, Input, Position, ReadySong, Upcoming};
use tlm_core::midi::{Message, MidiSink};

/// Taille maximale de bloc traitée d'un coup ; les blocs JACK plus grands sont
/// découpés. Le tampon est alloué avant l'activation.
const MAX_BLOCK: usize = 4096;
/// Entrées (hits, samples, MIDI) en transit vers le callback.
const INPUT_QUEUE: usize = 4096;
/// Songs remplacées, en route pour être libérées hors du callback.
const RETIRED_QUEUE: usize = 8;
/// Entrées audio au plus (le callback les range dans un tableau fixe).
pub const MAX_AUDIO_INPUTS: usize = MAX_INPUTS;
/// File de l'enregistrement ([`Connections::record`]), en secondes : le fil
/// qui écrit le fichier peut prendre ce retard sans rien perdre.
const RECORD_SECONDS: usize = 10;

/// Client JACK ouvert, pas encore actif : on lit sa fréquence avant de
/// construire le moteur.
pub struct Host {
    client: Client,
}

/// Une sortie MIDI : un port JACK par machine, dans l'ordre des sorties du
/// moteur.
#[derive(Clone, Debug)]
pub struct MidiPort {
    /// Nom du port créé (`midi_<name>`).
    pub name: String,
    /// Relier le port au premier port d'entrée dont le nom contient ce texte
    /// (insensible à la casse), par exemple `"digitakt"`.
    pub connect_to: String,
}

/// Où relier un port audio.
#[derive(Clone, Debug, PartialEq)]
pub enum Target {
    /// Le seul port dont le nom correspond à cette regex.
    Regex(String),
    /// Le n-ième port physique (à partir de 1).
    Physical(usize),
    /// Sortie : les deux premiers canaux de la sortie par défaut de
    /// PipeWire (G et D, ou un seul si elle est mono).
    Default,
}

/// Un port audio de tlm (entrée ou sortie).
#[derive(Clone, Debug)]
pub struct AudioPort {
    /// Nom du port créé.
    pub name: String,
    pub target: Target,
}

/// Les ports à créer et où les relier à l'activation.
#[derive(Clone, Debug, Default)]
pub struct Connections {
    /// Relier les ports audio (faux : rien ne sort ni n'entre).
    pub audio: bool,
    /// Dans l'ordre des entrées du moteur ([`tlm_core::Engine::input_lanes`]).
    pub inputs: Vec<AudioPort>,
    pub outputs: Vec<AudioPort>,
    /// Bus de mix rendus par le moteur (1 à [`LANES`]).
    pub lanes: usize,
    /// Par sortie : gains linéaires de [bus 0 G, bus 0 D, bus 1 G, …].
    pub gains: Vec<Vec<f32>>,
    pub midi: Vec<MidiPort>,
    /// Recopier le mix des bus (somme stéréo, avant les gains de salle) dans
    /// une file, pour [`Running::take_recording`].
    pub record: bool,
}

/// Un port audio de tlm et celui auquel il est relié.
#[derive(Clone, Debug)]
pub struct AudioLink {
    pub port: String,
    pub input: bool,
    /// Les ports reliés ; aucun : rien ne correspond (appareil absent).
    pub peers: Vec<String>,
}

/// Le moteur tourne ; le lâcher arrête le client.
pub struct Running {
    client: jack::AsyncClient<Notifications, Process>,
    shared: Arc<Shared>,
    inputs: Mutex<rtrb::Producer<Input>>,
    retired: Mutex<rtrb::Consumer<ReadySong>>,
    /// Le mix des bus, trame après trame (G, D), si [`Connections::record`].
    recording: Mutex<Option<rtrb::Consumer<f32>>>,
    /// Pour chaque sortie MIDI, le port effectivement relié (`None` : machine
    /// absente).
    pub midi_ports: Vec<Option<String>>,
    /// Ports audio et leurs liaisons (vide si l'audio n'est pas relié).
    pub audio_links: Vec<AudioLink>,
}

/// Pas de section en cours.
const NO_SECTION: u64 = u64::MAX;

struct Shared {
    stop: AtomicBool,
    stopped: AtomicBool,
    release: AtomicBool,
    xruns: AtomicU64,
    /// Trames d'enregistrement perdues, file pleine.
    dropped: AtomicU64,
    now: AtomicU64,
    section: AtomicU64,
    looping: AtomicBool,
    sounding: AtomicBool,
    /// [`Engine::effect`] au dernier cycle ([`pack_effect`]).
    effect: AtomicU32,
    /// [`Engine::upcoming`] en un seul mot : numéro de section (32 bits de
    /// poids fort) et décision.
    upcoming: AtomicU64,
    position: SharedPosition,
    /// Crête de chaque port audio (entrées puis sorties), puis de chaque bus
    /// de mix (G et D confondus), depuis la dernière lecture, en bits de `f32` : entre positifs, l'ordre des bits est
    /// celui des nombres.
    peaks: Vec<AtomicU32>,
    /// Gain le plus bas de chaque bus de mix sous son duck depuis la dernière
    /// lecture, en bits de `f32` (1 : rien de baissé).
    ducks: [AtomicU32; LANES],
}

/// [`Position`] écrite par le callback, lue d'un bloc par les autres threads
/// (seqlock : l'écrivain n'attend jamais).
#[derive(Default)]
struct SharedPosition {
    /// Impair pendant l'écriture.
    seq: AtomicU64,
    words: [AtomicU64; 6],
}

const NONE: u64 = u64::MAX;

impl SharedPosition {
    fn store(&self, p: &Position) {
        let seq = self.seq.load(Ordering::Relaxed);
        self.seq.store(seq + 1, Ordering::Relaxed);
        std::sync::atomic::fence(Ordering::Release);
        let words = [
            ((p.run as u64) << 32) | p.instance as u64,
            pack((p.instance, p.next)),
            ((p.looping as u64) << 63) | p.section.map_or(0, |s| s as u64 + 1),
            p.start,
            p.end.unwrap_or(NONE),
            p.length.unwrap_or(NONE),
        ];
        for (w, v) in self.words.iter().zip(words) {
            w.store(v, Ordering::Relaxed);
        }
        self.seq.store(seq + 2, Ordering::Release);
    }

    fn load(&self) -> Position {
        loop {
            let before = self.seq.load(Ordering::Acquire);
            let w: [u64; 6] = std::array::from_fn(|i| self.words[i].load(Ordering::Relaxed));
            std::sync::atomic::fence(Ordering::Acquire);
            if before.is_multiple_of(2) && self.seq.load(Ordering::Relaxed) == before {
                let some = |v: u64| (v != NONE).then_some(v);
                return Position {
                    run: (w[0] >> 32) as u32,
                    instance: w[0] as u32,
                    next: unpack(w[1]).1,
                    section: (w[2] & !(1 << 63)).checked_sub(1).map(|s| s as usize),
                    looping: w[2] >> 63 == 1,
                    start: w[3],
                    end: some(w[4]),
                    length: some(w[5]),
                };
            }
            std::hint::spin_loop();
        }
    }
}

fn pack((instance, next): (u32, Upcoming)) -> u64 {
    let code = match next {
        Upcoming::Undecided => 0,
        Upcoming::End => 1,
        Upcoming::Song => 0xFFFF_FFFF,
        Upcoming::Section(i) => 2 + i as u64,
    };
    ((instance as u64) << 32) | code
}

fn pack_effect(effect: Effect) -> u32 {
    match effect {
        Effect::None => 0,
        Effect::TapeStop => 1,
        Effect::Stopped => 2,
        Effect::Stutter(i) => 0x100 | i as u32,
    }
}

fn unpack_effect(v: u32) -> Effect {
    match v {
        1 => Effect::TapeStop,
        2 => Effect::Stopped,
        v if v & 0x100 != 0 => Effect::Stutter(v as u8),
        _ => Effect::None,
    }
}

fn unpack(v: u64) -> (u32, Upcoming) {
    let next = match v & 0xFFFF_FFFF {
        0 => Upcoming::Undecided,
        1 => Upcoming::End,
        0xFFFF_FFFF => Upcoming::Song,
        i => Upcoming::Section(i as usize - 2),
    };
    ((v >> 32) as u32, next)
}

impl Default for Shared {
    fn default() -> Self {
        Self {
            stop: AtomicBool::new(false),
            stopped: AtomicBool::new(false),
            release: AtomicBool::new(false),
            xruns: AtomicU64::new(0),
            dropped: AtomicU64::new(0),
            now: AtomicU64::new(0),
            section: AtomicU64::new(NO_SECTION),
            looping: AtomicBool::new(false),
            sounding: AtomicBool::new(true),
            effect: AtomicU32::new(0),
            upcoming: AtomicU64::new(0),
            position: SharedPosition::default(),
            peaks: Vec::new(),
            ducks: std::array::from_fn(|_| AtomicU32::new(1f32.to_bits())),
        }
    }
}

/// Nom JACK (la description PipeWire, ex. « Audio interne Stéréo
/// analogique ») de la sortie par défaut du système, lu dans `pw-dump`.
/// `None` sans PipeWire ou sans sortie par défaut.
fn default_sink() -> Option<String> {
    let dump = std::process::Command::new("pw-dump").output().ok()?;
    let objects: Vec<serde_json::Value> = serde_json::from_slice(&dump.stdout).ok()?;
    let name = objects.iter().find_map(|o| {
        o["metadata"].as_array()?.iter().find(|m| m["key"] == "default.audio.sink")?["value"]["name"].as_str()
    })?;
    objects.iter().find_map(|o| {
        let props = &o["info"]["props"];
        (props["node.name"] == name).then(|| props["node.description"].as_str().unwrap_or(name).to_string())
    })
}

impl Host {
    pub fn open(name: &str) -> Result<Self> {
        let (client, _) = Client::new(name, ClientOptions::NO_START_SERVER)
            .context("connexion à JACK impossible (PipeWire tourne-t-il, avec pipewire-jack ?)")?;
        Ok(Self { client })
    }

    pub fn sample_rate(&self) -> u32 {
        self.client.sample_rate()
    }

    pub fn buffer_size(&self) -> u32 {
        self.client.buffer_size()
    }

    /// Ports MIDI d'entrée visibles dans JACK (destinations possibles).
    pub fn midi_destinations(&self) -> Vec<String> {
        self.client.ports(None, Some("midi"), PortFlags::IS_INPUT)
    }

    /// Ports audio des autres clients : sources (`input`, pour nos entrées)
    /// ou destinations.
    pub fn audio_ports(&self, input: bool) -> Vec<String> {
        let own = format!("{}:", self.client.name());
        let flags = if input { PortFlags::IS_OUTPUT } else { PortFlags::IS_INPUT };
        self.client.ports(None, Some("audio"), flags).into_iter().filter(|p| !p.starts_with(&own)).collect()
    }

    /// Les ports auxquels relier une entrée (`input`) ou une sortie de tlm.
    /// Aucun si rien ne correspond ; erreur si la regex en désigne plusieurs.
    pub fn resolve(&self, target: &Target, input: bool) -> Result<Vec<String>> {
        let flags = if input { PortFlags::IS_OUTPUT } else { PortFlags::IS_INPUT };
        match target {
            Target::Physical(n) => {
                let physical = self.client.ports(None, Some("audio"), flags | PortFlags::IS_PHYSICAL);
                Ok(n.checked_sub(1).and_then(|i| physical.into_iter().nth(i)).into_iter().collect())
            }
            Target::Regex(re) => {
                let regex = regex::Regex::new(re).with_context(|| format!("regex {re:?}"))?;
                let found: Vec<String> = self.audio_ports(input).into_iter().filter(|p| regex.is_match(p)).collect();
                if found.len() > 1 {
                    bail!("{re:?} désigne {} ports au lieu d'un : {}", found.len(), found.join(", "));
                }
                Ok(found)
            }
            Target::Default => {
                if input {
                    bail!("la sortie par défaut ne se relie qu'à une sortie de tlm");
                }
                let Some(device) = default_sink() else { return Ok(Vec::new()) };
                let prefix = format!("{device}:");
                let ports = self.client.ports(None, Some("audio"), flags | PortFlags::IS_PHYSICAL);
                Ok(ports.into_iter().filter(|p| p.starts_with(&prefix)).take(2).collect())
            }
        }
    }

    pub fn run(self, engine: Engine, connections: &Connections) -> Result<Running> {
        if connections.inputs.len() > MAX_AUDIO_INPUTS {
            bail!("{} entrées audio, {MAX_AUDIO_INPUTS} au plus", connections.inputs.len());
        }
        let lanes = connections.lanes;
        if !(1..=LANES).contains(&lanes) {
            bail!("{lanes} bus de mix, de 1 à {LANES}");
        }
        if connections.gains.len() != connections.outputs.len() || connections.gains.iter().any(|g| g.len() != 2 * lanes) {
            bail!("gains : une ligne de {} par sortie attendue", 2 * lanes);
        }
        // Liaisons cherchées avant de créer nos ports : une regex ambiguë
        // arrête tout avant le démarrage.
        let mut audio_links = Vec::new();
        if connections.audio {
            for (ports, input) in [(&connections.inputs, true), (&connections.outputs, false)] {
                for port in ports {
                    let peers = self.resolve(&port.target, input).with_context(|| format!("port audio {}", port.name))?;
                    audio_links.push(AudioLink { port: port.name.clone(), input, peers });
                }
            }
        }
        let client = self.client;
        let ins = connections.inputs.iter().map(|p| client.register_port(&p.name, AudioIn::default())).collect::<Result<Vec<_>, _>>()?;
        let outs =
            connections.outputs.iter().map(|p| client.register_port(&p.name, AudioOut::default())).collect::<Result<Vec<_>, _>>()?;
        let own = |name: &str| format!("{}:{name}", client.name());
        let mut midi_out = Vec::new();
        let mut midi_ports = Vec::new();
        let candidates = client.ports(None, Some("midi"), PortFlags::IS_INPUT);
        for port in connections.midi.iter().take(MAX_OUTPUTS) {
            let out = client.register_port(&format!("midi_{}", port.name), MidiOut::default())?;
            let wanted = port.connect_to.to_lowercase();
            let found = candidates.iter().find(|p| p.to_lowercase().contains(&wanted)).cloned();
            midi_ports.push(found.map(|dst| (out.name(), dst)));
            midi_out.push(out);
        }
        let audio: Vec<(String, String)> = audio_links
            .iter()
            .flat_map(|l| {
                l.peers.iter().map(|peer| if l.input { (peer.clone(), own(&l.port)) } else { (own(&l.port), peer.clone()) })
            })
            .collect();

        let ports = connections.inputs.len() + connections.outputs.len() + lanes;
        let shared = Arc::new(Shared { peaks: (0..ports).map(|_| AtomicU32::new(0)).collect(), ..Shared::default() });
        let (producer, inputs) = rtrb::RingBuffer::new(INPUT_QUEUE);
        let (retire, retired) = rtrb::RingBuffer::new(RETIRED_QUEUE);
        let (record, recording) = if connections.record {
            let (p, c) = rtrb::RingBuffer::new(2 * RECORD_SECONDS * client.sample_rate() as usize);
            (Some(p), Some(c))
        } else {
            (None, None)
        };
        let process = Process {
            engine,
            inputs,
            retire,
            ins,
            outs,
            lanes,
            gains: connections.gains.concat(),
            midi_out,
            buffer: vec![0.0; 2 * lanes * MAX_BLOCK],
            record,
            shared: shared.clone(),
        };
        let client = client.activate_async(Notifications { shared: shared.clone() }, process)?;

        let c = client.as_client();
        for (src, dst) in &audio {
            c.connect_ports_by_name(src, dst).with_context(|| format!("{src} → {dst}"))?;
        }
        let mut connected = Vec::new();
        for port in midi_ports {
            connected.push(match port {
                Some((Ok(src), dst)) => {
                    c.connect_ports_by_name(&src, &dst).with_context(|| format!("{src} → {dst}"))?;
                    Some(dst)
                }
                _ => None,
            });
        }
        Ok(Running {
            client,
            shared,
            inputs: Mutex::new(producer),
            retired: Mutex::new(retired),
            recording: Mutex::new(recording),
            midi_ports: connected,
            audio_links,
        })
    }
}

impl Running {
    /// Demande l'arrêt (Stop MIDI compris) et attend qu'il soit effectif.
    pub fn stop(&self) {
        self.shared.stop.store(true, Ordering::Release);
        for _ in 0..200 {
            if self.shared.stopped.load(Ordering::Acquire) {
                break;
            }
            std::thread::sleep(std::time::Duration::from_millis(5));
        }
        // Laisse le temps au Stop de quitter le tampon MIDI.
        std::thread::sleep(std::time::Duration::from_millis(50));
    }

    /// Envoie au moteur, qui le prend au début du prochain cycle. Rend
    /// l'entrée si la file est pleine.
    #[allow(clippy::result_large_err)]
    pub fn send(&self, input: Input) -> Result<(), Input> {
        let mut inputs = self.inputs.lock().unwrap_or_else(|e| e.into_inner());
        inputs.push(input).map_err(|rtrb::PushError::Full(input)| input)
    }

    /// Libère la mémoire des songs remplacées ([`Input::Song`]) : à appeler
    /// de temps en temps.
    pub fn drop_retired(&self) {
        let mut retired = self.retired.lock().unwrap_or_else(|e| e.into_inner());
        while retired.pop().is_ok() {}
    }

    /// Où en est la lecture, au dernier cycle.
    pub fn position(&self) -> Position {
        self.shared.position.load()
    }

    /// Libère la section en boucle.
    pub fn release(&self) {
        self.shared.release.store(true, Ordering::Release);
    }

    /// Section en cours, si la song avance.
    pub fn section(&self) -> Option<usize> {
        let s = self.shared.section.load(Ordering::Relaxed);
        (s != NO_SECTION).then_some(s as usize)
    }

    pub fn is_looping(&self) -> bool {
        self.shared.looping.load(Ordering::Relaxed)
    }

    /// Numéro de la section en cours depuis le départ et ce qui la suit,
    /// comme [`Engine::upcoming`] au dernier cycle.
    pub fn upcoming(&self) -> (u32, Upcoming) {
        unpack(self.shared.upcoming.load(Ordering::Acquire))
    }

    /// L'effet de scène en cours ([`Engine::effect`]).
    pub fn effect(&self) -> Effect {
        unpack_effect(self.shared.effect.load(Ordering::Relaxed))
    }

    /// Faux quand la song est finie et que plus rien ne sonne.
    pub fn is_sounding(&self) -> bool {
        self.shared.sounding.load(Ordering::Relaxed)
    }

    /// La file de l'enregistrement ([`Connections::record`]) : trames
    /// stéréo entrelacées, depuis la première trame du client (temps 0 du
    /// moteur). Une seule fois.
    pub fn take_recording(&self) -> Option<rtrb::Consumer<f32>> {
        self.recording.lock().unwrap_or_else(|e| e.into_inner()).take()
    }

    /// Trames d'enregistrement perdues parce que la file était pleine.
    pub fn recording_dropped(&self) -> u64 {
        self.shared.dropped.load(Ordering::Relaxed)
    }

    pub fn xruns(&self) -> u64 {
        self.shared.xruns.load(Ordering::Relaxed)
    }

    /// Position du moteur, en échantillons.
    pub fn now(&self) -> u64 {
        self.shared.now.load(Ordering::Relaxed)
    }

    pub fn buffer_size(&self) -> u32 {
        self.client.as_client().buffer_size()
    }

    /// Gain le plus bas de chaque bus de mix sous son duck (`duck(...)`)
    /// depuis le dernier appel : 1 quand rien n'a baissé.
    pub fn take_ducks(&self) -> [f32; LANES] {
        std::array::from_fn(|i| f32::from_bits(self.shared.ducks[i].swap(1f32.to_bits(), Ordering::Relaxed)))
    }

    /// Crête de chaque port audio (entrées puis sorties, dans l'ordre de
    /// [`Connections`]), puis de chaque bus de mix, depuis le dernier appel,
    /// en valeur absolue.
    pub fn take_peaks(&self) -> Vec<f32> {
        self.shared.peaks.iter().map(|p| f32::from_bits(p.swap(0, Ordering::Relaxed))).collect()
    }

    /// Charge DSP du graphe JACK, en %.
    pub fn cpu_load(&self) -> f32 {
        self.client.as_client().cpu_load()
    }
}

struct Notifications {
    shared: Arc<Shared>,
}

impl jack::NotificationHandler for Notifications {
    fn xrun(&mut self, _: &Client) -> Control {
        self.shared.xruns.fetch_add(1, Ordering::Relaxed);
        Control::Continue
    }
}

struct Process {
    engine: Engine,
    inputs: rtrb::Consumer<Input>,
    retire: rtrb::Producer<ReadySong>,
    ins: Vec<jack::Port<AudioIn>>,
    outs: Vec<jack::Port<AudioOut>>,
    lanes: usize,
    /// [`Connections::gains`] à plat, sortie après sortie.
    gains: Vec<f32>,
    midi_out: Vec<jack::Port<MidiOut>>,
    buffer: Vec<f32>,
    record: Option<rtrb::Producer<f32>>,
    shared: Arc<Shared>,
}

/// Recopie la somme stéréo des bus (`buf` : un tampon de `2 × frames` par
/// bus) dans la file ; bloc perdu, et compté, si elle est pleine.
fn record_block(record: &mut rtrb::Producer<f32>, buf: &[f32], frames: usize, dropped: &AtomicU64) {
    let Ok(chunk) = record.write_chunk_uninit(2 * frames) else {
        dropped.fetch_add(frames as u64, Ordering::Relaxed);
        return;
    };
    let sum = (0..2 * frames).map(|i| buf.chunks_exact(2 * frames).map(|lane| lane[i]).sum::<f32>());
    chunk.fill_from_iter(sum);
}

/// Écrit les messages du moteur dans les tampons MIDI JACK du cycle.
struct JackMidi<'a> {
    writers: [Option<jack::MidiWriter<'a>>; MAX_OUTPUTS],
    /// Offset du sous-bloc dans le cycle JACK.
    offset: u32,
}

impl MidiSink for JackMidi<'_> {
    fn send(&mut self, port: u8, frame: u32, message: &Message) {
        if let Some(Some(writer)) = self.writers.get_mut(port as usize) {
            // Échec seulement si le tampon du cycle est plein : rien à faire de mieux.
            let _ = writer.write(&RawMidi { time: self.offset + frame, bytes: message.bytes() });
        }
    }
}

impl jack::ProcessHandler for Process {
    fn process(&mut self, _: &Client, ps: &ProcessScope) -> Control {
        if self.shared.stop.load(Ordering::Acquire) && self.engine.is_running() {
            self.engine.stop();
        }
        if self.shared.release.swap(false, Ordering::AcqRel) {
            self.engine.release();
        }
        while let Ok(input) = self.inputs.pop() {
            // Refusée seulement si le moteur est plein ; un sample perdu est
            // alors libéré ici, cas extrême accepté.
            self.engine.input(input);
            if let Some(song) = self.engine.take_retired() {
                // File pleine : libérée ici, cas extrême accepté.
                let _ = self.retire.push(song);
            }
        }
        let mut ports = self.midi_out.iter_mut();
        let writers = std::array::from_fn(|_| ports.next().map(|p| p.writer(ps)));
        let mut midi = JackMidi { writers, offset: 0 };
        let mut ins = self.ins.iter();
        let inputs: [&[f32]; MAX_AUDIO_INPUTS] = std::array::from_fn(|_| ins.next().map_or(&[][..], |p| p.as_slice(ps)));
        let inputs = &inputs[..self.ins.len()];
        let lanes = self.lanes;

        let n = ps.n_frames() as usize;
        let mut done = 0;
        let mut lane_peaks = [0f32; LANES];
        while done < n {
            let len = (n - done).min(MAX_BLOCK);
            let buf = &mut self.buffer[..2 * lanes * len];
            midi.offset = done as u32;
            let sub: [&[f32]; MAX_AUDIO_INPUTS] = std::array::from_fn(|i| inputs.get(i).map_or(&[][..], |x| &x[done..done + len]));
            self.engine.process_lanes(buf, len, &sub[..inputs.len()], &mut midi);
            for (p, lane) in lane_peaks.iter_mut().zip(buf.chunks_exact(2 * len)) {
                *p = lane.iter().fold(*p, |m, v| m.max(v.abs()));
            }
            if let Some(record) = &mut self.record {
                record_block(record, buf, len, &self.shared.dropped);
            }
            // Une song qui a enchaîné : l'ancienne est libérée ailleurs.
            if let Some(song) = self.engine.take_retired() {
                let _ = self.retire.push(song);
            }
            for (port, g) in self.outs.iter_mut().zip(self.gains.chunks_exact(2 * lanes)) {
                let out = &mut port.as_mut_slice(ps)[done..done + len];
                out.fill(0.0);
                for (lane, g) in buf.chunks_exact(2 * len).zip(g.as_chunks::<2>().0) {
                    let [gl, gr] = *g;
                    if gl == 0.0 && gr == 0.0 {
                        continue;
                    }
                    for (v, frame) in out.iter_mut().zip(lane.as_chunks::<2>().0) {
                        *v += gl * frame[0] + gr * frame[1];
                    }
                }
            }
            done += len;
        }

        let peak = |data: &[f32]| data.iter().fold(0f32, |m, v| m.max(v.abs()));
        let levels = self
            .ins
            .iter()
            .map(|p| peak(p.as_slice(ps)))
            .chain(self.outs.iter_mut().map(|p| peak(p.as_mut_slice(ps))))
            .chain(lane_peaks[..lanes].iter().copied());
        for (slot, level) in self.shared.peaks.iter().zip(levels) {
            slot.fetch_max(level.to_bits(), Ordering::Relaxed);
        }
        for (slot, gain) in self.shared.ducks.iter().zip(self.engine.duck_gains()) {
            slot.fetch_min(gain.max(0.0).to_bits(), Ordering::Relaxed);
        }

        let shared = &self.shared;
        shared.now.store(self.engine.now(), Ordering::Relaxed);
        let section = self.engine.current_section().map_or(NO_SECTION, |s| s as u64);
        shared.section.store(section, Ordering::Relaxed);
        shared.looping.store(self.engine.is_looping(), Ordering::Relaxed);
        shared.sounding.store(self.engine.is_sounding(), Ordering::Relaxed);
        shared.effect.store(pack_effect(self.engine.effect()), Ordering::Relaxed);
        shared.upcoming.store(pack(self.engine.upcoming()), Ordering::Release);
        shared.position.store(&self.engine.position());
        if !self.engine.is_running() {
            self.shared.stopped.store(true, Ordering::Release);
        }
        Control::Continue
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn position_round_trips() {
        let shared = SharedPosition::default();
        for p in [
            Position::default(),
            Position {
                run: 3,
                instance: 9,
                section: Some(2),
                start: 1 << 40,
                end: Some(5),
                length: None,
                next: Upcoming::Section(4),
                looping: true,
            },
        ] {
            shared.store(&p);
            assert_eq!(shared.load(), p);
        }
    }

    #[test]
    fn record_block_sums_the_lanes() {
        let (mut p, mut c) = rtrb::RingBuffer::new(6);
        let dropped = AtomicU64::new(0);
        // Deux bus, deux trames : [G0 D0 G1 D1] par bus.
        record_block(&mut p, &[1.0, 2.0, 3.0, 4.0, 10.0, 20.0, 30.0, 40.0], 2, &dropped);
        // Plus la place pour un bloc de deux trames : perdu et compté.
        record_block(&mut p, &[0.0; 8], 2, &dropped);
        assert_eq!(dropped.load(Ordering::Relaxed), 2);
        let got: Vec<f32> = std::iter::from_fn(|| c.pop().ok()).collect();
        assert_eq!(got, [11.0, 22.0, 33.0, 44.0]);
    }

    #[test]
    fn upcoming_round_trips() {
        for u in [(0, Upcoming::Undecided), (3, Upcoming::End), (u32::MAX, Upcoming::Section(41)), (2, Upcoming::Song)] {
            assert_eq!(unpack(pack(u)), u);
        }
    }
}
