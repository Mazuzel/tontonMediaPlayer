//! tontonOSC (`doc/tonton-osc.md`) : tlm mène, des applications le suivent
//! (un rack de VST, la scéno…). Chacune garde chez elle le détail de son
//! domaine et ne connaît que des noms : un **emplacement** (`[followers]` du
//! profil matériel) prend une **valeur**, écrite dans les `part(…, { … })`.
//! Rien sur la structure des morceaux. Tourne dans le fil de contrôle, jamais
//! dans le callback JACK.
//!
//! Messages (un datagramme UDP chacun), tous idempotents :
//! - `/tonton/set` `s` emplacement, `s` valeur : au début de la partie qui la
//!   demande ;
//! - `/tonton/prepare` `s` emplacement, `s` valeurs… : celles que
//!   l'emplacement prendra dans le morceau en cours et le suivant, à tenir
//!   prêtes ;
//! - `/tonton/time` `i` en lecture, `f` bpm, `i` partie, `f` temps dans la
//!   partie, `f` longueur de la partie (0 : sans fin), `f` début de la partie
//!   dans le morceau joué dans l'ordre de `song(…)`, en secondes (là où la
//!   prennent les stems) : à chaque temps et à chaque changement. Le numéro
//!   de partie change à chaque début de partie, tours de boucle compris.
//!
//! Tout part `lead_ms` en avance, tel que ce sera entendu : la latence du
//! suiveur se compense ici seulement. Tout est renvoyé toutes les
//! [`RESEND`], ce qui rattrape un paquet perdu ou un suiveur relancé.

use std::collections::{BTreeMap, BTreeSet};
use std::net::{SocketAddr, UdpSocket};
use std::time::{Duration, Instant};

use anyhow::{Context, Result};
use tlm_core::{Position, Upcoming};
use tlm_project::profile::{self, Hardware};

/// Période du renvoi complet.
pub(crate) const RESEND: Duration = Duration::from_secs(2);

/// Emplacement → valeur.
pub(crate) type Values = BTreeMap<String, String>;

/// Ce que les suiveurs savent d'une partie.
#[derive(Clone, Debug, PartialEq)]
pub(crate) struct PartCue {
    pub bpm: f64,
    /// Longueur en temps ; `None` : sans fin.
    pub beats: Option<f64>,
    /// Début dans le morceau joué dans l'ordre, en secondes : la somme des
    /// parties d'avant (une partie sans fin compte pour 0), comme les stems
    /// ([`tlm_core::Song::offsets`]).
    pub start: f64,
    /// Valeurs cumulées depuis le début du morceau : une partie qui ne cite
    /// pas un emplacement lui laisse sa valeur.
    pub values: Values,
}

/// Les parties d'un morceau, vues des suiveurs ([`crate::conductor::Conductor::cues`]).
#[derive(Clone, Debug, Default, PartialEq)]
pub(crate) struct Cues {
    pub parts: Vec<PartCue>,
}

/// Un départ demandé : lancement `run` à l'échantillon `start`, depuis la
/// partie `from`.
#[derive(Clone, Copy, Debug)]
pub(crate) struct Transport {
    pub run: u32,
    pub start: u64,
    pub from: usize,
}

/// Ce qu'on entend à un instant.
#[derive(Clone, Copy, Debug, PartialEq)]
pub(crate) struct Heard<'a> {
    pub part: &'a PartCue,
    /// (lancement, numéro de section) : change à chaque début de partie.
    pub key: (u32, u32),
    /// Temps depuis le début de la partie.
    pub beats: f64,
    pub length: Option<f64>,
}

/// Ce qu'on entendra à l'échantillon `t` (en avance sur la position `p` du
/// moteur) : partie en cours, ou la suivante si `t` passe sa fin. `None` :
/// rien ne joue. `next` : le morceau qui enchaîne et son lancement.
pub(crate) fn heard<'a>(
    t: u64,
    rate: u32,
    transport: Option<Transport>,
    p: &Position,
    current: &'a Cues,
    next: Option<(&'a Cues, u32)>,
) -> Option<Heard<'a>> {
    let transport = transport?;
    let at = |part: &'a PartCue, key, from: u64, length| {
        let beats = t.saturating_sub(from) as f64 * part.bpm / (60.0 * rate as f64);
        Some(Heard { part, key, beats, length })
    };
    if p.run != transport.run {
        // Départ demandé, pas encore pris par le moteur.
        let part = current.parts.get(transport.from).filter(|_| t >= transport.start)?;
        return at(part, (transport.run, 0), transport.start, part.beats);
    }
    let i = p.section?;
    match (p.end.filter(|&end| t >= end), p.next) {
        (Some(end), Upcoming::Section(j)) => {
            let part = current.parts.get(j)?;
            at(part, (p.run, p.instance + 1), end, part.beats)
        }
        (Some(end), Upcoming::Song) => {
            let (cues, run) = next?;
            let part = cues.parts.first()?;
            at(part, (run, 0), end, part.beats)
        }
        (Some(_), Upcoming::End) => None,
        // Pas encore décidé (le moteur décide au moins `lead` avant la fin) :
        // la partie continue.
        _ => {
            let part = current.parts.get(i)?;
            at(part, (p.run, p.instance), p.start, p.length.map(|l| l as f64 / tlm_core::clock::PPQN as f64))
        }
    }
}

/// Valeurs de chaque emplacement dans ces morceaux.
fn prepared(slots: &[String], songs: &[&Cues]) -> BTreeMap<String, BTreeSet<String>> {
    let mut out: BTreeMap<String, BTreeSet<String>> = slots.iter().map(|s| (s.clone(), BTreeSet::new())).collect();
    for part in songs.iter().flat_map(|c| &c.parts) {
        for (slot, value) in &part.values {
            if let Some(set) = out.get_mut(slot) {
                set.insert(value.clone());
            }
        }
    }
    out
}

/// Argument d'un message OSC.
#[derive(Clone, Copy, Debug)]
pub(crate) enum Arg<'a> {
    Int(i32),
    Float(f32),
    Str(&'a str),
}

/// Chaîne OSC : terminée par un zéro, complétée à un multiple de 4 octets.
fn push_str(out: &mut Vec<u8>, s: &str) {
    out.extend_from_slice(s.as_bytes());
    out.push(0);
    while !out.len().is_multiple_of(4) {
        out.push(0);
    }
}

/// Un message OSC 1.0 : adresse, étiquettes de type, arguments.
pub(crate) fn encode(address: &str, args: &[Arg]) -> Vec<u8> {
    let mut out = Vec::with_capacity(64);
    push_str(&mut out, address);
    let tags: String = std::iter::once(',')
        .chain(args.iter().map(|a| match a {
            Arg::Int(_) => 'i',
            Arg::Float(_) => 'f',
            Arg::Str(_) => 's',
        }))
        .collect();
    push_str(&mut out, &tags);
    for arg in args {
        match arg {
            Arg::Int(i) => out.extend_from_slice(&i.to_be_bytes()),
            Arg::Float(f) => out.extend_from_slice(&f.to_be_bytes()),
            Arg::Str(s) => push_str(&mut out, s),
        }
    }
    out
}

/// Un suiveur et ce qui lui a été envoyé.
struct Follower {
    name: String,
    socket: UdpSocket,
    address: SocketAddr,
    /// Avance en échantillons.
    lead: u64,
    slots: Vec<String>,
    /// Dernière valeur envoyée de chaque emplacement.
    sent: Values,
    prepared: BTreeMap<String, BTreeSet<String>>,
    /// Partie entendue et son numéro pour le suiveur.
    part: Option<(u32, u32)>,
    serial: i32,
    /// Dernier `/tonton/time` : (en lecture, partie, temps entier).
    time: Option<(bool, i32, i64)>,
    resent: Option<Instant>,
    /// Les envois échouent (signalé une fois), depuis la dernière erreur.
    failing: bool,
    failed_at: Option<Instant>,
}

impl Follower {
    fn open(name: &str, config: &profile::Follower, rate: u32) -> Result<Self> {
        let address: SocketAddr = config.address.parse().with_context(|| format!("[followers.{name}] adresse {:?}", config.address))?;
        let local = if address.is_ipv4() { "0.0.0.0:0" } else { "[::]:0" };
        let socket = UdpSocket::bind(local).with_context(|| format!("socket UDP pour {name}"))?;
        // Connectée : un « port injoignable » (rien n'écoute) revient en
        // erreur au prochain envoi, ce qui montre le suiveur absent.
        socket.connect(address).with_context(|| format!("socket UDP vers {address}"))?;
        socket.set_nonblocking(true)?;
        Ok(Self {
            name: name.into(),
            socket,
            address,
            lead: crate::seconds_to_samples(config.lead_ms / 1000.0, rate),
            slots: config.slots.clone(),
            sent: Values::new(),
            prepared: BTreeMap::new(),
            part: None,
            serial: 0,
            time: None,
            resent: None,
            failing: false,
            failed_at: None,
        })
    }

    /// Envoie un message ; rend une ligne de journal quand l'envoi se met à
    /// échouer ou repart. Rien n'écoute : le « port injoignable » revient à
    /// l'envoi suivant, pas à chaque envoi. Le suiveur n'est donc de retour
    /// qu'après [`RECOVERED`] sans erreur (plus d'un renvoi complet).
    fn send(&mut self, address: &str, args: &[Arg]) -> Option<String> {
        match self.socket.send(&encode(address, args)) {
            Ok(_) if self.failing && self.failed_at.is_none_or(|t| t.elapsed() >= RECOVERED) => {
                self.failing = false;
                Some(format!("{} : envoi rétabli vers {}", self.name, self.address))
            }
            Ok(_) => None,
            Err(e) => {
                self.failed_at = Some(Instant::now());
                (!std::mem::replace(&mut self.failing, true)).then(|| format!("{} : envoi vers {} impossible ({e})", self.name, self.address))
            }
        }
    }

    fn update(&mut self, now: u64, rate: u32, transport: Option<Transport>, p: &Position, current: &Cues, next: Option<(&Cues, u32)>) -> Vec<String> {
        let mut log = Vec::new();
        let resend = self.resent.is_none_or(|t| t.elapsed() >= RESEND);
        if resend {
            self.resent = Some(Instant::now());
        }
        // Ce qu'il faut tenir prêt, avant tout changement.
        let songs: Vec<&Cues> = std::iter::once(current).chain(next.map(|(c, _)| c)).collect();
        let prepared = prepared(&self.slots, &songs);
        for (slot, values) in &prepared {
            if resend || self.prepared.get(slot) != Some(values) {
                let args: Vec<Arg> = std::iter::once(Arg::Str(slot)).chain(values.iter().map(|v| Arg::Str(v))).collect();
                log.extend(self.send("/tonton/prepare", &args));
            }
        }
        // Une valeur d'un morceau qui n'est plus chargé ne vaut plus : ni
        // renvoyée, ni affichée (un morceau sans valeur pour un emplacement
        // laisse le suiveur à son défaut).
        self.sent.retain(|slot, value| prepared.get(slot).is_some_and(|values| values.contains(value)));
        self.prepared = prepared;
        if resend {
            for (slot, value) in self.sent.clone() {
                log.extend(self.send("/tonton/set", &[Arg::Str(&slot), Arg::Str(&value)]));
            }
        }
        let heard = heard(now + self.lead, rate, transport, p, current, next);
        if let Some(h) = heard {
            for slot in self.slots.clone() {
                let Some(value) = h.part.values.get(&slot) else { continue };
                if self.sent.get(&slot) != Some(value) {
                    self.sent.insert(slot.clone(), value.clone());
                    log.extend(self.send("/tonton/set", &[Arg::Str(&slot), Arg::Str(value)]));
                    log.push(format!("{} : {slot} → {value}", self.name));
                }
            }
            if self.part != Some(h.key) {
                self.part = Some(h.key);
                self.serial = self.serial.wrapping_add(1);
            }
        }
        let (bpm, beats, length, start) = heard.map_or((0.0, 0.0, 0.0, 0.0), |h| (h.part.bpm, h.beats, h.length.unwrap_or(0.0), h.part.start));
        let time = (heard.is_some(), self.serial, beats.floor() as i64);
        if resend || self.time != Some(time) {
            self.time = Some(time);
            let args = [Arg::Int(time.0 as i32), Arg::Float(bpm as f32), Arg::Int(self.serial), Arg::Float(beats as f32), Arg::Float(length as f32), Arg::Float(start as f32)];
            log.extend(self.send("/tonton/time", &args));
        }
        log
    }
}

/// Ce qu'un écran montre d'un suiveur.
#[derive(Clone, Debug, Default, PartialEq)]
pub(crate) struct FollowerState {
    pub name: String,
    /// Le dernier envoi a échoué : rien n'écoute à son adresse.
    pub failing: bool,
    /// Chaque emplacement et la dernière valeur envoyée.
    pub values: Vec<(String, Option<String>)>,
}

/// Sans erreur d'envoi depuis ce temps, un suiveur absent est de retour.
const RECOVERED: Duration = Duration::from_secs(3);

/// Les suiveurs du profil matériel (aucun : rien n'est envoyé).
pub(crate) struct Followers(Vec<Follower>);

impl Followers {
    pub fn open(hardware: &Hardware, rate: u32) -> Result<Self> {
        hardware.followers.iter().map(|(name, config)| Follower::open(name, config, rate)).collect::<Result<_>>().map(Self)
    }

    /// La plus grande avance, en échantillons : le moteur doit décider de la
    /// partie suivante au moins aussi tôt.
    pub fn lead(&self) -> u64 {
        self.0.iter().map(|f| f.lead).max().unwrap_or(0)
    }

    /// Une ligne par suiveur, pour le journal.
    pub fn describe(&self) -> Vec<String> {
        self.0.iter().map(|f| format!("{} : tontonOSC vers {} ({})", f.name, f.address, f.slots.join(", "))).collect()
    }

    pub fn states(&self) -> Vec<FollowerState> {
        self.0
            .iter()
            .map(|f| FollowerState {
                name: f.name.clone(),
                failing: f.failing,
                values: f.slots.iter().map(|s| (s.clone(), f.sent.get(s).cloned())).collect(),
            })
            .collect()
    }

    /// Suit la lecture : `now` est l'échantillon du moteur, `transport` le
    /// départ en cours (`None` : arrêté), `next` le morceau qui enchaîne.
    /// Rend les lignes du journal.
    pub fn update(&mut self, now: u64, rate: u32, transport: Option<Transport>, p: &Position, current: &Cues, next: Option<(&Cues, u32)>) -> Vec<String> {
        self.0.iter_mut().flat_map(|f| f.update(now, rate, transport, p, current, next)).collect()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn part(bpm: f64, beats: Option<f64>, values: &[(&str, &str)]) -> PartCue {
        PartCue { bpm, beats, start: 0.0, values: values.iter().map(|(a, b)| (a.to_string(), b.to_string())).collect() }
    }

    #[test]
    fn osc_encoding_pads_to_four_bytes() {
        let m = encode("/tonton/set", &[Arg::Str("GTR"), Arg::Str("Clean")]);
        assert_eq!(m, b"/tonton/set\0,ss\0GTR\0Clean\0\0\0".to_vec());
        let m = encode("/x", &[Arg::Int(258), Arg::Float(1.5)]);
        assert_eq!(m, b"/x\0\0,if\0\0\0\x01\x02\x3f\xc0\0\0".to_vec());
    }

    #[test]
    fn heard_projects_ahead_across_parts_loops_and_songs() {
        let rate = 48_000;
        // 120 BPM : un temps = 24 000 échantillons.
        let cues = Cues { parts: vec![part(120.0, Some(4.0), &[("Sceno", "A")]), part(120.0, Some(8.0), &[("Sceno", "B")])] };
        let next = Cues { parts: vec![part(60.0, None, &[("Sceno", "C")])] };
        let stopped = Position::default();
        assert_eq!(heard(0, rate, None, &stopped, &cues, None), None, "arrêté");
        // Départ demandé à 100 000 depuis la partie 1, pas encore pris.
        let go = Some(Transport { run: 1, start: 100_000, from: 1 });
        assert_eq!(heard(99_999, rate, go, &stopped, &cues, None), None);
        let h = heard(124_000, rate, go, &stopped, &cues, None).unwrap();
        assert_eq!((h.part, h.key, h.beats, h.length), (&cues.parts[1], (1, 0), 1.0, Some(8.0)));
        // Partie 0 en cours (lancement 1, section 3), suivie de la 1.
        let mut p = Position {
            run: 1,
            instance: 3,
            section: Some(0),
            start: 0,
            end: Some(96_000),
            length: Some(4 * tlm_core::clock::PPQN),
            next: Upcoming::Section(1),
            looping: false,
        };
        let go = Some(Transport { run: 1, start: 0, from: 0 });
        let h = heard(48_000, rate, go, &p, &cues, None).unwrap();
        assert_eq!((h.part, h.key, h.beats, h.length), (&cues.parts[0], (1, 3), 2.0, Some(4.0)));
        let h = heard(120_000, rate, go, &p, &cues, None).unwrap();
        assert_eq!((h.part, h.key, h.beats), (&cues.parts[1], (1, 4), 1.0), "passé la fin : la suivante");
        // Tour de boucle : même partie, nouveau numéro.
        p.next = Upcoming::Section(0);
        assert_eq!(heard(96_000, rate, go, &p, &cues, None).unwrap().key, (1, 4));
        // Pas encore décidé : la partie continue.
        p.next = Upcoming::Undecided;
        assert_eq!(heard(120_000, rate, go, &p, &cues, None).unwrap().key, (1, 3));
        // Le morceau suivant enchaîne, sous son propre lancement.
        p.next = Upcoming::Song;
        let h = heard(144_000, rate, go, &p, &cues, Some((&next, 2))).unwrap();
        assert_eq!((h.part, h.key, h.beats, h.length), (&next.parts[0], (2, 0), 1.0, None));
        p.next = Upcoming::End;
        assert_eq!(heard(96_000, rate, go, &p, &cues, None), None, "fin du morceau");
    }

    #[test]
    fn prepared_gathers_each_slot_values_over_songs() {
        let a = Cues { parts: vec![part(120.0, None, &[("Sceno", "A"), ("GTR", "Clean")]), part(120.0, None, &[("Sceno", "B"), ("GTR", "Clean")])] };
        let b = Cues { parts: vec![part(120.0, None, &[("Sceno", "A")])] };
        let slots = vec!["Sceno".to_string(), "Vide".to_string()];
        let set = |v: &[&str]| v.iter().map(|s| s.to_string()).collect::<BTreeSet<_>>();
        let p = prepared(&slots, &[&a, &b]);
        assert_eq!(p, BTreeMap::from([("Sceno".into(), set(&["A", "B"])), ("Vide".into(), set(&[]))]));
    }

    #[test]
    fn follower_sends_prepare_set_and_time_ahead() {
        let listener = UdpSocket::bind("127.0.0.1:0").unwrap();
        listener.set_read_timeout(Some(Duration::from_secs(1))).unwrap();
        let config = profile::Follower { address: listener.local_addr().unwrap().to_string(), lead_ms: 500.0, slots: vec!["Sceno".into()] };
        let rate = 48_000;
        let mut f = Follower::open("Scène", &config, rate).unwrap();
        assert_eq!(f.lead, 24_000);
        let recv = || {
            let mut buf = [0u8; 512];
            let n = listener.recv(&mut buf).unwrap();
            buf[..n].to_vec()
        };
        let cues = Cues { parts: vec![part(120.0, Some(4.0), &[("Sceno", "A"), ("GTR", "x")]), PartCue { start: 2.0, ..part(120.0, Some(4.0), &[("Sceno", "B")]) }] };
        let p = Position { run: 1, section: Some(0), end: Some(96_000), length: Some(4 * tlm_core::clock::PPQN), next: Upcoming::Section(1), ..Position::default() };
        let go = Some(Transport { run: 1, start: 0, from: 0 });

        // Premier appel : tout (prepare, set, time), puis plus rien.
        assert_eq!(f.update(0, rate, go, &p, &cues, None), ["Scène : Sceno → A"]);
        assert_eq!(recv(), encode("/tonton/prepare", &[Arg::Str("Sceno"), Arg::Str("A"), Arg::Str("B")]));
        assert_eq!(recv(), encode("/tonton/set", &[Arg::Str("Sceno"), Arg::Str("A")]));
        // Entendu dans 500 ms : 1 temps.
        let time = |playing, serial, beats: f32, start: f32| {
            encode("/tonton/time", &[Arg::Int(playing), Arg::Float(120.0), Arg::Int(serial), Arg::Float(beats), Arg::Float(4.0), Arg::Float(start)])
        };
        assert_eq!(recv(), time(1, 1, 1.0, 0.0));
        assert!(f.update(1_000, rate, go, &p, &cues, None).is_empty());
        listener.set_nonblocking(true).unwrap();
        assert!(listener.recv(&mut [0u8; 64]).is_err(), "rien de neuf");
        listener.set_nonblocking(false).unwrap();
        // Temps suivant.
        f.update(24_000, rate, go, &p, &cues, None);
        assert_eq!(recv(), time(1, 1, 2.0, 0.0));
        // 500 ms avant la fin de la partie : la suivante, nouveau numéro.
        assert_eq!(f.update(72_000, rate, go, &p, &cues, None), ["Scène : Sceno → B"]);
        assert_eq!(recv(), encode("/tonton/set", &[Arg::Str("Sceno"), Arg::Str("B")]));
        // Elle commence 2 s après le début du morceau (4 temps à 120).
        assert_eq!(recv(), time(1, 2, 0.0, 2.0));
        // Arrêt : la valeur reste, le temps dit l'arrêt.
        assert!(f.update(80_000, rate, None, &p, &cues, None).is_empty());
        assert_eq!(recv(), encode("/tonton/time", &[Arg::Int(0), Arg::Float(0.0), Arg::Int(2), Arg::Float(0.0), Arg::Float(0.0), Arg::Float(0.0)]));
        // Un morceau sans scéno chargé : la valeur de l'ancien est oubliée,
        // plus renvoyée.
        let other = Cues { parts: vec![part(120.0, Some(4.0), &[("GTR", "y")])] };
        assert!(f.update(81_000, rate, None, &p, &other, None).is_empty());
        assert_eq!(recv(), encode("/tonton/prepare", &[Arg::Str("Sceno")]));
        assert!(f.sent.is_empty());
        f.resent = None;  // le renvoi périodique
        f.update(82_000, rate, None, &p, &other, None);
        assert_eq!(recv(), encode("/tonton/prepare", &[Arg::Str("Sceno")]));
        assert_eq!(recv(), encode("/tonton/time", &[Arg::Int(0), Arg::Float(0.0), Arg::Int(2), Arg::Float(0.0), Arg::Float(0.0), Arg::Float(0.0)]));
    }
}
