//! Non-régression du son. Chaque morceau de `tests/rendus/` est rendu par
//! `tlm play --render`, puis comparé échantillon par échantillon à son rendu
//! de référence (`tests/rendus/reference/<nom>.flac`, 24 bits). Écart toléré :
//! aucun (0 LSB).
//!
//! Les morceaux sont petits, autonomes et indépendants du set. Leurs sons
//! viennent de `tests/rendus/sons.py`. Chacun teste un thème, une chose par
//! cycle ou par partie : l'instant du premier écart dit ce qui a bougé.
//!
//! Après un changement de son voulu, il faut regénérer les références (ffmpeg
//! requis) puis les commiter :
//!   TLM_BLESS=1 cargo test -p tlm-app --test rendus

use std::path::{Path, PathBuf};
use std::process::Command;

const RATE: f64 = 48_000.0;

fn dir() -> PathBuf {
    let dir = Path::new(env!("CARGO_MANIFEST_DIR")).join("../../tests/rendus");
    dir.canonicalize().unwrap_or(dir)
}

/// Rend `tests/rendus/<name>.js` (`cycles` : sans `song(...)`), sans
/// avertissement, et renvoie le WAV produit.
fn render(name: &str, cycles: u32) -> PathBuf {
    let out = Path::new(env!("CARGO_TARGET_TMPDIR")).join(format!("{name}.wav"));
    let run = Command::new(env!("CARGO_BIN_EXE_tlm"))
        .arg("play")
        .arg(dir().join(format!("{name}.js")))
        .arg("--render")
        .arg(&out)
        .arg("--data")
        .arg(dir())
        .args(["--cycles", &cycles.to_string()])
        .output()
        .expect("lancer tlm");
    let text = format!("{}{}", String::from_utf8_lossy(&run.stdout), String::from_utf8_lossy(&run.stderr));
    assert!(run.status.success(), "tlm play --render {name} a échoué :\n{text}");
    // Un sample ou une fonction manquante ne fait qu'avertir : la référence
    // garderait du silence sans qu'on le voie.
    assert!(!text.contains('⚠'), "tlm play --render {name} avertit :\n{text}");
    out
}

/// Échantillons entrelacés (G, D) et nombre de canaux.
fn read_wav(path: &Path) -> (Vec<i32>, u16) {
    let mut r = hound::WavReader::open(path).expect("lire le rendu");
    let channels = r.spec().channels;
    (r.samples::<i32>().map(|s| s.unwrap()).collect(), channels)
}

fn read_flac(path: &Path) -> (Vec<i32>, u16) {
    let mut r = claxon::FlacReader::open(path).unwrap_or_else(|e| {
        panic!("référence illisible {} ({e}) : la créer avec TLM_BLESS=1", path.display())
    });
    let info = r.streaminfo();
    assert_eq!(info.bits_per_sample, 24, "{} : la référence doit être en 24 bits", path.display());
    assert_eq!(info.sample_rate, RATE as u32);
    let channels = info.channels as u16;
    (r.samples().map(|s| s.unwrap()).collect(), channels)
}

fn bless(name: &str, wav: &Path, reference: &Path) {
    let ok = Command::new("ffmpeg")
        .args(["-v", "error", "-y", "-i"])
        .arg(wav)
        .args(["-c:a", "flac"])
        .arg(reference)
        .status()
        .expect("ffmpeg absent");
    assert!(ok.success(), "ffmpeg a échoué pour {name}");
    // La référence doit relire exactement le rendu (FLAC sans perte, 24 bits).
    assert_eq!(read_flac(reference), read_wav(wav), "{name} : la référence écrite ne relit pas le rendu");
    eprintln!("référence regénérée : {}", reference.display());
}

fn check(name: &str, cycles: u32) {
    let wav = render(name, cycles);
    let reference = dir().join("reference").join(format!("{name}.flac"));
    if std::env::var_os("TLM_BLESS").is_some() {
        return bless(name, &wav, &reference);
    }
    let (got, channels) = read_wav(&wav);
    let (want, want_channels) = read_flac(&reference);
    assert_eq!(channels, want_channels, "{name} : nombre de canaux");
    let ch = channels as usize;
    let seconds = |samples: usize| (samples / ch) as f64 / RATE;

    let mut first = None;
    let mut last = 0;
    let mut max = 0;
    let mut count = 0usize;
    for (i, (a, b)) in got.iter().zip(&want).enumerate() {
        let d = (a - b).unsigned_abs();
        if d > 0 {
            first.get_or_insert(i);
            last = i;
            max = max.max(d);
            count += 1;
        }
    }
    let length = if got.len() != want.len() {
        format!("durée {:.3} s au lieu de {:.3} s ; ", seconds(got.len()), seconds(want.len()))
    } else {
        String::new()
    };
    // Sans écart sur la partie commune, une durée différente compte quand même.
    let first = first.or_else(|| (!length.is_empty()).then_some(got.len().min(want.len())));
    if let Some(first) = first {
        panic!(
            "{name} : le rendu a changé. {length}{count} échantillons diffèrent, jusqu'à {max} LSB, \
             de {:.3} s à {:.3} s.\nRendu : {}\nRéférence : {}\nSi c'est voulu : TLM_BLESS=1 cargo test -p tlm-app --test rendus",
            seconds(first),
            seconds(last.max(first)),
            wav.display(),
            reference.display(),
        );
    }
}

#[test]
fn synthes() {
    check("synthes", 4);
}

#[test]
fn filtres_fm() {
    check("filtres-fm", 5);
}

#[test]
fn effets() {
    check("effets", 6);
}

#[test]
fn samples() {
    check("samples", 7);
}

#[test]
fn parties() {
    check("parties", 0);
}

#[test]
fn stems() {
    check("stems", 0);
}
