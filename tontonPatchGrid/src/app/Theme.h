#pragma once

// Theme.h — couleurs et LookAndFeel de l'application.
//
// Utilitaire et lisible, dans l'esprit de Surge XT : gris ardoise, texte blanc,
// orange pour ce qui est actif, bordures sombres franches. Ni arrondi, ni
// dégradé, ni ombre, ni animation : contraste de scène et presque rien à
// dessiner pour le vieux matériel.

#include <algorithm>
#include <string>

#include <juce_gui_basics/juce_gui_basics.h>

namespace up::app {

// Le constructeur `juce::String(const char*)` suppose de l'ASCII : tout texte
// affiché (littéraux accentués, noms venus du modèle) passe par ici.
inline juce::String ui(const char* utf8) { return juce::String::fromUTF8(utf8); }
inline juce::String ui(const std::string& utf8) {
    return juce::String::fromUTF8(utf8.data(), static_cast<int>(utf8.size()));
}

// « 3 » ou « 3/4 » : une entrée / sortie physique, ou une paire.
inline juce::String channelsText(int channel, int count) {
    return count > 1 ? juce::String(channel) + "/" + juce::String(channel + 1) : juce::String(channel);
}

namespace theme {

inline const juce::Colour background{0xff3b3f46}; // Fond de fenêtre
inline const juce::Colour header{0xff2f3339};     // Barre d'outils, en-têtes de ligne
inline const juce::Colour panel{0xff4b5059};      // Rangée
inline const juce::Colour cell{0xff26292e};       // Cases occupées, jauges, champs
inline const juce::Colour emptyCell{0xff42474f};  // Case vide : discrète, les plugins ressortent
inline const juce::Colour button{0xff5a606a};
inline const juce::Colour outline{0xff17191c};    // Bordures
inline const juce::Colour text{0xfff4f4f4};
inline const juce::Colour textDim{0xffbac4cf};
inline const juce::Colour info{0xff8fd3ff};       // Pastilles de routage
inline const juce::Colour accent{0xffff9a1f};     // Actif
inline const juce::Colour ink{0xff17191c};        // Texte sur fond clair
inline const juce::Colour failed{0xff7a2e27};
inline const juce::Colour danger{0xffff5c4d};
inline const juce::Colour warning{0xffffb347};
inline const juce::Colour levelLow{0xff6cc4ff};   // Vu-mètre : trop bas
inline const juce::Colour levelGood{0xff7ee07e};  // Vu-mètre : autour de la cible

class LookAndFeel final : public juce::LookAndFeel_V4 {
public:
    LookAndFeel() {
        auto scheme = getDarkColourScheme();
        scheme.setUIColour(ColourScheme::windowBackground, background);
        scheme.setUIColour(ColourScheme::widgetBackground, cell);
        scheme.setUIColour(ColourScheme::menuBackground, header);
        scheme.setUIColour(ColourScheme::outline, outline);
        scheme.setUIColour(ColourScheme::defaultText, text);
        scheme.setUIColour(ColourScheme::defaultFill, accent);
        scheme.setUIColour(ColourScheme::highlightedText, ink);
        scheme.setUIColour(ColourScheme::highlightedFill, accent);
        scheme.setUIColour(ColourScheme::menuText, text);
        setColourScheme(scheme);

        using namespace juce;
        setColour(ResizableWindow::backgroundColourId, background);
        setColour(DocumentWindow::textColourId, text);
        setColour(TextButton::buttonColourId, button);
        setColour(TextButton::buttonOnColourId, accent);
        setColour(TextButton::textColourOffId, text);
        setColour(TextButton::textColourOnId, ink);
        setColour(Label::textColourId, text);
        setColour(TextEditor::backgroundColourId, cell);
        setColour(TextEditor::textColourId, text);
        setColour(TextEditor::outlineColourId, outline);
        setColour(TextEditor::focusedOutlineColourId, accent);
        setColour(TextEditor::highlightColourId, accent.withAlpha(0.45f));
        setColour(TextEditor::highlightedTextColourId, text);
        setColour(CaretComponent::caretColourId, text);
        setColour(PopupMenu::backgroundColourId, header);
        setColour(PopupMenu::textColourId, text);
        setColour(PopupMenu::headerTextColourId, textDim);
        setColour(PopupMenu::highlightedBackgroundColourId, accent);
        setColour(PopupMenu::highlightedTextColourId, ink);
        setColour(AlertWindow::backgroundColourId, header);
        setColour(AlertWindow::textColourId, text);
        setColour(AlertWindow::outlineColourId, accent);
        setColour(ScrollBar::thumbColourId, emptyCell);
        setColour(ListBox::backgroundColourId, cell);
        setColour(ListBox::textColourId, text);
        setColour(TooltipWindow::backgroundColourId, cell);
        setColour(TooltipWindow::textColourId, text);
        setColour(TooltipWindow::outlineColourId, accent);
    }

    void drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour& backgroundColour,
                              bool highlighted, bool down) override {
        const auto area = b.getLocalBounds();
        const auto fill = down ? backgroundColour.brighter(0.2f) : highlighted ? backgroundColour.brighter(0.1f)
                                                                               : backgroundColour;
        g.setColour(b.isEnabled() ? fill : fill.withMultipliedAlpha(0.35f));
        g.fillRect(area);
        g.setColour(highlighted && b.isEnabled() ? text : outline);
        g.drawRect(area, 1);
    }

    juce::Font getTextButtonFont(juce::TextButton&, int buttonHeight) override {
        return juce::FontOptions(std::min(14.0f, static_cast<float>(buttonHeight) * 0.6f), juce::Font::bold);
    }

    juce::Font getPopupMenuFont() override { return juce::FontOptions(15.0f); }

    void drawPopupMenuBackground(juce::Graphics& g, int width, int height) override {
        g.fillAll(findColour(juce::PopupMenu::backgroundColourId));
        g.setColour(outline);
        g.drawRect(0, 0, width, height, 1);
    }

    void drawScrollbar(juce::Graphics& g, juce::ScrollBar&, int x, int y, int width, int height, bool vertical,
                       int thumbStart, int thumbSize, bool isMouseOver, bool isMouseDown) override {
        const auto thumb = vertical ? juce::Rectangle<int>(x + 2, thumbStart, width - 4, thumbSize)
                                    : juce::Rectangle<int>(thumbStart, y + 2, thumbSize, height - 4);
        g.setColour(isMouseOver || isMouseDown ? textDim : emptyCell);
        g.fillRect(thumb);
    }

    void drawTooltip(juce::Graphics& g, const juce::String& tip, int width, int height) override {
        g.fillAll(findColour(juce::TooltipWindow::backgroundColourId));
        g.setColour(findColour(juce::TooltipWindow::outlineColourId));
        g.drawRect(0, 0, width, height, 1);

        juce::AttributedString string;
        string.setJustification(juce::Justification::centred);
        string.append(tip, juce::FontOptions(13.0f, juce::Font::bold), findColour(juce::TooltipWindow::textColourId));
        juce::TextLayout layout;
        layout.createLayoutWithBalancedLineLengths(string, 400.0f);
        layout.draw(g, {static_cast<float>(width), static_cast<float>(height)});
    }

    void drawAlertBox(juce::Graphics& g, juce::AlertWindow& alert, const juce::Rectangle<int>&,
                      juce::TextLayout& layout) override {
        const auto bounds = alert.getLocalBounds();
        g.fillAll(alert.findColour(juce::AlertWindow::backgroundColourId));
        g.setColour(alert.findColour(juce::AlertWindow::outlineColourId));
        g.drawRect(bounds, 1);

        const juce::Rectangle<int> textArea(bounds.getX() + 16, 30, bounds.getWidth() - 32,
                                            bounds.getHeight() - getAlertWindowButtonHeight() - 20);
        layout.draw(g, textArea.toFloat());
    }
};

} // namespace theme

} // namespace up::app
