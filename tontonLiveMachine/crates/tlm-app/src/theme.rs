//! Couleurs et briques des écrans (`tlm live`, `tlm samples`).
//!
//! Une couleur, un sens : vert ce qui joue, ambre ce qui est armé (saut,
//! boucle, suivant), bleu le focus et les touches, magenta les stems, rouge
//! les alarmes et rien d'autre. Couleurs fixes (truecolor) : l'écran ne
//! dépend pas du thème du terminal, sauf le fond, laissé au terminal.

use ratatui::style::{Color, Modifier, Style};
use ratatui::text::{Line, Span};
use ratatui::widgets::{Block, BorderType, Borders, Padding};

/// Titres, ce qu'on doit lire d'abord.
pub const BRIGHT: Color = Color::Rgb(242, 244, 248);
pub const TEXT: Color = Color::Rgb(215, 220, 228);
/// Libellés, ce qui est secondaire.
pub const DIM: Color = Color::Rgb(107, 115, 133);
/// Ce qui est absent ou à venir.
pub const FAINT: Color = Color::Rgb(67, 74, 88);
pub const BORDER: Color = Color::Rgb(52, 59, 72);

pub const PLAY: Color = Color::Rgb(123, 216, 143);
pub const PLAY_DIM: Color = Color::Rgb(95, 184, 115);
/// Texte sur fond vert.
pub const PLAY_INK: Color = Color::Rgb(12, 26, 16);
pub const CUE: Color = Color::Rgb(240, 179, 90);
/// L'ambre éteint d'un clignotement, ou ce qui se prépare.
pub const CUE_DIM: Color = Color::Rgb(120, 92, 50);
pub const CUE_BG: Color = Color::Rgb(46, 38, 21);
pub const CUE_INK: Color = Color::Rgb(33, 22, 4);
pub const FOCUS: Color = Color::Rgb(91, 141, 239);
pub const FOCUS_INK: Color = Color::Rgb(11, 16, 32);
pub const KEY: Color = Color::Rgb(143, 176, 247);
pub const STEM: Color = Color::Rgb(199, 146, 234);
pub const STEM_DIM: Color = Color::Rgb(125, 100, 150);
pub const ALARM: Color = Color::Rgb(255, 107, 107);

/// Fonds : bandeau de transport, curseur, parties.
pub const BAND: Color = Color::Rgb(22, 26, 33);
pub const SELECTED: Color = Color::Rgb(34, 42, 56);
pub const PART: Color = Color::Rgb(27, 32, 41);
pub const PART_DONE: Color = Color::Rgb(20, 33, 26);

pub fn fg(color: Color) -> Style {
    Style::new().fg(color)
}

pub fn dim() -> Style {
    fg(DIM)
}

pub fn bold(color: Color) -> Style {
    fg(color).add_modifier(Modifier::BOLD)
}

/// Une pastille : texte foncé sur fond de couleur.
pub fn chip(text: impl Into<String>, bg: Color, ink: Color) -> Span<'static> {
    Span::styled(format!(" {} ", text.into()), Style::new().bg(bg).fg(ink).add_modifier(Modifier::BOLD))
}

/// Une pastille discrète : texte de couleur sur fond sombre de la même teinte.
pub fn soft_chip(text: impl Into<String>, color: Color, bg: Color) -> Span<'static> {
    Span::styled(format!(" {} ", text.into()), Style::new().bg(bg).fg(color).add_modifier(Modifier::BOLD))
}

/// Un panneau : cadre, étiquette en tête et, s'il y a lieu, un état à côté.
/// Le panneau actif a son cadre et son étiquette en bleu.
pub fn panel(label: &str, badge: Option<Span<'static>>, active: bool, padding: Padding) -> Block<'static> {
    let (border, tag) = if active { (FOCUS, chip(label, FOCUS, FOCUS_INK)) } else { (BORDER, chip(label, BORDER, BRIGHT)) };
    let mut title = vec![Span::styled("─", fg(border)), tag];
    if let Some(badge) = badge {
        title.extend([Span::raw(" "), badge]);
    }
    Block::new()
        .borders(Borders::ALL)
        .border_type(BorderType::Plain)
        .border_style(fg(border))
        .title(Line::from(title))
        .padding(padding)
}

/// Une ligne d'aide : chaque touche dans sa couleur, l'action en gris.
pub fn keys(items: &[(&str, &str, Color)]) -> Vec<Span<'static>> {
    let mut spans = Vec::new();
    for (i, (key, action, color)) in items.iter().enumerate() {
        if i > 0 {
            spans.push(Span::raw("   "));
        }
        spans.push(Span::styled(key.to_string(), bold(*color)));
        spans.push(Span::styled(format!(" {action}"), dim()));
    }
    spans
}
