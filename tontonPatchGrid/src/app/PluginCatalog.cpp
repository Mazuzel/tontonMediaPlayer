#include "app/PluginCatalog.h"

namespace up::app {

juce::File PluginCatalog::settingsDirectory() {
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("tontonPatchGrid");
}

juce::File PluginCatalog::catalogFile() const { return settingsDirectory().getChildFile("plugins.xml"); }

juce::File PluginCatalog::deadMansPedalFile() const { return settingsDirectory().getChildFile("scan-crash.txt"); }

PluginCatalog::PluginCatalog() {
    if (const auto xml = juce::parseXML(catalogFile()))
        knownPlugins.recreateFromXml(*xml);
    knownPlugins.addChangeListener(this);
}

PluginCatalog::~PluginCatalog() { knownPlugins.removeChangeListener(this); }

// Sauvegarde à chaque changement (scan, retrait) : le scan peut planter l'application.
void PluginCatalog::changeListenerCallback(juce::ChangeBroadcaster*) {
    if (! settingsDirectory().createDirectory())
        return;
    if (const auto xml = knownPlugins.createXml())
        xml->writeTo(catalogFile());
}

} // namespace up::app
