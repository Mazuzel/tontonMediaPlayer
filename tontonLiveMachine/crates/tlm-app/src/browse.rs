//! `tlm samples` : parcourir un dossier de samples et les écouter d'une
//! touche, pour choisir vite un kick ou une caisse claire.
//!
//! Le son passe par le moteur et le routage du profil, comme en live : un
//! sample s'entend au même niveau et sur le même bus que `s('…')` sans
//! `.gain()`. Chaque sample écouté reste dans la banque du moteur (place
//! pour [`MAX_SAMPLES`]) : le réécouter ne recharge rien.

use std::collections::HashMap;
use std::io::Write as _;
use std::path::{Path, PathBuf};
use std::time::Duration;

use anyhow::{Context, Result, bail};
use ratatui::Frame;
use ratatui::crossterm::event::{self, Event, KeyCode, KeyEvent, KeyEventKind, KeyModifiers, MouseButton, MouseEventKind};
use ratatui::crossterm::execute;
use ratatui::layout::{Constraint, Layout, Rect};
use ratatui::style::{Modifier, Style};
use ratatui::text::{Line, Span};
use ratatui::widgets::Paragraph;
use tlm_core::{Engine, Hit, Input};
use tlm_host_jack::Running;
use tlm_project::samples::SampleNames;

use crate::live::braille;
use crate::stage::{Stage, StageArgs};
use crate::conductor::DEFAULT_GAIN;
use crate::play::{MAX_SAMPLES, empty_bank};
use crate::theme::{BRIGHT, CUE, DIM, FOCUS, FOCUS_INK, KEY, PLAY, SELECTED, STEM, STEM_DIM, dim};
use crate::{CONNECTION_DELAY, db_to_gain};

/// Groupe de coupure : un sample lancé coupe le précédent.
const CUT: u16 = 1;
/// Colonnes de forme d'onde calculées par sample (deux par caractère).
const WAVE: usize = 512;
/// Au-delà, un fichier n'est pas chargé (ce n'est pas un sample court).
const MAX_SECONDS: f64 = 60.0;

/// Fichiers lisibles par [`tlm_project::samples::load_audio`].
fn is_audio(path: &Path) -> bool {
    path.extension().and_then(|e| e.to_str()).is_some_and(|e| e.eq_ignore_ascii_case("wav") || e.eq_ignore_ascii_case("flac"))
}

/// Tous les fichiers audio sous `root`, chemins relatifs à `root`, triés
/// sans tenir compte de la casse. Les dossiers illisibles sont sautés.
fn collect(root: &Path) -> Vec<String> {
    let mut found = Vec::new();
    let mut dirs = vec![root.to_path_buf()];
    while let Some(dir) = dirs.pop() {
        let Ok(entries) = std::fs::read_dir(&dir) else { continue };
        for entry in entries.flatten() {
            let path = entry.path();
            let Ok(kind) = entry.file_type() else { continue };
            if kind.is_dir() || (kind.is_symlink() && path.is_dir()) {
                dirs.push(path);
            } else if is_audio(&path)
                && let Ok(rel) = path.strip_prefix(root)
            {
                found.push(rel.to_string_lossy().into_owned());
            }
        }
    }
    found.sort_by_key(|p| p.to_lowercase());
    found
}

/// Le filtre : des alternatives séparées par des virgules, chacune faite de
/// mots joints par `+` qui doivent tous apparaître dans le chemin, sans
/// tenir compte de la casse. `bd,kick` : l'un ou l'autre ; `909+bd` : les
/// deux. Vide : tout passe.
fn matches(filter: &str, path: &str) -> bool {
    let path = path.to_lowercase();
    let mut any = false;
    for alternative in filter.to_lowercase().split(',') {
        let words: Vec<&str> = alternative.split('+').map(str::trim).filter(|w| !w.is_empty()).collect();
        if words.is_empty() {
            continue;
        }
        any = true;
        if words.iter().all(|w| path.contains(w)) {
            return true;
        }
    }
    !any
}

/// Un sample décodé.
struct Loaded {
    /// Indice dans la banque du moteur, une fois envoyé.
    bank: Option<usize>,
    /// Le sample, tant qu'il n'est pas envoyé au moteur.
    sample: Option<tlm_core::Sample>,
    seconds: f64,
    channels: u8,
    /// Crête de chaque tranche, [`WAVE`] tranches.
    peaks: Vec<f32>,
}

fn load(path: &Path, rate: u32) -> Result<Loaded> {
    let size = std::fs::metadata(path)?.len();
    // Garde-fou grossier avant de décoder : 60 s de stéréo 32 bits à 96 kHz.
    if size > (MAX_SECONDS * 96_000.0 * 8.0) as u64 {
        bail!("fichier de {} Mo : trop long pour un sample", size / 1_000_000);
    }
    let sample = tlm_project::samples::load_audio(path, rate)?;
    let frames = sample.frames();
    let seconds = frames as f64 / rate as f64;
    let mut peaks = vec![0f32; WAVE];
    for i in 0..frames {
        let (l, r) = sample.frame(i);
        let b = i * WAVE / frames.max(1);
        peaks[b] = peaks[b].max(l.abs()).max(r.abs());
    }
    Ok(Loaded { bank: None, channels: sample.channels(), sample: Some(sample), seconds, peaks })
}

struct Browser {
    root: PathBuf,
    /// Base des chemins à copier dans `samples({…}, 'samples/')` : le dossier
    /// `samples` des données quand `root` est dedans, sinon `root`.
    base: PathBuf,
    files: Vec<String>,
    filter: String,
    /// Indices dans `files` des fichiers qui passent le filtre.
    shown: Vec<usize>,
    /// Position dans `shown`.
    cursor: usize,
    /// Première ligne affichée.
    top: usize,
    /// Rangée de l'écran où commence la liste, et sa hauteur (pour la souris).
    list_area: Rect,
    loaded: HashMap<usize, Result<Loaded, String>>,
    /// Échantillons envoyés à la banque du moteur.
    sent: usize,
    /// Fichier en cours de lecture et moment de son départ (horloge moteur).
    playing: Option<(usize, u64)>,
    auto: bool,
    message: String,
    rate: u32,
    names: SampleNames,
    /// Presse-papiers du bureau, ouvert à la première copie (`None` : pas
    /// encore essayé). Gardé ouvert : sous X11, le texte copié est servi par
    /// ce programme tant qu'il tourne.
    clipboard: Option<Result<arboard::Clipboard, String>>,
}

impl Browser {
    fn refilter(&mut self) {
        let current = self.shown.get(self.cursor).copied();
        self.shown = (0..self.files.len()).filter(|&i| matches(&self.filter, &self.files[i])).collect();
        self.cursor = current.and_then(|c| self.shown.iter().position(|&i| i == c)).unwrap_or(0);
    }

    fn selected(&self) -> Option<usize> {
        self.shown.get(self.cursor).copied()
    }

    /// Chemin à mettre dans `samples({…})`.
    fn sample_path(&self, file: usize) -> String {
        let full = self.root.join(&self.files[file]);
        full.strip_prefix(&self.base).map_or_else(|_| full.to_string_lossy().into_owned(), |p| p.to_string_lossy().into_owned())
    }

    /// `nom: 'chemin',`, comme une ligne de `samples({…})`.
    fn sample_line(&mut self, file: usize) -> String {
        let path = self.sample_path(file);
        let name = self.names.name(&path);
        format!("{name}: '{path}',")
    }

    fn ensure_loaded(&mut self, file: usize) {
        if !self.loaded.contains_key(&file) {
            let path = self.root.join(&self.files[file]);
            let loaded = load(&path, self.rate).map_err(|e| format!("{e:#}"));
            self.loaded.insert(file, loaded);
        }
    }

    fn play(&mut self, file: usize, running: Option<&Running>) {
        self.ensure_loaded(file);
        let Some(running) = running else { return };
        let full = self.sent >= MAX_SAMPLES;
        let Some(Ok(loaded)) = self.loaded.get_mut(&file) else {
            if let Some(Err(e)) = self.loaded.get(&file) {
                self.message = format!("illisible : {e}");
            }
            return;
        };
        if loaded.bank.is_none() {
            if full {
                self.message = format!("{MAX_SAMPLES} samples écoutés : relance tlm samples pour vider la banque");
                return;
            }
            let Some(sample) = loaded.sample.take() else { return };
            if let Err(Input::Sample(sample)) = running.send(Input::Sample(sample)) {
                loaded.sample = Some(sample);
                self.message = "moteur occupé, réessaie".into();
                return;
            }
            loaded.bank = Some(self.sent);
            self.sent += 1;
        }
        let Some(bank) = loaded.bank else { return };
        // Au niveau de `s('…')` sans `.gain()` dans un morceau.
        let hit = Hit { gain: DEFAULT_GAIN as f32, cut: CUT, ..Hit::new(0, bank) };
        if running.send(Input::Hit(hit)).is_ok() {
            self.playing = Some((file, running.now()));
            self.message.clear();
        }
    }

    /// Coupe le son : un coup muet du même groupe de coupure.
    fn stop(&mut self, running: Option<&Running>) {
        let Some((file, _)) = self.playing.take() else { return };
        if let (Some(running), Some(Ok(Loaded { bank: Some(bank), .. }))) = (running, self.loaded.get(&file)) {
            let _ = running.send(Input::Hit(Hit { gain: 0.0, cut: CUT, ..Hit::new(0, *bank) }));
        }
    }

    fn move_to(&mut self, cursor: usize, running: Option<&Running>) {
        if self.shown.is_empty() {
            return;
        }
        let cursor = cursor.min(self.shown.len() - 1);
        let changed = cursor != self.cursor;
        self.cursor = cursor;
        if changed && self.auto {
            self.play(self.shown[cursor], running);
        }
    }

    fn copy(&mut self, file: usize) {
        let line = self.sample_line(file);
        // Presse-papiers du bureau (X11, ou Wayland via XWayland), plus OSC 52
        // pour les terminaux qui le gèrent (et à travers ssh).
        let clipboard = self.clipboard.get_or_insert_with(|| arboard::Clipboard::new().map_err(|e| e.to_string()));
        let desktop = match clipboard {
            Ok(c) => c.set_text(line.clone()).map_err(|e| e.to_string()),
            Err(e) => Err(e.clone()),
        };
        let mut out = std::io::stdout();
        let _ = write!(out, "\x1b]52;c;{}\x07", base64(line.as_bytes()));
        let _ = out.flush();
        self.message = match desktop {
            Ok(()) => format!("copié : {line}"),
            Err(e) => format!("copié par le terminal seulement ({e}) : {line}"),
        };
    }

    /// Faux : quitter.
    fn key(&mut self, key: KeyEvent, running: Option<&Running>) -> bool {
        let ctrl = key.modifiers.contains(KeyModifiers::CONTROL);
        let page = self.list_area.height.max(2) as usize - 1;
        match key.code {
            KeyCode::Char('c' | 'q') if ctrl => return false,
            KeyCode::Char('u') if ctrl => {
                self.filter.clear();
                self.refilter();
            }
            KeyCode::Char('y') if ctrl => {
                if let Some(file) = self.selected() {
                    self.copy(file);
                }
            }
            KeyCode::Char(' ') | KeyCode::Enter => {
                if let Some(file) = self.selected() {
                    self.play(file, running);
                }
            }
            KeyCode::Esc => self.stop(running),
            KeyCode::Tab => {
                self.auto = !self.auto;
                self.message = if self.auto { "lecture au déplacement".into() } else { "lecture à Espace seulement".into() };
            }
            KeyCode::Up => self.move_to(self.cursor.saturating_sub(1), running),
            KeyCode::Down => self.move_to(self.cursor + 1, running),
            KeyCode::PageUp => self.move_to(self.cursor.saturating_sub(page), running),
            KeyCode::PageDown => self.move_to(self.cursor + page, running),
            KeyCode::Home => self.move_to(0, running),
            KeyCode::End => self.move_to(usize::MAX, running),
            KeyCode::Backspace => {
                self.filter.pop();
                self.refilter();
            }
            KeyCode::Char(c) if !ctrl => {
                self.filter.push(c);
                self.refilter();
            }
            _ => {}
        }
        true
    }

    fn click(&mut self, column: u16, row: u16, running: Option<&Running>) {
        let area = self.list_area;
        if column < area.x || column >= area.x + area.width || row < area.y || row >= area.y + area.height {
            return;
        }
        let index = self.top + (row - area.y) as usize;
        if index < self.shown.len() {
            self.cursor = index;
            self.play(self.shown[index], running);
        }
    }
}

fn base64(bytes: &[u8]) -> String {
    const ABC: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let mut out = String::with_capacity(bytes.len().div_ceil(3) * 4);
    for chunk in bytes.chunks(3) {
        let n = chunk.iter().enumerate().fold(0u32, |n, (i, &b)| n | (b as u32) << (16 - 8 * i));
        for i in 0..4 {
            out.push(if i <= chunk.len() { ABC[(n >> (18 - 6 * i) & 63) as usize] as char } else { '=' });
        }
    }
    out
}

/// Forme d'onde sur `width` caractères (crêtes, échelle linéaire).
fn wave_line(peaks: &[f32], width: usize) -> String {
    let columns = 2 * width;
    let at = |c: usize| {
        let (b0, b1) = (c * peaks.len() / columns, ((c + 1) * peaks.len() / columns).max(c * peaks.len() / columns + 1));
        peaks[b0.min(peaks.len() - 1)..b1.min(peaks.len())].iter().fold(0f32, |m, x| m.max(*x)).min(1.0)
    };
    (0..width).map(|i| braille(at(2 * i), at(2 * i + 1))).collect()
}

fn draw(f: &mut Frame, b: &mut Browser, now: u64) {
    let [top, search, list, info, wave, help] = Layout::vertical([
        Constraint::Length(1),
        Constraint::Length(1),
        Constraint::Min(1),
        Constraint::Length(2),
        Constraint::Length(1),
        Constraint::Length(1),
    ])
    .areas(f.area());

    let title = Line::from(vec![
        Span::styled(" Samples ", Style::new().fg(FOCUS_INK).bg(FOCUS).add_modifier(Modifier::BOLD)),
        Span::raw(format!(" {}  ", b.root.display())),
        Span::styled(format!("{} / {} fichiers", b.shown.len(), b.files.len()), dim()),
        Span::styled(if b.auto { "  · lecture au déplacement" } else { "" }, Style::new().fg(CUE)),
    ]);
    f.render_widget(Paragraph::new(title), top);

    let search_line = Line::from(vec![
        Span::styled(" Filtre : ", dim()),
        Span::styled(b.filter.clone(), Style::new().fg(BRIGHT).add_modifier(Modifier::BOLD)),
        Span::styled("▏", Style::new().fg(KEY)),
        Span::styled(if b.filter.is_empty() { "  tape pour filtrer : « sd », « bd,kick », « 909+bd »" } else { "" }, dim()),
    ]);
    f.render_widget(Paragraph::new(search_line), search);

    // Liste, défilée pour garder le curseur visible.
    b.list_area = list;
    let height = list.height as usize;
    if b.cursor < b.top {
        b.top = b.cursor;
    } else if height > 0 && b.cursor >= b.top + height {
        b.top = b.cursor + 1 - height;
    }
    b.top = b.top.min(b.shown.len().saturating_sub(height));
    let playing = b.playing.and_then(|(file, start)| {
        let Some(Ok(l)) = b.loaded.get(&file) else { return None };
        let elapsed = now.saturating_sub(start) as f64 / b.rate as f64;
        (elapsed < l.seconds).then_some((file, elapsed / l.seconds))
    });
    let lines: Vec<Line> = b.shown[b.top..(b.top + height).min(b.shown.len())]
        .iter()
        .enumerate()
        .map(|(row, &file)| {
            let path = &b.files[file];
            let (dir, name) = path.rfind('/').map_or(("", path.as_str()), |i| path.split_at(i + 1));
            let selected = b.top + row == b.cursor;
            let mark = match playing {
                Some((p, _)) if p == file => Span::styled(" ▶ ", Style::new().fg(PLAY).add_modifier(Modifier::BOLD)),
                _ => Span::raw("   "),
            };
            let base = if selected { Style::new().bg(SELECTED) } else { Style::new() };
            let mut line = Line::from(vec![
                mark,
                Span::styled(dir.to_string(), base.fg(DIM)),
                Span::styled(name.to_string(), if selected { base.fg(BRIGHT).add_modifier(Modifier::BOLD) } else { base }),
            ]);
            if selected {
                line = line.style(base);
            }
            line
        })
        .collect();
    if lines.is_empty() {
        f.render_widget(Paragraph::new(Line::styled("   aucun fichier ne correspond", dim())), list);
    } else {
        f.render_widget(Paragraph::new(lines), list);
    }

    // Le sample sélectionné : ligne à copier, durée, forme d'onde.
    let selected = b.selected();
    let (info_lines, wave_text) = match selected {
        None => (vec![Line::raw("")], String::new()),
        Some(file) => {
            let line = b.sample_line(file);
            let details = match b.loaded.get(&file) {
                Some(Ok(l)) => format!("{:.3} s, {}", l.seconds, if l.channels == 1 { "mono" } else { "stéréo" }),
                Some(Err(e)) => format!("illisible : {e}"),
                None => String::new(),
            };
            let wave = match b.loaded.get(&file) {
                Some(Ok(l)) => wave_line(&l.peaks, wave.width.saturating_sub(2) as usize),
                _ => String::new(),
            };
            (
                vec![
                    Line::from(vec![Span::styled(" ", dim()), Span::styled(line, Style::new().fg(PLAY))]),
                    Line::from(vec![Span::styled(format!(" {details}"), dim()), Span::styled(format!("  {}", b.message), Style::new().fg(CUE))]),
                ],
                wave,
            )
        }
    };
    f.render_widget(Paragraph::new(info_lines), info);
    // Forme d'onde, la partie déjà jouée en plus clair.
    let width = wave_text.chars().count();
    let played = playing.filter(|(p, _)| Some(*p) == selected).map_or(0, |(_, t)| (t * width as f64) as usize);
    let (done, rest): (String, String) = (wave_text.chars().take(played).collect(), wave_text.chars().skip(played).collect());
    f.render_widget(
        Paragraph::new(Line::from(vec![
            Span::raw(" "),
            Span::styled(done, Style::new().fg(STEM)),
            Span::styled(rest, Style::new().fg(STEM_DIM)),
        ])),
        wave,
    );

    let keys = Line::from(vec![
        Span::styled(" Espace", Style::new().fg(KEY).add_modifier(Modifier::BOLD)),
        Span::styled("/clic écouter  ", dim()),
        Span::styled("Échap", Style::new().fg(KEY).add_modifier(Modifier::BOLD)),
        Span::styled(" couper  ", dim()),
        Span::styled("↑↓ PgUp PgDn", Style::new().fg(KEY).add_modifier(Modifier::BOLD)),
        Span::styled(" choisir  ", dim()),
        Span::styled("Tab", Style::new().fg(KEY).add_modifier(Modifier::BOLD)),
        Span::styled(" lecture au déplacement  ", dim()),
        Span::styled("^Y", Style::new().fg(KEY).add_modifier(Modifier::BOLD)),
        Span::styled(" copier  ", dim()),
        Span::styled("^U", Style::new().fg(KEY).add_modifier(Modifier::BOLD)),
        Span::styled(" vider le filtre  ", dim()),
        Span::styled("^C", Style::new().fg(KEY).add_modifier(Modifier::BOLD)),
        Span::styled(" quitter", dim()),
    ]);
    f.render_widget(Paragraph::new(keys), help);
}

pub(crate) struct Options {
    pub gain: f32,
    pub no_audio: bool,
    pub stage: StageArgs,
}

pub(crate) fn run(dir: Option<&Path>, data: &Path, options: &Options) -> Result<()> {
    let samples_dir = data.join("samples");
    let root = dir.map_or_else(|| samples_dir.clone(), Path::to_path_buf);
    let root = root.canonicalize().with_context(|| format!("dossier {}", root.display()))?;
    let base = samples_dir.canonicalize().ok().filter(|s| root.starts_with(s)).unwrap_or_else(|| root.clone());
    let files = collect(&root);
    if files.is_empty() {
        bail!("aucun .wav ni .flac sous {}", root.display());
    }

    // Le moteur seul, sans machines : rien ne part en MIDI.
    let stage = Stage::load(data, &options.stage)?;
    let host = stage.open_host()?;
    let rate = host.sample_rate();
    let mut engine = Engine::new(rate, empty_bank());
    engine.master_gain = db_to_gain(options.gain);
    stage.configure(&mut engine);
    let mut connections = stage.connections(options.no_audio);
    connections.midi.clear();
    let running = host.run(engine, &connections)?;
    let missing: Vec<String> = stage.report(&running).into_iter().filter(|(bad, _)| *bad).map(|(_, l)| l).collect();
    std::thread::sleep(Duration::from_secs_f64(CONNECTION_DELAY.min(0.3)));
    let audio = Some(&running);

    let mut b = Browser {
        root,
        base,
        shown: (0..files.len()).collect(),
        files,
        filter: String::new(),
        cursor: 0,
        top: 0,
        list_area: Rect::default(),
        loaded: HashMap::new(),
        sent: 0,
        playing: None,
        auto: false,
        message: missing.join(" ; "),
        rate,
        names: SampleNames::default(),
        clipboard: None,
    };

    let mut terminal = ratatui::init();
    let _ = execute!(std::io::stdout(), ratatui::crossterm::event::EnableMouseCapture);
    let result = (|| -> Result<()> {
        loop {
            if let Some(file) = b.selected() {
                b.ensure_loaded(file);
            }
            let now = running.now();
            terminal.draw(|f| draw(f, &mut b, now))?;
            if !event::poll(Duration::from_millis(30))? {
                continue;
            }
            match event::read()? {
                Event::Key(key) if key.kind == KeyEventKind::Press => {
                    if !b.key(key, audio) {
                        return Ok(());
                    }
                }
                Event::Mouse(m) => match m.kind {
                    MouseEventKind::Down(MouseButton::Left) => b.click(m.column, m.row, audio),
                    MouseEventKind::ScrollUp => b.move_to(b.cursor.saturating_sub(3), audio),
                    MouseEventKind::ScrollDown => b.move_to(b.cursor + 3, audio),
                    _ => {}
                },
                _ => {}
            }
        }
    })();
    let _ = execute!(std::io::stdout(), ratatui::crossterm::event::DisableMouseCapture);
    ratatui::restore();
    running.stop();
    result
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn filter_alternatives_and_words() {
        let kick = "California-Drums-Studio-City/Kicks/Su-Kick9.wav";
        let bd = "Vintage Drum Machines/BD 909.wav";
        let sd = "Vintage Drum Machines/SD1_SP12.wav";
        assert!(matches("", sd));
        assert!(matches("sd", sd) && !matches("sd", kick));
        assert!(matches("bd,kick", kick) && matches("bd,kick", bd) && !matches("bd,kick", sd));
        assert!(matches("KICK", kick));
        assert!(matches("909+bd", bd) && !matches("909+sd", bd));
        assert!(matches("bd, ", bd) && matches(",", sd));
    }

    #[test]
    fn base64_like_the_standard() {
        assert_eq!(base64(b""), "");
        assert_eq!(base64(b"f"), "Zg==");
        assert_eq!(base64(b"fo"), "Zm8=");
        assert_eq!(base64(b"foo"), "Zm9v");
        assert_eq!(base64(b"kick: 'a/b.wav',"), "a2ljazogJ2EvYi53YXYnLA==");
    }
}

#[cfg(test)]
mod screen_tests {
    use super::*;
    use ratatui::backend::TestBackend;

    #[test]
    fn screen_shows_filtered_paths_and_the_line_to_copy() {
        let files: Vec<String> =
            ["Drums/Kicks/Su-Kick9.wav", "Drums/SD1_SP12.wav", "Vintage/BD 909.flac"].map(String::from).to_vec();
        let mut b = Browser {
            root: PathBuf::from("/x/samples"),
            base: PathBuf::from("/x/samples"),
            shown: (0..files.len()).collect(),
            files,
            filter: "bd,kick".into(),
            cursor: 0,
            top: 0,
            list_area: Rect::default(),
            loaded: HashMap::new(),
            sent: 0,
            playing: None,
            auto: false,
            message: String::new(),
            rate: 48_000,
            names: SampleNames::default(),
            clipboard: None,
        };
        b.refilter();
        b.loaded.insert(0, Ok(Loaded { bank: None, sample: None, seconds: 0.5, channels: 1, peaks: vec![1.0; WAVE] }));
        let mut terminal = ratatui::Terminal::new(TestBackend::new(90, 10)).unwrap();
        terminal.draw(|f| draw(f, &mut b, 0)).unwrap();
        let text: Vec<String> = (0..10)
            .map(|y| (0..90).map(|x| terminal.backend().buffer()[(x, y)].symbol().to_string()).collect::<String>())
            .collect();
        let screen = text.join("\n");
        assert!(screen.contains("2 / 3 fichiers"), "{screen}");
        assert!(screen.contains("Drums/Kicks/Su-Kick9.wav") && screen.contains("Vintage/BD 909.flac"), "{screen}");
        assert!(!screen.contains("SD1_SP12"), "{screen}");
        assert!(screen.contains("su_kick9: 'Drums/Kicks/Su-Kick9.wav',"), "{screen}");
        assert!(screen.contains("0.500 s, mono") && screen.contains("⣿⣿⣿"), "{screen}");
        println!("{screen}");
    }
}
