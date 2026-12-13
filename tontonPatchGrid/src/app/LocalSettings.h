#pragma once

// LocalSettings.h — réglages propres à CETTE machine : carte son et buffer.
//
// ~/.config/tontonPatchGrid/settings.xml, jamais dans le rack : le rack reste
// portable d'une machine à l'autre.

#include <string>

#include <juce_core/juce_core.h>

#include "app/PluginCatalog.h"

namespace up::app {

struct LocalSettings {
    std::string inputDevice;  // Périphérique audio (nom JACK) ; vide : choix automatique
    std::string outputDevice;
    int         bufferSize = 0;  // Échantillons ; 0 : taille du serveur audio

    static juce::File file() { return PluginCatalog::settingsDirectory().getChildFile("settings.xml"); }

    static LocalSettings load() {
        LocalSettings settings;
        if (const auto xml = juce::parseXML(file())) {
            settings.inputDevice  = xml->getStringAttribute("audioInput").toStdString();
            settings.outputDevice = xml->getStringAttribute("audioOutput").toStdString();
            settings.bufferSize   = xml->getIntAttribute("bufferSize", 0);
        }
        return settings;
    }

    bool save() const {
        if (! file().getParentDirectory().createDirectory())
            return false;
        juce::XmlElement xml("PATCH_GRID_SETTINGS");
        xml.setAttribute("audioInput", juce::String::fromUTF8(inputDevice.c_str()));
        xml.setAttribute("audioOutput", juce::String::fromUTF8(outputDevice.c_str()));
        xml.setAttribute("bufferSize", bufferSize);
        return xml.writeTo(file());
    }
};

} // namespace up::app
