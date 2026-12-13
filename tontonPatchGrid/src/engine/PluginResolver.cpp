#include "engine/PluginResolver.h"

#include <vector>

namespace up::engine {

namespace {

juce::Array<juce::PluginDescription> findTypes(juce::AudioPluginFormat& format, const juce::String& fileOrIdentifier) {
    juce::OwnedArray<juce::PluginDescription> found;
    format.findAllTypesForFile(found, fileOrIdentifier);

    juce::Array<juce::PluginDescription> result;
    for (const auto* description : found)
        result.add(*description);
    return result;
}

} // namespace

juce::String formatNameOf(PluginFormat format) {
    return toString(format); // "VST3" / "LV2" : identiques aux noms de format JUCE
}

std::string uidOf(const juce::PluginDescription& description) {
    if (description.pluginFormatName == formatNameOf(PluginFormat::LV2))
        return description.fileOrIdentifier.toStdString();
    return juce::String::toHexString(description.uniqueId).paddedLeft('0', 8).toUpperCase().toStdString();
}

std::optional<PluginRef> refFromDescription(const juce::PluginDescription& description) {
    const auto format = pluginFormatFromString(description.pluginFormatName.toStdString());
    if (! format)
        return std::nullopt;
    return PluginRef{*format, description.name.toStdString(), uidOf(description),
                     description.fileOrIdentifier.toStdString()};
}

std::optional<juce::PluginDescription> pickDescription(const PluginRef&                           ref,
                                                       const juce::Array<juce::PluginDescription>& candidates) {
    const auto         formatName = formatNameOf(ref.format);
    const juce::String uid(ref.uid);
    const juce::String name(ref.name);

    std::optional<juce::PluginDescription> byName;
    for (const auto& candidate : candidates) {
        if (candidate.pluginFormatName != formatName)
            continue;
        if (uid.isNotEmpty() && juce::String(uidOf(candidate)).equalsIgnoreCase(uid))
            return candidate;
        if (! byName && name.isNotEmpty() && candidate.name.equalsIgnoreCase(name))
            byName = candidate;
    }
    return byName;
}

PluginResolver::PluginResolver(juce::AudioPluginFormatManager& formats) : formats(formats) {}

juce::AudioPluginFormat* PluginResolver::findFormat(PluginFormat format) const {
    const auto wanted = formatNameOf(format);
    for (auto* candidate : formats.getFormats())
        if (candidate->getName() == wanted)
            return candidate;
    return nullptr;
}

const juce::Array<juce::PluginDescription>& PluginResolver::scanDefaultLocations(juce::AudioPluginFormat& format) {
    auto [it, inserted] = scanCache.try_emplace(format.getName());
    if (inserted) {
        auto identifiers = format.searchPathsForPlugins(format.getDefaultLocationsToSearch(), true, false);
        // LV2 renvoie le chemin du bundle une fois par plugin qu'il contient :
        // sans dédoublonnage, chaque bundle serait rechargé N fois (N×N descriptions).
        identifiers.removeDuplicates(false);
        for (const auto& identifier : identifiers)
            it->second.addArray(findTypes(format, identifier));
    }
    return it->second;
}

std::optional<juce::PluginDescription> PluginResolver::resolve(const PluginRef& ref, std::string& error) {
    auto* format = findFormat(ref.format);
    if (format == nullptr) {
        error = std::string("Format ") + toString(ref.format) + " non disponible dans ce build";
        return std::nullopt;
    }

    // 1. Pistes directes. L'uid n'est une piste que pour LV2 (c'est l'URI) ;
    //    un chemin VST3 doit être absolu pour être testé.
    std::vector<std::string> hints{ref.identifier};
    if (ref.format == PluginFormat::LV2)
        hints.push_back(ref.uid);

    for (const auto& hint : hints) {
        if (hint.empty())
            continue;
        if (ref.format == PluginFormat::VST3 && ! juce::File::isAbsolutePath(hint))
            continue;
        if (! format->fileMightContainThisPluginType(hint))
            continue;

        const auto candidates = findTypes(*format, hint);
        if (auto match = pickDescription(ref, candidates))
            return match;
        // Référence minimale écrite à la main : juste un chemin/URI sans ambiguïté.
        if (ref.uid.empty() && ref.name.empty() && candidates.size() == 1)
            return candidates.getFirst();
    }

    // 2. Catalogue de la machine.
    if (knownPlugins != nullptr)
        if (auto match = pickDescription(ref, knownPlugins->getTypes()))
            return match;

    // 3. Relocalisation (machine différente, plugin déplacé ou mis à jour).
    if (auto match = pickDescription(ref, scanDefaultLocations(*format)))
        return match;

    error = "Plugin introuvable : " + (ref.name.empty() ? ref.uid : ref.name) + " (" + toString(ref.format) + ")";
    return std::nullopt;
}

std::unique_ptr<juce::AudioPluginInstance> PluginResolver::instantiate(const PluginRef& ref, double sampleRate,
                                                                       int blockSize, std::string& error) {
    const auto description = resolve(ref, error);
    if (! description)
        return nullptr;

    juce::String message;
    auto         instance = formats.createPluginInstance(*description, sampleRate, blockSize, message);
    if (instance == nullptr)
        error = "Échec d'instanciation de " + description->name.toStdString() + " : " + message.toStdString();
    return instance;
}

} // namespace up::engine
