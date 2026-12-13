//! MIDI sortant, horodaté à l'échantillon près dans le bloc audio.

pub const START: u8 = 0xFA;
pub const STOP: u8 = 0xFC;
pub const CLOCK: u8 = 0xF8;
/// Contrôleur « all notes off ».
pub const ALL_NOTES_OFF: u8 = 123;

/// Message court (1 à 3 octets), copiable sans allocation.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Message {
    bytes: [u8; 3],
    len: u8,
}

impl Message {
    pub const fn realtime(status: u8) -> Self {
        Self { bytes: [status, 0, 0], len: 1 }
    }

    /// `channel` de 0 à 15.
    pub const fn program_change(channel: u8, program: u8) -> Self {
        Self { bytes: [0xC0 | (channel & 0x0F), program & 0x7F, 0], len: 2 }
    }

    /// `channel` de 0 à 15.
    pub const fn note_on(channel: u8, note: u8, velocity: u8) -> Self {
        Self { bytes: [0x90 | (channel & 0x0F), note & 0x7F, velocity & 0x7F], len: 3 }
    }

    pub const fn note_off(channel: u8, note: u8) -> Self {
        Self { bytes: [0x80 | (channel & 0x0F), note & 0x7F, 0], len: 3 }
    }

    pub const fn control_change(channel: u8, control: u8, value: u8) -> Self {
        Self { bytes: [0xB0 | (channel & 0x0F), control & 0x7F, value & 0x7F], len: 3 }
    }

    /// Note-off, ou note-on de vélocité nulle.
    pub fn is_note_off(&self) -> bool {
        let [status, _, velocity] = self.bytes;
        self.len == 3 && (status & 0xF0 == 0x80 || (status & 0xF0 == 0x90 && velocity == 0))
    }

    /// (canal, note) d'un note-on de vélocité non nulle.
    pub fn note_on_key(&self) -> Option<(u8, u8)> {
        let [status, note, velocity] = self.bytes;
        (self.len == 3 && status & 0xF0 == 0x90 && velocity > 0).then_some((status & 0x0F, note))
    }

    /// (canal, note) d'un note-off.
    pub fn note_off_key(&self) -> Option<(u8, u8)> {
        self.is_note_off().then_some((self.bytes[0] & 0x0F, self.bytes[1]))
    }

    pub fn bytes(&self) -> &[u8] {
        &self.bytes[..self.len as usize]
    }

    /// Ordre d'envoi au même instant : les note-off d'abord, puis le
    /// transport, puis le reste. Une note relâchée en fin de partie l'est
    /// avant le Stop ou le tick où la machine change de pattern ; une machine
    /// démarrée reçoit ses premières notes après le Start ; une note répétée
    /// n'est pas coupée par la fin de la précédente.
    fn rank(&self) -> u8 {
        if self.is_note_off() {
            0
        } else if self.bytes[0] >= 0xF8 {
            1
        } else {
            2
        }
    }
}

/// Destination des messages d'un bloc. `port` est l'indice de la sortie (une
/// par machine), `frame` l'offset dans le bloc ; les appels arrivent dans
/// l'ordre chronologique.
pub trait MidiSink {
    fn send(&mut self, port: u8, frame: u32, message: &Message);
}

/// Pour calculer le son sans sortie MIDI (rendu hors ligne, tests).
pub struct NoMidi;

impl MidiSink for NoMidi {
    fn send(&mut self, _port: u8, _frame: u32, _message: &Message) {}
}

/// Tampon de taille fixe qui trie les messages d'un bloc avant de les envoyer,
/// par instant puis par [`Message::rank`]. À égalité, l'ordre d'ajout est
/// conservé (Stop avant Start, Start avant la première clock).
pub(crate) struct BlockEvents {
    events: [(u32, u8, Message); Self::CAPACITY],
    len: usize,
}

impl BlockEvents {
    /// Largement assez pour des blocs de quelques millisecondes ; au-delà, les
    /// messages en trop sont perdus.
    pub const CAPACITY: usize = 256;

    pub fn new() -> Self {
        Self { events: [(0, 0, Message::realtime(0)); Self::CAPACITY], len: 0 }
    }

    pub fn push(&mut self, frame: u32, port: u8, message: Message) {
        if self.len == Self::CAPACITY {
            debug_assert!(false, "trop de messages MIDI dans un bloc");
            return;
        }
        // Tri par insertion stable : il y a au plus quelques messages par bloc.
        let key = (frame, message.rank());
        let mut i = self.len;
        while i > 0 && (self.events[i - 1].0, self.events[i - 1].2.rank()) > key {
            self.events[i] = self.events[i - 1];
            i -= 1;
        }
        self.events[i] = (frame, port, message);
        self.len += 1;
    }

    pub fn flush(&mut self, sink: &mut impl MidiSink) {
        for (frame, port, message) in &self.events[..self.len] {
            sink.send(*port, *frame, message);
        }
        self.len = 0;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    struct Log(alloc::vec::Vec<(u32, u8)>);

    impl MidiSink for Log {
        fn send(&mut self, _port: u8, frame: u32, message: &Message) {
            self.0.push((frame, message.bytes()[0]));
        }
    }

    #[test]
    fn same_instant_sends_note_offs_then_transport_then_the_rest() {
        let mut events = BlockEvents::new();
        events.push(10, 0, Message::note_on(0, 60, 100));
        events.push(10, 0, Message::note_off(0, 60));
        events.push(5, 0, Message::program_change(0, 1));
        events.push(10, 0, Message::realtime(STOP));
        events.push(10, 0, Message::realtime(START));
        events.push(10, 0, Message::realtime(CLOCK));
        let mut log = Log(alloc::vec::Vec::new());
        events.flush(&mut log);
        assert_eq!(log.0, [(5, 0xC0), (10, 0x80), (10, STOP), (10, START), (10, CLOCK), (10, 0x90)]);
    }
}
