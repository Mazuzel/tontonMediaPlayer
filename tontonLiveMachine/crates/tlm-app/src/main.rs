//! `tlm` : ligne de commande de tontonLiveMachine.

mod browse;
mod conductor;
mod live;
mod pad;
mod play;
mod stage;
mod theme;
mod tonton_osc;

use std::path::{Path, PathBuf};

use anyhow::{Context, Result, bail};
use clap::{Parser, Subcommand};
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering};
use std::time::{Duration, Instant};

use tlm_core::Output;
use tlm_host_jack::{Host, Running, Target};
use tlm_project::profile::{self, Hardware};

use crate::stage::{Stage, StageArgs};

pub(crate) const SAMPLE_RATE: u32 = 48_000;

#[derive(Parser)]
#[command(name = "tlm", about = "tontonLiveMachine")]
struct Cli {
    #[command(subcommand)]
    command: Command,
    /// Laisser le processeur dormir entre deux blocs audio (veilles C
    /// profondes) : par défaut, les commandes qui jouent les interdisent
    /// (/dev/cpu_dma_latency), sinon xruns au réveil.
    #[arg(long, global = true)]
    cpu_idle: bool,
}

#[derive(Subcommand)]
enum Command {
    /// Joue un morceau (fichier de code Strudel) via JACK ; chaque
    /// enregistrement du fichier est réévalué et s'entend aussitôt. Avec
    /// `song(...)`, Entrée libère une partie en boucle. `--record` l'enregistre
    /// joué en vrai ; `--render` le rend hors ligne, sans carte son.
    Play {
        /// Fichier de code Strudel.
        code: PathBuf,
        /// Dossier des samples et des profils.
        #[arg(long, default_value_os_t = default_data())]
        data: PathBuf,
        /// Partie de départ d'un morceau : numéro (à partir de 1) ou nom.
        #[arg(long)]
        from: Option<String>,
        /// Envoie Start, la clock et Stop aux machines du profil matériel qui ont
        /// `clock = true`.
        #[arg(long)]
        clock: bool,
        #[arg(long, default_value_t = -6.0, allow_negative_numbers = true)]
        gain: f32,
        /// Ne pas relier la sortie audio aux haut-parleurs.
        #[arg(long)]
        no_audio: bool,
        /// Arrêt automatique au bout de N secondes.
        #[arg(long)]
        seconds: Option<f64>,
        /// Taille de bloc demandée à PipeWire (latence : 128 ≈ 2,7 ms à 48 kHz).
        #[arg(long, default_value_t = 128)]
        quantum: u32,
        /// Enregistre dans ce WAV le mix des bus, machines comprises (par les
        /// entrées audio), du départ à la fin du morceau ; les boucles sont
        /// jouées une fois.
        #[arg(long)]
        record: Option<PathBuf>,
        /// Avec --record : secondes enregistrées après la fin (queues de réverb).
        #[arg(long, default_value_t = 2.0)]
        tail: f64,
        /// Rend dans ce WAV, hors ligne et sans carte son (déterministe, au bit
        /// près) : le morceau entier s'il y a un `song(...)`, boucles jouées une
        /// fois, sinon `--cycles` cycles. Sans les machines ni les entrées.
        #[arg(long, conflicts_with_all = ["record", "tail", "from", "clock", "no_audio", "seconds", "machines_only", "venue"])]
        render: Option<PathBuf>,
        /// Avec --render, sans `song(...)` : nombre de cycles rendus (défaut 8).
        #[arg(long, requires = "render")]
        cycles: Option<u32>,
        /// Seules les machines jouent : tlm n'envoie que le MIDI et les program
        /// changes, sans aucun son (synthés, samples, stems). Avec --record et un
        /// profil qui n'a qu'une machine, pour enregistrer ses pistes.
        #[arg(long)]
        machines_only: bool,
        #[command(flatten)]
        stage: StageArgs,
    },
    /// Mène le set dans le terminal : setlist (`setlist.toml` du dossier de
    /// données, morceaux dans `songs/<nom>/<nom>.js`), parties, play/stop,
    /// sauts, boucles.
    Live {
        #[arg(long, default_value_os_t = default_data())]
        data: PathBuf,
        /// Envoie Start, la clock et Stop aux machines du profil matériel qui ont
        /// `clock = true`.
        #[arg(long)]
        clock: bool,
        #[arg(long, default_value_t = -6.0, allow_negative_numbers = true)]
        gain: f32,
        /// Ne pas relier la sortie audio aux haut-parleurs.
        #[arg(long)]
        no_audio: bool,
        /// Joue tout le set sans intervention (mode auto, boucles jouées une
        /// fois), l'enregistre d'un trait dans ce WAV (le mix des bus, machines
        /// comprises) et quitte. Les débuts de parties vont dans un `.tsv` à côté :
        /// heure Unix, secondes dans le WAV, morceau, partie
        #[arg(long, conflicts_with = "no_audio")]
        record: Option<PathBuf>,
        /// Taille de bloc demandée à PipeWire (latence : 128 ≈ 2,7 ms à 48 kHz).
        #[arg(long, default_value_t = 128)]
        quantum: u32,
        #[command(flatten)]
        stage: StageArgs,
    },
    /// Parcourt un dossier de samples (data/samples par défaut) et ses
    /// sous-dossiers : filtre en tapant, Espace ou clic pour écouter.
    Samples {
        /// Dossier à parcourir.
        dir: Option<PathBuf>,
        #[arg(long, default_value_os_t = default_data())]
        data: PathBuf,
        /// Gain de sortie en dB, comme `tlm live`.
        #[arg(long, default_value_t = -6.0, allow_negative_numbers = true)]
        gain: f32,
        /// Ne pas relier la sortie audio aux haut-parleurs.
        #[arg(long)]
        no_audio: bool,
        /// Taille de bloc demandée à PipeWire (latence : 128 ≈ 2,7 ms à 48 kHz).
        #[arg(long, default_value_t = 128)]
        quantum: u32,
        #[command(flatten)]
        stage: StageArgs,
    },
    /// Liste les ports audio et MIDI visibles dans JACK et vérifie ceux du
    /// profil matériel.
    Ports {
        #[arg(long, default_value_os_t = default_data())]
        data: PathBuf,
        #[command(flatten)]
        stage: StageArgs,
    },
}

/// Les ports JACK ne sont reliés qu'après l'activation : rien n'est envoyé
/// avant ce délai, sinon c'est perdu.
pub(crate) const CONNECTION_DELAY: f64 = 0.1;

fn main() -> Result<()> {
    let Cli { command, cpu_idle } = Cli::parse();
    match command {
        Command::Play { render: Some(output), code, data, gain, cycles, stage, .. } => {
            play::render(&code, &data, &output, cycles.unwrap_or(8), gain, stage.hardware.as_deref())
        }
        Command::Play { code, data, from, clock, gain, no_audio, seconds, quantum, record, tail, machines_only, stage, .. } => {
            let _awake = realtime(quantum, cpu_idle);
            let record = record.map(|output| play::Record { output, tail });
            let options = play::Play { from: from.as_deref(), clock, machines_only, record: record.as_ref() };
            play::live(&code, &data, &options, &LiveOptions { gain, no_audio, seconds, stage })
        }
        Command::Live { data, clock, gain, no_audio, record, quantum, stage } => {
            let _awake = realtime(quantum, cpu_idle);
            live::run(&data, clock, record.as_deref(), &LiveOptions { gain, no_audio, seconds: None, stage })
        }
        Command::Samples { dir, data, gain, no_audio, quantum, stage } => {
            let _awake = realtime(quantum, cpu_idle);
            browse::run(dir.as_deref(), &data, &browse::Options { gain, no_audio, stage })
        }
        Command::Ports { data, stage } => ports(&data, &stage),
    }
}

/// Prépare une commande qui joue : taille de bloc demandée à PipeWire, et
/// processeur tenu éveillé tant que le résultat vit (voir `keep_cpu_awake`).
fn realtime(quantum: u32, cpu_idle: bool) -> Option<std::fs::File> {
    // Lu par pipewire-jack à la connexion. Aucun autre thread ne tourne encore.
    unsafe { std::env::set_var("PIPEWIRE_QUANTUM", format!("{quantum}/48000")) };
    if cpu_idle { None } else { keep_cpu_awake() }
}

/// Interdit les veilles profondes du processeur (C-states) tant que le
/// fichier rendu reste ouvert : le noyau garde la latence demandée (0 µs)
/// jusqu'à sa fermeture, puis revient seul au réglage normal. Le réveil d'une
/// veille profonde coûte jusqu'à ~0,9 ms sur un portable, un tiers d'un bloc
/// de 128 : mesuré avec Patch Grid, 38 xruns par minute → 14 (→ 0 avec le
/// gouverneur `performance`). Accessible au groupe `audio` sur la plupart des
/// distributions ; sinon, un avertissement et on joue quand même.
fn keep_cpu_awake() -> Option<std::fs::File> {
    use std::io::Write;
    let path = "/dev/cpu_dma_latency";
    let opened = std::fs::OpenOptions::new().write(true).open(path);
    match opened.and_then(|mut file| file.write_all(&0i32.to_ne_bytes()).map(|()| file)) {
        Ok(file) => Some(file),
        Err(error) => {
            eprintln!("avertissement : veilles du processeur non bloquées ({path} : {error}) ; risque de xruns");
            None
        }
    }
}

pub(crate) use profile::db_to_gain;

fn ports(data: &Path, args: &StageArgs) -> Result<()> {
    let host = Host::open("tlm-ports")?;
    println!("JACK : {} Hz, blocs de {} trames", host.sample_rate(), host.buffer_size());
    for (title, ports) in [
        ("Sources audio (pour les entrées)", host.audio_ports(true)),
        ("Destinations audio (pour les sorties)", host.audio_ports(false)),
        ("Destinations MIDI", host.midi_destinations()),
    ] {
        println!("{title} :");
        for port in ports {
            println!("  {port}");
        }
    }
    let stage = Stage::load(data, args)?;
    println!("Profils : {}", stage.title());
    let connections = stage.connections(false);
    let mut ok = true;
    for (ports, input) in [(&connections.inputs, true), (&connections.outputs, false)] {
        for port in ports {
            let wanted = match &port.target {
                Target::Regex(re) => format!("{re:?}"),
                Target::Physical(n) => format!("physique {n}"),
                Target::Default => "sortie par défaut".into(),
            };
            let arrow = if input { "←" } else { "→" };
            match host.resolve(&port.target, input) {
                Ok(peers) if !peers.is_empty() => println!("  ✓ {} {arrow} {}", port.name, peers.join(" + ")),
                Ok(_) => {
                    ok = false;
                    println!("  ✗ {} {arrow} {wanted} : aucun port", port.name);
                }
                Err(e) => {
                    ok = false;
                    println!("  ✗ {} : {e:#}", port.name);
                }
            }
        }
    }
    let midi = host.midi_destinations();
    for m in &stage.hardware.machines {
        let wanted = m.port.to_lowercase();
        match midi.iter().find(|p| p.to_lowercase().contains(&wanted)) {
            Some(p) => println!("  ✓ {} → {p}", m.name),
            None => {
                ok = false;
                println!("  ✗ {} → {:?} : aucun port MIDI", m.name, m.port);
            }
        }
    }
    for w in &stage.routing.warnings {
        println!("  ⚠ {w}");
    }
    if !ok {
        println!("Il manque des ports : tlm jouera sans eux.");
    }
    Ok(())
}

pub(crate) fn seconds_to_samples(seconds: f64, rate: u32) -> u64 {
    (seconds * rate as f64).round() as u64
}

/// Réglages communs aux commandes qui jouent.
pub(crate) struct LiveOptions {
    pub gain: f32,
    pub no_audio: bool,
    pub seconds: Option<f64>,
    pub stage: StageArgs,
}

/// Affiche les liaisons audio et MIDI après le démarrage.
pub(crate) fn print_links(stage: &Stage, running: &Running, clock: bool) {
    println!("Profils : {}", stage.title());
    for (missing, line) in stage.report(running) {
        println!("  {} {line}", if missing { "⚠" } else { "✓" });
    }
    for (m, port) in stage.hardware.machines.iter().zip(&running.midi_ports) {
        match port {
            Some(port) => println!("  ✓ {} → {port}{}", m.name, if clock && m.clock { " (clock)" } else { "" }),
            None => println!("  ⚠ {} : pas branché", m.name),
        }
    }
}

/// Une sortie du moteur par machine du profil matériel, dans le même ordre.
pub(crate) fn outputs_of(hardware: &Hardware, rate: u32) -> Vec<Output> {
    let ms = |ms: f64| seconds_to_samples(ms / 1000.0, rate);
    hardware
        .machines
        .iter()
        .map(|m| Output {
            clock: m.clock,
            clock_advance: ms(m.clock_advance_ms),
            program_lead: ms(m.program_lead_ms),
            release_retrig: m.release_retrig,
        })
        .collect()
}

/// Partie de départ : numéro (à partir de 1) ou nom, insensible à la casse.
pub(crate) fn part_index(from: Option<&str>, names: &[&str]) -> Result<usize> {
    let Some(f) = from else { return Ok(0) };
    match f.parse::<usize>() {
        Ok(n) if (1..=names.len()).contains(&n) => Ok(n - 1),
        Ok(n) => bail!("partie {n} : la song en a {}", names.len()),
        Err(_) => names.iter().position(|p| p.eq_ignore_ascii_case(f)).with_context(|| format!("aucune partie {f:?}")),
    }
}

/// Affiche la partie en cours ; Entrée libère la partie en boucle.
pub(crate) struct PartsDisplay {
    names: Vec<String>,
    looped: Vec<bool>,
    shown: Option<usize>,
    enter: std::sync::mpsc::Receiver<()>,
}

impl PartsDisplay {
    pub(crate) fn new(names: Vec<String>, looped: Vec<bool>) -> Self {
        let (tx, enter) = std::sync::mpsc::channel();
        std::thread::spawn(move || {
            let mut line = String::new();
            while std::io::stdin().read_line(&mut line).is_ok_and(|n| n > 0) {
                line.clear();
                if tx.send(()).is_err() {
                    break;
                }
            }
        });
        Self { names, looped, shown: None, enter }
    }

    /// À appeler régulièrement pendant le jeu.
    pub(crate) fn update(&mut self, running: &Running) {
        if self.enter.try_recv().is_ok() {
            running.release();
        }
        let section = running.section();
        if section != self.shown {
            self.shown = section;
            if let Some(i) = section {
                let hint = if self.looped[i] { "   (boucle : Entrée pour continuer)" } else { "" };
                eprintln!("\r▶ {}/{} {}{hint}{:30}", i + 1, self.names.len(), self.names[i], "");
            }
        }
    }
}

/// Attend la fin (song terminée, Ctrl-C ou `seconds`) en affichant l'état
/// chaque seconde ; `each` est appelé toutes les 20 ms.
pub(crate) fn supervise(running: &Running, rate: u32, seconds: Option<f64>, mut each: impl FnMut(&Running)) {
    let interrupted = Arc::new(AtomicBool::new(false));
    let flag = interrupted.clone();
    if let Err(e) = ctrlc::set_handler(move || flag.store(true, Ordering::Release)) {
        eprintln!("Ctrl-C non intercepté : {e}");
    }
    let began = Instant::now();
    let mut last_report = Instant::now();
    while !interrupted.load(Ordering::Acquire) && running.is_sounding() && seconds.is_none_or(|s| began.elapsed().as_secs_f64() < s) {
        std::thread::sleep(Duration::from_millis(20));
        each(running);
        if last_report.elapsed() >= Duration::from_secs(1) {
            last_report = Instant::now();
            let t = running.now() as f64 / rate as f64;
            eprint!("\r{t:7.1} s   charge DSP {:4.1} %   xruns {}   ", running.cpu_load(), running.xruns());
        }
    }
    running.stop();
    eprintln!("\nArrêt. xruns : {}", running.xruns());
}

/// Dossier de données par défaut (samples, morceaux, profils) : celui du
/// bundle de scène, `$TONTON_BUNDLE/data` (comme Patch Grid,
/// `doc/live-setup.md`), sinon `data`.
fn default_data() -> PathBuf {
    std::env::var_os("TONTON_BUNDLE").map_or_else(|| PathBuf::from("data"), |bundle| PathBuf::from(bundle).join("data"))
}

/// Le code d'un morceau : `songs/<nom>/<nom>.js`, à côté de ses stems
/// (`audio/`) et des programmes de la scéno.
pub(crate) fn song_file(data: &Path, name: &str) -> PathBuf {
    data.join("songs").join(name).join(format!("{name}.js"))
}

/// Les morceaux de `setlist.toml`, dans l'ordre.
pub(crate) fn read_setlist(data: &Path) -> Result<Vec<String>> {
    #[derive(serde::Deserialize)]
    struct Setlist {
        songs: Vec<String>,
    }
    let path = data.join("setlist.toml");
    let text = std::fs::read_to_string(&path).with_context(|| format!("lecture de {}", path.display()))?;
    let list: Setlist = toml::from_str(&text).with_context(|| path.display().to_string())?;
    Ok(list.songs)
}

/// Écrit le WAV en appelant `process` bloc par bloc jusqu'à `frames` trames
/// ou tant que `process` rend vrai. Rend (trames, crête).
pub(crate) fn write_wav(output: &Path, block: usize, frames: Option<usize>, mut process: impl FnMut(&mut [f32]) -> bool) -> Result<(usize, f32)> {
    let spec = hound::WavSpec { channels: 2, sample_rate: SAMPLE_RATE, bits_per_sample: 24, sample_format: hound::SampleFormat::Int };
    let mut wav = hound::WavWriter::create(output, spec)?;
    let mut buf = vec![0.0f32; 2 * block.max(1)];
    let mut peak = 0.0f32;
    let mut done = 0;
    while frames.is_none_or(|f| done < f) {
        let n = frames.map_or(block.max(1), |f| (f - done).min(block.max(1)));
        let out = &mut buf[..2 * n];
        let more = process(out);
        for &v in out.iter() {
            peak = peak.max(v.abs());
            wav.write_sample((v.clamp(-1.0, 1.0) * 8_388_607.0) as i32)?;
        }
        done += n;
        if !more {
            break;
        }
    }
    wav.finalize()?;
    Ok((done, peak))
}

pub(crate) fn peak_db(peak: f32) -> String {
    format!("crête {:.1} dBFS{}", 20.0 * peak.max(1e-9).log10(), if peak > 1.0 { " (écrêté)" } else { "" })
}
