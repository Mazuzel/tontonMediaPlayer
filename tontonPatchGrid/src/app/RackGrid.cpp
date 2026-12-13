#include "app/RackGrid.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

#include "app/Theme.h"

namespace up::app {

namespace {

constexpr int kHeaderWidth = 214;
constexpr int kGap         = 6;
constexpr int kCellGap     = 8;
constexpr int kCellHeight  = 78; // Hauteur de l'en-tête : nom, état, pastilles ; et du mix
constexpr int kRowHeight   = 8 + kCellHeight + 8;
constexpr int kMinCell     = 104;
constexpr int kLedSize     = 9;
constexpr int kChipHeight  = 20;
constexpr int kStateHeight = 24;
constexpr int kMeterWidth  = 84;
constexpr int kMixWidth    = 104;

// Vu-mètre : volume perçu (LUFS momentary) comparé à une cible commune à toutes
// les lignes, pour aligner leurs volumes. Réglages à affiner à l'usage.
constexpr float        kTargetLufs       = -18.0f;  // Cible commune
constexpr float        kToleranceLu      = 3.0f;    // Vert : cible ± 3 LU
constexpr float        kHotLu            = 6.0f;    // Orange jusqu'à cible + 6 LU, rouge au-delà
constexpr float        kClipPeakDb       = -1.0f;   // Pic au-dessus : rouge (risque d'écrêtage)
constexpr float        kMeterFloorDb     = -48.0f;  // Bas de l'échelle (le haut est 0)
constexpr juce::uint32 kPeakHoldMs       = 1500;
constexpr float        kPeakFallDbPerSec = 20.0f;
constexpr juce::uint32 kClipHoldMs       = 2000;
constexpr juce::uint32 kReadoutRefreshMs = 250;     // Chiffres lisibles : pas à chaque relevé

// Durée d'extinction du témoin MIDI après le dernier message.
constexpr juce::uint32 kLedFadeMs = 250;

// Ce que la grille lit du document pour une ligne, en plus du modèle.
struct RowFlags {
    bool                           modified  = false;
    bool                           rehearsal = false;
    bool                           muted     = false;
    bool                           soloed    = false;
    std::array<bool, kColumnCount> bypassed{};
};

// --- Pastille cliquable de l'en-tête (canal MIDI, entrée, sortie) ------------------

class Chip final : public juce::Component, public juce::SettableTooltipClient {
public:
    std::function<void(juce::Component&)> onClick;

    void setText(const juce::String& newText, bool isDimmed) {
        if (newText == label && isDimmed == dimmed)
            return;
        label  = newText;
        dimmed = isDimmed;
        repaint();
    }

    int preferredWidth() const { return juce::GlyphArrangement::getStringWidthInt(font(), label) + 12; }

    void paint(juce::Graphics& g) override {
        const auto area = getLocalBounds();
        g.setColour(theme::cell);
        g.fillRect(area);
        g.setColour(isMouseOver() ? theme::text : theme::outline);
        g.drawRect(area, 1);
        g.setColour(dimmed ? theme::textDim : theme::info);
        g.setFont(font());
        g.drawText(label, area, juce::Justification::centred, false);
    }

    void mouseEnter(const juce::MouseEvent&) override { repaint(); }
    void mouseExit(const juce::MouseEvent&) override { repaint(); }
    void mouseUp(const juce::MouseEvent& e) override {
        if (e.mouseWasClicked() && onClick)
            onClick(*this);
    }

private:
    static juce::Font font() { return juce::FontOptions(13.0f, juce::Font::bold); }

    juce::String label;
    bool         dimmed = false;
};

// --- Réglage par glisser horizontal : volume ou panoramique --------------------------
//
// Glisser vers la droite (et vers le haut pour le volume) : monte (Maj : fin). Sensibilité
// fixe, indépendante de la largeur de la case ; le pointeur est masqué et
// illimité pendant le geste, on n'est jamais arrêté par le bord de l'écran.
// Molette : petit pas (Maj : très fin). Double-clic : valeur neutre (0 dB, centre).

class DragValue final : public juce::Component, public juce::SettableTooltipClient {
public:
    enum class Kind { Volume, Pan };

    explicit DragValue(Kind kind) : kind(kind) {}

    std::function<void()> onChange;

    double getValue() const noexcept { return value; }

    void setValue(double newValue) {
        newValue = clamp(newValue);
        if (newValue == value || isMouseButtonDown())
            return;
        value = newValue;
        repaint();
    }

    void paint(juce::Graphics& g) override {
        const auto area = getLocalBounds();
        g.setColour(theme::cell);
        g.fillRect(area);

        // Barre orange en pied de case ; la valeur se lit en blanc au-dessus.
        const auto strip = area.reduced(2).removeFromBottom(4);
        const int  x     = strip.getX() + juce::roundToInt(ratio(value) * static_cast<float>(strip.getWidth()));
        g.setColour(theme::accent);
        if (kind == Kind::Volume) {
            g.fillRect(strip.withRight(x));
        } else {
            const int centre = strip.getCentreX();
            g.fillRect(juce::Rectangle<int>::leftTopRightBottom(std::min(x, centre) - 1, strip.getY(),
                                                                std::max(x, centre) + 1, strip.getBottom()));
        }

        g.setColour(isMouseOverOrDragging() ? theme::text : theme::outline);
        g.drawRect(area, 1);
        g.setColour(theme::text);
        g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
        g.drawText(describe(), area.withTrimmedBottom(4), juce::Justification::centred, false);
    }

    void mouseEnter(const juce::MouseEvent&) override { repaint(); }
    void mouseExit(const juce::MouseEvent&) override { repaint(); }
    void mouseDown(const juce::MouseEvent& e) override {
        e.source.enableUnboundedMouseMovement(true);
        restartDrag(e);
    }

    void mouseDrag(const juce::MouseEvent& e) override {
        // Maj enfoncée ou relâchée en cours de geste : on repart de la valeur
        // actuelle, sans saut.
        if (e.mods.isShiftDown() != dragFine)
            restartDrag(e);
        const auto   offset   = e.getPosition() - dragOrigin;
        // Volume : droite ou haut monte ; panoramique : horizontal seulement.
        const double distance = kind == Kind::Volume ? offset.x - offset.y : offset.x;
        change(dragStart + distance * (kind == Kind::Volume ? kVolumePerPixel : kPanPerPixel) * (dragFine ? kFine : 1.0));
    }

    void mouseUp(const juce::MouseEvent& e) override { e.source.enableUnboundedMouseMovement(false); }

    void mouseDoubleClick(const juce::MouseEvent&) override { change(0.0); }

    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override {
        // Avec Maj, certains systèmes changent la molette en défilement horizontal.
        const float delta = wheel.deltaY != 0.0f ? wheel.deltaY : wheel.deltaX;
        if (delta == 0.0f)
            return;
        const double step = (kind == Kind::Volume ? kVolumeWheelStep : kPanWheelStep) * (e.mods.isShiftDown() ? kFine : 1.0);
        // Pas arrondi : on retombe toujours sur des valeurs rondes (0.5 dB, 0.1 dB fin).
        const double next = value + (delta > 0.0f ? step : -step);
        change(std::round(next / step) * step);
    }

private:
    void change(double newValue) {
        newValue = clamp(newValue);
        if (newValue == value)
            return;
        value = newValue;
        repaint();
        if (onChange)
            onChange();
    }

    double minimum() const { return kind == Kind::Volume ? kMinVolumeDb : -1.0; }
    double maximum() const { return kind == Kind::Volume ? kMaxVolumeDb : 1.0; }
    double clamp(double v) const { return std::clamp(v, minimum(), maximum()); }
    float  ratio(double v) const { return static_cast<float>((v - minimum()) / (maximum() - minimum())); }

    juce::String describe() const {
        if (kind == Kind::Volume) {
            if (value <= kMinVolumeDb)
                return ui("VOL -∞");
            return juce::String("VOL ") + (value > 0.0 ? "+" : "") + juce::String(value, 1);
        }
        const int percent = juce::roundToInt(std::abs(value) * 100.0);
        return percent == 0 ? juce::String("PAN C") : juce::String(value < 0.0 ? "PAN L" : "PAN R") + juce::String(percent);
    }

    void restartDrag(const juce::MouseEvent& e) {
        dragStart  = value;
        dragOrigin = e.getPosition();
        dragFine   = e.mods.isShiftDown();
    }

    // Sensibilité : volume 0,2 dB par pixel (−60 → +12 dB en 360 px), panoramique 1 % ;
    // Maj divise par 5. Molette : 0,5 dB ou 5 %, Maj : 0,1 dB ou 1 %.
    static constexpr double kVolumePerPixel  = 0.2;
    static constexpr double kPanPerPixel     = 0.01;
    static constexpr double kVolumeWheelStep = 0.5;
    static constexpr double kPanWheelStep    = 0.05;
    static constexpr double kFine            = 0.2;

    const Kind         kind;
    double             value     = 0.0;
    double             dragStart = 0.0;
    juce::Point<int>   dragOrigin;
    bool               dragFine  = false;
};

// --- Vu-mètre de ligne ------------------------------------------------------------

class LevelMeter final : public juce::Component, public juce::SettableTooltipClient {
public:
    LevelMeter() {
        setTooltip(ui("Volume perçu de la ligne (LUFS, 400 ms), cible ") + juce::String(kTargetLufs, 0)
                   + ui(" LUFS (repère)\nBleu : trop bas · vert : cible ± ") + juce::String(kToleranceLu, 0)
                   + ui(" · orange : au-dessus · rouge : trop fort ou pic > ") + juce::String(kClipPeakDb, 0)
                   + ui(" dBFS\nTrait fin : pic de l'échantillon le plus fort"));
    }

    void update(const engine::RowLevel& level, juce::uint32 nowMs) {
        const float peakDb     = juce::Decibels::gainToDecibels(level.peak, -100.0f);
        const float elapsedSec = static_cast<float>(nowMs - lastUpdateMs) / 1000.0f;
        lastUpdateMs           = nowMs;

        // Pic maintenu, puis retombée progressive.
        if (peakDb >= heldPeakDb) {
            heldPeakDb   = peakDb;
            peakHeldAtMs = nowMs;
        } else if (nowMs - peakHeldAtMs > kPeakHoldMs) {
            heldPeakDb = std::max(peakDb, heldPeakDb - kPeakFallDbPerSec * elapsedSec);
        }
        if (peakDb > kClipPeakDb)
            clipAtMs = nowMs, hasClipped = true;
        const bool clipping = hasClipped && nowMs - clipAtMs < kClipHoldMs;

        lufs = level.momentaryLufs;
        if (nowMs - readoutAtMs >= kReadoutRefreshMs) {
            readoutAtMs     = nowMs;
            const auto text = describe(lufs, heldPeakDb);
            if (text != readout) {
                readout = text;
                repaint(textBounds());
            }
        }

        const auto bar    = barBounds();
        const int  levelY = yFor(lufs, bar);
        const int  peakY  = yFor(heldPeakDb, bar);
        const auto colour = colourFor(lufs, clipping);
        if (levelY != shownLevelY || peakY != shownPeakY) {
            shownLevelY = levelY;
            shownPeakY  = peakY;
            repaint(bar.expanded(4, 2));
        }
        if (colour != shownColour) {
            shownColour = colour;
            repaint();
        }
    }

    void paint(juce::Graphics& g) override {
        const auto bar = barBounds();
        g.setColour(theme::cell);
        g.fillRect(bar);

        if (lufs > engine::LoudnessMeter::kSilenceLufs && shownLevelY < bar.getBottom()) {
            g.setColour(shownColour);
            g.fillRect(bar.withTop(shownLevelY));
        }

        // Repère de la cible, qui déborde de la jauge.
        g.setColour(theme::text);
        g.fillRect(bar.getX() - 3, yFor(kTargetLufs, bar), bar.getWidth() + 6, 1);

        if (shownPeakY < bar.getBottom()) {
            g.setColour(shownColour == theme::danger ? theme::danger : theme::text);
            g.fillRect(bar.getX(), shownPeakY, bar.getWidth(), 2);
        }

        // Trois lignes : sonie, unité, pic.
        auto text = textBounds();
        g.setFont(juce::FontOptions(17.0f, juce::Font::bold));
        g.setColour(lufs > engine::LoudnessMeter::kSilenceLufs ? shownColour : theme::textDim);
        g.drawText(readout.upToFirstOccurrenceOf("\n", false, false), text.removeFromTop(20),
                   juce::Justification::centredLeft, false);
        g.setFont(juce::FontOptions(11.5f, juce::Font::bold));
        g.setColour(theme::textDim);
        g.drawText("LUFS", text.removeFromTop(13), juce::Justification::centredLeft, false);
        g.drawText(readout.fromFirstOccurrenceOf("\n", false, false), text.removeFromTop(13),
                   juce::Justification::centredLeft, false);
    }

private:
    juce::Rectangle<int> barBounds() const { return getLocalBounds().withWidth(10).reduced(0, 2).withX(3); }

    juce::Rectangle<int> textBounds() const {
        const auto area = getLocalBounds().withLeft(barBounds().getRight() + 8);
        return area.withSizeKeepingCentre(area.getWidth(), 46);
    }

    static int yFor(float db, juce::Rectangle<int> bar) {
        const float ratio = std::clamp((db - kMeterFloorDb) / -kMeterFloorDb, 0.0f, 1.0f);
        return bar.getBottom() - juce::roundToInt(ratio * static_cast<float>(bar.getHeight()));
    }

    static juce::Colour colourFor(float lufs, bool clipping) {
        if (clipping || lufs > kTargetLufs + kHotLu)
            return theme::danger;
        if (lufs > kTargetLufs + kToleranceLu)
            return theme::warning;
        if (lufs >= kTargetLufs - kToleranceLu)
            return theme::levelGood;
        return theme::levelLow;
    }

    // Deux lignes : la sonie, puis le pic.
    static juce::String describe(float lufs, float peakDb) {
        const auto value = lufs > engine::LoudnessMeter::kSilenceLufs ? juce::String(lufs, 1) : ui("--.-");
        const auto peak  = peakDb > kMeterFloorDb ? ui("PIC ") + juce::String(peakDb, 1) : ui("PIC --");
        return value + "\n" + peak;
    }

    float        lufs         = engine::LoudnessMeter::kSilenceLufs;
    float        heldPeakDb   = -100.0f;
    juce::uint32 peakHeldAtMs = 0, clipAtMs = 0, readoutAtMs = 0, lastUpdateMs = 0;
    bool         hasClipped   = false;
    juce::String readout      = describe(engine::LoudnessMeter::kSilenceLufs, -100.0f);
    int          shownLevelY  = std::numeric_limits<int>::max();
    int          shownPeakY   = std::numeric_limits<int>::max();
    juce::Colour shownColour  = theme::levelLow;
};

} // namespace

// --- Case : un slot plugin ------------------------------------------------------

class RackGrid::SlotCell final : public juce::Component, public juce::SettableTooltipClient {
public:
    SlotCell(RackGrid& grid, int slotIndex) : grid(grid), slotIndex(slotIndex) {}

    void update(int newRowIndex, const Slot& slot, const engine::SlotReport& report, bool isBypassed) {
        rowIndex = newRowIndex;
        status   = slot.plugin ? report.status : engine::SlotStatus::Empty;
        bypassed = isBypassed && status == engine::SlotStatus::Loaded;
        title    = slot.plugin ? ui(slot.plugin->name.empty() ? slot.plugin->uid : slot.plugin->name).toUpperCase()
                               : juce::String();

        switch (status) {
            case engine::SlotStatus::Empty:
                detail = {};
                setTooltip(ui("Clic : charger un plugin"));
                break;
            case engine::SlotStatus::Loaded:
                detail = bypassed ? ui("BYPASS")
                                  : juce::String(toString(slot.plugin->format)) + " " + juce::String(report.numInputs)
                                        + ui("→") + juce::String(report.numOutputs) + (report.acceptsMidi ? " MIDI" : "");
                setTooltip(ui("Clic : ouvrir l'éditeur · clic droit : bypass, remplacer, retirer"));
                break;
            case engine::SlotStatus::Failed:
                detail = ui("INTROUVABLE");
                setTooltip(ui(report.error) + ui("\nClic : choisir un autre plugin"));
                break;
        }
        repaint();
    }

    void paint(juce::Graphics& g) override {
        using engine::SlotStatus;
        const bool hover  = isMouseOver(true);
        const bool active = status == SlotStatus::Loaded && ! bypassed;
        const auto area   = getLocalBounds();

        g.setColour(status == SlotStatus::Failed  ? theme::failed
                    : status == SlotStatus::Empty ? theme::emptyCell
                                                  : theme::cell);
        g.fillRect(area);
        if (active) { // Plugin en service : repère orange
            g.setColour(theme::accent);
            g.fillRect(area.withWidth(4));
        }
        g.setColour(hover ? theme::text : theme::outline);
        g.drawRect(area, 1);

        g.setColour(theme::textDim);
        g.setFont(juce::FontOptions(11.5f, juce::Font::bold));
        g.drawText(juce::String(slotIndex + 1), area.reduced(6, 4), juce::Justification::topRight);

        if (status == SlotStatus::Empty) {
            g.setColour(hover ? theme::text : theme::textDim);
            g.setFont(juce::FontOptions(24.0f, juce::Font::bold));
            g.drawText("+", area, juce::Justification::centred);
            return;
        }

        auto text = area.reduced(10, 6).withTrimmedRight(12);
        g.setColour(bypassed ? theme::textDim : theme::text);
        g.setFont(juce::FontOptions(14.5f, juce::Font::bold));
        g.drawFittedText(title, text.removeFromTop(text.getHeight() / 2 + 2), juce::Justification::bottomLeft, 1, 0.85f);
        g.setColour(status == SlotStatus::Failed ? theme::text : bypassed ? theme::warning : theme::textDim);
        g.setFont(juce::FontOptions(12.5f, active ? juce::Font::plain : juce::Font::bold));
        g.drawFittedText(detail, text.withTrimmedTop(2), juce::Justification::topLeft, 1, 0.85f);
    }

    void mouseEnter(const juce::MouseEvent&) override { repaint(); }
    void mouseExit(const juce::MouseEvent&) override { repaint(); }

    void mouseDown(const juce::MouseEvent& e) override {
        if (e.mods.isPopupMenu() && grid.callbacks.slotClicked)
            grid.callbacks.slotClicked(rowIndex, slotIndex, *this, true);
    }

    void mouseUp(const juce::MouseEvent& e) override {
        if (! e.mods.isPopupMenu() && e.mouseWasClicked() && grid.callbacks.slotClicked)
            grid.callbacks.slotClicked(rowIndex, slotIndex, *this, false);
    }

private:
    RackGrid&          grid;
    const int          slotIndex;
    int                rowIndex = 0;
    engine::SlotStatus status   = engine::SlotStatus::Empty;
    bool               bypassed = false;
    juce::String       title, detail;
};

// --- Sélecteur d'état : l'état actif, sous le nom de la ligne -------------------
//
// Clic : la liste des états (en choisir un le rappelle) et « nouvel état ».
// Clic droit : options de l'état actif (mémoriser, renommer, mode, suppression).

class RackGrid::StateSelector final : public juce::Component, public juce::SettableTooltipClient {
public:
    explicit StateSelector(RackGrid& grid) : grid(grid) {}

    void update(int newRowIndex, const Row& row, bool isModified) {
        rowIndex = newRowIndex;
        modified = isModified;
        active   = -1;
        names.clear();
        for (size_t i = 0; i < row.states.size(); ++i) {
            names.add(ui(row.states[i].name).toUpperCase());
            if (row.states[i].id == row.activeState)
                active = static_cast<int>(i);
        }

        if (active >= 0) {
            const auto& state = row.states[static_cast<size_t>(active)];
            setTooltip(ui("État actif")
                       + (state.recall == RecallMode::Opaque ? ui(" · patch complet (court fondu)")
                                                             : ui(" · paramètres (instantané)"))
                       + ui("\nClic : changer d'état, en créer un · clic droit : mémoriser, renommer, options"));
        } else {
            setTooltip(ui("Clic : choisir un état, ou mémoriser les réglages actuels dans un nouvel état"));
        }
        repaint();
    }

    void setModified(bool isModified) {
        if (modified == isModified)
            return;
        modified = isModified;
        if (active >= 0)
            repaint();
    }

    void paint(juce::Graphics& g) override {
        const auto area = getLocalBounds();
        const bool on   = active >= 0;
        g.setColour(on ? theme::accent : theme::cell);
        g.fillRect(area);
        g.setColour(isMouseOver() ? theme::text : theme::outline);
        g.drawRect(area, 1);

        auto text = area.reduced(8, 0);

        // Flèche de liste déroulante.
        const auto arrow = text.removeFromRight(10).toFloat().withSizeKeepingCentre(9.0f, 5.0f);
        juce::Path path;
        path.addTriangle(arrow.getX(), arrow.getY(), arrow.getRight(), arrow.getY(), arrow.getCentreX(), arrow.getBottom());
        g.setColour(on ? theme::ink : theme::textDim);
        g.fillPath(path);
        text.removeFromRight(6);

        // Rang de l'état actif sur le nombre d'états : on voit s'il en reste d'autres.
        if (! names.isEmpty()) {
            const auto rank = (on ? juce::String(active + 1) : juce::String("-")) + "/" + juce::String(names.size());
            g.setFont(juce::FontOptions(11.5f, juce::Font::bold));
            g.drawText(rank, text.removeFromRight(32), juce::Justification::centredRight, false);
        }

        g.setFont(juce::FontOptions(13.5f, juce::Font::bold));
        g.setColour(on ? theme::ink : theme::textDim);
        const auto label = on                 ? names[active] + (modified ? " *" : "")
                           : names.isEmpty() ? ui("AUCUN ÉTAT")
                                             : ui("CHOISIR UN ÉTAT");
        g.drawFittedText(label, text, juce::Justification::centredLeft, 1, 0.85f);
    }

    void mouseEnter(const juce::MouseEvent&) override { repaint(); }
    void mouseExit(const juce::MouseEvent&) override { repaint(); }

    void mouseDown(const juce::MouseEvent& e) override {
        if (e.mods.isPopupMenu() && active >= 0 && grid.callbacks.stateClicked)
            grid.callbacks.stateClicked(rowIndex, active, *this, true);
    }

    void mouseUp(const juce::MouseEvent& e) override {
        if (! e.mods.isPopupMenu() && e.mouseWasClicked())
            showList();
    }

private:
    static constexpr int kAddItem = 1000; // Les états ont les identifiants 1…n

    void showList() {
        juce::PopupMenu menu;
        for (int i = 0; i < names.size(); ++i)
            menu.addItem(i + 1, names[i], true, i == active);
        if (! names.isEmpty())
            menu.addSeparator();
        menu.addItem(kAddItem, ui("+ Nouvel état (mémorise les réglages actuels)"));

        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withMinimumWidth(getWidth()),
                           [safe = juce::Component::SafePointer<StateSelector>(this)](int result) {
                               if (safe == nullptr || result == 0)
                                   return;
                               auto& callbacks = safe->grid.callbacks;
                               if (result == kAddItem) {
                                   if (callbacks.stateAddRequested)
                                       callbacks.stateAddRequested(safe->rowIndex);
                               } else if (callbacks.stateClicked) {
                                   callbacks.stateClicked(safe->rowIndex, result - 1, *safe, false);
                               }
                           });
    }

    RackGrid&         grid;
    int               rowIndex = 0;
    juce::StringArray names;
    int               active   = -1;
    bool              modified = false;
};

// --- Rangée : en-tête (nom, état, pastilles), 5 cases, vu-mètre, mix ----------------------

class RackGrid::RowView final : public juce::Component, public juce::SettableTooltipClient {
public:
    explicit RowView(RackGrid& grid)
        : grid(grid), stateSelector(grid), volume(DragValue::Kind::Volume), pan(DragValue::Kind::Pan) {
        nameLabel.setEditable(false, true, false);
        nameLabel.setFont(juce::FontOptions(16.5f, juce::Font::bold));
        nameLabel.setColour(juce::Label::textColourId, theme::text);
        nameLabel.setTooltip(ui("Double-clic pour renommer"));
        nameLabel.onTextChange = [this] {
            if (this->grid.callbacks.rowRenamed)
                this->grid.callbacks.rowRenamed(rowIndex, nameLabel.getText().toStdString());
        };
        addAndMakeVisible(nameLabel);

        menuButton.setButtonText("...");
        menuButton.setTooltip(ui("Type d'entrée, relais du Program Change, suppression"));
        menuButton.onClick = [this] {
            if (this->grid.callbacks.rowMenuRequested)
                this->grid.callbacks.rowMenuRequested(rowIndex, menuButton);
        };
        addAndMakeVisible(menuButton);

        const auto setupChip = [this](Chip& chip, std::function<void(int, juce::Component&)> RackGrid::Callbacks::*action) {
            chip.onClick = [this, action](juce::Component& anchor) {
                if (const auto& callback = this->grid.callbacks.*action)
                    callback(rowIndex, anchor);
            };
            addAndMakeVisible(chip);
        };
        setupChip(midiChip, &RackGrid::Callbacks::midiChannelRequested);
        setupChip(inputChip, &RackGrid::Callbacks::inputRequested);
        setupChip(outputChip, &RackGrid::Callbacks::outputRequested);

        for (int i = 0; i < kColumnCount; ++i) {
            cells[i] = std::make_unique<SlotCell>(grid, i);
            addAndMakeVisible(*cells[i]);
        }
        addAndMakeVisible(stateSelector);
        addAndMakeVisible(levelMeter);

        const auto mixChanged = [this] {
            if (this->grid.callbacks.mixChanged)
                this->grid.callbacks.mixChanged(rowIndex, volume.getValue(), pan.getValue());
        };
        volume.onChange = mixChanged;
        pan.onChange    = mixChanged;
        addAndMakeVisible(volume);
        addAndMakeVisible(pan);

        muteButton.setButtonText("M");
        muteButton.setColour(juce::TextButton::buttonOnColourId, theme::danger);
        muteButton.setColour(juce::TextButton::textColourOnId, theme::text);
        muteButton.setTooltip(ui("Mute de la ligne (non enregistré)"));
        muteButton.onClick = [this] {
            if (this->grid.callbacks.muteToggled)
                this->grid.callbacks.muteToggled(rowIndex);
        };
        soloButton.setButtonText("S");
        soloButton.setColour(juce::TextButton::buttonOnColourId, theme::levelLow);
        soloButton.setTooltip(ui("Solo : seules les lignes en solo sonnent (non enregistré)"));
        soloButton.onClick = [this] {
            if (this->grid.callbacks.soloToggled)
                this->grid.callbacks.soloToggled(rowIndex);
        };
        addAndMakeVisible(muteButton);
        addAndMakeVisible(soloButton);
    }

    void update(int newRowIndex, const Row& row, const engine::RowReport& report, const RowFlags& flags) {
        rowIndex = newRowIndex;
        // Ligne déplacée ou rack rechargé : le compteur MIDI peut repartir de zéro,
        // on reprend une référence sans faire clignoter le témoin.
        activityPrimed = false;
        stateModified  = flags.modified;

        if (! nameLabel.isBeingEdited())
            nameLabel.setText(ui(row.name).toUpperCase(), juce::dontSendNotification);

        juce::StringArray lines;
        for (const auto& warning : report.warnings)
            lines.add(ui(warning));
        warnings = lines.joinIntoString("\n");
        setTooltip(warnings);

        midiChip.setText("MIDI " + juce::String(row.midiChannel).paddedLeft('0', 2)
                             + (row.relayProgramChange ? " PC" : ""),
                         false);
        midiChip.setTooltip(ui("Canal MIDI de la ligne : notes et contrôleurs ; le Program Change ne change pas d'état")
                            + (row.relayProgramChange ? ui("\nLe Program Change est aussi relayé aux plugins") : ui(""))
                            + ui("\nClic : changer de canal"));

        const bool isAudio = row.input.type == InputType::Audio;
        inputChip.setVisible(isAudio);
        inputChip.setText("IN " + channelsText(row.input.channel, row.input.channels), false);
        inputChip.setTooltip(ui("Entrée physique de la ligne\nClic : choisir l'entrée ou la paire"));

        outputChip.setText("OUT " + channelsText(row.output.channel, row.output.channels), flags.rehearsal);
        outputChip.setTooltip(flags.rehearsal
                                  ? ui("Sortie de concert (en répétition, toutes les lignes sortent sur la sortie "
                                       "commune)\nClic : choisir la sortie de concert")
                                  : ui("Sortie physique de la ligne : unique (la chaîne travaille en mono) ou "
                                       "paire\nClic : choisir la sortie"));

        const auto&        mix  = mixFor(row, flags.rehearsal);
        const juce::String mode = flags.rehearsal ? ui("répétition") : ui("concert");
        volume.setValue(mix.volumeDb);
        volume.setTooltip(ui("Volume de la ligne en ") + mode + ui(", commun à tous les états\n")
                          + ui("Glisser vers le haut ou la droite (Maj : fin) · molette (Maj : 0,1 dB) · double-clic : 0 dB"));
        pan.setValue(mix.pan);
        pan.setTooltip(ui("Panoramique en ") + mode + ui(" (sans effet sur une sortie unique)\n")
                       + ui("Glisser vers la droite (Maj : fin) · molette (Maj : 1 %) · double-clic : centre"));
        muteButton.setToggleState(flags.muted, juce::dontSendNotification);
        soloButton.setToggleState(flags.soloed, juce::dontSendNotification);

        for (int i = 0; i < kColumnCount; ++i)
            cells[i]->update(rowIndex, row.slots[i], report.slots[i], flags.bypassed[i]);
        stateSelector.update(rowIndex, row, flags.modified);
        resized();
        repaint();
    }

    // Allume le témoin si le compteur a bougé depuis le dernier relevé, sinon le
    // laisse s'éteindre progressivement.
    void pollMidiActivity(uint32_t count, juce::uint32 nowMs) {
        if (! activityPrimed) {
            lastActivityCount = count;
            activityPrimed    = true;
        } else if (count != lastActivityCount) {
            lastActivityCount = count;
            lastActivityMs    = nowMs;
        }

        const auto  elapsed = nowMs - lastActivityMs;
        const float level   = elapsed >= kLedFadeMs ? 0.0f : 1.0f - static_cast<float>(elapsed) / kLedFadeMs;
        if (level != ledLevel) {
            ledLevel = level;
            repaint(ledBounds().expanded(1));
        }
    }

    void pollLevel(const engine::RowLevel& level, juce::uint32 nowMs) { levelMeter.update(level, nowMs); }

    // Renvoie true si la marque « modifié » a changé.
    bool setStateModified(bool modified) {
        if (stateModified == modified)
            return false;
        stateModified = modified;
        stateSelector.setModified(modified);
        return true;
    }

    void resized() override {
        auto bounds = getLocalBounds();
        auto header = bounds.removeFromLeft(kHeaderWidth).reduced(8, 8);
        auto top    = header.removeFromTop(24);
        menuButton.setBounds(top.removeFromRight(28));
        nameLabel.setBounds(top.withTrimmedRight(4));
        header.removeFromTop(4);
        stateSelector.setBounds(header.removeFromTop(kStateHeight));
        header.removeFromTop(6);

        auto chips = header.removeFromTop(kChipHeight);
        ledArea    = chips.removeFromLeft(kLedSize + 6);
        midiChip.setBounds(chips.removeFromLeft(midiChip.preferredWidth()));
        chips.removeFromLeft(4);
        if (inputChip.isVisible()) {
            inputChip.setBounds(chips.removeFromLeft(inputChip.preferredWidth()));
            chips.removeFromLeft(4);
        }
        outputChip.setBounds(chips.removeFromLeft(outputChip.preferredWidth()));
        warningArea = chips.withTrimmedLeft(6);

        auto mix = bounds.removeFromRight(kMixWidth).reduced(0, 8).withTrimmedRight(8);
        volume.setBounds(mix.removeFromTop(22));
        mix.removeFromTop(5);
        pan.setBounds(mix.removeFromTop(22));
        mix.removeFromTop(5);
        auto buttons = mix.removeFromTop(24);
        muteButton.setBounds(buttons.removeFromLeft((buttons.getWidth() - 6) / 2));
        buttons.removeFromLeft(6);
        soloButton.setBounds(buttons);

        levelMeter.setBounds(bounds.removeFromRight(kMeterWidth).reduced(0, 8).withTrimmedRight(6));

        auto cellsArea = bounds.reduced(0, 8).withTrimmedRight(10);

        const int cellWidth = (cellsArea.getWidth() - (kColumnCount - 1) * kCellGap) / kColumnCount;
        for (auto& cell : cells) {
            cell->setBounds(cellsArea.removeFromLeft(cellWidth));
            cellsArea.removeFromLeft(kCellGap);
        }
    }

    void paint(juce::Graphics& g) override {
        const auto area = getLocalBounds();
        g.setColour(theme::panel);
        g.fillRect(area);
        // En-tête : bande plus sombre, comme un titre de section.
        g.setColour(theme::header);
        g.fillRect(area.withWidth(kHeaderWidth - 6));
        g.setColour(theme::outline);
        g.fillRect(kHeaderWidth - 6, 0, 1, getHeight());
        g.drawRect(area, 1);

        // Témoin d'activité MIDI : un carré qui s'allume en bleu.
        const auto led = ledBounds();
        g.setColour(ledLevel > 0.0f ? theme::cell.interpolatedWith(theme::info, ledLevel) : theme::cell);
        g.fillRect(led);
        g.setColour(theme::outline);
        g.drawRect(led, 1);

        if (warnings.isNotEmpty()) {
            g.setColour(theme::warning);
            g.setFont(juce::FontOptions(16.0f, juce::Font::bold));
            g.drawText("!", warningArea, juce::Justification::centredLeft, false);
        }
    }

    void mouseDown(const juce::MouseEvent& e) override {
        if (e.mods.isPopupMenu() && e.x < kHeaderWidth && grid.callbacks.rowMenuRequested)
            grid.callbacks.rowMenuRequested(rowIndex, menuButton);
    }

private:
    juce::Rectangle<int> ledBounds() const {
        return {ledArea.getX(), ledArea.getCentreY() - kLedSize / 2, kLedSize, kLedSize};
    }

    RackGrid&                                          grid;
    int                                                rowIndex = 0;
    juce::Label                                        nameLabel;
    juce::TextButton                                   menuButton;
    Chip                                               midiChip, inputChip, outputChip;
    std::array<std::unique_ptr<SlotCell>, kColumnCount> cells;
    StateSelector                                      stateSelector;
    LevelMeter                                         levelMeter;
    DragValue                                          volume, pan;
    juce::TextButton                                   muteButton, soloButton;
    juce::String                                       warnings;
    juce::Rectangle<int>                               ledArea, warningArea;
    bool                                               stateModified = false;

    // Témoin d'activité MIDI.
    uint32_t     lastActivityCount = 0;
    bool         activityPrimed    = false;
    juce::uint32 lastActivityMs    = 0;
    float        ledLevel          = 0.0f;
};

// --- Grille ---------------------------------------------------------------------

RackGrid::RackGrid(const RackDocument& document, Callbacks callbacks)
    : document(document), callbacks(std::move(callbacks)) {}

RackGrid::~RackGrid() = default;

void RackGrid::refresh() {
    const auto& rows = document.rack().rows;
    while (rowViews.size() > rows.size())
        rowViews.pop_back();
    while (rowViews.size() < rows.size()) {
        rowViews.push_back(std::make_unique<RowView>(*this));
        addAndMakeVisible(*rowViews.back());
    }

    for (size_t i = 0; i < rows.size(); ++i) {
        const int rowIndex = static_cast<int>(i);
        RowFlags  flags;
        flags.modified  = document.isStateModified(rowIndex);
        flags.rehearsal = document.isRehearsal();
        flags.muted     = document.isRowMuted(rowIndex);
        flags.soloed    = document.isRowSoloed(rowIndex);
        for (int slot = 0; slot < kColumnCount; ++slot)
            flags.bypassed[slot] = document.isSlotBypassed(rowIndex, slot);
        rowViews[i]->update(rowIndex, rows[i], document.report(rowIndex), flags);
    }

    resized();
    repaint();
}

bool RackGrid::pollLiveStatus(const std::function<LiveStatus(int rowIndex)>& status) {
    const auto now             = juce::Time::getMillisecondCounter();
    bool       modifiedChanged = false;
    for (size_t i = 0; i < rowViews.size(); ++i) {
        const auto live = status(static_cast<int>(i));
        rowViews[i]->pollMidiActivity(live.midiActivity, now);
        rowViews[i]->pollLevel(live.level, now);
        modifiedChanged = rowViews[i]->setStateModified(live.stateModified) || modifiedChanged;
    }
    return modifiedChanged;
}

int RackGrid::preferredHeight() const {
    return kGap + static_cast<int>(rowViews.size()) * (kRowHeight + kGap);
}

int RackGrid::minimumWidth() const {
    return 2 * kGap + kHeaderWidth + kColumnCount * kMinCell + (kColumnCount - 1) * kCellGap + 10 + kMeterWidth
           + kMixWidth;
}

void RackGrid::paint(juce::Graphics& g) {
    g.fillAll(theme::background);
    if (rowViews.empty()) {
        g.setColour(theme::text);
        g.setFont(juce::FontOptions(15.0f, juce::Font::bold));
        g.drawText(ui("AUCUNE LIGNE. « + MIDI » AJOUTE UN INSTRUMENT, « + AUDIO » UNE ENTRÉE."),
                   getLocalBounds().withHeight(140), juce::Justification::centred);
    }
}

void RackGrid::resized() {
    int y = kGap;
    for (auto& row : rowViews) {
        row->setBounds(kGap, y, getWidth() - 2 * kGap, kRowHeight);
        y += kRowHeight + kGap;
    }
}

} // namespace up::app
