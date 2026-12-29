//! Manette USB au format SNES pour `tlm live` (interface joystick de Linux,
//! `/dev/input/by-id/*-joystick`).
//!
//! Lue dans son propre fil : chaque appui devient un [`Button`], envoyé à
//! l'écran qui le traite comme une touche. Débranchée, la manette est
//! recherchée toutes les secondes : on peut la rebrancher en plein set.

use std::fs::File;
use std::io::Read;
use std::path::PathBuf;
use std::sync::mpsc::Sender;
use std::time::Duration;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Button {
    Up,
    Down,
    Left,
    Right,
    A,
    B,
    X,
    Y,
    L,
    R,
    Select,
    Start,
}

/// Numéros des boutons des manettes SNES USB génériques (081f:e401) : ceux
/// que RetroArch leur connaît.
const BUTTONS: [(u8, Button); 8] = [
    (0, Button::X),
    (1, Button::A),
    (2, Button::B),
    (3, Button::Y),
    (4, Button::L),
    (5, Button::R),
    (8, Button::Select),
    (9, Button::Start),
];

const JS_EVENT_BUTTON: u8 = 0x01;
const JS_EVENT_AXIS: u8 = 0x02;
/// L'état initial que le noyau envoie à l'ouverture : pas un appui.
const JS_EVENT_INIT: u8 = 0x80;
/// Au-delà, la croix est enfoncée (les axes vont de −32767 à 32767).
const AXIS_PRESSED: i16 = 16384;

/// Un événement de `/dev/input/js*` : temps (ms), valeur, type, numéro.
fn decode(e: &[u8; 8]) -> Option<(u8, i16, u8)> {
    let value = i16::from_le_bytes([e[4], e[5]]);
    (e[6] & JS_EVENT_INIT == 0).then_some((e[6], value, e[7]))
}

/// Croix : axe 0 gauche-droite, axe 1 haut-bas. Un appui par passage du
/// centre à un côté ; `held` retient le côté tenu de chaque axe.
fn button(kind: u8, value: i16, number: u8, held: &mut [i8; 2]) -> Option<Button> {
    match kind {
        JS_EVENT_BUTTON if value == 1 => {
            BUTTONS.iter().find(|(n, _)| *n == number).map(|(_, b)| *b)
        }
        JS_EVENT_AXIS if number < 2 => {
            let side = if value <= -AXIS_PRESSED {
                -1
            } else if value >= AXIS_PRESSED {
                1
            } else {
                0
            };
            let was = std::mem::replace(&mut held[number as usize], side);
            match (number, side) {
                _ if side == was => None,
                (0, -1) => Some(Button::Left),
                (0, 1) => Some(Button::Right),
                (1, -1) => Some(Button::Up),
                (1, 1) => Some(Button::Down),
                _ => None,
            }
        }
        _ => None,
    }
}

fn find() -> Option<PathBuf> {
    let mut found: Vec<PathBuf> = std::fs::read_dir("/dev/input/by-id")
        .ok()?
        .filter_map(|e| e.ok().map(|e| e.path()))
        .filter(|p| {
            p.file_name()
                .and_then(|n| n.to_str())
                .is_some_and(|n| n.ends_with("-joystick") && !n.ends_with("-event-joystick"))
        })
        .collect();
    found.sort();
    found.into_iter().next()
}

/// Nom lisible : `usb-081f_USB_gamepad-joystick` → `USB gamepad`.
fn label(path: &std::path::Path) -> String {
    let name = path
        .file_name()
        .and_then(|n| n.to_str())
        .unwrap_or("manette");
    let name = name
        .strip_prefix("usb-")
        .unwrap_or(name)
        .strip_suffix("-joystick")
        .unwrap_or(name);
    let name = name.split_once('_').map_or(name, |(_, rest)| rest);
    name.replace('_', " ")
}

/// Lit la manette sans fin, dans un fil à part. `log` dit les branchements.
pub fn spawn(buttons: Sender<Button>, log: impl Fn(bool, String) + Send + 'static) {
    std::thread::spawn(move || {
        let mut absent_said = false;
        loop {
            let Some(path) = find() else {
                absent_said = true;
                std::thread::sleep(Duration::from_secs(1));
                continue;
            };
            let name = label(&path);
            let mut file = match File::open(&path) {
                Ok(f) => f,
                Err(e) => {
                    if !absent_said {
                        log(false, format!("manette {name} : {e}"));
                    }
                    absent_said = true;
                    std::thread::sleep(Duration::from_secs(1));
                    continue;
                }
            };
            log(true, format!("manette {name} branchée"));
            absent_said = false;
            let mut held = [0i8; 2];
            let mut event = [0u8; 8];
            while file.read_exact(&mut event).is_ok() {
                if let Some((kind, value, number)) = decode(&event)
                    && let Some(b) = button(kind, value, number, &mut held)
                    && buttons.send(b).is_err()
                {
                    return;
                }
            }
            log(false, format!("manette {name} débranchée"));
            std::thread::sleep(Duration::from_secs(1));
        }
    });
}

#[cfg(test)]
mod tests {
    use super::*;

    fn event(value: i16, kind: u8, number: u8) -> [u8; 8] {
        let v = value.to_le_bytes();
        [0, 0, 0, 0, v[0], v[1], kind, number]
    }

    #[test]
    fn buttons_and_cross_become_presses() {
        let mut held = [0; 2];
        let mut press = |e: [u8; 8]| decode(&e).and_then(|(k, v, n)| button(k, v, n, &mut held));
        assert_eq!(press(event(1, JS_EVENT_BUTTON, 9)), Some(Button::Start));
        assert_eq!(
            press(event(0, JS_EVENT_BUTTON, 9)),
            None,
            "relâcher n'est pas un appui"
        );
        assert_eq!(
            press(event(1, JS_EVENT_BUTTON | JS_EVENT_INIT, 1)),
            None,
            "état initial ignoré"
        );
        assert_eq!(press(event(-32767, JS_EVENT_AXIS, 1)), Some(Button::Up));
        assert_eq!(
            press(event(-32767, JS_EVENT_AXIS, 1)),
            None,
            "tenu : un seul appui"
        );
        assert_eq!(press(event(0, JS_EVENT_AXIS, 1)), None);
        assert_eq!(press(event(32767, JS_EVENT_AXIS, 1)), Some(Button::Down));
        assert_eq!(press(event(32767, JS_EVENT_AXIS, 0)), Some(Button::Right));
        assert_eq!(
            press(event(-32767, JS_EVENT_AXIS, 0)),
            Some(Button::Left),
            "d'un côté à l'autre"
        );
    }

    #[test]
    fn label_is_readable() {
        assert_eq!(
            label(std::path::Path::new(
                "/dev/input/by-id/usb-081f_USB_gamepad-joystick"
            )),
            "USB gamepad"
        );
    }
}
