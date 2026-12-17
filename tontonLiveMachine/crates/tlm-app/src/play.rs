//! `tlm play` : jeu en direct d'un fichier de code Strudel (avec ou sans
//! `song(...)`, enregistrement possible) et rendu WAV hors ligne (`--render`).

use std::collections::VecDeque;
use std::path::Path;
use std::time::{Instant, SystemTime};

use anyhow::{Context, Result};
use tlm_core::{Engine, Input, SampleBank};
use tlm_project::profile::Hardware;

use crate::conductor::{Conductor, MidiMachine};
use crate::stage::Stage;
use crate::tonton_osc::{Followers, Transport};
use crate::{
    CONNECTION_DELAY, LiveOptions, PartsDisplay, SAMPLE_RATE, db_to_gain, outputs_of, part_index, peak_db, print_links,
    seconds_to_samples, supervise, write_wav,
};

/// Place réservée dans la banque pour les samples chargés en cours de jeu.
pub(crate) const MAX_SAMPLES: usize = 4096;
/// Avance des requêtes sur le moteur en direct : couvre un tour de contrôle
/// et un bloc JACK. C'est aussi, à une fenêtre de requête près, le délai
/// avant qu'une modification du code s'entende.
pub(crate) const HORIZON: f64 = 0.15;

/// Banque vide, avec la place pour tous les samples à venir.
pub(crate) fn empty_bank() -> SampleBank {
    let mut bank = SampleBank::default();
    bank.reserve(MAX_SAMPLES);
    bank
}

pub(crate) fn read_code(path: &Path) -> Result<String> {
    std::fs::read_to_string(path).with_context(|| format!("lecture de {}", path.display()))
}

/// Affiche les avertissements en attente du conducteur.
fn print_warnings(conductor: &mut Conductor) {
    for w in conductor.take_warnings() {
        eprintln!("\r  ⚠ {w}");
    }
}

fn file_name(path: &Path) -> String {
    path.file_stem().map_or_else(|| "strudel".into(), |s| s.to_string_lossy().into_owned())
}

pub(crate) fn machines(hardware: &Hardware, rate: u32) -> Vec<MidiMachine> {
    let ms = |ms: f64| seconds_to_samples(ms / 1000.0, rate);
    hardware.machines.iter().map(|m| MidiMachine { name: m.name.clone(), advance: ms(m.clock_advance_ms) }).collect()
}

/// Rend dans un WAV : le morceau entier (boucles jouées une fois) s'il y a
/// un `song(...)`, sinon `cycles` cycles du pattern.
pub fn render(code_path: &Path, data: &Path, output: &Path, cycles: u32, gain_db: f32, hardware: Option<&str>) -> Result<()> {
    let code = read_code(code_path)?;
    let hardware = Hardware::load(data, hardware)?;
    let t = Instant::now();
    let mut conductor = Conductor::new(&code, data, SAMPLE_RATE, machines(&hardware, SAMPLE_RATE))?;
    let (song, warnings) = conductor.engine_song(&file_name(code_path), &hardware)?;
    println!("Strudel prêt en {:.0} ms", t.elapsed().as_secs_f64() * 1e3);
    for w in warnings {
        println!("  ⚠ {w}");
    }
    print_warnings(&mut conductor);
    let names: Vec<String> = song.sections.iter().map(|s| s.name.clone()).collect();
    let is_song = conductor.song_def().is_some();

    let mut engine = Engine::new(SAMPLE_RATE, empty_bank());
    engine.master_gain = db_to_gain(gain_db);
    engine.set_outputs(&outputs_of(&hardware, SAMPLE_RATE));
    engine.set_min_lookahead(128);
    engine.play(song);
    conductor.start(0, 0);
    let frames = (!is_song).then(|| {
        let tempo = tlm_core::Timeline::new(SAMPLE_RATE, conductor.tempo());
        tempo.sample_of_pulse(cycles as u64 * 4 * tlm_core::clock::PPQN) as usize
    });
    let mut error = None;
    let mut section = None;
    let (written, peak) = write_wav(output, 128, frames, |out| {
        if is_song && engine.current_section() != section {
            section = engine.current_section();
            if let Some(i) = section {
                println!("{:8.3} s  ▶ {}", engine.now() as f64 / SAMPLE_RATE as f64, names[i]);
            }
        }
        // Une boucle est jouée une fois.
        if engine.is_looping() {
            engine.release();
        }
        let position = engine.position();
        match conductor.pump(engine.now() + (out.len() / 2) as u64, |n| (n == position.instance).then_some(position)) {
            Ok(inputs) => inputs.into_iter().for_each(|i| {
                engine.input(i);
            }),
            Err(e) => error = Some(e),
        }
        print_warnings(&mut conductor);
        engine.process(out);
        error.is_none() && (frames.is_some() || engine.is_sounding())
    })?;
    if let Some(e) = error {
        return Err(e);
    }
    let seconds = written as f64 / SAMPLE_RATE as f64;
    println!(
        "{} haps, requêtes {:.1} ms ({:.1} % du temps joué)",
        conductor.haps,
        conductor.query_time.as_secs_f64() * 1e3,
        conductor.query_time.as_secs_f64() / seconds * 100.0
    );
    println!("{} : {seconds:.2} s, {}", output.display(), peak_db(peak));
    Ok(())
}

/// Enregistrement d'un jeu en direct (`tlm play --record`).
pub struct Record {
    pub output: std::path::PathBuf,
    /// Secondes encore enregistrées après la fin du morceau (queues de
    /// réverb du Cycles, qui arrivent par les entrées audio).
    pub tail: f64,
}

/// Écrit dans un WAV le mix des bus que recopie le callback JACK
/// ([`tlm_host_jack::Connections::record`]), à partir du début du morceau.
pub(crate) struct Recorder {
    wav: hound::WavWriter<std::io::BufWriter<std::fs::File>>,
    queue: rtrb::Consumer<f32>,
    /// Échantillons (G et D comptés à part) encore à sauter : l'attente avant
    /// le départ.
    skip: u64,
    samples: u64,
    peak: f32,
}

impl Recorder {
    pub(crate) fn new(path: &Path, rate: u32, queue: rtrb::Consumer<f32>, start: u64) -> Result<Self> {
        let spec = hound::WavSpec { channels: 2, sample_rate: rate, bits_per_sample: 24, sample_format: hound::SampleFormat::Int };
        let wav = hound::WavWriter::create(path, spec).with_context(|| format!("création de {}", path.display()))?;
        Ok(Self { wav, queue, skip: 2 * start, samples: 0, peak: 0.0 })
    }

    /// Vide la file dans le fichier.
    pub(crate) fn drain(&mut self) -> Result<()> {
        while let Ok(v) = self.queue.pop() {
            if self.skip > 0 {
                self.skip -= 1;
                continue;
            }
            self.peak = self.peak.max(v.abs());
            self.wav.write_sample((v.clamp(-1.0, 1.0) * 8_388_607.0) as i32)?;
            self.samples += 1;
        }
        Ok(())
    }

    /// Rend (trames, crête).
    pub(crate) fn finish(mut self) -> Result<(u64, f32)> {
        self.drain()?;
        self.wav.finalize()?;
        Ok((self.samples / 2, self.peak))
    }
}

/// Heure Unix (s) de l'échantillon `at`, quand le moteur en est à `now`.
pub(crate) fn unix_time(now: u64, at: u64, rate: u32) -> f64 {
    let unix = SystemTime::now().duration_since(SystemTime::UNIX_EPOCH).map_or(0.0, |d| d.as_secs_f64());
    unix + (at as f64 - now as f64) / rate as f64
}

/// Options de jeu de `tlm play`.
pub struct Play<'a> {
    /// Partie de départ : numéro (à partir de 1) ou nom.
    pub from: Option<&'a str>,
    pub clock: bool,
    /// Voir [`Conductor::set_machines_only`].
    pub machines_only: bool,
    pub record: Option<&'a Record>,
}

/// Joue un fichier Strudel via JACK et le réévalue à chaque enregistrement.
/// Avec `record`, enregistre le mix des bus (machines comprises, par les
/// entrées audio) et joue les boucles une fois.
pub fn live(code_path: &Path, data: &Path, play: &Play, live: &LiveOptions) -> Result<()> {
    let Play { from, clock, machines_only, record } = *play;
    if record.is_some() && live.no_audio {
        anyhow::bail!("--record enregistre les machines par les entrées audio : sans --no-audio");
    }
    let stage = Stage::load(data, &live.stage)?;
    let hardware = &stage.hardware;
    let host = stage.open_host()?;
    let rate = host.sample_rate();
    let mut code = read_code(code_path)?;
    eprint!("Chargement de {}…", code_path.display());
    let mut conductor = Conductor::new(&code, data, rate, machines(hardware, rate))?;
    conductor.set_machines_only(machines_only);
    conductor.set_buses(stage.routing.buses.clone());
    let (song, warnings) = conductor.engine_song(&file_name(code_path), hardware)?;
    eprintln!(" ok");
    for w in warnings {
        println!("  ⚠ {w}");
    }
    print_warnings(&mut conductor);
    let names: Vec<String> = song.sections.iter().map(|s| s.name.clone()).collect();
    let looped: Vec<bool> = song.sections.iter().map(|s| s.looped).collect();
    let from = part_index(from, &names.iter().map(String::as_str).collect::<Vec<_>>())?;

    let mut engine = Engine::new(rate, empty_bank());
    engine.master_gain = db_to_gain(live.gain);
    stage.configure(&mut engine);
    let mut outputs = outputs_of(hardware, rate);
    for o in &mut outputs {
        o.clock &= clock;
    }
    engine.set_outputs(&outputs);
    let horizon = seconds_to_samples(HORIZON, rate);
    let mut followers = Followers::open(hardware, rate)?;
    // Les suiveurs voient la partie suivante `lead` en avance : elle doit
    // être décidée avant.
    engine.set_min_lookahead(horizon.max(followers.lead()));
    let lead = hardware
        .machines
        .iter()
        .map(|m| m.program_lead_ms / 1000.0)
        .fold(followers.lead() as f64 / rate as f64, f64::max);
    engine.load(song);

    let connections = tlm_host_jack::Connections { record: record.is_some(), ..stage.connections(live.no_audio) };
    let running = host.run(engine, &connections)?;
    print_links(&stage, &running, clock);
    if machines_only {
        let names: Vec<&str> = hardware.machines.iter().map(|m| m.name.as_str()).collect();
        match names.as_slice() {
            [] => println!("  ⚠ --machines-only : aucune machine dans le profil matériel, rien ne jouera"),
            _ => println!("Machines seules ({}) : aucun son de tlm, ni stems", names.join(", ")),
        }
    }
    // Départ une fois les ports reliés, comme dans `tlm live` : le program
    // change de la première partie part `lead` avant, et se perdait quand le
    // départ était fixé avant l'activation (port MIDI pas encore relié).
    let start = running.now() + seconds_to_samples(CONNECTION_DELAY + lead + HORIZON, rate);
    conductor.start(start, from);
    let mut backlog: VecDeque<Input> = VecDeque::new();
    backlog.push_back(Input::Start { at: start, from, run: 1 });
    backlog.extend(conductor.pump(start + horizon, |_| None)?);
    while let Some(input) = backlog.pop_front() {
        if let Err(input) = running.send(input) {
            backlog.push_front(input);
            break;
        }
    }
    // Le callback a pris le départ : la song « sonne », `supervise` peut
    // attendre sa fin.
    let waiting = Instant::now();
    while running.position().run != 1 && waiting.elapsed().as_secs() < 2 {
        std::thread::sleep(std::time::Duration::from_millis(5));
    }
    let mut recorder = match (record, running.take_recording()) {
        (Some(r), Some(queue)) => {
            println!("Enregistrement du mix des bus → {}", r.output.display());
            // Pour les débuts de parties de tools/render_setlist.py.
            println!("Départ du morceau : {:.3} (heure Unix)", unix_time(running.now(), start, rate));
            Some(Recorder::new(&r.output, rate, queue, start)?)
        }
        _ => None,
    };
    let mut record_error = None;
    let mut cues = conductor.cues(hardware);
    let transport = Some(Transport { run: 1, start, from });
    followers.describe().iter().for_each(|l| println!("{l}"));
    println!(
        "{} à {} BPM, {} Hz, blocs de {} trames. Chaque enregistrement du fichier est rejoué ; {}Ctrl-C pour arrêter.",
        code_path.display(),
        conductor.tempo().bpm(),
        rate,
        running.buffer_size(),
        if conductor.song_def().is_some() { "Entrée : sortir d'une boucle, " } else { "" }
    );

    let modified = |p: &Path| std::fs::metadata(p).and_then(|m| m.modified()).ok();
    let mut stamp: Option<SystemTime> = modified(code_path);
    let mut parts = PartsDisplay::new(names, looped);
    // Stems remixés en tâche de fond après un enregistrement (le dernier
    // demandé seulement).
    let (remixed_tx, remixed) = std::sync::mpsc::channel::<(u64, anyhow::Result<(Vec<tlm_core::Backing>, Vec<String>)>)>();
    let mut remix = 0u64;
    supervise(&running, rate, live.seconds, |running| {
        if conductor.song_def().is_some() {
            parts.update(running);
        }
        if let Some(r) = &mut recorder {
            // Une boucle est jouée une fois, comme en rendu.
            if running.is_looping() {
                running.release();
            }
            if record_error.is_none() {
                record_error = r.drain().err();
            }
        }
        let now = modified(code_path);
        if now != stamp {
            stamp = now;
            match read_code(code_path) {
                Ok(new) if new != code => {
                    code = new;
                    match conductor.evaluate(&code) {
                        Ok(warnings) => {
                            eprintln!("\r✓ réévalué{:40}", "");
                            cues = conductor.cues(hardware);
                            for w in warnings {
                                eprintln!("  ⚠ {w}");
                            }
                            if let Some(ducks) = conductor.take_duck_change() {
                                backlog.push_back(Input::Ducks(ducks));
                            }
                            if let Some(gains) = conductor.take_gain_change() {
                                backlog.push_back(Input::Gains(gains));
                            }
                            if let Some(stems) = conductor.take_stem_change() {
                                remix += 1;
                                let (number, tx) = (remix, remixed_tx.clone());
                                std::thread::spawn(move || {
                                    let _ = tx.send((number, tlm_project::samples::mix_backing(&stems, rate)));
                                });
                            }
                        }
                        Err(e) => eprintln!("\r✗ {e:#}\n  (le code précédent continue)"),
                    }
                }
                Ok(_) => {}
                Err(e) => eprintln!("\r✗ {e:#}"),
            }
        }
        while let Ok((number, result)) = remixed.try_recv() {
            match result {
                Ok((backings, warnings)) if number == remix => {
                    backlog.push_back(Input::Backings(backings));
                    eprintln!("\r✓ stems remixés{:40}", "");
                    for w in warnings {
                        eprintln!("  ⚠ {w}");
                    }
                }
                Ok(_) => {}
                Err(e) => eprintln!("\r✗ stems : {e:#}"),
            }
        }
        let position = running.position();
        match conductor.pump(running.now() + horizon, |n| (n == position.instance).then_some(position)) {
            Ok(inputs) => backlog.extend(inputs),
            Err(e) => eprintln!("\r✗ requête : {e:#}"),
        }
        print_warnings(&mut conductor);
        for line in followers.update(running.now(), rate, transport, &position, &cues, None) {
            eprintln!("\r  {line}");
        }
        while let Some(input) = backlog.pop_front() {
            if let Err(input) = running.send(input) {
                backlog.push_front(input);
                break;
            }
        }
    });
    // Les suiveurs voient l'arrêt.
    followers.update(running.now(), rate, None, &running.position(), &cues, None);
    if let Some(mut r) = recorder {
        let tail = record.map_or(0.0, |r| r.tail);
        let until = Instant::now() + std::time::Duration::from_secs_f64(tail);
        while record_error.is_none() && Instant::now() < until {
            std::thread::sleep(std::time::Duration::from_millis(20));
            record_error = r.drain().err();
        }
        if let Some(e) = record_error {
            return Err(e);
        }
        let (frames, peak) = r.finish()?;
        let output = record.map_or(Path::new(""), |r| r.output.as_path());
        println!("{} : {:.2} s, {}", output.display(), frames as f64 / rate as f64, peak_db(peak));
        let dropped = running.recording_dropped();
        if dropped > 0 {
            println!("  ⚠ {dropped} trames perdues (file d'enregistrement pleine)");
        }
    }
    Ok(())
}
