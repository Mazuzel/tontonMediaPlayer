//! Profils de scène (`doc/live-setup.md` §12), lus au démarrage :
//!
//! - le **profil matériel** (`hardware/<nom>.toml`) : ce qui est branché. Il
//!   déclare les ports audio, les sources neutres qui en sortent (et la source
//!   interne `strudel`, tout ce que joue le moteur), leur routage par défaut
//!   vers des bus logiques, et les machines MIDI ;
//! - le **profil de salle** (`venue/<nom>.toml`) : comment les bus logiques
//!   partent sur les sorties physiques, avec leurs gains.
//!
//! Sans profil matériel, tlm joue comme avant : sortie stéréo sur les deux
//! premières sorties physiques, aucune machine.

use std::collections::BTreeMap;
use std::path::{Path, PathBuf};

use anyhow::{Context, Result, bail};
use serde::Deserialize;

use tlm_core::{LANES, NO_LANE, ProgramChange};


pub const HARDWARE_DIR: &str = "hardware";
pub const VENUE_DIR: &str = "venue";
/// Profil pris quand on n'en nomme pas.
pub const DEFAULT_NAME: &str = "default";
/// Source interne : tout ce que joue le moteur (Strudel, samples, stems).
pub const INTERNAL: &str = "strudel";
/// Ancien fichier des machines, remplacé par le profil matériel.
pub const LEGACY_SETUP: &str = "setup.toml";

/// Profil matériel intégré, pris s'il n'y a pas de `hardware/default.toml` :
/// stéréo, aucune machine. Modèle à copier pour en écrire un.
pub const DEFAULT_HARDWARE: &str = r#"# Profil matériel : ce qui est branché (doc/live-setup.md §12).
# Choisi par `--hardware <nom>` (hardware/<nom>.toml), sinon hardware/default.toml.

name = "default"
# Salle prise sans `--venue` (sinon venue/default.toml), pour un profil dont
# les sorties ne sont pas celles de la scène :
# venue = "stereo"

[audio]
client_name = "tontonLiveMachine"

# Ports audio de tlm. `port` : regex sur les noms PipeWire (voir `tlm ports`),
# qui doit désigner exactement un port ; `physical = n` : n-ième port physique.
# `gain_db` : gain numérique de la sortie (ex. −3 dB pour deux bus sur une
# voie). Il ne peut pas dépasser 0 dBFS : un appareil qui atténue en aval se
# règle sur l'appareil.
[audio.outputs]
out_l = { physical = 1 }
out_r = { physical = 2 }

# [audio.inputs]
# machines_mix = { port = "Scarlett.*:capture_AUX2" }

# Sources neutres : d'où vient le signal, pas ce qu'il contient.
[sources]
"strudel" = { internal = "strudel" }
# "machines.mix" = { input = "machines_mix" }

# Bus de chaque source, quand le morceau ne dit rien.
[default_routing]
"strudel" = "bus.main"
# "machines.mix" = "bus.main"

# Machines MIDI pilotées par tlm, une sortie MIDI chacune.
#
# name             : nom utilisé dans les `programs` des songs et `.midi(…)`
# port             : bout du nom du port JACK (voir `tlm ports`) ; machine
#                    ignorée si elle n'est pas branchée
# channel          : canal des program changes (1-16)
# clock            : envoyer Start, la clock et Stop
# clock_advance_ms : avance de la clock et des notes sur le son (latence de
#                    la machine)
# program_lead_ms  : avance des program changes sur le début de la partie ; ils
#                    doivent arriver avant la fin du pattern en cours
# release_retrig   : au Stop et au changement de partie, rejouer 100 ms à
#                    vélocité 1 chaque note encore tenue : le Model:Cycles
#                    laisse sinon bourdonner une note malgré son note-off
# patches          : noms de patch → numéro de program, pour les machines qui
#                    ne parlent pas en patterns Elektron (A01…H16)

[[machine]]
name = "Digitakt"
port = "digitakt"
channel = 10
clock = true
clock_advance_ms = 5.0
program_lead_ms = 300.0

[[machine]]
name = "MC"
port = "model:cycles"
channel = 10
clock = true
clock_advance_ms = 5.0
program_lead_ms = 300.0
release_retrig = true

# [[machine]]
# name = "Synthe"
# port = "synthe"
# channel = 10
# patches = { Pakela = 0, AgeIdiot = 1, Calliope = 5 }

# Suiveurs : applications pilotées en tontonOSC (doc/tonton-osc.md), comme
# un rack de VST ou la scéno. Dans les `part(…, { … })`, un nom qui n'est pas
# une machine ci-dessus est un emplacement d'un suiveur, et sa valeur un nom
# que le suiveur connaît (un patch, un programme de visuels…).
#
# address : où le suiveur écoute l'OSC (UDP)
# lead_ms : avance sur le son (changements et position) : sa latence
# slots   : ses emplacements (sans tenir compte de la casse)
#
# [followers.Rack]
# address = "127.0.0.1:9000"
# lead_ms = 30.0
# slots = ["ORGUES", "MAZ"]
"#;

/// Profil de salle intégré, pris s'il n'y a pas de `venue/default.toml`.
/// Modèle à copier pour en écrire un.
pub const DEFAULT_VENUE: &str = r#"# Profil de salle : bus logiques → sorties du profil matériel.
# Choisi par `--venue <nom>` (venue/<nom>.toml), sinon venue/default.toml.
#
# side : "mono" (défaut, (G+D)/2), "l" ou "r" (un côté d'un bus stéréo).

name = "default"

[map]
"bus.main" = [{ out = "out_l", side = "l" }, { out = "out_r", side = "r" }]
"#;

// ── Profil matériel ─────────────────────────────────────────────────────────

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Hardware {
    #[serde(default)]
    pub name: String,
    /// Salle prise sans `--venue` (sinon `venue/default.toml`) : un profil
    /// aux sorties différentes de la scène porte la sienne.
    pub venue: Option<String>,
    #[serde(default)]
    pub audio: Audio,
    #[serde(default)]
    pub sources: BTreeMap<String, Source>,
    #[serde(default)]
    pub default_routing: BTreeMap<String, String>,
    #[serde(default, rename = "machine")]
    pub machines: Vec<Machine>,
    /// Suiveurs pilotés en tontonOSC, par nom (`[followers.<nom>]`).
    #[serde(default)]
    pub followers: BTreeMap<String, Follower>,
}

/// `[followers.<nom>]` : une application qui suit tlm en tontonOSC
/// (`doc/tonton-osc.md`).
#[derive(Clone, Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Follower {
    /// Où elle écoute (UDP), ex. `127.0.0.1:9000`.
    pub address: String,
    /// Avance des messages sur le son : sa latence (changement de patch,
    /// retard vidéo).
    #[serde(default)]
    pub lead_ms: f64,
    /// Ses emplacements : les noms des `part(…, { … })` qui lui reviennent.
    pub slots: Vec<String>,
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Audio {
    #[serde(default = "default_client")]
    pub client_name: String,
    #[serde(default)]
    pub inputs: BTreeMap<String, AudioPort>,
    #[serde(default)]
    pub outputs: BTreeMap<String, AudioPort>,
}

impl Default for Audio {
    fn default() -> Self {
        Self { client_name: default_client(), inputs: BTreeMap::new(), outputs: BTreeMap::new() }
    }
}

fn default_client() -> String {
    "tontonLiveMachine".into()
}

#[derive(Clone, Debug, Default, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct AudioPort {
    /// Regex sur les noms de ports PipeWire.
    pub port: Option<String>,
    /// N-ième port physique (à partir de 1).
    pub physical: Option<usize>,
    /// Sortie seulement : la sortie par défaut du système (celle de
    /// PipeWire), sur ses deux premiers canaux (G et D).
    #[serde(default)]
    pub default: bool,
    #[serde(default)]
    pub gain_db: f32,
}

/// Où relier un port audio.
#[derive(Clone, Debug, PartialEq)]
pub enum Connect {
    Regex(String),
    Physical(usize),
    /// La sortie par défaut du système.
    Default,
}

impl AudioPort {
    pub fn connect(&self) -> Option<Connect> {
        match (&self.port, self.physical, self.default) {
            (Some(re), None, false) => Some(Connect::Regex(re.clone())),
            (None, Some(n), false) if n >= 1 => Some(Connect::Physical(n)),
            (None, None, true) => Some(Connect::Default),
            _ => None,
        }
    }
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Source {
    /// Entrée audio de `[audio.inputs]`.
    pub input: Option<String>,
    /// Source interne (seule possible : `strudel`).
    pub internal: Option<String>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ProgramIssue {
    /// Machine absente du profil matériel.
    UnknownMachine,
    /// Ni patch connu, ni pattern Elektron, ni numéro.
    UnknownProgram,
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Machine {
    pub name: String,
    pub port: String,
    pub channel: u8,
    #[serde(default)]
    pub clock: bool,
    #[serde(default)]
    pub clock_advance_ms: f64,
    #[serde(default = "default_lead")]
    pub program_lead_ms: f64,
    #[serde(default)]
    pub release_retrig: bool,
    #[serde(default)]
    pub patches: BTreeMap<String, u8>,
}

fn default_lead() -> f64 {
    300.0
}

/// Fichier d'un profil : un chemin `.toml`, ou un nom cherché dans
/// `<data>/<dir>/`.
fn profile_path(data: &Path, dir: &str, name: &str) -> PathBuf {
    let path = PathBuf::from(name);
    if path.extension().is_some_and(|e| e == "toml") { path } else { data.join(dir).join(format!("{name}.toml")) }
}

fn read<T: serde::de::DeserializeOwned>(path: &Path) -> Result<T> {
    let text = std::fs::read_to_string(path).with_context(|| format!("lecture de {}", path.display()))?;
    toml::from_str(&text).with_context(|| format!("{}", path.display()))
}

impl Hardware {
    /// Lit le profil `name` (sinon `hardware/default.toml`, sinon le profil
    /// intégré) et le vérifie.
    pub fn load(data: &Path, name: Option<&str>) -> Result<Self> {
        let path = profile_path(data, HARDWARE_DIR, name.unwrap_or(DEFAULT_NAME));
        let mut hardware = if path.exists() {
            read::<Self>(&path)?
        } else if let Some(name) = name {
            bail!("profil matériel {name:?} introuvable ({})", path.display());
        } else if data.join(LEGACY_SETUP).exists() {
            bail!(
                "{} n'est plus lu : ses [[machine]] vont dans {} (modèle : `profile::DEFAULT_HARDWARE`, doc/live-setup.md §12)",
                data.join(LEGACY_SETUP).display(),
                path.display()
            );
        } else {
            Self::builtin()
        };
        if hardware.name.is_empty() {
            hardware.name = path.file_stem().map_or_else(|| DEFAULT_NAME.into(), |s| s.to_string_lossy().into_owned());
        }
        hardware.check().with_context(|| format!("profil matériel {}", hardware.name))?;
        Ok(hardware)
    }

    /// Sans fichier : stéréo sur les deux premières sorties physiques.
    pub fn builtin() -> Self {
        let mut hardware: Self = toml::from_str(DEFAULT_HARDWARE).expect("profil intégré");
        hardware.name = "intégré".into();
        hardware.machines.clear();
        hardware
    }

    fn check(&self) -> Result<()> {
        for (name, port) in self.audio.inputs.iter().chain(&self.audio.outputs) {
            match port.connect() {
                Some(Connect::Regex(re)) => {
                    regex::Regex::new(&re).with_context(|| format!("port {name} : regex {re:?}"))?;
                }
                Some(Connect::Physical(_)) => {}
                Some(Connect::Default) if self.audio.inputs.contains_key(name) => {
                    bail!("entrée {name} : `default = true` est réservé aux sorties")
                }
                Some(Connect::Default) => {}
                None => bail!("port {name} : il faut un seul de `port = \"regex\"`, `physical = n` (n ≥ 1) ou `default = true`"),
            }
        }
        for (name, source) in &self.sources {
            match (&source.input, &source.internal) {
                (Some(input), None) if self.audio.inputs.contains_key(input) => {}
                (Some(input), None) => bail!("source {name} : entrée {input:?} absente de [audio.inputs]"),
                (None, Some(internal)) if internal == INTERNAL => {}
                (None, Some(internal)) => bail!("source {name} : source interne {internal:?} inconnue (seule : {INTERNAL:?})"),
                _ => bail!("source {name} : il faut soit `input`, soit `internal`"),
            }
        }
        for input in self.audio.inputs.keys() {
            let users: Vec<&String> =
                self.sources.iter().filter(|(_, s)| s.input.as_ref() == Some(input)).map(|(n, _)| n).collect();
            if users.len() > 1 {
                bail!("entrée {input} : plusieurs sources ({})", users.iter().map(|s| s.as_str()).collect::<Vec<_>>().join(", "));
            }
        }
        if self.sources.values().filter(|s| s.internal.is_some()).count() > 1 {
            bail!("la source interne {INTERNAL:?} est déclarée deux fois");
        }
        for source in self.default_routing.keys() {
            // La source interne existe toujours, déclarée ou non.
            if source != INTERNAL && !self.sources.contains_key(source) {
                bail!("[default_routing] : source {source:?} absente de [sources]");
            }
        }
        for (i, m) in self.machines.iter().enumerate() {
            if self.machines[..i].iter().any(|o| o.name.eq_ignore_ascii_case(&m.name)) {
                bail!("machine {} déclarée deux fois", m.name);
            }
        }
        let mut slots: Vec<(&str, &str)> = Vec::new();
        for (name, f) in &self.followers {
            f.address
                .parse::<std::net::SocketAddr>()
                .with_context(|| format!("[followers.{name}] : adresse {:?} (attendu : \"127.0.0.1:9000\")", f.address))?;
            if !(0.0..=2000.0).contains(&f.lead_ms) {
                bail!("[followers.{name}] : lead_ms {} hors de 0…2000", f.lead_ms);
            }
            if f.slots.is_empty() {
                bail!("[followers.{name}] : aucun emplacement (slots)");
            }
            for slot in &f.slots {
                if self.machine(slot).is_some() {
                    bail!("[followers.{name}] : l'emplacement {slot} est aussi une machine");
                }
                if let Some((other, _)) = slots.iter().find(|(_, s)| s.eq_ignore_ascii_case(slot)) {
                    bail!("[followers.{name}] : l'emplacement {slot} est déjà à {other}");
                }
                slots.push((name, slot));
            }
        }
        Ok(())
    }

    /// Indice de la machine (insensible à la casse).
    pub fn machine(&self, name: &str) -> Option<usize> {
        self.machines.iter().position(|m| m.name.eq_ignore_ascii_case(name))
    }

    /// Emplacement d'un suiveur, tel qu'écrit dans le profil (insensible à
    /// la casse).
    pub fn slot(&self, name: &str) -> Option<&str> {
        self.followers.values().flat_map(|f| &f.slots).find(|s| s.eq_ignore_ascii_case(name)).map(String::as_str)
    }

    /// Program change pour `value` (patch, pattern Elektron ou numéro) sur la
    /// machine `machine` ; la sortie du moteur est l'indice de la machine.
    pub fn program_change(&self, machine: &str, value: &str) -> Result<ProgramChange, ProgramIssue> {
        let m = self.machine(machine).ok_or(ProgramIssue::UnknownMachine)?;
        let config = &self.machines[m];
        let program = config.program(value).ok_or(ProgramIssue::UnknownProgram)?;
        Ok(ProgramChange { output: m as u8, channel: config.channel.clamp(1, 16) - 1, program })
    }
}

/// Numéro de program change d'un pattern Elektron : A01 → 0 … H16 → 127.
pub fn program_of(code: &str) -> Option<u8> {
    let mut chars = code.chars();
    let bank = chars.next()?.to_ascii_uppercase();
    let number: u8 = chars.as_str().parse().ok()?;
    if !('A'..='H').contains(&bank) || !(1..=16).contains(&number) {
        return None;
    }
    Some((bank as u8 - b'A') * 16 + number - 1)
}

impl Machine {
    /// Numéro de program d'une valeur de song : nom de patch, pattern
    /// Elektron (A01…H16) ou numéro (0-127).
    pub fn program(&self, value: &str) -> Option<u8> {
        self.patches
            .get(value)
            .copied()
            .or_else(|| program_of(value))
            .or_else(|| value.parse().ok().filter(|p| *p < 128))
    }
}

// ── Profil de salle ─────────────────────────────────────────────────────────

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Venue {
    #[serde(default)]
    pub name: String,
    /// Bus logique → envois vers les sorties.
    #[serde(default)]
    pub map: BTreeMap<String, Vec<Send>>,
}

#[derive(Debug, Deserialize)]
#[serde(deny_unknown_fields)]
pub struct Send {
    pub out: String,
    #[serde(default)]
    pub gain_db: f32,
    #[serde(default)]
    pub side: Side,
}

/// Ce qu'une sortie mono prend d'un bus stéréo.
#[derive(Clone, Copy, Debug, Default, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "lowercase")]
pub enum Side {
    /// (G + D) / 2.
    #[default]
    Mono,
    L,
    R,
}

impl Venue {
    /// Lit le profil `name`, sinon la salle du profil matériel, sinon
    /// `venue/default.toml`. Le profil matériel intégré a sa salle intégrée.
    pub fn load(data: &Path, name: Option<&str>, hardware: &Hardware) -> Result<Self> {
        let name = name.or(hardware.venue.as_deref());
        let path = profile_path(data, VENUE_DIR, name.unwrap_or(DEFAULT_NAME));
        let mut venue = if path.exists() {
            read::<Self>(&path)?
        } else if name.is_none() && hardware.audio.outputs.keys().eq(Hardware::builtin().audio.outputs.keys()) {
            Self::builtin()
        } else {
            bail!("profil de salle introuvable ({}) : `--venue <nom>` ou {}/{DEFAULT_NAME}.toml", path.display(), VENUE_DIR);
        };
        if venue.name.is_empty() {
            venue.name = path.file_stem().map_or_else(|| DEFAULT_NAME.into(), |s| s.to_string_lossy().into_owned());
        }
        Ok(venue)
    }

    pub fn builtin() -> Self {
        let mut venue: Self = toml::from_str(DEFAULT_VENUE).expect("salle intégrée");
        venue.name = "intégrée".into();
        venue
    }
}

// ── Mixage : ce que reçoit chaque sortie ────────────────────────────────────

/// `kick` ou `bus.kick` → `bus.kick`.
pub fn bus_name(name: &str) -> String {
    if name.starts_with("bus.") { name.to_string() } else { format!("bus.{name}") }
}

/// Les bus de mix du moteur, pour traduire les noms du morceau.
#[derive(Clone, Debug, Default)]
pub struct Buses {
    /// Noms complets (`bus.kick`), dans l'ordre des bus du moteur. Vide : un
    /// seul bus, qui prend tout (rendu en WAV).
    pub names: Vec<String>,
    /// Bus du son de tlm quand le morceau ne dit rien.
    pub default_lane: u8,
    /// Sources neutres branchées sur une entrée : nom → indice d'entrée.
    pub sources: Vec<(String, usize)>,
    /// Bus de chaque entrée quand le morceau ne dit rien ([`NO_LANE`]).
    pub input_lanes: Vec<u8>,
}

impl Buses {
    /// Bus d'un nom du morceau (`kick` ou `bus.kick`).
    pub fn lane(&self, name: &str) -> Option<u8> {
        let name = bus_name(name);
        self.names.iter().position(|n| *n == name).map(|i| i as u8)
    }

    /// Entrée d'une source neutre (`cycles.r`).
    pub fn input(&self, source: &str) -> Option<usize> {
        self.sources.iter().find(|(s, _)| s == source).map(|(_, i)| *i)
    }
}

/// Ports et gains calculés depuis les deux profils, prêts pour l'hôte audio.
#[derive(Debug)]
pub struct Routing {
    /// Entrées audio, dans l'ordre des entrées du moteur.
    pub inputs: Vec<(String, Connect)>,
    pub outputs: Vec<(String, Connect)>,
    pub buses: Buses,
    /// Par sortie : gains linéaires de [bus 0 G, bus 0 D, bus 1 G, …].
    pub gains: Vec<Vec<f32>>,
    /// Par sortie : les bus que la salle y envoie.
    pub sent: Vec<Vec<u8>>,
    /// Sources sans bus, bus sans sortie… : à afficher.
    pub warnings: Vec<String>,
}

pub fn db_to_gain(db: f32) -> f32 {
    10f32.powf(db / 20.0)
}

/// Bus sans sortie, pour ce qui n'est routé nulle part.
const NOWHERE: &str = "(nulle part)";

impl Routing {
    pub fn new(hardware: &Hardware, venue: &Venue) -> Result<Self> {
        let outputs: Vec<&String> = hardware.audio.outputs.keys().collect();
        let inputs: Vec<&String> = hardware.audio.inputs.keys().collect();
        let map: BTreeMap<String, &Vec<Send>> = venue.map.iter().map(|(b, s)| (bus_name(b), s)).collect();
        for (bus, sends) in &map {
            for send in sends.iter() {
                if !hardware.audio.outputs.contains_key(&send.out) {
                    bail!(
                        "salle {} : {bus} → sortie {:?} absente du profil matériel {} ({})",
                        venue.name,
                        send.out,
                        hardware.name,
                        outputs.iter().map(|s| s.as_str()).collect::<Vec<_>>().join(", ")
                    );
                }
            }
        }
        let mut warnings = Vec::new();
        // Les bus : ceux de la salle, puis ceux où le matériel route sans
        // que la salle les envoie quelque part.
        let mut names: Vec<String> = map.keys().cloned().collect();
        for bus in hardware.default_routing.values().map(|b| bus_name(b)) {
            if !names.contains(&bus) {
                warnings.push(format!("{bus} n'a pas de sortie dans la salle {} : pas entendu", venue.name));
                names.push(bus);
            }
        }
        let lane = |names: &mut Vec<String>, bus: Option<String>| -> u8 {
            let bus = bus.unwrap_or_else(|| NOWHERE.into());
            match names.iter().position(|n| *n == bus) {
                Some(i) => i as u8,
                None => {
                    names.push(bus);
                    (names.len() - 1) as u8
                }
            }
        };
        let internal = hardware.default_routing.get(INTERNAL).map(|b| bus_name(b));
        if internal.is_none() {
            warnings.push(format!("[default_routing] sans {INTERNAL:?} : le son de tlm n'est pas entendu"));
        }
        let default_lane = lane(&mut names, internal);
        let mut sources = Vec::new();
        let mut input_lanes = vec![NO_LANE; inputs.len()];
        for (name, source) in &hardware.sources {
            let Some(input) = &source.input else { continue };
            let i = inputs.iter().position(|n| *n == input).expect("vérifié au chargement");
            sources.push((name.clone(), i));
            match hardware.default_routing.get(name) {
                Some(bus) => input_lanes[i] = lane(&mut names, Some(bus_name(bus))),
                None => warnings.push(format!("source {name} sans bus par défaut : entendue seulement si le morceau la route")),
            }
        }
        if names.len() > LANES {
            bail!("{} bus de mix ({}), {LANES} au plus", names.len(), names.join(", "));
        }
        let mut gains = vec![vec![0f32; 2 * names.len()]; outputs.len()];
        let mut sent = vec![Vec::new(); outputs.len()];
        for (b, bus) in names.iter().enumerate() {
            for send in map.get(bus).map_or(&[][..], |s| s.as_slice()) {
                let o = outputs.iter().position(|n| **n == send.out).expect("vérifié plus haut");
                if !sent[o].contains(&(b as u8)) {
                    sent[o].push(b as u8);
                }
                let g = db_to_gain(send.gain_db + hardware.audio.outputs[&send.out].gain_db);
                let row = &mut gains[o];
                match send.side {
                    Side::Mono => {
                        row[2 * b] += 0.5 * g;
                        row[2 * b + 1] += 0.5 * g;
                    }
                    Side::L => row[2 * b] += g,
                    Side::R => row[2 * b + 1] += g,
                }
            }
        }
        for (name, port) in &hardware.audio.inputs {
            if port.gain_db != 0.0 {
                warnings.push(format!("entrée {name} : gain_db ignoré (seules les sorties ont un gain)"));
            }
        }
        let ports = |m: &BTreeMap<String, AudioPort>| {
            m.iter().map(|(n, p)| (n.clone(), p.connect().expect("vérifié au chargement"))).collect()
        };
        Ok(Self {
            inputs: ports(&hardware.audio.inputs),
            outputs: ports(&hardware.audio.outputs),
            buses: Buses { names, default_lane, sources, input_lanes },
            gains,
            sent,
            warnings,
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn elektron_pattern_codes_are_programs() {
        assert_eq!(program_of("A01"), Some(0));
        assert_eq!(program_of("A16"), Some(15));
        assert_eq!(program_of("B01"), Some(16));
        assert_eq!(program_of("f10"), Some(89));
        assert_eq!(program_of("H16"), Some(127));
        assert_eq!(program_of("I01"), None);
        assert_eq!(program_of("A17"), None);
        assert_eq!(program_of("A00"), None);
    }

    #[test]
    fn default_profiles_parse_and_resolve_programs() {
        let mut hardware: Hardware = toml::from_str(DEFAULT_HARDWARE).unwrap();
        hardware.check().unwrap();
        assert_eq!(hardware.machines.len(), 2);
        assert_eq!(hardware.machine("digitakt"), Some(0));
        let dt = &hardware.machines[0];
        assert!(dt.clock);
        assert_eq!(dt.program("F10"), Some(89));
        assert_eq!(dt.program("12"), Some(12));
        assert_eq!(dt.program("Calliope"), None);
        hardware.machines[1].patches.insert("Calliope".into(), 5);
        assert_eq!(hardware.machines[1].program("Calliope"), Some(5));
        assert!(hardware.followers.is_empty());
        let followers = "[followers.Rack]\naddress = \"127.0.0.1:9000\"\nslots = [\"ORGUES\", \"MAZ\"]\n\
                         [followers.Sceno]\naddress = \"127.0.0.1:9001\"\nlead_ms = 80\nslots = [\"Sceno\"]";
        let mut with: Hardware = toml::from_str(followers).unwrap();
        with.check().unwrap();
        assert_eq!(with.followers["Rack"].lead_ms, 0.0);
        assert_eq!(with.slot("orgues"), Some("ORGUES"));
        assert_eq!(with.slot("Digitakt"), None);
        with.followers.get_mut("Sceno").unwrap().slots.push("maz".into());
        assert!(with.check().unwrap_err().to_string().contains("déjà à Rack"));
        with.followers.get_mut("Sceno").unwrap().slots.pop();
        with.followers.get_mut("Rack").unwrap().address = "localhost".into();
        assert!(with.check().is_err());

        let routing = Routing::new(&hardware, &Venue::builtin()).unwrap();
        assert_eq!(routing.outputs, [("out_l".into(), Connect::Physical(1)), ("out_r".into(), Connect::Physical(2))]);
        assert_eq!(routing.gains, [vec![1.0, 0.0], vec![0.0, 1.0]]);
        assert!(routing.warnings.is_empty());
    }

    #[test]
    fn stage_routing_sums_buses_with_gains() {
        let hardware: Hardware = toml::from_str(
            r#"
            [audio.inputs]
            cycles_l = { port = "capture_AUX2" }
            cycles_r = { port = "capture_AUX3" }
            [audio.outputs]
            out1 = { port = "playback_AUX0" }
            out2 = { port = "playback_AUX1", gain_db = 6.0 }
            [sources]
            "cycles.l" = { input = "cycles_l" }
            "cycles.r" = { input = "cycles_r" }
            "strudel" = { internal = "strudel" }
            [default_routing]
            "cycles.l" = "bus.kick"
            "cycles.r" = "bus.bass"
            "strudel" = "bus.midhigh"
            "#,
        )
        .unwrap();
        hardware.check().unwrap();
        // Deux voies : grave sur out1, le reste sur out2 (calibrée à +6 dB).
        let venue: Venue = toml::from_str(
            r#"
            [map]
            "bus.kick" = [{ out = "out1", gain_db = -6.0 }]
            "bus.bass" = [{ out = "out1", gain_db = -6.0 }]
            "bus.midhigh" = [{ out = "out2", gain_db = -6.0 }]
            "#,
        )
        .unwrap();
        let routing = Routing::new(&hardware, &venue).unwrap();
        let half = db_to_gain(-6.0);
        let close = |a: &[f32], b: &[f32]| a.iter().zip(b).all(|(x, y)| (x - y).abs() < 1e-6);
        let b = &routing.buses;
        assert_eq!(b.names, ["bus.bass", "bus.kick", "bus.midhigh"]);
        assert_eq!((b.default_lane, b.input_lanes.as_slice()), (2, &[1, 0][..]));
        assert_eq!((b.lane("kick"), b.lane("bus.kick"), b.lane("x"), b.input("cycles.r")), (Some(1), Some(1), None, Some(1)));
        let q = 0.5 * half;
        assert!(close(&routing.gains[0], &[q, q, q, q, 0.0, 0.0]));
        assert!(close(&routing.gains[1], &[0.0, 0.0, 0.0, 0.0, 0.5, 0.5]));

        // La salle du profil matériel, sauf `--venue`.
        let mut stereo = hardware;
        stereo.venue = Some("ailleurs/stereo.toml".into());
        let err = |name| Venue::load(Path::new("."), name, &stereo).unwrap_err().to_string();
        assert!(err(None).contains("ailleurs/stereo.toml"));
        assert!(err(Some("scene")).contains("venue/scene.toml"));
        let hardware = stereo;

        let missing: Venue = toml::from_str(r#"map = { "bus.kick" = [{ out = "out3" }] }"#).unwrap();
        assert!(Routing::new(&hardware, &missing).is_err());
        let partial: Venue = toml::from_str(r#"map = { "bus.kick" = [{ out = "out1" }] }"#).unwrap();
        assert_eq!(Routing::new(&hardware, &partial).unwrap().warnings.len(), 2);
    }

    #[test]
    fn an_output_can_follow_the_system_default() {
        let hardware: Hardware = toml::from_str("venue = \"mono\"\n[audio.outputs]\nout1 = { default = true }").unwrap();
        hardware.check().unwrap();
        let mono: Venue = toml::from_str(r#"map = { "bus.main" = [{ out = "out1" }] }"#).unwrap();
        let routing = Routing::new(&hardware, &mono).unwrap();
        assert_eq!(routing.outputs, [("out1".into(), Connect::Default)]);
        assert_eq!(routing.gains[0][..2], [0.5, 0.5]);
    }

    #[test]
    fn bad_profiles_are_refused() {
        for text in [
            r#"[audio.outputs]
               a = { port = "x", physical = 1 }"#,
            r#"[audio.outputs]
               a = { port = "(" }"#,
            r#"[audio.outputs]
               a = { physical = 1, default = true }"#,
            r#"[audio.inputs]
               a = { default = true }"#,
            r#"[sources]
               x = { input = "absente" }"#,
            r#"[default_routing]
               x = "bus.main""#,
            r#"[[machine]]
               name = "MC"
               port = "a"
               channel = 1
               [[machine]]
               name = "mc"
               port = "b"
               channel = 2"#,
        ] {
            let hardware: Hardware = toml::from_str(text).unwrap();
            assert!(hardware.check().is_err(), "{text}");
        }
    }
}
