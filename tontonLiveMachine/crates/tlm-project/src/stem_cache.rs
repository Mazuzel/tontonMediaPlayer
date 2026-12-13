//! Cache des stems mixés (`~/.cache/tlm/`) : décoder les FLAC d'un morceau
//! prend l'essentiel de son chargement (≈ 0,7 s pour Charo sur 8 cœurs,
//! bien plus sur une vieille machine). Le mix de chaque bus s'écrit une fois
//! en 16 bits, avec un facteur d'échelle par bus (la crête du bus = 32 767 :
//! jamais de saturation, bruit à −96 dB sous la crête), puis se relit.
//!
//! La clé couvre tout ce qui change le mix : fichiers (chemin, taille, date),
//! gains, bus, égalisation, fréquence. Un stem modifié donne une autre clé :
//! le mix est refait et réécrit. Le mix est toujours quantifié, même sans
//! cache, pour que le son ne dépende pas de son état. Une erreur de cache
//! n'empêche jamais de jouer : on décode, comme avant.

use std::fs;
use std::io::Write;
use std::path::{Path, PathBuf};
use std::time::SystemTime;

use tlm_core::{Backing, Sample};

use crate::samples::{Stem, StemWave};

/// À changer quand le format du fichier ou le calcul du mix change.
const VERSION: u32 = 1;
const MAGIC: &[u8; 8] = b"TLMSTEMS";
/// Taille au-delà de laquelle les plus vieux mix partent.
const MAX_BYTES: u64 = 2 << 30;

/// Ce que rend [`crate::samples::mix_stems`].
pub(crate) type Mixed = (Vec<Backing>, Vec<StemWave>, Vec<String>);

/// `$XDG_CACHE_HOME/tlm`, sinon `~/.cache/tlm`. Aucun dans les tests
/// unitaires (pas d'écriture chez l'utilisateur·ice).
pub(crate) fn dir() -> Option<PathBuf> {
    if cfg!(test) {
        return None;
    }
    let base = std::env::var_os("XDG_CACHE_HOME")
        .filter(|d| !d.is_empty())
        .map(PathBuf::from)
        .or_else(|| std::env::var_os("HOME").map(|h| PathBuf::from(h).join(".cache")))?;
    Some(base.join("tlm"))
}

/// FNV-1a 64 bits : stable d'une version de Rust à l'autre.
struct Fnv(u64);

impl Fnv {
    fn bytes(&mut self, b: &[u8]) {
        for &x in b {
            self.0 = (self.0 ^ x as u64).wrapping_mul(0x100_0000_01b3);
        }
    }
}

/// Clé du mix de ces stems ; `None` si un fichier manque (le décodage dira
/// lequel).
pub(crate) fn key(stems: &[Stem], rate: u32, buckets: usize) -> Option<u64> {
    let mut h = Fnv(0xcbf2_9ce4_8422_2325);
    h.bytes(&VERSION.to_le_bytes());
    h.bytes(&rate.to_le_bytes());
    h.bytes(&(buckets as u64).to_le_bytes());
    for s in stems {
        let meta = fs::metadata(&s.path).ok()?;
        let modified = meta.modified().ok()?.duration_since(SystemTime::UNIX_EPOCH).ok()?;
        let path = fs::canonicalize(&s.path).unwrap_or_else(|_| s.path.clone());
        h.bytes(path.as_os_str().as_encoded_bytes());
        h.bytes(&[0]);
        h.bytes(&meta.len().to_le_bytes());
        h.bytes(&modified.as_nanos().to_le_bytes());
        h.bytes(&s.volume.to_bits().to_le_bytes());
        h.bytes(&[s.lane]);
        h.bytes(format!("{:?}", s.eq).as_bytes());
    }
    Some(h.0)
}

fn file(dir: &Path, key: u64) -> PathBuf {
    dir.join(format!("{key:016x}.stems"))
}

/// Facteur d'échelle d'un bus : sa crête vaut 32 767.
fn scale_of(data: &[f32]) -> f32 {
    let peak = data.iter().fold(0f32, |m, v| m.max(v.abs()));
    if peak > 0.0 { peak / 32_767.0 } else { 1.0 }
}

fn quantize(data: &[f32], scale: f32) -> impl Iterator<Item = i16> + '_ {
    data.iter().map(move |v| (v / scale).round().clamp(-32_767.0, 32_767.0) as i16)
}

/// Ramène chaque bus à ce que le cache en garde (16 bits).
pub(crate) fn quantize_backings(backings: &mut [Backing]) {
    for b in backings {
        let scale = scale_of(b.sample.data());
        let data = quantize(b.sample.data(), scale).map(|q| q as f32 * scale).collect();
        b.sample = Sample::new(b.sample.channels(), data);
    }
}

/// Le mix en cache, s'il y est et se lit en entier.
pub(crate) fn read(dir: &Path, key: u64) -> Option<Mixed> {
    let path = file(dir, key);
    let bytes = fs::read(&path).ok()?;
    let mixed = parse(&bytes)?;
    // Servi : il passe en dernier pour le ménage.
    if let Ok(f) = fs::File::options().write(true).open(&path) {
        let _ = f.set_modified(SystemTime::now());
    }
    Some(mixed)
}

struct Reader<'a>(&'a [u8]);

impl<'a> Reader<'a> {
    fn take(&mut self, n: usize) -> Option<&'a [u8]> {
        let (a, b) = self.0.split_at_checked(n)?;
        self.0 = b;
        Some(a)
    }
    fn u32(&mut self) -> Option<u32> {
        Some(u32::from_le_bytes(self.take(4)?.try_into().ok()?))
    }
    fn u64(&mut self) -> Option<u64> {
        Some(u64::from_le_bytes(self.take(8)?.try_into().ok()?))
    }
    fn f32(&mut self) -> Option<f32> {
        Some(f32::from_le_bytes(self.take(4)?.try_into().ok()?))
    }
    fn f64(&mut self) -> Option<f64> {
        Some(f64::from_le_bytes(self.take(8)?.try_into().ok()?))
    }
}

fn parse(bytes: &[u8]) -> Option<Mixed> {
    let mut r = Reader(bytes);
    if r.take(8)? != MAGIC || r.u32()? != VERSION {
        return None;
    }
    let mut backings = Vec::new();
    for _ in 0..r.u32()? {
        let lane = r.take(1)?[0];
        let channels = r.take(1)?[0];
        let scale = r.f32()?;
        let n = usize::try_from(r.u64()?).ok()?;
        let raw = r.take(n.checked_mul(2)?)?;
        let data = raw.as_chunks::<2>().0.iter().map(|c| i16::from_le_bytes(*c) as f32 * scale).collect();
        if channels != 1 && channels != 2 {
            return None;
        }
        backings.push(Backing { lane, sample: Sample::new(channels, data) });
    }
    let mut waves = Vec::new();
    for _ in 0..r.u32()? {
        let seconds = r.f64()?;
        let peaks = (0..r.u32()?).map(|_| r.f32()).collect::<Option<_>>()?;
        waves.push(StemWave { peaks, seconds });
    }
    let mut warnings = Vec::new();
    for _ in 0..r.u32()? {
        let n = r.u32()? as usize;
        warnings.push(String::from_utf8(r.take(n)?.to_vec()).ok()?);
    }
    r.0.is_empty().then_some((backings, waves, warnings))
}

/// Écrit le mix (déjà passé par [`quantize_backings`]), puis fait le ménage.
/// Écrit à côté puis renommé : un chargement concurrent ne lit jamais un
/// fichier à moitié écrit.
pub(crate) fn write(dir: &Path, key: u64, (backings, waves, warnings): &Mixed) -> std::io::Result<()> {
    let mut out = Vec::new();
    out.extend_from_slice(MAGIC);
    out.extend_from_slice(&VERSION.to_le_bytes());
    out.extend_from_slice(&(backings.len() as u32).to_le_bytes());
    for b in backings {
        let data = b.sample.data();
        let scale = scale_of(data);
        out.push(b.lane);
        out.push(b.sample.channels());
        out.extend_from_slice(&scale.to_le_bytes());
        out.extend_from_slice(&(data.len() as u64).to_le_bytes());
        out.reserve(2 * data.len());
        quantize(data, scale).for_each(|q| out.extend_from_slice(&q.to_le_bytes()));
    }
    out.extend_from_slice(&(waves.len() as u32).to_le_bytes());
    for w in waves {
        out.extend_from_slice(&w.seconds.to_le_bytes());
        out.extend_from_slice(&(w.peaks.len() as u32).to_le_bytes());
        w.peaks.iter().for_each(|p| out.extend_from_slice(&p.to_le_bytes()));
    }
    out.extend_from_slice(&(warnings.len() as u32).to_le_bytes());
    for w in warnings {
        out.extend_from_slice(&(w.len() as u32).to_le_bytes());
        out.extend_from_slice(w.as_bytes());
    }
    fs::create_dir_all(dir)?;
    let path = file(dir, key);
    let tmp = path.with_extension(format!("tmp{}", std::process::id()));
    fs::File::create(&tmp)?.write_all(&out)?;
    fs::rename(&tmp, &path)?;
    prune(dir);
    Ok(())
}

/// Au-delà de [`MAX_BYTES`], les mix servis le moins récemment partent.
fn prune(dir: &Path) {
    let Ok(entries) = fs::read_dir(dir) else { return };
    let mut files: Vec<(SystemTime, u64, PathBuf)> = entries
        .filter_map(|e| {
            let e = e.ok()?;
            let path = e.path();
            if path.extension()? != "stems" {
                return None;
            }
            let meta = e.metadata().ok()?;
            Some((meta.modified().ok()?, meta.len(), path))
        })
        .collect();
    let mut total: u64 = files.iter().map(|f| f.1).sum();
    files.sort();
    for (_, len, path) in files {
        if total <= MAX_BYTES {
            break;
        }
        if fs::remove_file(&path).is_ok() {
            total -= len;
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_mix_reads_back_exactly_as_quantized() {
        let dir = std::env::temp_dir().join(format!("tlm-stem-cache-{}", std::process::id()));
        let data: Vec<f32> = (0..1000).map(|i| (i as f32 * 0.01).sin() * 1.7).collect();
        let mut backings = vec![Backing { lane: 2, sample: Sample::new(1, data.clone()) }];
        quantize_backings(&mut backings);
        // 16 bits sous la crête : l'écart reste sous un pas de quantification.
        let step = 1.7 / 32_767.0;
        assert!(backings[0].sample.data().iter().zip(&data).all(|(a, b)| (a - b).abs() <= step));
        let waves = vec![StemWave { peaks: vec![0.5, 0.25], seconds: 3.5 }];
        let mixed = (backings, waves, vec!["stem é en stéréo".to_string()]);
        write(&dir, 42, &mixed).unwrap();
        let (b, w, warn) = read(&dir, 42).unwrap();
        assert_eq!(b[0].lane, 2);
        // Relu : identique à ce qui a été joué la première fois.
        assert_eq!(b[0].sample.data(), mixed.0[0].sample.data());
        assert_eq!((w[0].peaks.clone(), w[0].seconds), (vec![0.5, 0.25], 3.5));
        assert_eq!(warn, mixed.2);
        assert!(read(&dir, 43).is_none());
        // Tronqué : ignoré.
        let f = file(&dir, 42);
        let bytes = fs::read(&f).unwrap();
        fs::write(&f, &bytes[..bytes.len() - 3]).unwrap();
        assert!(read(&dir, 42).is_none());
        fs::remove_dir_all(&dir).unwrap();
    }
}
