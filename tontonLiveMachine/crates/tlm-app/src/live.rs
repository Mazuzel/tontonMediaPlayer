//! `tlm live` : mener le set entier depuis le terminal (ARCHITECTURE.md §7.2).
//!
//! Deux fils. Le fil de contrôle possède le moteur JACK et Strudel : il
//! charge les morceaux, prépare les notes en avance et surveille le fichier
//! joué. Le fil principal dessine l'écran et lit le clavier. Ils ne partagent
//! qu'un instantané de l'état ([`View`]) et une file d'ordres : un écran figé
//! n'arrête ni le son ni la clock.

use std::collections::VecDeque;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::sync::mpsc::{self, Receiver, Sender, TryRecvError};
use std::sync::{Arc, Mutex, MutexGuard};
use std::time::{Duration, Instant, SystemTime};

use anyhow::{Context, Result};
use ratatui::crossterm::event::{self, Event, KeyCode, KeyEvent, KeyEventKind, KeyModifiers};
use ratatui::prelude::*;
use ratatui::widgets::{Block, List, ListItem, ListState, Padding, Paragraph};
use tlm_core::clock::PPQN;
use tlm_core::{Backing, Effect, Engine, Input, LANES, NO_LANE, ReadySong, STUTTERS, Song, Tempo, Timeline, Upcoming};
use tlm_host_jack::Running;
use tlm_project::profile::{Buses, Hardware};
use tlm_project::samples::{Stem, StemWave, mix_stems};

use crate::conductor::{Activity, Conductor, INSTRUMENTS, scan_activity};
use crate::pad::Button;
use crate::play::{HORIZON, Recorder, empty_bank, machines, read_code, unix_time};
use crate::stage::{MeterKind, Stage, StageArgs};
use crate::theme::*;
use crate::tonton_osc::{Cues, FollowerState, Followers, Transport};
use crate::{LiveOptions, db_to_gain, outputs_of, read_setlist, seconds_to_samples};

/// Une mesure de 4 noires (un cycle Strudel).
const BAR_PULSES: u64 = 4 * PPQN;
/// Marge avant un départ, en plus de l'avance des program changes.
const START_MARGIN: f64 = 0.05;
/// Délai pour confirmer une action par un second appui.
const CONFIRM: Duration = Duration::from_secs(3);
/// Durée du cassette stop (`s`), en temps au tempo de la partie.
const TAPE_STOP_BEATS: u32 = 4;
/// Lignes gardées dans le journal.
const JOURNAL: usize = 50;
/// Tranches de la forme d'onde de chaque stem.
const WAVE_BUCKETS: usize = 2000;
/// `--record` : ce qu'on garde après la fin du set (queues de réverb).
const RECORD_TAIL: Duration = Duration::from_secs(2);

/// `record` : jouer le set sans intervention, l'enregistrer et quitter.
pub fn run(data: &Path, clock: bool, record: Option<&Path>, live: &LiveOptions) -> Result<()> {
    let songs: Vec<Entry> = read_setlist(data)?
        .into_iter()
        .map(|name| {
            let path = crate::song_file(data, &name);
            Entry { available: path.is_file(), name }
        })
        .collect();
    let view = Arc::new(Mutex::new(View { songs, began: Some(Instant::now()), ..View::default() }));
    let (orders, inbox) = mpsc::channel();
    if record.is_some() {
        let first = lock(&view).songs.iter().position(|s| s.available).context("aucun morceau de la setlist n'a de fichier")?;
        let _ = orders.send(Order::Auto);
        let _ = orders.send(Order::Load(first));
    }
    let (ready, started) = mpsc::channel();
    let control = {
        let (view, data, gain, no_audio, stage) = (view.clone(), data.to_path_buf(), live.gain, live.no_audio, live.stage.clone());
        let record = record.map(Path::to_path_buf);
        std::thread::spawn(move || match Control::open(&data, &stage, clock, gain, no_audio, record.as_deref(), view) {
            Ok(mut control) => {
                let _ = ready.send(Ok(()));
                control.serve(&inbox);
            }
            Err(e) => {
                let _ = ready.send(Err(e));
            }
        })
    };
    started.recv()??;
    let (buttons, pad) = mpsc::channel();
    if record.is_none() {
        let view = view.clone();
        crate::pad::spawn(buttons, move |ok, text| lock(&view).log(if ok { Level::Ok } else { Level::Warn }, text));
    }
    let result = screen(&view, &orders, &pad);
    let _ = orders.send(Order::Quit);
    let _ = control.join();
    result
}

// ── État partagé ─────────────────────────────────────────────────────────────

#[derive(Clone, Debug)]
struct Entry {
    name: String,
    /// `songs/<nom>/<nom>.js` existe.
    available: bool,
}

#[derive(Clone, Debug, Default)]
struct SongView {
    /// Rang dans la setlist.
    index: usize,
    name: String,
    parts: Vec<PartView>,
    stems: Vec<StemView>,
    /// Coups de chaque instrument sur tout le morceau ; vide en attendant
    /// le balayage ([`scan_activity`]).
    activity: Vec<Activity>,
    /// Noms courts des bus de mix, dans l'ordre du moteur (vide : un seul).
    buses: Vec<String>,
    default_lane: u8,
    /// Sources du profil matériel et leur bus dans chaque partie.
    inputs: Vec<(String, Vec<u8>)>,
    /// `duck(...)` : (bus baissé, bus écouté), en noms courts.
    ducks: Vec<(String, String)>,
}

/// Forme d'onde simplifiée d'un stem, niveaux ramenés de 0 à 1 (le stem le
/// plus fort du morceau touche 1).
#[derive(Clone, Debug)]
struct StemView {
    name: String,
    lane: u8,
    peaks: Vec<f32>,
    seconds: f64,
}

#[derive(Clone, Debug)]
struct PartView {
    name: String,
    /// 0 : sans fin (un pattern sans `song(...)`).
    seconds: f64,
    looped: bool,
    bpm: f64,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Level {
    Ok,
    Info,
    Warn,
    Error,
}

#[derive(Clone, Debug)]
struct Logged {
    at: Duration,
    level: Level,
    text: String,
}

/// Un vu-mètre : crête tenue en dBFS, et si le port a écrêté.
#[derive(Clone, Debug)]
struct MeterView {
    label: String,
    kind: MeterKind,
    db: f32,
    clipped: bool,
}

/// Ce que l'écran affiche, recopié par le fil de contrôle à chaque tour.
#[derive(Clone, Debug, Default)]
struct View {
    began: Option<Instant>,
    songs: Vec<Entry>,
    song: Option<SongView>,
    loading: Option<String>,
    playing: bool,
    /// Le morceau est allé jusqu'au bout (pas un Stop).
    finished: bool,
    section: Option<usize>,
    looping: bool,
    /// Stutter ou cassette stop en cours.
    effect: Effect,
    /// Avancement dans la partie en cours, de 0 à 1.
    progress: f64,
    /// Mesure en cours (à partir de 1) ; 0 : pas encore commencé.
    bar: u64,
    /// Mesures de la partie en cours (un saut la raccourcit) ; 0 : sans fin.
    bars: u64,
    /// Temps dans la mesure en cours, de 0 à 3.
    beat: u8,
    /// Saut demandé, pas encore fait.
    jump: Option<usize>,
    /// Secondes depuis le début du morceau, d'après la structure.
    elapsed: f64,
    dsp: f32,
    xruns: u64,
    machines: Vec<(String, bool)>,
    /// Suiveurs tontonOSC et les valeurs de leurs emplacements.
    followers: Vec<FollowerState>,
    /// Le profil de salle.
    venue: String,
    journal: VecDeque<Logged>,
    /// Enchaîner sur le morceau suivant de la setlist à la fin de celui-ci.
    auto: bool,
    /// `--record` : le set est fini, l'écran se ferme.
    over: bool,
    /// Le morceau qui enchaînera, déjà prêt.
    next: Option<usize>,
    /// Morceau préparé en tâche de fond pour enchaîner.
    preparing: Option<usize>,
    /// Enchaînement choisi (`n`, `N`) : le morceau, et s'il part à la fin
    /// de la partie.
    chosen: Option<(usize, bool)>,
    /// Instruments du morceau chargé, s'ils sont coupés, et leur bus de mix.
    instruments: Vec<(String, bool, Option<String>)>,
    /// Entrées puis sorties audio.
    meters: Vec<MeterView>,
    /// Baisse la plus forte de chaque bus de mix sous son duck, tenue (dB,
    /// ≤ 0), dans l'ordre du moteur.
    ducked: Vec<f32>,
}

impl View {
    fn log(&mut self, level: Level, text: impl Into<String>) {
        let at = self.began.map_or(Duration::ZERO, |b| b.elapsed());
        self.journal.push_back(Logged { at, level, text: text.into() });
        while self.journal.len() > JOURNAL {
            self.journal.pop_front();
        }
    }
}

fn lock(view: &Mutex<View>) -> MutexGuard<'_, View> {
    view.lock().unwrap_or_else(|e| e.into_inner())
}

enum Order {
    Load(usize),
    /// Jouer depuis le début de la partie donnée.
    Play(usize),
    Stop,
    /// Sauter à la partie donnée, à la barre de mesure suivante.
    Jump(usize),
    /// Boucler la partie en cours, ou la libérer.
    Loop,
    /// Mode auto : enchaîner sur le morceau suivant, ou plus.
    Auto,
    /// Enchaîner sur ce morceau à la fin de celui-ci, ou de la partie en
    /// cours (`part_end`) ; le même ordre deux fois l'annule.
    Chain { index: usize, part_end: bool },
    /// Couper le n-ième instrument, ou le rendre.
    Mute(usize),
    /// Lancer le stutter n° i de [`STUTTERS`], ou le relâcher s'il joue.
    Stutter(u8),
    /// Finir le morceau en cassette stop.
    TapeStop,
    Panic,
    /// Éteindre les témoins d'écrêtage.
    ClearClips,
    Quit,
}

// ── Fil de contrôle ──────────────────────────────────────────────────────────

/// Un morceau chargé : celui qui joue, ou celui qui enchaînera.
struct Current {
    view: SongView,
    path: PathBuf,
    code: String,
    stamp: Option<SystemTime>,
    conductor: Conductor,
    tempos: Vec<Tempo>,
    /// Instruments coupés, dans l'ordre de [`Conductor::instruments`].
    muted: Vec<bool>,
    /// Voir [`Conductor::route_changes`].
    routes: Vec<Option<String>>,
    /// Numéro du dernier balayage demandé ([`Control::start_scan`]).
    scan: u64,
    /// Les parties vues des suiveurs ([`Conductor::cues`]).
    cues: Cues,
}

/// Crête tenue d'un port audio.
struct Meter {
    peak: f32,
    held: Instant,
    clipped: bool,
}

/// Durée pendant laquelle une crête reste affichée.
const PEAK_HOLD: Duration = Duration::from_secs(1);

/// Un morceau préparé dans un fil à part (décoder les stems prend une
/// seconde ou plus), avec la song du moteur.
struct Prepared {
    current: Current,
    song: Song,
    warnings: Vec<String>,
    /// Taille de la banque du moteur quand la préparation a commencé.
    base: usize,
    took: Duration,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Purpose {
    /// Le charger (arrête la lecture).
    Load,
    /// Le faire enchaîner (mode auto, `n`, `N`).
    Next,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct Request {
    index: usize,
    purpose: Purpose,
}

/// Une préparation finie, ou son erreur.
type Done = (Request, Result<Prepared, String>);

/// Des stems remixés (numéro de la demande), leurs formes d'onde et les
/// avertissements du mixage.
type Remixed = (u64, Result<(Vec<Backing>, Vec<StemView>, Vec<String>), String>);

/// Coups des instruments d'un morceau : son rang dans la setlist et le
/// numéro du balayage.
type Scanned = (usize, u64, Result<Vec<Activity>, String>);

/// Le morceau qui enchaîne, déjà dans le moteur ([`Input::Queue`]).
struct Following {
    current: Current,
    run: u32,
    /// Le moteur a annoncé l'enchaînement : le conductor prépare ses notes.
    started: bool,
}

/// `tlm live --record` : le set d'un trait dans un WAV, et les débuts de
/// parties dans un `.tsv`.
struct Recording {
    path: PathBuf,
    wav: Recorder,
    parts: std::fs::File,
    started: bool,
    /// Dernière section écrite : lancement et numéro.
    section: Option<(u32, u32)>,
    /// Fin du set.
    ended: Option<Instant>,
}

struct Control {
    data: PathBuf,
    hardware: Arc<Hardware>,
    buses: Arc<Buses>,
    rate: u32,
    running: Running,
    horizon: u64,
    /// Avance la plus longue (program changes, suiveurs).
    lead: u64,
    view: Arc<Mutex<View>>,
    current: Option<Current>,
    following: Option<Following>,
    auto: bool,
    /// Voir [`View::chosen`].
    chosen: Option<(usize, bool)>,
    /// Préparation en cours (une à la fois) et la suivante demandée.
    loading: Option<Request>,
    pending: Option<Request>,
    prepared: (Sender<Done>, Receiver<Done>),
    /// Stems remixés après un enregistrement ; seul le dernier numéro
    /// demandé, pour le morceau en cours, passe au moteur.
    remixed: (Sender<Remixed>, Receiver<Remixed>),
    remix: u64,
    /// Balayages finis ([`Control::start_scan`]) et le dernier numéro donné.
    scanned: (Sender<Scanned>, Receiver<Scanned>),
    scans: u64,
    /// Samples déjà dans la banque du moteur (tous morceaux confondus).
    bank_len: usize,
    /// Numéro du lancement en cours, et du dernier attribué.
    run: u32,
    runs: u32,
    playing: bool,
    /// Départ du lancement en cours et sa partie.
    start: u64,
    from: usize,
    /// Saut demandé : partie visée et numéro de la section d'où il part.
    jump: Option<(usize, u32)>,
    /// Entrées pas encore entrées dans la file du moteur (pleine).
    backlog: VecDeque<Input>,
    /// Entrées puis sorties audio, comme [`View::meters`].
    meters: Vec<Meter>,
    /// Gain le plus bas de chaque bus sous son duck, tenu comme une crête.
    ducked: [Meter; LANES],
    /// Section (lancement, numéro) dont le routage est déjà au journal.
    route_logged: Option<(u32, u32)>,
    /// Suiveurs tontonOSC du profil matériel.
    followers: Followers,
    recording: Option<Recording>,
}

fn modified(path: &Path) -> Option<SystemTime> {
    std::fs::metadata(path).and_then(|m| m.modified()).ok()
}

/// Nom affiché et bus de mix de chaque stem du morceau.
fn stem_names(conductor: &Conductor) -> Vec<(String, u8)> {
    let names: Vec<String> = conductor.song_def().map(|d| d.stems.iter().map(|s| file_stem(&s.file)).collect()).unwrap_or_default();
    names.into_iter().zip(conductor.stem_lanes()).collect()
}

/// Formes d'onde des stems pour l'écran, ramenées au plus fort.
fn stem_views(waves: Vec<StemWave>, names: Vec<(String, u8)>) -> Vec<StemView> {
    let loudest = waves.iter().flat_map(|w| w.peaks.iter()).fold(0f32, |m, p| m.max(*p)).max(1e-6);
    waves
        .into_iter()
        .zip(names)
        .map(|(w, (name, lane))| StemView { name, lane, peaks: w.peaks.iter().map(|p| p / loudest).collect(), seconds: w.seconds })
        .collect()
}

/// Charge un morceau : Strudel, samples, stems mixés et leurs formes d'onde.
fn prepare(data: &Path, hardware: &Hardware, buses: &Buses, rate: u32, base: usize, index: usize, name: &str) -> Result<Prepared> {
    let t = Instant::now();
    let path = crate::song_file(data, name);
    let code = read_code(&path)?;
    let mut conductor = Conductor::with_bank(&code, data, rate, machines(hardware, rate), base)?;
    conductor.set_buses(buses.clone());
    let (song, warnings, waves) = conductor.engine_song_waves(name, hardware, WAVE_BUCKETS)?;
    let stems = stem_views(waves, stem_names(&conductor));
    let tempos = conductor.sections().iter().map(|s| s.0).collect();
    let view = SongView {
        index,
        name: name.into(),
        parts: parts_view(&conductor, name),
        stems,
        activity: Vec::new(),
        buses: conductor.bus_names(),
        default_lane: conductor.default_lane(),
        inputs: conductor.input_routes(),
        ducks: conductor.duck_view(),
    };
    let routes = conductor.route_changes();
    let cues = conductor.cues(hardware);
    let current =
        Current { view, stamp: modified(&path), path, code, conductor, tempos, muted: Vec::new(), routes, scan: 0, cues };
    Ok(Prepared { current, song, warnings, base, took: t.elapsed() })
}

fn file_stem(file: &str) -> String {
    Path::new(file).file_stem().map_or_else(|| file.into(), |s| s.to_string_lossy().into_owned())
}

impl Control {
    fn open(
        data: &Path,
        stage: &StageArgs,
        clock: bool,
        gain: f32,
        no_audio: bool,
        record: Option<&Path>,
        view: Arc<Mutex<View>>,
    ) -> Result<Self> {
        let stage = Stage::load(data, stage)?;
        let host = stage.open_host()?;
        let rate = host.sample_rate();
        let mut engine = Engine::new(rate, empty_bank());
        engine.master_gain = db_to_gain(gain);
        stage.configure(&mut engine);
        let mut outputs = outputs_of(&stage.hardware, rate);
        for o in &mut outputs {
            o.clock &= clock;
        }
        engine.set_outputs(&outputs);
        let horizon = seconds_to_samples(HORIZON, rate);
        let followers = Followers::open(&stage.hardware, rate)?;
        // Les suiveurs voient la partie suivante `lead` en avance : elle doit
        // être décidée avant.
        engine.set_min_lookahead(horizon.max(followers.lead()));
        let lead = stage
            .hardware
            .machines
            .iter()
            .map(|m| m.program_lead_ms / 1000.0)
            .fold(followers.lead() as f64 / rate as f64, f64::max);
        let connections = tlm_host_jack::Connections { record: record.is_some(), ..stage.connections(no_audio) };
        let running = host.run(engine, &connections)?;
        // Depuis le temps 0 du moteur : une position du moteur est une position
        // dans le WAV.
        let recording = match (record, running.take_recording()) {
            (Some(path), Some(queue)) => {
                let tsv = path.with_extension("tsv");
                Some(Recording {
                    path: path.to_path_buf(),
                    wav: Recorder::new(path, rate, queue, 0)?,
                    parts: std::fs::File::create(&tsv).with_context(|| format!("création de {}", tsv.display()))?,
                    started: false,
                    section: None,
                    ended: None,
                })
            }
            _ => None,
        };
        {
            let mut v = lock(&view);
            followers.describe().into_iter().for_each(|l| v.log(Level::Info, l));
            v.log(Level::Info, format!("Profils : {}", stage.title()));
            v.venue = stage.venue.name.clone();
            v.meters = stage
                .meter_labels()
                .into_iter()
                .map(|(label, kind)| MeterView { label, kind, db: f32::NEG_INFINITY, clipped: false })
                .collect();
            for (missing, line) in stage.report(&running) {
                v.log(if missing { Level::Warn } else { Level::Info }, line);
            }
            v.machines = stage.hardware.machines.iter().zip(&running.midi_ports).map(|(m, p)| (m.name.clone(), p.is_some())).collect();
            let clocked: Vec<&str> =
                stage.hardware.machines.iter().filter(|m| clock && m.clock).map(|m| m.name.as_str()).collect();
            v.log(
                Level::Info,
                format!(
                    "JACK {rate} Hz, blocs de {} ; clock : {}",
                    running.buffer_size(),
                    if clocked.is_empty() { "aucune machine (--clock pour l'envoyer)".into() } else { clocked.join(", ") }
                ),
            );
        }
        Ok(Self {
            data: data.to_path_buf(),
            buses: Arc::new(stage.routing.buses),
            hardware: Arc::new(stage.hardware),
            rate,
            running,
            horizon,
            lead: seconds_to_samples(lead, rate),
            view,
            current: None,
            following: None,
            auto: false,
            chosen: None,
            loading: None,
            pending: None,
            prepared: mpsc::channel(),
            remixed: mpsc::channel(),
            scanned: mpsc::channel(),
            scans: 0,
            remix: 0,
            bank_len: 0,
            run: 0,
            runs: 0,
            playing: false,
            start: 0,
            from: 0,
            jump: None,
            backlog: VecDeque::new(),
            meters: Vec::new(),
            ducked: std::array::from_fn(|_| Meter { peak: 0.0, held: Instant::now(), clipped: false }),
            route_logged: None,
            followers,
            recording,
        })
    }

    fn log(&self, level: Level, text: impl Into<String>) {
        lock(&self.view).log(level, text);
    }

    fn serve(&mut self, inbox: &Receiver<Order>) {
        loop {
            loop {
                match inbox.try_recv() {
                    Ok(Order::Quit) | Err(TryRecvError::Disconnected) => {
                        self.playing = false;
                        self.follow();
                        self.running.stop();
                        self.end_recording();
                        return;
                    }
                    Ok(order) => self.obey(order),
                    Err(TryRecvError::Empty) => break,
                }
            }
            self.receive();
            self.watch();
            self.receive_remix();
            self.receive_scan();
            self.pump();
            self.follow();
            self.update_view();
            self.record();
            self.running.drop_retired();
            std::thread::sleep(Duration::from_millis(5));
        }
    }

    /// `--record` : vide la file dans le WAV, lance le set une fois le premier
    /// morceau et le suivant prêts, note les débuts de parties, joue les
    /// boucles une fois, et ferme l'écran après la fin.
    fn record(&mut self) {
        let Some(mut r) = self.recording.take() else { return };
        let mut written = r.wav.drain();
        if !r.started && self.loading.is_none() && self.pending.is_none() {
            r.started = true;
            self.play(0);
            // Le premier morceau n'a pas pu se charger (voir le journal).
            lock(&self.view).over = !self.playing;
        }
        let p = self.running.position();
        if self.playing
            && p.run == self.run
            && r.section != Some((p.run, p.instance))
            && let (Some(s), Some(c)) = (p.section, &self.current)
        {
            r.section = Some((p.run, p.instance));
            let unix = unix_time(self.running.now(), p.start, self.rate);
            let line = format!("{unix:.4}\t{:.4}\t{}\t{}", p.start as f64 / self.rate as f64, c.view.name, c.view.parts[s].name);
            written = written.and(writeln!(r.parts, "{line}").map_err(Into::into));
            if p.looping {
                self.send(Input::Loop(false));
            }
        }
        if !self.playing && lock(&self.view).finished {
            if r.ended.get_or_insert_with(Instant::now).elapsed() > RECORD_TAIL {
                lock(&self.view).over = true;
            }
        } else {
            r.ended = None;
        }
        if let Err(e) = written {
            self.log(Level::Error, format!("enregistrement : {e:#}"));
            lock(&self.view).over = true;
        }
        self.recording = Some(r);
    }

    /// Termine le WAV, et le bilan (l'écran est déjà fermé).
    fn end_recording(&mut self) {
        let Some(r) = self.recording.take() else { return };
        match r.wav.finish() {
            Ok((frames, _)) => println!("{} : {:.1} s, xruns {}", r.path.display(), frames as f64 / self.rate as f64, self.running.xruns()),
            Err(e) => eprintln!("✗ {} : {e:#}", r.path.display()),
        }
        for l in lock(&self.view).journal.iter().filter(|l| l.level == Level::Error) {
            eprintln!("✗ {}", l.text);
        }
        let dropped = self.running.recording_dropped();
        if dropped > 0 {
            println!("  ⚠ {dropped} trames perdues (file d'enregistrement pleine)");
        }
    }

    fn obey(&mut self, order: Order) {
        match order {
            Order::Load(index) => self.request(Request { index, purpose: Purpose::Load }),
            Order::Play(from) => self.play(from),
            Order::Stop => self.stop(),
            Order::Jump(to) if self.playing => {
                self.send(Input::Jump(to));
                self.jump = Some((to, self.running.position().instance));
            }
            Order::Loop if self.playing => {
                let p = self.running.position();
                self.send(Input::Loop(!(p.run == self.run && p.looping)));
            }
            Order::Auto => self.toggle_auto(),
            Order::Chain { index, part_end } => self.choose(index, part_end),
            Order::Mute(i) => self.mute(i),
            Order::Stutter(i) if self.playing => {
                let on = self.running.effect() != Effect::Stutter(i);
                self.send(Input::Stutter(on.then_some(i)));
            }
            Order::TapeStop if self.playing => {
                self.send(Input::TapeStop { beats: TAPE_STOP_BEATS });
                self.log(Level::Info, format!("cassette stop sur {TAPE_STOP_BEATS} temps"));
            }
            Order::Panic => {
                self.stop();
                self.send(Input::Panic);
                self.log(Level::Warn, "panique : tout arrêté, all notes off sur toutes les machines");
            }
            Order::ClearClips => self.meters.iter_mut().for_each(|m| m.clipped = false),
            Order::Jump(_) | Order::Loop | Order::Stutter(_) | Order::TapeStop | Order::Quit => {}
        }
    }

    /// Envoie au moteur, dans l'ordre, derrière ce qui attend déjà.
    fn send(&mut self, input: Input) {
        self.backlog.push_back(input);
        self.flush();
    }

    fn flush(&mut self) {
        while let Some(input) = self.backlog.pop_front() {
            if let Err(input) = self.running.send(input) {
                self.backlog.push_front(input);
                break;
            }
        }
    }

    /// Prépare un morceau dans un fil à part. Un seul à la fois : une demande
    /// qui arrive pendant ce temps attend son tour.
    fn request(&mut self, request: Request) {
        let Some(entry) = lock(&self.view).songs.get(request.index).cloned() else { return };
        if self.loading.is_some() {
            // Un chargement demandé passe avant tout ; un enchaînement, après.
            if request.purpose == Purpose::Load || self.pending.is_none_or(|p| p.purpose == Purpose::Next) {
                self.pending = Some(request);
            }
            return;
        }
        self.loading = Some(request);
        {
            let mut v = lock(&self.view);
            match request.purpose {
                Purpose::Load => v.loading = Some(entry.name.clone()),
                Purpose::Next => v.preparing = Some(request.index),
            }
        }
        let (data, hardware, buses, rate, base, tx) =
            (self.data.clone(), self.hardware.clone(), self.buses.clone(), self.rate, self.bank_len, self.prepared.0.clone());
        std::thread::spawn(move || {
            let result = prepare(&data, &hardware, &buses, rate, base, request.index, &entry.name).map_err(|e| format!("{} : {e:#}", entry.name));
            let _ = tx.send((request, result));
        });
    }

    /// Les préparations finies.
    fn receive(&mut self) {
        while let Ok((request, result)) = self.prepared.1.try_recv() {
            self.loading = None;
            {
                let mut v = lock(&self.view);
                v.loading = None;
                v.preparing = None;
            }
            // Une demande de chargement venue entre-temps l'emporte.
            if let Some(next) = self.pending.take() {
                if next.purpose == Purpose::Load || request.purpose == Purpose::Next {
                    self.request(next);
                    continue;
                }
                self.pending = Some(next);
            }
            match result {
                Err(e) => self.log(Level::Error, e),
                // La banque a grandi pendant ce temps (code réévalué) : à refaire.
                Ok(p) if p.base != self.bank_len => self.request(request),
                Ok(p) => match request.purpose {
                    Purpose::Load => self.accept_load(p),
                    Purpose::Next => self.accept_next(p),
                },
            }
            if let Some(next) = self.pending.take() {
                self.request(next);
            }
        }
    }

    /// Ses samples, puis ses avertissements au journal.
    fn welcome(&mut self, p: &mut Prepared) {
        match p.current.conductor.pump(0, |_| None) {
            Ok(inputs) => inputs.into_iter().for_each(|i| self.send(i)),
            Err(e) => self.log(Level::Error, format!("{e:#}")),
        }
        self.bank_len = p.current.conductor.bank_len();
        let mut v = lock(&self.view);
        let view = &p.current.view;
        v.log(Level::Ok, format!("{} prêt en {:.1} s ({} parties)", view.name, p.took.as_secs_f64(), view.parts.len()));
        for w in p.warnings.drain(..).chain(p.current.conductor.take_warnings()) {
            v.log(Level::Warn, w);
        }
    }

    fn accept_load(&mut self, mut p: Prepared) {
        if self.playing {
            self.stop();
        }
        self.unqueue();
        // Le moteur oublie les mutes avec la song.
        self.send(Input::Song(ReadySong::new(std::mem::take(&mut p.song), self.rate)));
        p.current.conductor.set_tag_base(0);
        p.current.scan = self.start_scan(p.current.view.index, p.current.code.clone());
        self.welcome(&mut p);
        {
            let mut v = lock(&self.view);
            v.song = Some(p.current.view.clone());
            (v.finished, v.chosen) = (false, None);
        }
        self.current = Some(p.current);
        self.remix += 1;
        self.chosen = None;
        self.prepare_next();
    }

    fn accept_next(&mut self, mut p: Prepared) {
        let Some((index, part_end)) = self.wanted_next() else { return };
        if index != p.current.view.index {
            return;
        }
        self.unqueue();
        // L'autre moitié des numéros d'instrument que celui qui joue.
        let base = self.current.as_ref().map_or(0, |c| c.conductor.tag_base());
        p.current.conductor.set_tag_base(INSTRUMENTS as u8 - base);
        p.current.scan = self.start_scan(p.current.view.index, p.current.code.clone());
        self.welcome(&mut p);
        self.runs += 1;
        let run = self.runs;
        let song = ReadySong::new(std::mem::take(&mut p.song), self.rate);
        self.send(Input::Queue { song, run, part_end });
        lock(&self.view).next = Some(p.current.view.index);
        self.following = Some(Following { current: p.current, run, started: false });
    }

    /// Le morceau suivant de la setlist qui a un fichier.
    fn next_index(&self, index: usize) -> Option<usize> {
        let v = lock(&self.view);
        (index + 1..v.songs.len()).find(|&i| v.songs[i].available)
    }

    /// Le morceau qui doit enchaîner, et s'il part à la fin de la partie :
    /// celui choisi, sinon en mode auto le suivant de la setlist.
    fn wanted_next(&self) -> Option<(usize, bool)> {
        if self.chosen.is_some() {
            return self.chosen;
        }
        let index = self.current.as_ref().filter(|_| self.auto)?.view.index;
        self.next_index(index).map(|i| (i, false))
    }

    /// Prépare le morceau qui doit enchaîner.
    fn prepare_next(&mut self) {
        match self.wanted_next() {
            Some((index, _)) => self.request(Request { index, purpose: Purpose::Next }),
            None if self.auto && self.current.is_some() => self.log(Level::Info, "fin de la setlist : rien à enchaîner"),
            None => {}
        }
    }

    fn choose(&mut self, index: usize, part_end: bool) {
        if !self.playing {
            return;
        }
        if self.following.as_ref().is_some_and(|f| f.started) {
            self.log(Level::Warn, "trop tard : l'enchaînement est déjà annoncé");
            return;
        }
        let name = lock(&self.view).songs.get(index).map(|e| e.name.clone()).unwrap_or_default();
        self.unqueue();
        if self.chosen == Some((index, part_end)) {
            self.chosen = None;
            self.log(Level::Info, format!("enchaînement sur {name} annulé"));
        } else {
            self.chosen = Some((index, part_end));
            let when = if part_end { "à la fin de la partie" } else { "à la fin du morceau" };
            self.log(Level::Info, format!("enchaîne sur {name} {when}"));
        }
        lock(&self.view).chosen = self.chosen;
        self.prepare_next();
    }

    fn mute(&mut self, i: usize) {
        let Some(current) = &mut self.current else { return };
        let Some(name) = current.conductor.instruments().get(i).cloned() else { return };
        current.muted.resize(current.conductor.instruments().len(), false);
        current.muted[i] = !current.muted[i];
        let (tag, on) = (current.conductor.tag(i), current.muted[i]);
        self.send(Input::Mute(tag, on));
        self.log(Level::Info, format!("{name} {}", if on { "coupé" } else { "rendu" }));
    }

    /// Retire du moteur le morceau qui devait enchaîner.
    fn unqueue(&mut self) {
        if self.following.take().is_some() {
            self.send(Input::Unqueue);
        }
        lock(&self.view).next = None;
    }

    fn toggle_auto(&mut self) {
        self.auto = !self.auto;
        lock(&self.view).auto = self.auto;
        if self.auto {
            self.log(Level::Info, "auto : enchaîne sur le morceau suivant");
            if self.following.is_none() {
                self.prepare_next();
            }
        } else if self.following.as_ref().is_some_and(|f| f.started) {
            self.log(Level::Warn, "auto coupé trop tard : l'enchaînement est déjà annoncé");
        } else if self.chosen.is_some() {
            self.log(Level::Info, "auto coupé (l'enchaînement choisi reste)");
        } else {
            self.unqueue();
            self.log(Level::Info, "auto coupé");
        }
    }

    fn play(&mut self, from: usize) {
        let Some(current) = &self.current else { return };
        if from >= current.view.parts.len() {
            return;
        }
        if self.playing {
            self.stop();
        }
        let start = self.running.now() + self.lead + self.horizon + seconds_to_samples(START_MARGIN, self.rate);
        self.runs += 1;
        self.run = self.runs;
        self.send(Input::Start { at: start, from, run: self.run });
        if let Some(current) = &mut self.current {
            current.conductor.start(start, from);
        }
        (self.playing, self.start, self.from, self.jump) = (true, start, from, None);
        lock(&self.view).finished = false;
    }

    /// Les suiveurs tontonOSC suivent la lecture (`doc/tonton-osc.md`).
    fn follow(&mut self) {
        let none = Cues::default();
        let current = self.current.as_ref().map_or(&none, |c| &c.cues);
        let next = self.following.as_ref().map(|f| (&f.current.cues, f.run));
        let transport = self.playing.then_some(Transport { run: self.run, start: self.start, from: self.from });
        let log = self.followers.update(self.running.now(), self.rate, transport, &self.running.position(), current, next);
        if !log.is_empty() {
            let mut v = lock(&self.view);
            log.into_iter().for_each(|l| v.log(Level::Info, l));
        }
    }

    fn stop(&mut self) {
        // Ce qui attend encore appartient au lancement arrêté, sauf les samples
        // et les songs.
        self.backlog.retain(|i| matches!(i, Input::Sample(_) | Input::Song(_) | Input::Queue { .. } | Input::Unqueue));
        self.send(Input::Stop);
        if let Some(current) = &mut self.current {
            current.conductor.stop();
        }
        // Le morceau suivant reste en attente, pour la prochaine fin.
        if let Some(f) = &mut self.following {
            f.started = false;
            f.current.conductor.stop();
        }
        (self.playing, self.jump) = (false, None);
    }

    /// Réévalue le morceau chargé quand son fichier change.
    fn watch(&mut self) {
        let Some(current) = &mut self.current else { return };
        let stamp = modified(&current.path);
        if stamp == current.stamp {
            return;
        }
        current.stamp = stamp;
        let mut remix = None;
        let mut rescan = None;
        let mut ducks = None;
        let mut gains = None;
        let (level, text) = match read_code(&current.path) {
            Ok(code) if code == current.code => return,
            Ok(code) => {
                current.code = code;
                // Les samples nouveaux se rangent après ceux du suivant.
                current.conductor.set_bank_len(self.bank_len);
                match current.conductor.evaluate(&current.code) {
                    Ok(warnings) => {
                        self.bank_len = current.conductor.bank_len();
                        remix = current.conductor.take_stem_change().map(|stems| (stems, stem_names(&current.conductor)));
                        ducks = current.conductor.take_duck_change();
                        gains = current.conductor.take_gain_change();
                        current.view.ducks = current.conductor.duck_view();
                        rescan = Some((current.view.index, current.code.clone()));
                        current.cues = current.conductor.cues(&self.hardware);
                        let mut v = lock(&self.view);
                        warnings.into_iter().for_each(|w| v.log(Level::Warn, w));
                        (Level::Ok, format!("{} réévalué", file_label(&current.path)))
                    }
                    Err(e) => (Level::Error, format!("{e:#} (le code précédent continue)")),
                }
            }
            Err(e) => (Level::Error, format!("{e:#}")),
        };
        self.log(level, text);
        if let Some(ducks) = ducks {
            self.send(Input::Ducks(ducks));
        }
        if let Some(gains) = gains {
            self.send(Input::Gains(gains));
        }
        if let Some((stems, names)) = remix {
            self.start_remix(stems, names);
        }
        if let Some((index, code)) = rescan {
            let scan = self.start_scan(index, code);
            if let Some(current) = &mut self.current {
                current.scan = scan;
            }
        }
    }

    /// Balaie les coups des instruments dans un fil à part (≈ 0,3 s) ;
    /// [`Control::receive_scan`] les donne à l'écran. Rend le numéro.
    fn start_scan(&mut self, index: usize, code: String) -> u64 {
        self.scans += 1;
        let (number, buses, tx) = (self.scans, self.buses.clone(), self.scanned.0.clone());
        std::thread::spawn(move || {
            let result = scan_activity(&code, &buses, WAVE_BUCKETS).map_err(|e| format!("activité des instruments : {e:#}"));
            let _ = tx.send((index, number, result));
        });
        number
    }

    /// Les balayages finis, pour le morceau chargé ou celui qui enchaîne
    /// s'il n'en a pas demandé d'autre depuis.
    fn receive_scan(&mut self) {
        while let Ok((index, number, result)) = self.scanned.1.try_recv() {
            let rows = match result {
                Ok(rows) => rows,
                Err(e) => {
                    self.log(Level::Warn, e);
                    continue;
                }
            };
            let following = self.following.as_mut().map(|f| &mut f.current);
            for (current, shown) in [(self.current.as_mut(), true), (following, false)] {
                let Some(c) = current.filter(|c| c.view.index == index && c.scan == number) else { continue };
                c.conductor.know_activity(&rows);
                c.view.activity = rows.clone();
                if shown {
                    lock(&self.view).song = Some(c.view.clone());
                }
            }
        }
    }

    /// Remixe les stems dans un fil à part (décoder prend une seconde ou
    /// plus) ; [`Control::receive_remix`] passe le résultat au moteur.
    fn start_remix(&mut self, stems: Vec<Stem>, names: Vec<(String, u8)>) {
        self.remix += 1;
        let (number, rate, tx) = (self.remix, self.rate, self.remixed.0.clone());
        self.log(Level::Info, "stems modifiés : remix en cours");
        std::thread::spawn(move || {
            let result = mix_stems(&stems, rate, WAVE_BUCKETS)
                .map(|(backings, waves, warnings)| (backings, stem_views(waves, names), warnings))
                .map_err(|e| format!("stems : {e:#}"));
            let _ = tx.send((number, result));
        });
    }

    /// Les remix finis : le dernier demandé, si le morceau n'a pas changé
    /// entre-temps, remplace les backings du moteur à la même position.
    fn receive_remix(&mut self) {
        while let Ok((number, result)) = self.remixed.1.try_recv() {
            if number != self.remix {
                continue;
            }
            match result {
                Ok((backings, stems, warnings)) => {
                    self.send(Input::Backings(backings));
                    warnings.into_iter().for_each(|w| self.log(Level::Warn, w));
                    if let Some(current) = &mut self.current {
                        current.view.stems = stems;
                        lock(&self.view).song = Some(current.view.clone());
                    }
                    self.log(Level::Ok, "stems remixés");
                }
                Err(e) => self.log(Level::Error, e),
            }
        }
    }

    fn pump(&mut self) {
        let until = self.running.now() + self.horizon;
        let p = self.running.position();
        // Le moteur annonce l'enchaînement : le suivant commence à la fin.
        if self.playing
            && p.run == self.run
            && p.next == Upcoming::Song
            && let (Some(end), Some(f)) = (p.end, &mut self.following)
            && !f.started
        {
            f.current.conductor.start(end, 0);
            f.started = true;
        }
        let mut errors = Vec::new();
        let mut warnings = Vec::new();
        let running = &self.running;
        let loaded = [self.current.as_mut().filter(|_| self.playing).map(|c| (c, self.run))]
            .into_iter()
            .chain([self.following.as_mut().filter(|f| f.started).map(|f| (&mut f.current, f.run))])
            .flatten();
        for (current, run) in loaded {
            let result = current.conductor.pump(until, |n| {
                let p = running.position();
                (p.run == run && p.instance == n).then_some(p)
            });
            match result {
                Ok(inputs) => self.backlog.extend(inputs),
                Err(e) => errors.push(format!("requête : {e:#}")),
            }
            warnings.extend(current.conductor.take_warnings());
        }
        if !errors.is_empty() || !warnings.is_empty() {
            let mut v = lock(&self.view);
            errors.into_iter().for_each(|e| v.log(Level::Error, e));
            warnings.into_iter().for_each(|w| v.log(Level::Warn, w));
        }
        self.flush();
        // Le suivant a pris la main.
        if self.following.as_ref().is_some_and(|f| f.started && p.run == f.run)
            && let Some(f) = self.following.take()
        {
            (self.run, self.start, self.playing, self.jump) = (f.run, p.start, true, None);
            {
                let mut v = lock(&self.view);
                v.log(Level::Ok, format!("enchaîne sur {}", f.current.view.name));
                v.song = Some(f.current.view.clone());
                // La partie affichée était celle du morceau fini : update_view
                // donnera celle du nouveau (pas d'indice d'une autre song).
                (v.next, v.chosen, v.section, v.jump) = (None, None, None, None);
            }
            // Ses notes sont toutes parties : ses mutes se libèrent pour le
            // morceau d'après, qui reprendra ses numéros.
            self.remix += 1;
            if let Some(old) = self.current.replace(f.current) {
                for (i, _) in old.muted.iter().enumerate().filter(|(_, m)| **m) {
                    self.send(Input::Mute(old.conductor.tag(i), false));
                }
            }
            self.chosen = None;
            self.prepare_next();
        }
        // Fin du morceau.
        if self.playing && p.run == self.run && p.section.is_none() && self.running.now() > self.start {
            self.playing = false;
            let mut v = lock(&self.view);
            v.finished = true;
            v.log(Level::Info, "fin du morceau");
        }
    }

    fn update_view(&mut self) {
        let p = self.running.position();
        let section = if self.playing && p.run == self.run { p.section } else { None };
        if let Some((to, from)) = self.jump
            && (p.instance != from || !self.playing)
            && (section == Some(to) || !self.playing)
        {
            self.jump = None;
        }
        let now = self.running.now();
        let peaks = self.running.take_peaks();
        if self.meters.len() != peaks.len() {
            self.meters = peaks.iter().map(|_| Meter { peak: 0.0, held: Instant::now(), clipped: false }).collect();
        }
        for (m, p) in self.meters.iter_mut().zip(&peaks) {
            if *p >= m.peak || m.held.elapsed() > PEAK_HOLD {
                (m.peak, m.held) = (*p, Instant::now());
            }
            m.clipped |= *p >= 1.0;
        }
        // Baisse = 1 - gain, tenue comme une crête.
        for (m, g) in self.ducked.iter_mut().zip(self.running.take_ducks()) {
            let reduction = 1.0 - g;
            if reduction >= m.peak || m.held.elapsed() > PEAK_HOLD {
                (m.peak, m.held) = (reduction, Instant::now());
            }
        }
        let new_section = section.map(|_| (p.run, p.instance)).filter(|s| Some(*s) != self.route_logged);
        let mut v = lock(&self.view);
        v.ducked = self.ducked.iter().map(|m| 20.0 * (1.0 - m.peak).max(1e-6).log10()).collect();
        for (view, m) in v.meters.iter_mut().zip(&self.meters) {
            view.db = 20.0 * m.peak.max(1e-9).log10();
            view.clipped = m.clipped;
        }
        if let (Some(key), Some(s), Some(c)) = (new_section, section, &self.current) {
            self.route_logged = Some(key);
            if let Some(Some(change)) = c.routes.get(s) {
                v.log(Level::Info, format!("{} : {change}", c.view.parts[s].name));
            }
        }
        v.instruments = self.current.as_ref().map_or_else(Vec::new, |c| {
            let muted = |i: usize| c.muted.get(i).copied().unwrap_or(false);
            let bus = |i: usize| c.conductor.instrument_bus(i).map(str::to_string);
            c.conductor.instruments().iter().enumerate().map(|(i, name)| (name.clone(), muted(i), bus(i))).collect()
        });
        v.playing = self.playing;
        v.section = section;
        v.looping = section.is_some() && p.looping;
        v.effect = self.running.effect();
        v.jump = self.jump.map(|j| j.0);
        v.dsp = self.running.cpu_load();
        v.xruns = self.running.xruns();
        v.followers = self.followers.states();
        (v.progress, v.bar, v.beat, v.elapsed) = (0.0, 0, 0, 0.0);
        v.bars = p.length.map_or(0, |l| l.div_ceil(BAR_PULSES));
        if let (Some(s), Some(current)) = (section, &self.current)
            && now >= p.start
        {
            let played = now - p.start;
            let timeline = Timeline::new(self.rate, current.tempos[s]);
            let pulse = timeline.pulse_ceil(played);
            v.bar = pulse / BAR_PULSES + 1;
            v.beat = ((pulse % BAR_PULSES) / PPQN) as u8;
            if let Some(end) = p.end {
                v.progress = played as f64 / (end - p.start).max(1) as f64;
            }
            v.elapsed = current.view.parts[..s].iter().map(|p| p.seconds).sum::<f64>() + played as f64 / self.rate as f64;
        }
    }
}

fn file_label(path: &Path) -> String {
    path.file_name().map_or_else(String::new, |n| n.to_string_lossy().into_owned())
}

/// Les parties telles que l'écran les montre ; un pattern sans `song(...)`
/// est une partie sans fin, du nom du morceau.
fn parts_view(conductor: &Conductor, name: &str) -> Vec<PartView> {
    let sections = conductor.sections();
    let Some(def) = conductor.song_def() else {
        return vec![PartView {
            name: name.into(),
            seconds: 0.0,
            looped: false,
            bpm: conductor.tempo().bpm(),
        }];
    };
    def.parts
        .iter()
        .zip(sections)
        .map(|(part, (tempo, pulses))| {
            let pulses = pulses.unwrap_or(0);
            PartView {
                name: part.name.clone(),
                seconds: pulses as f64 / PPQN as f64 * 60.0 / tempo.bpm(),
                looped: part.looped,
                bpm: tempo.bpm(),
            }
        })
        .collect()
}

// ── Écran ────────────────────────────────────────────────────────────────────

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Confirm {
    Load(usize),
    Quit,
}

/// Ce qui ne vit que dans l'écran : sélection et confirmations.
#[derive(Default)]
struct Ui {
    song: usize,
    part: usize,
    list: ListState,
    confirm: Option<(Confirm, Instant)>,
    /// Message bref en bas d'écran.
    notice: Option<(String, Instant)>,
    /// Pour suivre la partie jouée : la sélection avance avec elle tant
    /// qu'on ne l'a pas déplacée.
    shown_section: Option<usize>,
    shown_song: Option<usize>,
    was_playing: bool,
    /// Phase du clignotement (le morceau suivant), deux fois par seconde.
    blink: bool,
    /// Start de la manette sur un morceau pas encore chargé : le jouer dès
    /// qu'il l'est.
    start_when_loaded: Option<usize>,
}

impl Ui {
    fn follow(&mut self, v: &View) {
        let loaded = v.song.as_ref().map(|s| s.index);
        if loaded != self.shown_song {
            // Un enchaînement : la sélection suit le morceau qui joue.
            if v.playing && self.shown_song == Some(self.song)
                && let Some(i) = loaded
            {
                self.song = i;
            }
            self.shown_song = loaded;
            self.part = 0;
            self.shown_section = None;
        }
        if v.section != self.shown_section {
            if let Some(s) = v.section
                && (self.shown_section == Some(self.part) || self.shown_section.is_none() && !self.was_playing)
            {
                self.part = s;
            }
            if v.section.is_some() || !v.playing {
                self.shown_section = v.section;
            }
        }
        if self.was_playing && !v.playing && v.finished {
            self.part = 0;
        }
        self.was_playing = v.playing;
        if self.confirm.is_some_and(|(_, t)| t.elapsed() > CONFIRM) {
            self.confirm = None;
        }
    }

    fn notice(&mut self, text: impl Into<String>) {
        self.notice = Some((text.into(), Instant::now()));
    }

    /// Vrai si l'action est confirmée (second appui) ; sinon la demande.
    fn confirmed(&mut self, what: Confirm, prompt: String) -> bool {
        if self.confirm.is_some_and(|(c, _)| c == what) {
            self.confirm = None;
            return true;
        }
        self.confirm = Some((what, Instant::now()));
        self.notice(prompt);
        false
    }

    /// Rend faux pour quitter.
    fn key(&mut self, key: KeyEvent, v: &View, orders: &Sender<Order>) -> bool {
        let send = |o| {
            let _ = orders.send(o);
        };
        let parts = v.song.as_ref().map_or(0, |s| s.parts.len());
        let loaded = v.song.as_ref().map(|s| s.index);
        if !matches!(key.code, KeyCode::Enter | KeyCode::Char('q')) && !is_ctrl_c(&key) {
            self.confirm = None;
        }
        self.start_when_loaded = None;
        if let KeyCode::Char(c) = key.code
            && let Some(i) = mute_key(c)
        {
            if i < v.instruments.len() {
                send(Order::Mute(i));
            } else if v.song.is_some() {
                let n = (i + 1) % 10;
                self.notice(match v.instruments.len() {
                    0 => format!("{n} : aucun instrument à couper dans ce morceau (stems et entrées seulement)"),
                    k => format!("{n} : pas d'instrument n° {n} ({k} dans ce morceau)"),
                });
            }
            return true;
        }
        if let KeyCode::Char(c) = key.code
            && let Some(i) = stutter_key(c)
        {
            if v.playing {
                send(Order::Stutter(i as u8));
            } else {
                self.notice("stutter : pendant le jeu");
            }
            return true;
        }
        match key.code {
            KeyCode::Up | KeyCode::Char('k') => self.song = self.song.saturating_sub(1),
            KeyCode::Down | KeyCode::Char('j') => self.song = (self.song + 1).min(v.songs.len().saturating_sub(1)),
            KeyCode::Left | KeyCode::Char('h') => self.part = self.part.saturating_sub(1),
            KeyCode::Right => self.part = (self.part + 1).min(parts.saturating_sub(1)),
            KeyCode::Enter if loaded != Some(self.song) => {
                let Some(entry) = v.songs.get(self.song) else { return true };
                if !entry.available {
                    self.notice(format!("pas de fichier songs/{0}/{0}.js", entry.name));
                } else if !v.playing
                    || self.confirmed(Confirm::Load(self.song), format!("Entrée encore : arrêter et charger {}", entry.name))
                {
                    send(Order::Load(self.song));
                }
            }
            KeyCode::Enter if v.playing => send(Order::Jump(self.part)),
            KeyCode::Enter | KeyCode::Char(' ') if !v.playing && loaded.is_some() => send(Order::Play(self.part)),
            KeyCode::Char(' ') if v.playing => send(Order::Stop),
            KeyCode::Char('l') if v.playing => send(Order::Loop),
            KeyCode::Char('a') => send(Order::Auto),
            KeyCode::Char('s') if v.playing => send(Order::TapeStop),
            KeyCode::Char(c @ ('n' | 'N')) => match v.songs.get(self.song) {
                _ if !v.playing => self.notice("n, N : pendant le jeu (Entrée charge le morceau)"),
                Some(entry) if !entry.available => self.notice(format!("pas de fichier songs/{0}/{0}.js", entry.name)),
                Some(_) => send(Order::Chain { index: self.song, part_end: c == 'N' }),
                None => {}
            },
            KeyCode::Char('!') => send(Order::Panic),
            KeyCode::Char('c') if !is_ctrl_c(&key) => send(Order::ClearClips),
            KeyCode::Char('q') => return !self.confirmed(Confirm::Quit, "q encore pour quitter".into()),
            KeyCode::Char('c') if is_ctrl_c(&key) => return !self.confirmed(Confirm::Quit, "Ctrl-C encore pour quitter".into()),
            KeyCode::Esc => self.notice = None,
            _ => {}
        }
        true
    }
}

impl Ui {
    /// Un bouton de la manette : les touches du clavier, sauf Start.
    fn pad(&mut self, button: Button, v: &View, orders: &Sender<Order>) -> bool {
        let code = match button {
            Button::Up => KeyCode::Up,
            Button::Down => KeyCode::Down,
            Button::Left => KeyCode::Left,
            Button::Right => KeyCode::Right,
            Button::L => KeyCode::Char('l'),
            Button::R => KeyCode::Char('a'),
            // Stutters : st4, st16, chop, fall.
            Button::A => KeyCode::Char('z'),
            Button::B => KeyCode::Char('r'),
            Button::Y => KeyCode::Char('R'),
            Button::X => KeyCode::Char('Z'),
            Button::Select => KeyCode::Enter,
            Button::Start => {
                self.start(v, orders);
                return true;
            }
        };
        self.key(KeyEvent::new(code, KeyModifiers::NONE), v, orders)
    }

    /// Start : à l'arrêt, jouer le morceau choisi (le charger d'abord s'il
    /// le faut) depuis la partie choisie ; pendant le jeu, cassette stop.
    fn start(&mut self, v: &View, orders: &Sender<Order>) {
        self.confirm = None;
        self.start_when_loaded = None;
        let loaded = v.song.as_ref().map(|s| s.index);
        if v.playing {
            let _ = orders.send(Order::TapeStop);
        } else if loaded == Some(self.song) {
            let _ = orders.send(Order::Play(self.part));
        } else if let Some(entry) = v.songs.get(self.song) {
            if entry.available {
                let _ = orders.send(Order::Load(self.song));
                self.start_when_loaded = Some(self.song);
            } else {
                self.notice(format!("pas de fichier songs/{0}/{0}.js", entry.name));
            }
        }
    }

    /// Joue le morceau demandé par Start dès qu'il est chargé.
    fn start_loaded(&mut self, v: &View, orders: &Sender<Order>) {
        if let Some(i) = self.start_when_loaded
            && v.song.as_ref().is_some_and(|s| s.index == i)
        {
            self.start_when_loaded = None;
            if !v.playing {
                let _ = orders.send(Order::Play(self.part));
            }
        }
    }
}

/// Touche de mute du n-ième instrument : 1…9 puis 0, en QWERTY comme en
/// AZERTY (sans Maj).
fn mute_key(c: char) -> Option<usize> {
    "1234567890".chars().position(|k| k == c).or_else(|| "&é\"'(-è_çà".chars().position(|k| k == c))
}

/// Touche du n-ième stutter : la rangée sous les chiffres, en AZERTY
/// (`z e r t y…p`), puis la même avec Maj, autant que de [`STUTTERS`].
fn stutter_key(c: char) -> Option<usize> {
    let i = "zertyuiop".chars().position(|k| k == c).or_else(|| "ZERTYUIOP".chars().position(|k| k == c).map(|i| i + 9))?;
    (i < STUTTERS.len()).then_some(i)
}

fn is_ctrl_c(key: &KeyEvent) -> bool {
    key.code == KeyCode::Char('c') && key.modifiers.contains(KeyModifiers::CONTROL)
}

fn screen(view: &Mutex<View>, orders: &Sender<Order>, pad: &Receiver<Button>) -> Result<()> {
    let mut terminal = ratatui::init();
    let mut ui = Ui::default();
    let began = Instant::now();
    let result = (|| -> Result<()> {
        loop {
            let v = lock(view).clone();
            if v.over {
                return Ok(());
            }
            ui.follow(&v);
            ui.start_loaded(&v, orders);
            while let Ok(button) = pad.try_recv() {
                if !ui.pad(button, &v, orders) {
                    return Ok(());
                }
            }
            ui.blink = (began.elapsed().as_millis() / 500).is_multiple_of(2);
            terminal.draw(|f| draw(f, &v, &mut ui))?;
            if event::poll(Duration::from_millis(40))?
                && let Event::Key(key) = event::read()?
                && key.kind == KeyEventKind::Press
                && !ui.key(key, &v, orders)
            {
                return Ok(());
            }
        }
    })();
    ratatui::restore();
    result
}

// ── Écran ────────────────────────────────────────────────────────────────────
//
// Un bandeau de transport, puis quatre panneaux : SETLIST et le morceau en
// haut, RIG (les suiveurs), NIVEAUX et JOURNAL en bas. Couleurs : `theme`.

/// Hauteur à partir de laquelle l'écran prend de l'air (lignes vides entre
/// les blocs, marge dans les panneaux).
const ROOMY: u16 = 30;

fn draw(f: &mut Frame, v: &View, ui: &mut Ui) {
    let area = f.area();
    let air = u16::from(area.height >= ROOMY);
    let bottom = bottom_rows(v) + 2 + 2 * air;
    let [header, _, band, _, top, low, _, footer] = Layout::vertical([
        Constraint::Length(1),
        Constraint::Length(air),
        Constraint::Length(1),
        Constraint::Length(air),
        Constraint::Min(8),
        Constraint::Length(bottom),
        Constraint::Length(air),
        Constraint::Length(1),
    ])
    .areas(area);
    draw_header(f, header, v);
    draw_band(f, band, v, ui);
    let [left, right] = Layout::horizontal([Constraint::Length(setlist_width(v)), Constraint::Min(0)]).spacing(1).areas(top);
    draw_setlist(f, left, v, ui, air);
    draw_song(f, right, v, ui, air);
    draw_bottom(f, low, v, air);
    draw_footer(f, footer, ui);
}

fn draw_header(f: &mut Frame, area: Rect, v: &View) {
    let mut left = vec![Span::styled(" tlm", bold(BRIGHT)), Span::styled(" live", dim())];
    if !v.venue.is_empty() {
        left.extend([Span::styled("  ·  salle ", dim()), Span::styled(v.venue.clone(), fg(TEXT))]);
    }
    let mut right = Vec::new();
    let mut dot = |name: &str, on: bool, off: Color| {
        right.extend([
            Span::styled(format!("{name} "), dim()),
            Span::styled(if on { "●" } else { "○" }, fg(if on { PLAY } else { off })),
            Span::raw("   "),
        ]);
    };
    for (name, connected) in &v.machines {
        dot(name, *connected, FAINT);
    }
    for follower in &v.followers {
        dot(&follower.name, !follower.failing, ALARM);
    }
    right.extend([
        Span::styled("DSP ", dim()),
        Span::styled(format!("{:.0} %", v.dsp), fg(TEXT)),
        Span::styled("   xruns ", dim()),
        Span::styled(v.xruns.to_string(), fg(if v.xruns > 0 { ALARM } else { TEXT })),
        Span::raw(" "),
    ]);
    left_right(f, area, left, right);
}

fn spans_width(spans: &[Span]) -> u16 {
    spans.iter().map(|s| s.width()).sum::<usize>() as u16
}

/// Une ligne avec un bloc à gauche et un à droite ; la droite passe d'abord,
/// la gauche est coupée si la place manque.
fn left_right(f: &mut Frame, area: Rect, left: Vec<Span<'static>>, right: Vec<Span<'static>>) {
    let right_width = spans_width(&right).min(area.width);
    let left_area = Rect { width: area.width.saturating_sub(right_width + 1), ..area };
    f.render_widget(Paragraph::new(Line::from(left)), left_area);
    f.render_widget(Paragraph::new(Line::from(right)).right_aligned(), area);
}

fn clock(seconds: f64) -> String {
    let s = seconds.max(0.0).round() as u64;
    format!("{:02}:{:02}", s / 60, s % 60)
}

/// Le bandeau de transport : ce qu'on cherche des yeux en jouant, et à
/// droite ce qui est armé.
fn draw_band(f: &mut Frame, area: Rect, v: &View, ui: &Ui) {
    f.render_widget(Block::new().style(Style::new().bg(BAND)), area);
    let gap = || Span::raw("    ");
    let mut left = vec![Span::raw(" ")];
    let song = v.song.as_ref();
    if let Some(name) = &v.loading {
        left.extend([chip("CHARGEMENT", CUE, CUE_INK), Span::raw("   "), Span::styled(format!("{name}…"), fg(CUE))]);
    } else if v.playing {
        left.push(chip("▶ JOUE", PLAY, PLAY_INK));
    } else {
        left.push(chip("■ ARRÊT", BORDER, BRIGHT));
    }
    if let (None, Some(song)) = (&v.loading, song) {
        left.extend([Span::raw("   "), Span::styled(song.name.clone(), bold(BRIGHT))]);
        let total: f64 = song.parts.iter().map(|p| p.seconds).sum();
        match v.section.and_then(|s| song.parts.get(s)) {
            Some(part) if v.playing => {
                left.extend([Span::styled("  ›  ", dim()), Span::styled(part.name.clone(), bold(PLAY))]);
                left.extend([Span::styled("   mesure ", dim()), Span::styled(v.bar.to_string(), bold(BRIGHT))]);
                if v.bars > 0 {
                    left.push(Span::styled(format!("/{}", v.bars), dim()));
                }
                left.push(gap());
                for beat in 0..4u8 {
                    let (mark, color) = match beat.cmp(&v.beat) {
                        std::cmp::Ordering::Less => ("●", PLAY_DIM),
                        std::cmp::Ordering::Equal => ("●", BRIGHT),
                        std::cmp::Ordering::Greater => ("○", FAINT),
                    };
                    left.extend([Span::styled(mark, fg(color)), Span::raw(" ")]);
                }
                left.extend([gap(), Span::styled(format!("{:.0}", part.bpm), bold(BRIGHT)), Span::styled(" bpm", dim())]);
                left.extend([gap(), Span::styled(clock(v.elapsed), fg(TEXT)), Span::styled(format!(" / {}", clock(total)), dim())]);
            }
            _ if v.playing => left.extend([Span::styled("  ›  ", dim()), Span::styled("départ…", dim())]),
            _ => {
                if let Some(part) = song.parts.get(ui.part) {
                    left.extend([Span::styled("  ›  depuis ", dim()), Span::styled(part.name.clone(), fg(TEXT))]);
                    left.extend([gap(), Span::styled(format!("{:.0}", part.bpm), fg(TEXT)), Span::styled(" bpm", dim())]);
                }
                left.extend([gap(), Span::styled(clock(total), dim())]);
            }
        }
    }
    let mut right = Vec::new();
    let mut push = |s: Span<'static>| {
        right.extend([s, Span::raw("  ")]);
    };
    if v.looping {
        push(chip("↻ BOUCLE", CUE, CUE_INK));
    }
    match v.effect {
        Effect::Stutter(i) => push(chip(format!("⟳ STUTTER {}", STUTTERS[i as usize].name), CUE, CUE_INK)),
        Effect::TapeStop => push(chip("⏏ CASSETTE STOP", ALARM, CUE_INK)),
        Effect::None | Effect::Stopped => {}
    }
    if let Some(to) = v.jump.and_then(|j| song.and_then(|s| s.parts.get(j))) {
        push(chip(format!("→ {}", to.name), CUE, CUE_INK));
    }
    if v.auto {
        push(soft_chip("AUTO", CUE, CUE_BG));
    }
    let name = |i: usize| v.songs.get(i).map_or("", |e| e.name.as_str());
    match (v.chosen, v.next) {
        (Some((i, true)), _) => push(soft_chip(format!("⏭ {} · fin de partie", name(i)), CUE, CUE_BG)),
        (Some((i, false)), _) | (None, Some(i)) => push(soft_chip(format!("⏭ {}", name(i)), CUE, CUE_BG)),
        _ => {}
    }
    left_right(f, area, left, right);
}

/// Aussi large que le plus long nom, cadre et marges compris.
fn setlist_width(v: &View) -> u16 {
    v.songs.iter().map(|s| s.name.chars().count()).max().unwrap_or(10).clamp(10, 26) as u16 + 4
}

/// Les morceaux, sans pictogramme : fond vert pour celui qui joue, ambre qui
/// clignote pour le suivant, barre de fond pour le curseur, gris pour un
/// morceau introuvable.
fn draw_setlist(f: &mut Frame, area: Rect, v: &View, ui: &mut Ui, air: u16) {
    let loaded = v.song.as_ref().map(|s| s.index);
    let following = v.chosen.map(|(i, _)| i).or(v.next);
    let items: Vec<ListItem> = v
        .songs
        .iter()
        .enumerate()
        .map(|(i, entry)| {
            let mut style = match i {
                _ if loaded == Some(i) && v.playing => Style::new().bg(PLAY).fg(PLAY_INK).add_modifier(Modifier::BOLD),
                _ if loaded == Some(i) => bold(PLAY),
                _ if following == Some(i) => bold(if ui.blink { CUE } else { CUE_DIM }),
                _ if v.preparing == Some(i) => fg(CUE_DIM),
                _ if !entry.available => fg(FAINT),
                _ => fg(TEXT),
            };
            if i == ui.song && !(loaded == Some(i) && v.playing) {
                style = style.bg(SELECTED);
                if style.fg == Some(TEXT) {
                    style = bold(BRIGHT).bg(SELECTED);
                }
            }
            ListItem::new(format!(" {}", entry.name)).style(style)
        })
        .collect();
    ui.list.select(Some(ui.song));
    let list = List::new(items).block(panel("SETLIST", None, false, Padding::new(0, 0, air, air)));
    f.render_stateful_widget(list, area, &mut ui.list);
}

fn draw_song(f: &mut Frame, area: Rect, v: &View, ui: &Ui, air: u16) {
    let title = v.song.as_ref().map_or_else(|| "MORCEAU".to_string(), |s| s.name.to_uppercase());
    // La ligne vide sous la frise cède la place au mix quand il ne tient pas.
    let rows = v.song.as_ref().map_or(0, |song| mix_lines(&mix_groups(v, song))) as u16;
    let air = if area.height.saturating_sub(2 + 2 + air) < rows { 0 } else { air };
    let block = panel(&title, None, true, Padding::horizontal(1));
    let inner = block.inner(area);
    f.render_widget(block, area);
    if let Some(name) = &v.loading {
        f.render_widget(Paragraph::new(Span::styled(format!("Chargement de {name}…"), fg(CUE))), inner);
        return;
    }
    let Some(song) = &v.song else {
        f.render_widget(Paragraph::new(Span::styled("Aucun morceau chargé : ↑↓ puis ⏎", dim())), inner);
        return;
    };
    let [names, bar, _, mix] =
        Layout::vertical([Constraint::Length(1), Constraint::Length(1), Constraint::Length(air), Constraint::Min(0)]).areas(inner);
    let groups = mix_groups(v, song);
    let gutter = mix_gutter(v, &groups);
    let shift = |r: Rect| Rect { x: r.x + gutter.total, width: r.width.saturating_sub(gutter.total), ..r };
    let layout = strip_layout(&song.parts, shift(names).width as usize, ui.part);
    draw_parts(f, shift(names), shift(bar), v, ui, song, &layout);
    draw_mix(f, mix, &gutter, v, song, &groups, &layout);
}

/// Une ligne du mix : ce qui alimente un bus.
enum MixRow<'a> {
    /// Un instrument du code : sa place dans [`View::instruments`] (touche
    /// de mute) et ses coups sur tout le morceau, s'ils sont balayés.
    Instrument { index: usize, peaks: Option<&'a [f32]> },
    Stem(&'a StemView),
    /// Une entrée audio : sa source et les parties où elle va dans ce bus.
    Input { source: &'a str, parts: Vec<bool> },
}

/// Un bus de mix et ce qui l'alimente ; `bus: None` : les instruments
/// joués en MIDI sur les machines (leur son revient par une entrée).
struct MixGroup<'a> {
    bus: Option<String>,
    rows: Vec<MixRow<'a>>,
}

/// Ordre des bus, du grave à l'aigu : kick, basse, les autres, main.
fn bus_rank(bus: &str) -> (u8, String) {
    match bus {
        "kick" => (0, String::new()),
        "bass" => (1, String::new()),
        "main" => (3, String::new()),
        other => (2, other.into()),
    }
}

/// Lignes de la vue temporelle : un titre par groupe, puis ses sources.
fn mix_lines(groups: &[MixGroup]) -> usize {
    groups.iter().map(|g| 1 + g.rows.len()).sum()
}

/// Les lignes du mix rangées par bus : instruments, puis stems, puis
/// entrées audio. Seuls les bus qui servent dans le morceau apparaissent ;
/// les instruments joués en MIDI sur les machines viennent en dernier.
fn mix_groups<'a>(v: &'a View, song: &'a SongView) -> Vec<MixGroup<'a>> {
    let name_of = |lane: u8| song.buses.get(lane as usize).cloned().unwrap_or_else(|| "main".into());
    let mut groups: Vec<MixGroup> = Vec::new();
    let mut push = |bus: Option<String>, row: MixRow<'a>| match groups.iter_mut().find(|g| g.bus == bus) {
        Some(g) => g.rows.push(row),
        None => groups.push(MixGroup { bus, rows: vec![row] }),
    };
    for (index, (name, _, bus)) in v.instruments.iter().enumerate() {
        let activity = song.activity.iter().find(|a| a.id == *name);
        let bus = match (bus, activity) {
            (Some(bus), _) => Some(bus.clone()),
            (None, Some(a)) => a.lane.map(name_of),
            (None, None) => Some(name_of(song.default_lane)),
        };
        push(bus, MixRow::Instrument { index, peaks: activity.map(|a| a.peaks.as_slice()) });
    }
    for stem in &song.stems {
        push(Some(name_of(stem.lane)), MixRow::Stem(stem));
    }
    for (source, lanes) in &song.inputs {
        let mut seen: Vec<u8> = Vec::new();
        for &lane in lanes.iter().filter(|l| **l != NO_LANE) {
            if !seen.contains(&lane) {
                seen.push(lane);
                push(Some(name_of(lane)), MixRow::Input { source, parts: lanes.iter().map(|l| *l == lane).collect() });
            }
        }
    }
    groups.sort_by_key(|g| g.bus.as_deref().map_or((9, String::new()), bus_rank));
    groups
}

fn row_name<'a>(v: &'a View, row: &MixRow<'a>) -> &'a str {
    match row {
        MixRow::Instrument { index, .. } => &v.instruments[*index].0,
        MixRow::Stem(stem) => &stem.name,
        MixRow::Input { source, .. } => source,
    }
}

/// Colonnes de la marge du mix : retrait, touche, nom (et « muet »).
struct Gutter {
    name: u16,
    total: u16,
}

const MUTED_LABEL: &str = " muet";
/// Retrait des sources sous le titre de leur bus.
const INDENT: u16 = 2;

fn mix_gutter(v: &View, groups: &[MixGroup]) -> Gutter {
    let name = groups.iter().flat_map(|g| &g.rows).map(|r| row_name(v, r).chars().count()).max().unwrap_or(0).clamp(4, 14) as u16;
    Gutter { name, total: INDENT + 3 + name + MUTED_LABEL.len() as u16 + 2 }
}

/// Couleur d'un niveau : rouge près de 0 dBFS, ambre au-dessus de −6.
fn level_color(db: f32, clipped: bool) -> Color {
    if clipped || db > -3.0 {
        ALARM
    } else if db > -6.0 {
        CUE
    } else {
        PLAY
    }
}

/// « −12 », « CLIP » ou « ○ » (silence) sur 4 colonnes.
fn level_span(db: f32, clipped: bool) -> Span<'static> {
    if clipped {
        Span::styled("CLIP", bold(ALARM))
    } else if db < -60.0 {
        Span::styled("   ○", fg(FAINT))
    } else {
        Span::styled(format!("{db:>4.0}"), fg(level_color(db, false)))
    }
}

/// Barre de vu-mètre de −48 à 0 dBFS.
fn meter_bar(db: f32, clipped: bool, width: usize) -> [Span<'static>; 2] {
    let n = ((((db + 48.0) / 48.0).clamp(0.0, 1.0) * width as f32).round() as usize).min(width);
    [Span::styled("▮".repeat(n), fg(level_color(db, clipped))), Span::styled("▯".repeat(width - n), fg(FAINT))]
}

/// Le titre de chaque bus, puis une ligne par source qui l'alimente. Sans la
/// place, les dernières lignes laissent un « … ».
fn draw_mix(f: &mut Frame, area: Rect, gutter: &Gutter, v: &View, song: &SongView, groups: &[MixGroup], layout: &StripLayout) {
    let total: f64 = song.parts.iter().map(|p| p.seconds).sum();
    let hidden = mix_lines(groups).saturating_sub(area.height as usize);
    let last = area.bottom().saturating_sub(u16::from(hidden > 0));
    let mut y = area.y;
    'groups: for g in groups {
        let title = g.bus.as_deref().map_or_else(|| "MIDI → machines".into(), str::to_uppercase);
        for row in std::iter::once(None).chain(g.rows.iter().map(Some)) {
            if y >= last {
                break 'groups;
            }
            let rect = Rect { y, height: 1, ..area };
            y += 1;
            let Some(row) = row else {
                f.render_widget(Paragraph::new(Span::styled(title.clone(), bold(BRIGHT))), rect);
                continue;
            };
            let width = gutter.name as usize;
            let name: String = row_name(v, row).chars().take(width).collect();
            let (key, style, muted) = match row {
                MixRow::Instrument { index, .. } => {
                    let key = "1234567890".chars().nth(*index).unwrap_or(' ');
                    let muted = v.instruments[*index].1;
                    let style = if muted { fg(FAINT).add_modifier(Modifier::CROSSED_OUT) } else { fg(TEXT) };
                    (Span::styled(key.to_string(), bold(KEY)), style, muted)
                }
                MixRow::Stem(_) => (Span::styled("≈", fg(STEM)), fg(STEM), false),
                MixRow::Input { .. } => (Span::styled("⇠", dim()), fg(TEXT), false),
            };
            let mut spans = vec![Span::raw(" ".repeat(INDENT as usize)), key, Span::raw("  "), Span::styled(format!("{name:<width$}"), style)];
            if muted {
                spans.push(Span::styled(MUTED_LABEL, fg(ALARM)));
            }
            f.render_widget(Paragraph::new(Line::from(spans)), rect);
            let track = Rect { x: rect.x + gutter.total, width: rect.width.saturating_sub(gutter.total), ..rect };
            match row {
                MixRow::Instrument { peaks: Some(peaks), .. } => {
                    let look = if muted { Look::Muted } else { Look::Hits };
                    draw_track(f, track, v, song, layout, look, |_, t0, t1| density(peaks, total, t0, t1));
                }
                MixRow::Instrument { peaks: None, .. } => {}
                MixRow::Stem(stem) => draw_track(f, track, v, song, layout, Look::Stem, |_, t0, t1| {
                    let mid = (t0 + t1) / 2.0;
                    let level = |a, b| peak_between(&stem.peaks, stem.seconds, a, b);
                    braille(level(t0, mid), level(mid, t1))
                }),
                MixRow::Input { parts, .. } => {
                    draw_track(f, track, v, song, layout, Look::Hits, |i, _, _| if parts.get(i) == Some(&true) { '━' } else { ' ' })
                }
            }
        }
    }
    if hidden > 0 {
        let rect = Rect { y: last, height: 1, ..area };
        f.render_widget(Paragraph::new(Span::styled(format!("… {hidden} lignes de plus (agrandir la fenêtre)"), dim())), rect);
    }
}

const LEVELS: [char; 9] = [' ', '▁', '▂', '▃', '▄', '▅', '▆', '▇', '█'];

/// Le plus haut de `peaks` (des tranches égales sur `seconds`) entre `t0` et
/// `t1` secondes.
fn peak_between(peaks: &[f32], seconds: f64, t0: f64, t1: f64) -> f32 {
    let n = peaks.len();
    let bucket = |t: f64| ((t / seconds.max(1e-9)) * n as f64) as usize;
    let (b0, b1) = (bucket(t0), bucket(t1).max(bucket(t0) + 1).min(n));
    peaks.get(b0..b1).map_or(0.0, |p| p.iter().fold(0f32, |m, x| m.max(*x)))
}

/// Deux colonnes de forme d'onde dans un caractère braille (2 × 4 points),
/// remplies depuis le bas : deux fois plus fin en largeur que les blocs.
pub(crate) fn braille(left: f32, right: f32) -> char {
    const LEFT: [u32; 4] = [0x40, 0x04, 0x02, 0x01];
    const RIGHT: [u32; 4] = [0x80, 0x20, 0x10, 0x08];
    let dots = |peak: f32, column: &[u32; 4]| {
        let level = ((peak * 4.0).round() as usize).min(4);
        column[..level].iter().sum::<u32>()
    };
    let bits = dots(left, &LEFT) + dots(right, &RIGHT);
    if bits == 0 { ' ' } else { char::from_u32(0x2800 + bits).unwrap_or(' ') }
}

/// Densité de coups entre `t0` et `t1` : un coup, même isolé, se voit.
fn density(peaks: &[f32], seconds: f64, t0: f64, t1: f64) -> char {
    let peak = peak_between(peaks, seconds, t0, t1);
    if peak <= 0.0 { ' ' } else { LEVELS[((peak * 8.0).ceil() as usize).clamp(1, 8)] }
}

fn part_label(p: &PartView) -> String {
    format!(" {}{}", p.name, if p.looped { " ↻" } else { "" })
}

/// Colonnes de la frise : la largeur de chaque partie (celles hors de
/// l'écran à 0), un blanc compris.
struct StripLayout {
    widths: Vec<usize>,
}

/// Une case par partie, large selon sa durée quand tout tient, sinon au plus
/// juste et qui défile pour garder la partie `focus` (la sélection, qui suit
/// la partie jouée) à l'écran.
fn strip_layout(parts: &[PartView], width: usize, focus: usize) -> StripLayout {
    let min: Vec<usize> = parts.iter().map(|p| part_label(p).chars().count() + 2).collect();
    let total: f64 = parts.iter().map(|p| p.seconds).sum();
    // Chaque partie a son nom, la place qui reste se partage selon la durée.
    let extra = width.saturating_sub(min.iter().sum());
    let mut widths: Vec<usize> = parts
        .iter()
        .zip(&min)
        .map(|(p, &m)| if total > 0.0 { m + (extra as f64 * p.seconds / total) as usize } else { m })
        .collect();
    let focus = focus.min(parts.len().saturating_sub(1));
    let mut first = 0;
    if widths.iter().sum::<usize>() > width {
        widths = min;
        while first < focus && widths[first..=focus].iter().sum::<usize>() > width {
            first += 1;
        }
    }
    let mut used = 0;
    for (i, w) in widths.iter_mut().enumerate() {
        *w = if i < first { 0 } else { (*w).min(width - used) };
        used += *w;
    }
    // Les arrondis de la répartition vont à la dernière partie.
    if let Some(last) = widths.last_mut()
        && first == 0
    {
        *last += width - used;
    }
    StripLayout { widths }
}

/// Colonnes jouées de la partie `i`, sur `w`.
fn played(v: &View, i: usize, w: usize) -> usize {
    match v.section {
        Some(s) if i < s => w,
        Some(s) if i == s => ((v.progress.clamp(0.0, 1.0) * w as f64).round() as usize).min(w),
        _ => 0,
    }
}

/// La frise des parties en blocs et, dessous, l'avancement avec la tête de
/// lecture.
fn draw_parts(f: &mut Frame, names: Rect, bar: Rect, v: &View, ui: &Ui, song: &SongView, layout: &StripLayout) {
    let (mut top, mut bottom) = (Vec::new(), Vec::new());
    for (i, part) in song.parts.iter().enumerate() {
        let w = layout.widths[i];
        if w == 0 {
            continue;
        }
        let cell = w - 1;
        let current = v.section == Some(i);
        let style = match i {
            _ if current => Style::new().bg(PLAY).fg(PLAY_INK).add_modifier(Modifier::BOLD),
            _ if v.jump == Some(i) => Style::new().bg(CUE_BG).fg(CUE).add_modifier(Modifier::BOLD | Modifier::UNDERLINED),
            _ if ui.part == i => Style::new().bg(SELECTED).fg(BRIGHT).add_modifier(Modifier::BOLD),
            _ if v.section.is_some_and(|s| i < s) => Style::new().bg(PART_DONE).fg(PLAY_DIM),
            _ => Style::new().bg(PART).fg(TEXT),
        };
        let text: String = format!("{:<cell$}", part_label(part)).chars().take(cell).collect();
        top.extend([Span::styled(text, style), Span::raw(" ")]);
        let done = played(v, i, cell);
        if current && done < cell {
            bottom.extend([
                Span::styled("━".repeat(done), fg(PLAY)),
                Span::styled("╋", bold(BRIGHT)),
                Span::styled("─".repeat(cell - done - 1), fg(FAINT)),
            ]);
        } else {
            bottom.extend([Span::styled("━".repeat(done), fg(PLAY_DIM)), Span::styled("─".repeat(cell - done), fg(FAINT))]);
        }
        bottom.push(Span::raw(" "));
    }
    f.render_widget(Paragraph::new(Line::from(top)), names);
    f.render_widget(Paragraph::new(Line::from(bottom)), bar);
}

/// Couleurs d'une ligne du mix.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Look {
    Hits,
    Muted,
    Stem,
}

/// Une ligne du mix sous la frise : chaque partie dans sa case, `cell(partie,
/// t0, t1)` donne le caractère d'une colonne (de `t0` à `t1` secondes depuis
/// le début du morceau). Ce qui est joué est en couleur, la tête de lecture
/// en blanc, la suite en gris. Une ligne coupée reste sombre.
fn draw_track(f: &mut Frame, area: Rect, v: &View, song: &SongView, layout: &StripLayout, look: Look, cell: impl Fn(usize, f64, f64) -> char) {
    let (past, future) = match look {
        Look::Hits => (PLAY_DIM, DIM),
        Look::Muted => (FAINT, FAINT),
        Look::Stem => (STEM, STEM_DIM),
    };
    let mut spans = Vec::new();
    let mut t0 = 0.0;
    for (i, part) in song.parts.iter().enumerate() {
        let w = layout.widths[i];
        let (start, seconds) = (t0, part.seconds);
        t0 += seconds;
        if w == 0 {
            continue;
        }
        let width = w - 1;
        let at = |c: usize| start + seconds * c as f64 / width as f64;
        let text: Vec<char> = (0..width).map(|c| cell(i, at(c), at(c + 1))).collect();
        let done = played(v, i, width);
        spans.push(Span::styled(text[..done].iter().collect::<String>(), fg(past)));
        let mut rest = done;
        if v.section == Some(i) && done < width && look != Look::Muted {
            let head = text[done];
            spans.push(if head == ' ' { Span::styled("│", fg(FAINT)) } else { Span::styled(head.to_string(), bold(BRIGHT)) });
            rest += 1;
        }
        spans.push(Span::styled(text[rest..].iter().collect::<String>(), fg(future)));
        spans.push(Span::raw(" "));
    }
    f.render_widget(Paragraph::new(Line::from(spans)), area);
}

// ── Rangée du bas : RIG, NIVEAUX, JOURNAL ───────────────────────────────────

/// Lignes utiles de la rangée du bas, cadres et marges non compris.
fn bottom_rows(v: &View) -> u16 {
    let slots: usize = v.followers.iter().map(|f| f.values.len()).sum();
    let (buses, ports) = meter_counts(v);
    let levels = if buses + ports > 0 { 1 + buses.max(ports) } else { 0 };
    slots.max(levels).clamp(4, 8) as u16
}

fn meter_counts(v: &View) -> (usize, usize) {
    let buses = v.meters.iter().filter(|m| m.kind == MeterKind::Bus).count();
    (buses, v.meters.len() - buses)
}

/// Le nom d'un vu-mètre ; pour une sortie, le port seul (« out1 » et non
/// « out1 kick+bass » : les bus qu'elle reçoit ne changent pas en jouant).
fn short_label(m: &MeterView) -> &str {
    match m.kind {
        MeterKind::Output => m.label.split(' ').next().unwrap_or(&m.label),
        _ => &m.label,
    }
}

/// Largeur des noms des vu-mètres d'une colonne.
const METER_NAME: usize = 14;
const METER_BAR: usize = 8;

fn draw_bottom(f: &mut Frame, area: Rect, v: &View, air: u16) {
    let pad = Padding::new(1, 1, air, air);
    let mut columns = Vec::new();
    // RIG : la largeur des emplacements et des valeurs, ou rien sans suiveur.
    let rig = (!v.followers.is_empty()).then(|| {
        let slot = v.followers.iter().flat_map(|f| &f.values).map(|(s, _)| s.chars().count()).max().unwrap_or(0);
        let value = v.followers.iter().flat_map(|f| &f.values).map(|(_, x)| x.as_deref().map_or(1, |x| x.chars().count())).max().unwrap_or(0);
        // L'étiquette et l'état « ⚠ … absent » tiennent dans le cadre.
        let absent: Vec<usize> = v.followers.iter().filter(|f| f.failing).map(|f| f.name.chars().count()).collect();
        let title = match absent.as_slice() {
            [] => 7,
            [one] => 7 + 1 + one + 11,
            _ => 7 + 1 + 13,
        };
        (slot, (slot + 3 + value.max(8) + 4).max(title + 2).max(16) as u16)
    });
    if let Some((_, w)) = rig {
        columns.push(Constraint::Length(w));
    }
    let (buses, ports) = meter_counts(v);
    let name = |kind: bool| v.meters.iter().filter(|m| (m.kind == MeterKind::Bus) == kind).map(|m| short_label(m).chars().count()).max().unwrap_or(0).min(METER_NAME);
    let (bus_name, port_name) = (name(true), name(false));
    // nom, barre, niveau, et la baisse du duck pour les bus.
    let bus_width = if buses > 0 { bus_name + 1 + METER_BAR + 1 + 4 + 6 } else { 0 };
    let port_width = if ports > 0 { port_name + 1 + METER_BAR + 1 + 4 } else { 0 };
    let levels = buses + ports > 0;
    if levels {
        let gap = if buses > 0 && ports > 0 { 4 } else { 0 };
        columns.push(Constraint::Length((bus_width + gap + port_width + 4) as u16));
    }
    columns.push(Constraint::Min(20));
    let areas = Layout::horizontal(columns).spacing(1).split(area);
    let mut next = areas.iter().copied();
    if let Some((slot, _)) = rig
        && let Some(area) = next.next()
    {
        draw_rig(f, area, v, slot, pad);
    }
    if levels && let Some(area) = next.next() {
        draw_levels(f, area, v, (bus_name, bus_width), port_name, pad);
    }
    if let Some(area) = next.next() {
        draw_journal(f, area, v, pad);
    }
}

/// Les emplacements des suiveurs et leur valeur ; ceux d'un suiveur qui ne
/// répond pas en rouge.
fn draw_rig(f: &mut Frame, area: Rect, v: &View, slot: usize, pad: Padding) {
    let absent: Vec<&str> = v.followers.iter().filter(|f| f.failing).map(|f| f.name.as_str()).collect();
    let badge = match absent.as_slice() {
        [] => None,
        [one] => Some(soft_chip(format!("⚠ {one} absent"), CUE, CUE_BG)),
        many => Some(soft_chip(format!("⚠ {} absents", many.len()), CUE, CUE_BG)),
    };
    let lines: Vec<Line> = v
        .followers
        .iter()
        .flat_map(|follower| {
            follower.values.iter().map(move |(name, value)| {
                let label = if follower.failing { fg(ALARM) } else { dim() };
                let value = match value {
                    Some(value) => Span::styled(value.clone(), fg(if follower.failing { DIM } else { BRIGHT })),
                    None => Span::styled("—", fg(FAINT)),
                };
                Line::from(vec![Span::styled(format!("{name:<slot$}   "), label), value])
            })
        })
        .collect();
    f.render_widget(Paragraph::new(lines).block(panel("RIG", badge, false, pad)), area);
}

/// Les vu-mètres : les bus d'un côté (avec la baisse du duck quand il
/// agit), les entrées et sorties de l'autre.
fn draw_levels(f: &mut Frame, area: Rect, v: &View, (bus_name, bus_width): (usize, usize), port_name: usize, pad: Padding) {
    let block = panel("NIVEAUX", None, false, pad);
    let inner = block.inner(area);
    f.render_widget(block, area);
    let mut buses: Vec<&MeterView> = v.meters.iter().filter(|m| m.kind == MeterKind::Bus).collect();
    buses.sort_by_key(|m| bus_rank(&m.label));
    let ports: Vec<&MeterView> = v.meters.iter().filter(|m| m.kind != MeterKind::Bus).collect();
    let meter = |m: &MeterView, width: usize| {
        let label: String = short_label(m).chars().take(width).collect();
        let mut spans = vec![Span::styled(format!("{label:<width$} "), if m.clipped { bold(ALARM) } else { fg(TEXT) })];
        spans.extend(meter_bar(m.db, m.clipped, METER_BAR));
        spans.extend([Span::raw(" "), level_span(m.db, m.clipped)]);
        spans
    };
    let ducked = |bus: &str| {
        let song = v.song.as_ref()?;
        song.ducks.iter().any(|(target, _)| target == bus).then_some(())?;
        let db = song.buses.iter().position(|b| b == bus).and_then(|i| v.ducked.get(i)).copied()?;
        (db < -0.5).then(|| Span::styled(format!(" ↓{:.1}", -db), fg(STEM)))
    };
    let mut column = |x: u16, title: &str, lines: Vec<Line<'static>>| {
        let rect = Rect { x: inner.x + x, width: inner.width.saturating_sub(x), ..inner };
        let mut all = vec![Line::styled(title.to_string(), fg(FAINT))];
        all.extend(lines);
        f.render_widget(Paragraph::new(all), rect);
    };
    let x = if buses.is_empty() {
        0
    } else {
        let lines = buses
            .iter()
            .map(|m| {
                let mut spans = meter(m, bus_name);
                spans.extend(ducked(&m.label));
                Line::from(spans)
            })
            .collect();
        column(0, "bus", lines);
        bus_width as u16 + 4
    };
    if !ports.is_empty() {
        column(x, "entrées / sorties", ports.iter().map(|m| Line::from(meter(m, port_name))).collect());
    }
}

fn draw_journal(f: &mut Frame, area: Rect, v: &View, pad: Padding) {
    let block = panel("JOURNAL", None, false, pad);
    let height = block.inner(area).height as usize;
    let lines: Vec<Line> = v
        .journal
        .iter()
        .rev()
        .take(height)
        .rev()
        .map(|l| {
            let (mark, color) = match l.level {
                Level::Ok => ("✓", PLAY),
                Level::Info => ("·", DIM),
                Level::Warn => ("⚠", CUE),
                Level::Error => ("✗", ALARM),
            };
            let s = l.at.as_secs();
            let text = if matches!(l.level, Level::Warn | Level::Error) { BRIGHT } else { TEXT };
            Line::from(vec![
                Span::styled(format!("{:02}:{:02} ", s / 60, s % 60), fg(FAINT)),
                Span::styled(format!("{mark} "), fg(color)),
                Span::styled(l.text.clone(), fg(text)),
            ])
        })
        .collect();
    f.render_widget(Paragraph::new(lines).block(block), area);
}

/// Les touches : la navigation à gauche, le reste à droite. Sans la place,
/// les moins utiles en live disparaissent d'abord. Un message bref prend
/// leur place.
fn draw_footer(f: &mut Frame, area: Rect, ui: &Ui) {
    if let Some((text, at)) = &ui.notice
        && at.elapsed() < CONFIRM
    {
        f.render_widget(Paragraph::new(Span::styled(format!(" {text}"), bold(CUE))), area);
        return;
    }
    // (touche, action, couleur, à droite, rang : le plus petit part en premier)
    let mut all = vec![
        ("↑↓", "morceau", KEY, false, 6),
        ("←→", "partie", KEY, false, 5),
        ("⏎", "charger / sauter", KEY, false, 8),
        ("␣", "jouer / arrêter", KEY, false, 9),
        ("1…0", "muets", KEY, false, 3),
        ("l", "boucle", CUE, true, 4),
        ("z…p ⇧", "stutter", CUE, true, 5),
        ("s", "cassette stop", CUE, true, 5),
        ("a", "auto", CUE, true, 2),
        ("n N", "enchaîner", CUE, true, 1),
        ("c", "effacer CLIP", KEY, true, 0),
        ("!", "panique", ALARM, true, 7),
        ("q", "quitter", KEY, true, 10),
    ];
    loop {
        let side = |right: bool| {
            let items: Vec<_> = all.iter().filter(|i| i.3 == right).map(|i| (i.0, i.1, i.2)).collect();
            keys(&items)
        };
        let (mut left, mut right) = (vec![Span::raw(" ")], side(true));
        left.extend(side(false));
        right.push(Span::raw(" "));
        if spans_width(&left) + 3 + spans_width(&right) <= area.width || all.len() <= 1 {
            left_right(f, area, left, right);
            return;
        }
        let lowest = all.iter().enumerate().min_by_key(|(_, i)| i.4).map_or(0, |(n, _)| n);
        all.remove(lowest);
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use ratatui::Terminal;
    use ratatui::backend::TestBackend;

    fn text(terminal: &Terminal<TestBackend>) -> String {
        let width = terminal.backend().buffer().area.width as usize;
        let cells: Vec<String> = terminal.backend().buffer().content().iter().map(|c| c.symbol().to_string()).collect();
        cells.chunks(width).map(|l| l.concat().trim_end().to_string()).collect::<Vec<_>>().join("\n")
    }

    fn screen(width: u16, height: u16, v: &View) -> String {
        let mut terminal = Terminal::new(TestBackend::new(width, height)).unwrap();
        let mut ui = Ui::default();
        ui.follow(v);
        terminal.draw(|f| draw(f, v, &mut ui)).unwrap();
        text(&terminal)
    }

    fn part(name: &str) -> PartView {
        PartView { name: name.into(), seconds: 10.0, looped: false, bpm: 120.0 }
    }

    fn meter(label: &str, kind: MeterKind, db: f32) -> MeterView {
        MeterView { label: label.into(), kind, db, clipped: false }
    }

    /// Un morceau en cours : un kick, une basse en stem, une entrée, un
    /// instrument coupé et un autre joué en MIDI sur une machine.
    fn playing() -> View {
        let kick: Vec<f32> = (0..20).map(|i| if i < 10 { 1.0 } else { 0.0 }).collect();
        let song = SongView {
            index: 1,
            name: "Legume".into(),
            parts: vec![part("A"), part("B")],
            stems: vec![StemView { name: "Basse".into(), lane: 0, peaks: vec![0.5; 20], seconds: 20.0 }],
            activity: vec![
                Activity { id: "kick".into(), lane: Some(1), peaks: kick },
                Activity { id: "hats".into(), lane: Some(2), peaks: vec![0.3; 20] },
                Activity { id: "md".into(), lane: None, peaks: vec![1.0; 20] },
            ],
            buses: ["bass", "kick", "main"].map(String::from).to_vec(),
            default_lane: 2,
            inputs: vec![("cycles.r".into(), vec![2, 0])],
            ducks: vec![("bass".into(), "kick".into())],
        };
        View {
            songs: ["Intro", "Legume", "Bardino"].map(|n| Entry { name: n.into(), available: true }).to_vec(),
            song: Some(song),
            playing: true,
            section: Some(0),
            progress: 0.5,
            bar: 3,
            bars: 8,
            beat: 2,
            elapsed: 5.0,
            next: Some(2),
            venue: "Petit Bain".into(),
            machines: vec![("Digitakt".into(), true)],
            followers: vec![
                FollowerState { name: "PatchGrid".into(), failing: false, values: vec![("ORGUES".into(), Some("Charo".into())), ("MAZ".into(), None)] },
                FollowerState { name: "Sceno".into(), failing: true, values: vec![("Sceno".into(), Some("Legume/A".into()))] },
            ],
            instruments: vec![("kick".into(), false, Some("kick".into())), ("hats".into(), true, None), ("md".into(), false, None)],
            meters: vec![
                meter("cycles.r", MeterKind::Input, -18.0),
                meter("out1", MeterKind::Output, -12.0),
                meter("bass", MeterKind::Bus, -70.0),
                meter("kick", MeterKind::Bus, -12.0),
                meter("main", MeterKind::Bus, -9.0),
            ],
            ducked: vec![-4.5, 0.0, 0.0],
            ..View::default()
        }
    }

    fn row<'a>(text: &'a str, needle: &str) -> (usize, &'a str) {
        text.lines().enumerate().find(|(_, l)| l.contains(needle)).unwrap_or_else(|| panic!("« {needle} » absent :\n{text}"))
    }

    #[test]
    fn screen_shows_transport_panels_and_keys() {
        let text = screen(110, 30, &playing());
        let header = text.lines().next().unwrap();
        assert!(header.contains("salle Petit Bain") && header.contains("Digitakt ●") && header.contains("Sceno ○"), "{text}");
        let (_, band) = row(&text, "▶ JOUE");
        assert!(band.contains("Legume  ›  A   mesure 3/8    ● ● ● ○     120 bpm    00:05 / 00:20"), "{band}");
        assert!(band.trim_end().ends_with("⏭ Bardino"), "{band}");
        // Les suiveurs : la valeur de chaque emplacement, l'absent signalé.
        assert!(row(&text, "RIG").1.contains("⚠ Sceno absent"));
        assert!(row(&text, "ORGUES   Charo").0 < row(&text, "MAZ      —").0);
        // Les touches tiennent sur une ligne : les moins utiles sont parties.
        let footer = text.lines().last().unwrap();
        assert!(footer.starts_with(" ↑↓ morceau") && footer.ends_with("q quitter") && !footer.contains("CLIP"), "{footer}");
    }

    #[test]
    fn timeline_titles_each_bus_and_lists_its_sources() {
        let text = screen(110, 30, &playing());
        let (title, _) = row(&text, "│ KICK ");
        let (kick, line) = row(&text, "│   1  kick");
        // Le kick joue en A, pas en B.
        let run = line.find('█').map(|i| &line[i..]).unwrap_or_default();
        assert!(run.trim_start_matches('█').trim_end().ends_with('│') && run.matches('█').count() > 20, "{line}");
        let (bass, _) = row(&text, "│ BASS ");
        let (stem, _) = row(&text, "│   ≈  Basse");
        let (input, _) = row(&text, "│   ⇠  cycles.r");
        let (main, _) = row(&text, "│ MAIN ");
        let (hats, line) = row(&text, "│   2  hats");
        assert!(line.contains("hats     muet"), "{line}");
        // md joue en MIDI sur une machine : à la fin, sous son titre.
        let (midi, _) = row(&text, "│ MIDI → machines");
        let (md, _) = row(&text, "│   3  md");
        let order = [title, kick, bass, stem, input, main, hats, hats + 1, midi, md];
        assert!(order.windows(2).all(|w| w[1] == w[0] + 1), "{text}");
    }

    #[test]
    fn levels_show_buses_in_mix_order_with_ducking() {
        let text = screen(110, 30, &playing());
        let (kick, line) = row(&text, "kick ▮▮▮▮▮▮▯▯  -12");
        assert!(line.contains("cycles.r ▮▮▮▮▮▯▯▯  -18"), "{line}");
        let (bass, line) = row(&text, "bass ▯▯▯▯▯▯▯▯    ○ ↓4.5");
        assert!(line.contains("out1     ▮▮▮▮▮▮▯▯  -12"), "{line}");
        assert!(kick < bass && bass < row(&text, "main ▮▮▮▮▮▮▮▯   -9").0);
    }

    #[test]
    fn setlist_shows_states_by_color() {
        let v = playing();
        let mut terminal = Terminal::new(TestBackend::new(110, 30)).unwrap();
        let mut ui = Ui { blink: true, ..Ui::default() };
        ui.follow(&v);
        terminal.draw(|f| draw(f, &v, &mut ui)).unwrap();
        let text = text(&terminal);
        let cell = |needle: &str| {
            let (y, line) = row(&text, needle);
            let x = line[..line.find(needle).unwrap()].chars().count() + 1;
            terminal.backend().buffer()[(x as u16, y as u16)].clone()
        };
        assert_eq!(cell("│ Legume ").bg, PLAY, "le morceau qui joue sur fond vert");
        assert_eq!(cell("│ Bardino").fg, CUE, "le suivant en ambre");
        assert_eq!(cell("│ Intro").bg, SELECTED, "le curseur");
    }

    /// Enchaînement : un instant, la vue peut montrer le nouveau morceau avec
    /// la partie (et le saut) de l'ancien. L'écran ne doit pas tomber.
    #[test]
    fn screen_survives_a_section_of_the_previous_song() {
        let song = SongView { name: "Legume_intro".into(), parts: vec![part("A"), part("B")], ..SongView::default() };
        let v = View { song: Some(song), section: Some(8), jump: Some(7), playing: true, ..View::default() };
        screen(80, 24, &v);
        screen(30, 8, &v);
    }
}
