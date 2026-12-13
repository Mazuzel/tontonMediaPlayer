//! Profils de scène (`doc/live-setup.md` §12) chargés au démarrage : ports
//! audio, gains de sortie, machines MIDI. Jamais rechargés pendant le jeu.

use std::path::Path;

use anyhow::Result;
use tlm_core::Engine;
use tlm_host_jack::{AudioPort, Connections, Host, MidiPort, Running, Target};
use tlm_project::profile::{Connect, Hardware, Routing, Venue};

/// `--hardware` et `--venue`, communs aux commandes qui jouent.
#[derive(clap::Args, Clone, Debug, Default)]
pub(crate) struct StageArgs {
    /// Profil matériel : nom (data/hardware/<nom>.toml) ou chemin. Par
    /// défaut data/hardware/default.toml, sinon stéréo sur les deux premières
    /// sorties physiques, sans machine.
    #[arg(long)]
    pub hardware: Option<String>,
    /// Profil de salle : nom (data/venue/<nom>.toml) ou chemin. Par défaut
    /// data/venue/default.toml.
    #[arg(long)]
    pub venue: Option<String>,
}

/// Ce que mesure un vu-mètre.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub(crate) enum MeterKind {
    Input,
    Output,
    /// Un bus de mix, avant les gains de la salle.
    Bus,
}

pub(crate) struct Stage {
    pub hardware: Hardware,
    pub venue: Venue,
    pub routing: Routing,
}

fn target(connect: &Connect) -> Target {
    match connect {
        Connect::Regex(re) => Target::Regex(re.clone()),
        Connect::Physical(n) => Target::Physical(*n),
        Connect::Default => Target::Default,
    }
}

impl Stage {
    pub fn load(data: &Path, args: &StageArgs) -> Result<Self> {
        let hardware = Hardware::load(data, args.hardware.as_deref())?;
        let venue = Venue::load(data, args.venue.as_deref(), &hardware)?;
        let routing = Routing::new(&hardware, &venue)?;
        Ok(Self { hardware, venue, routing })
    }

    /// Bus par défaut du moteur et de ses entrées.
    pub fn configure(&self, engine: &mut Engine) {
        let buses = &self.routing.buses;
        engine.default_lane = buses.default_lane;
        for (lane, default) in engine.input_lanes.iter_mut().zip(&buses.input_lanes) {
            *lane = *default;
        }
    }

    pub fn open_host(&self) -> Result<Host> {
        Host::open(&self.hardware.audio.client_name)
    }

    /// Ports audio du profil (reliés sauf `no_audio`), une sortie MIDI par
    /// machine.
    pub fn connections(&self, no_audio: bool) -> Connections {
        let ports = |ports: &[(String, Connect)]| {
            ports.iter().map(|(name, c)| AudioPort { name: name.clone(), target: target(c) }).collect()
        };
        Connections {
            audio: !no_audio,
            inputs: ports(&self.routing.inputs),
            outputs: ports(&self.routing.outputs),
            lanes: self.routing.buses.names.len(),
            gains: self.routing.gains.clone(),
            midi: self.hardware.machines.iter().map(|m| MidiPort { name: m.name.clone(), connect_to: m.port.clone() }).collect(),
            record: false,
        }
    }

    /// Nom de chaque vu-mètre, dans l'ordre de [`Running::take_peaks`] : une
    /// entrée par sa source (`cycles.l`), une sortie par ses bus
    /// (`out1 kick+bass`), puis chaque bus de mix (`kick`).
    pub fn meter_labels(&self) -> Vec<(String, MeterKind)> {
        let routing = &self.routing;
        let inputs = routing.inputs.iter().enumerate().map(|(i, (port, _))| {
            let source = routing.buses.sources.iter().find(|(_, n)| *n == i).map_or(port.as_str(), |(s, _)| s.as_str());
            (source.to_string(), MeterKind::Input)
        });
        let outputs = routing.outputs.iter().zip(&routing.sent).map(|((port, _), sent)| {
            let buses: Vec<&str> = sent
                .iter()
                .map(|&b| routing.buses.names[b as usize].as_str())
                .map(|b| b.strip_prefix("bus.").unwrap_or(b))
                .collect();
            let label = if buses.is_empty() { port.clone() } else { format!("{port} {}", buses.join("+")) };
            (label, MeterKind::Output)
        });
        let buses = routing.buses.names.iter().map(|b| (b.strip_prefix("bus.").unwrap_or(b).to_string(), MeterKind::Bus));
        inputs.chain(outputs).chain(buses).collect()
    }

    /// « matériel X, salle Y ».
    pub fn title(&self) -> String {
        format!("matériel {}, salle {}", self.hardware.name, self.venue.name)
    }

    /// Ce qui est relié et ce qui manque, après le démarrage : (manque,
    /// ligne). Les avertissements du routage viennent en premier.
    pub fn report(&self, running: &Running) -> Vec<(bool, String)> {
        let mut lines: Vec<(bool, String)> = self.routing.warnings.iter().map(|w| (true, w.clone())).collect();
        for link in &running.audio_links {
            let arrow = if link.input { "←" } else { "→" };
            lines.push(match link.peers.as_slice() {
                [] => (true, format!("{} : aucun port ne correspond (appareil absent ?)", link.port)),
                peers => (false, format!("{} {arrow} {}", link.port, peers.join(" + "))),
            });
        }
        lines
    }
}
