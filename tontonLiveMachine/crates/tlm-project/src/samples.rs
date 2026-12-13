//! Chargement des fichiers audio (WAV, FLAC) : samples de la banque et
//! backings des songs.

use std::collections::{BTreeMap, HashMap};
use std::path::{Path, PathBuf};

use anyhow::{Context, Result, bail};
use rubato::{FftFixedIn, Resampler};
use tlm_core::filter::{EqBand, filter_mono};
use tlm_core::{Backing, Sample, SampleBank};

use crate::stem_cache;

/// Son décodé : données entrelacées.
struct Decoded {
    rate: u32,
    channels: usize,
    data: Vec<f32>,
}

fn decode(path: &Path) -> Result<Decoded> {
    let flac = path.extension().is_some_and(|e| e.eq_ignore_ascii_case("flac"));
    let open = || format!("ouverture de {}", path.display());
    let decoded = if flac {
        let mut reader = claxon::FlacReader::open(path).with_context(open)?;
        let info = reader.streaminfo();
        let scale = 1.0 / (1u64 << (info.bits_per_sample - 1)) as f32;
        let data = reader.samples().map(|s| s.map(|v| v as f32 * scale)).collect::<Result<_, _>>()?;
        Decoded { rate: info.sample_rate, channels: info.channels as usize, data }
    } else {
        let mut reader = hound::WavReader::open(path).with_context(open)?;
        let spec = reader.spec();
        let data = match spec.sample_format {
            hound::SampleFormat::Float => reader.samples::<f32>().collect::<Result<_, _>>()?,
            hound::SampleFormat::Int => {
                let scale = 1.0 / (1u64 << (spec.bits_per_sample - 1)) as f32;
                reader.samples::<i32>().map(|s| s.map(|v| v as f32 * scale)).collect::<Result<_, _>>()?
            }
        };
        Decoded { rate: spec.sample_rate, channels: spec.channels as usize, data }
    };
    if decoded.channels == 0 {
        bail!("{} : aucun canal", path.display());
    }
    Ok(decoded)
}

/// Décode un WAV ou un FLAC, garde au plus deux canaux et rééchantillonne à
/// `rate`.
pub fn load_audio(path: &Path, rate: u32) -> Result<Sample> {
    let d = decode(path)?;
    let channels = d.channels.min(2);
    // Mono ou stéréo : les données telles quelles. Au-delà, les deux premiers
    // canaux, sans allouer par trame.
    let frames: Vec<f32> = if channels == d.channels {
        d.data
    } else {
        d.data.chunks_exact(d.channels).flat_map(|f| f[..channels].iter().copied()).collect()
    };
    let data = resample(&frames, channels, d.rate, rate).with_context(|| format!("rééchantillonnage de {}", path.display()))?;
    Ok(Sample::new(channels as u8, data))
}

/// Rééchantillonnage par FFT (rubato) : propre jusqu'en haut du spectre, ce
/// qui compte pour des backings mixés.
fn resample(data: &[f32], channels: usize, from: u32, to: u32) -> Result<Vec<f32>> {
    if from == to || data.is_empty() {
        return Ok(data.to_vec());
    }
    let frames = data.len() / channels;
    let expected = (frames as u64 * to as u64 / from as u64) as usize;
    let planar: Vec<Vec<f32>> = (0..channels).map(|c| data.iter().skip(c).step_by(channels).copied().collect()).collect();
    let mut resampler = FftFixedIn::<f32>::new(from as usize, to as usize, 1024, 2, channels)?;
    let delay = resampler.output_delay();
    let mut out: Vec<Vec<f32>> = vec![Vec::with_capacity(expected + delay + 2048); channels];
    fn append(out: &mut [Vec<f32>], chunk: Vec<Vec<f32>>) {
        for (o, c) in out.iter_mut().zip(chunk) {
            o.extend_from_slice(&c);
        }
    }
    let mut pos = 0;
    while pos + resampler.input_frames_next() <= frames {
        let n = resampler.input_frames_next();
        let chunk: Vec<&[f32]> = planar.iter().map(|p| &p[pos..pos + n]).collect();
        append(&mut out, resampler.process(&chunk, None)?);
        pos += n;
    }
    if pos < frames {
        let rest: Vec<&[f32]> = planar.iter().map(|p| &p[pos..]).collect();
        append(&mut out, resampler.process_partial(Some(&rest), None)?);
    }
    // Vide le filtre jusqu'à avoir toute la durée.
    while out[0].len() < delay + expected {
        append(&mut out, resampler.process_partial(None::<&[&[f32]]>, None)?);
    }
    Ok((delay..delay + expected).flat_map(|i| out.iter().map(move |o| o[i])).collect())
}

/// Une piste de backing à mixer.
pub struct Stem {
    pub path: PathBuf,
    /// Gain linéaire.
    pub volume: f32,
    /// Bus de mix du moteur.
    pub lane: u8,
    /// Filtres et égalisation (`.hpf()`, `.peak()`…), dans l'ordre, appliqués
    /// au mixage : rien dans le temps réel.
    pub eq: Vec<EqBand>,
}

/// Un stem prêt à mixer : replié en mono, filtré, à sa fréquence d'origine.
struct Prepared {
    rate: u32,
    /// Canaux du fichier (pour l'avertissement du repli en mono).
    channels: usize,
    data: Vec<f32>,
}

fn prepare(stem: &Stem) -> Result<Prepared> {
    let d = decode(&stem.path)?;
    let mut data = mono(&d);
    filter_mono(&stem.eq, d.rate, &mut data);
    Ok(Prepared { rate: d.rate, channels: d.channels, data })
}

/// Mixe les stems d'une song en un backing **mono** à `rate` par bus de mix
/// (chaque bus sort en mono sur son canal : la moitié de la mémoire d'un
/// backing stéréo). Refait à chaque changement des stems pendant le jeu
/// (voir `tlm_core::Input::Backings`). Rend aussi les avertissements (stem
/// stéréo replié).
pub fn mix_backing(stems: &[Stem], rate: u32) -> Result<(Vec<Backing>, Vec<String>)> {
    mix_stems(stems, rate, 0).map(|(backings, _, warnings)| (backings, warnings))
}

/// Forme d'onde simplifiée d'un stem : niveau efficace (RMS) de chaque
/// tranche de temps, volume compris, pour l'afficher. Plus parlant que la
/// crête, qui sature sur une batterie.
#[derive(Clone, Debug, Default)]
pub struct StemWave {
    pub peaks: Vec<f32>,
    /// Durée du stem.
    pub seconds: f64,
}

/// Comme [`mix_backing`], avec la forme d'onde de chaque stem en `buckets`
/// tranches. Relu du cache (`~/.cache/tlm/`, voir `stem_cache`) s'il y est ;
/// sinon mixé, en 16 bits comme le cache, puis écrit dedans.
pub fn mix_stems(stems: &[Stem], rate: u32, buckets: usize) -> Result<(Vec<Backing>, Vec<StemWave>, Vec<String>)> {
    let cache = stem_cache::dir().zip(stem_cache::key(stems, rate, buckets));
    if let Some((dir, key)) = &cache
        && let Some(mixed) = stem_cache::read(dir, *key)
    {
        return Ok(mixed);
    }
    let mut mixed = mix_decoded(stems, rate, buckets)?;
    stem_cache::quantize_backings(&mut mixed.0);
    if let Some((dir, key)) = &cache {
        // Sans cache (disque plein, droits) : on joue quand même.
        let _ = stem_cache::write(dir, *key, &mixed);
    }
    Ok(mixed)
}

/// Décode et mixe. Les stems se décodent en parallèle ; s'ils ont tous la
/// même fréquence, ils se mixent avant le rééchantillonnage, fait une seule
/// fois.
fn mix_decoded(stems: &[Stem], rate: u32, buckets: usize) -> Result<(Vec<Backing>, Vec<StemWave>, Vec<String>)> {
    let decoded: Vec<Prepared> = std::thread::scope(|scope| {
        let jobs: Vec<_> = stems.iter().map(|stem| scope.spawn(|| prepare(stem))).collect();
        jobs.into_iter().map(|j| j.join().expect("décodage")).collect::<Result<_>>()
    })?;
    let mut warnings = Vec::new();
    for (d, stem) in decoded.iter().zip(stems) {
        let name = stem.path.file_name().map_or_else(|| stem.path.display().to_string(), |n| n.to_string_lossy().into_owned());
        if d.channels > 1 {
            warnings.push(format!(
                "stem {name} en stéréo : replié en mono ((G + D) / 2) à chaque chargement ; tools/stems-48k.sh --mono le fait une fois pour toutes"
            ));
        }
    }
    let waves = decoded.iter().zip(stems).map(|(d, stem)| wave(d, stem.volume, buckets)).collect();
    let mut lanes: Vec<u8> = stems.iter().map(|s| s.lane).collect();
    lanes.sort_unstable();
    lanes.dedup();
    let mut backings = Vec::new();
    for lane in lanes {
        let group: Vec<(&Prepared, &Stem)> = decoded.iter().zip(stems).filter(|(_, s)| s.lane == lane).collect();
        if let Some(sample) = mix_group(&group, rate)? {
            backings.push(Backing { lane, sample });
        }
    }
    Ok((backings, waves, warnings))
}

/// Mixe des stems préparés en un son mono à `rate`.
fn mix_group(group: &[(&Prepared, &Stem)], rate: u32) -> Result<Option<Sample>> {
    let Some((first, _)) = group.first() else { return Ok(None) };
    let same_rate = group.iter().all(|(d, _)| d.rate == first.rate);
    let mut mix: Vec<f32> = Vec::new();
    for &(d, stem) in group {
        let resampled;
        let m = if same_rate {
            &d.data
        } else {
            resampled = resample(&d.data, 1, d.rate, rate)?;
            &resampled
        };
        if mix.len() < m.len() {
            mix.resize(m.len(), 0.0);
        }
        for (x, y) in mix.iter_mut().zip(m) {
            *x += y * stem.volume;
        }
    }
    if same_rate {
        mix = resample(&mix, 1, first.rate, rate)?;
    }
    Ok((!mix.is_empty()).then(|| Sample::new(1, mix)))
}

/// Un canal : la moyenne des canaux, comme une sortie mono de tlm
/// ((G + D) / 2).
fn mono(d: &Decoded) -> Vec<f32> {
    if d.channels == 1 {
        return d.data.clone();
    }
    let scale = 1.0 / d.channels as f32;
    d.data.chunks_exact(d.channels).map(|f| f.iter().sum::<f32>() * scale).collect()
}

/// Sur le son mono filtré : ce que l'on entend.
fn wave(d: &Prepared, volume: f32, buckets: usize) -> StemWave {
    let frames = d.data.len();
    let seconds = frames as f64 / d.rate as f64;
    if buckets == 0 || frames == 0 {
        return StemWave { peaks: Vec::new(), seconds };
    }
    let peaks = (0..buckets)
        .map(|b| {
            let (from, to) = (b * frames / buckets, ((b + 1) * frames / buckets).max(b * frames / buckets + 1).min(frames));
            let chunk = &d.data[from..to];
            (chunk.iter().map(|v| v * v).sum::<f32>() / chunk.len() as f32).sqrt() * volume
        })
        .collect();
    StemWave { peaks, seconds }
}

/// Charge chaque fichier une seule fois.
pub struct BankBuilder {
    root: PathBuf,
    rate: u32,
    bank: SampleBank,
    loaded: HashMap<String, usize>,
}

impl BankBuilder {
    /// `root` : dossier racine des données, auquel les chemins sont relatifs.
    pub fn new(root: &Path, rate: u32) -> Self {
        Self { root: root.to_path_buf(), rate, bank: SampleBank::default(), loaded: HashMap::new() }
    }

    pub fn index_of(&mut self, rel_path: &str) -> Result<usize> {
        if let Some(&i) = self.loaded.get(rel_path) {
            return Ok(i);
        }
        let sample = load_audio(&self.root.join(rel_path), self.rate)?;
        let i = self.bank.add(sample);
        self.loaded.insert(rel_path.to_string(), i);
        Ok(i)
    }

    pub fn finish(self) -> SampleBank {
        self.bank
    }
}

/// Noms courts des samples, pour la mini-notation (`samples({ nom: 'chemin' })`).
#[derive(Default)]
pub struct SampleNames {
    /// Chemin (relatif aux données) → nom.
    by_path: BTreeMap<String, String>,
}

impl SampleNames {
    /// Nom du sample `path`, tiré du nom de fichier : minuscules, chiffres et
    /// `_` seulement (la mini-notation donne un sens à `-`, `.`, `:`…). Deux
    /// fichiers de même nom reçoivent `nom`, puis `nom_2`.
    pub fn name(&mut self, path: &str) -> String {
        if let Some(name) = self.by_path.get(path) {
            return name.clone();
        }
        let stem = Path::new(path).file_stem().map(|s| s.to_string_lossy().to_lowercase()).unwrap_or_default();
        let mut base: String = stem.chars().map(|c| if c.is_ascii_alphanumeric() { c } else { '_' }).collect();
        base = base.trim_matches('_').to_string();
        if base.is_empty() || base.starts_with(|c: char| c.is_ascii_digit()) {
            base = format!("s{base}");
        }
        let mut name = base.clone();
        let mut n = 2;
        while self.by_path.values().any(|v| *v == name) {
            name = format!("{base}_{n}");
            n += 1;
        }
        self.by_path.insert(path.to_string(), name.clone());
        name
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sample_names_suit_the_mini_notation() {
        let mut names = SampleNames::default();
        assert_eq!(names.name("samples/Kicks/BD-909.wav"), "bd_909");
        assert_eq!(names.name("samples/other/bd 909.wav"), "bd_909_2");
        assert_eq!(names.name("samples/Kicks/BD-909.wav"), "bd_909");
        assert_eq!(names.name("samples/808.wav"), "s808");
    }

    #[test]
    fn stems_mix_into_mono_backings_with_warnings() {
        let dir = std::env::temp_dir().join(format!("tlm-mono-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let write = |name: &str, channels: u16, frames: &[f32]| {
            let spec = hound::WavSpec { channels, sample_rate: 48_000, bits_per_sample: 32, sample_format: hound::SampleFormat::Float };
            let mut w = hound::WavWriter::create(dir.join(name), spec).unwrap();
            frames.iter().for_each(|v| w.write_sample(*v).unwrap());
            w.finalize().unwrap();
        };
        write("st.wav", 2, &[1.0, 0.0, 0.5, 0.5]);
        write("mo.wav", 1, &[0.25, 0.25]);
        let stem = |file: &str| Stem { path: dir.join(file), volume: 1.0, lane: 0, eq: Vec::new() };
        let (backings, warnings) = mix_backing(&[stem("st.wav"), stem("mo.wav")], 48_000).unwrap();
        assert_eq!(backings.len(), 1);
        let s = &backings[0].sample;
        assert_eq!((s.channels(), s.frames()), (1, 2));
        // (G + D) / 2 du stéréo, plus le mono.
        assert_eq!([s.frame(0), s.frame(1)], [(0.75, 0.75), (0.75, 0.75)]);
        assert_eq!(warnings.len(), 1, "{warnings:?}");
        assert!(warnings[0].contains("st.wav en stéréo"));
        // Filtré au mixage : un passe-haut à 1 kHz efface un 50 Hz, la
        // forme d'onde montre le son filtré.
        let sine: Vec<f32> = (0..48_000).map(|i| (std::f32::consts::TAU * 50.0 * i as f32 / 48_000.0).sin()).collect();
        write("lo.wav", 1, &sine);
        let mut lo = stem("lo.wav");
        let (_, raw, _) = mix_stems(std::slice::from_ref(&lo), 48_000, 4).unwrap();
        lo.eq = vec![EqBand { band: tlm_core::filter::Band::Highpass { frequency: 1000.0, resonance: 0.0 }, steep: true }];
        let (backings, waves, _) = mix_stems(&[lo], 48_000, 4).unwrap();
        let s = &backings[0].sample;
        let peak = (24_000..48_000).map(|i| s.frame(i).0.abs()).fold(0f32, f32::max);
        assert!(peak < 1e-3, "{peak}");
        assert!(waves[0].peaks[3] < raw[0].peaks[3] / 100.0);
        for name in ["st.wav", "mo.wav", "lo.wav"] {
            std::fs::remove_file(dir.join(name)).unwrap();
        }
        std::fs::remove_dir(&dir).unwrap();
    }

    #[test]
    fn load_audio_keeps_at_most_two_channels() {
        let dir = std::env::temp_dir().join(format!("tlm-load-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let write = |name: &str, channels: u16, frames: &[f32]| {
            let spec = hound::WavSpec { channels, sample_rate: 48_000, bits_per_sample: 32, sample_format: hound::SampleFormat::Float };
            let mut w = hound::WavWriter::create(dir.join(name), spec).unwrap();
            frames.iter().for_each(|v| w.write_sample(*v).unwrap());
            w.finalize().unwrap();
        };
        write("st.wav", 2, &[0.1, 0.2, 0.3, 0.4]);
        write("tri.wav", 3, &[0.1, 0.2, 0.9, 0.3, 0.4, 0.9]);
        for name in ["st.wav", "tri.wav"] {
            let s = load_audio(&dir.join(name), 48_000).unwrap();
            assert_eq!((s.channels(), s.frames()), (2, 2), "{name}");
            assert_eq!([s.frame(0), s.frame(1)], [(0.1, 0.2), (0.3, 0.4)], "{name}");
            std::fs::remove_file(dir.join(name)).unwrap();
        }
        std::fs::remove_dir(&dir).unwrap();
    }

    #[test]
    fn resample_keeps_duration_and_alignment() {
        // Un sinus de 1 kHz en stéréo (droite inversée), 44,1 → 48 kHz.
        let sine = |rate: f64, i: usize| (i as f64 * 2.0 * std::f64::consts::PI * 1000.0 / rate).sin() as f32;
        let src: Vec<f32> = (0..44_100).flat_map(|i| [sine(44_100.0, i), -sine(44_100.0, i)]).collect();
        let out = resample(&src, 2, 44_100, 48_000).unwrap();
        assert_eq!(out.len(), 2 * 48_000);
        // Durée multiple exact des blocs du rééchantillonneur.
        assert_eq!(resample(&src[..2 * 8192], 2, 44_100, 48_000).unwrap().len(), 2 * 8916);
        // Pas de décalage (le retard du filtre est compensé), loin des bords.
        for i in 1000..47_000 {
            assert!((out[2 * i] - sine(48_000.0, i)).abs() < 1e-3, "trame {i} : {} au lieu de {}", out[2 * i], sine(48_000.0, i));
            assert_eq!(out[2 * i + 1], -out[2 * i]);
        }
    }
}
