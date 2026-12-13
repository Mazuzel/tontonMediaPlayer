#include "plugin/InstrumentLibrary.h"

namespace tms::library
{
namespace
{

constexpr const char* kBundlePrefix = "bundle:";
constexpr const char* kLibraryPrefix = "library:";

juce::String relativePath (const juce::File& file, const juce::File& root)
{
    return file.getRelativePathFrom (root).replaceCharacter ('\\', '/');
}

juce::File findByName (const juce::File& dir, const juce::String& fileName)
{
    if (fileName.isEmpty() || ! dir.isDirectory())
        return {};
    const auto direct = dir.getChildFile (fileName);
    if (direct.existsAsFile())
        return direct;
    const auto found = dir.findChildFiles (juce::File::findFiles, true, fileName, juce::File::FollowSymlinks::noCycles);
    return found.isEmpty() ? juce::File() : found.getFirst();
}

// Le fichier est-il déjà sous la racine active (bundle, sinon bibliothèque) ?
bool isInsideActiveRoot (const juce::File& file)
{
    const auto bundle = bundleRoot();
    const auto root = bundle != juce::File() ? bundle : libraryDir();
    return file.isAChildOf (root);
}

} // namespace

juce::File bundleRoot()
{
    const auto value = juce::SystemStats::getEnvironmentVariable (kBundleEnvVar, {});
    if (value.isEmpty() || ! juce::File::isAbsolutePath (value))
        return {};
    const juce::File dir (value);
    return dir.isDirectory() ? dir : juce::File();
}

juce::File libraryDir()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("tontonMorphSound");
}

juce::File activeInstrumentsDir()
{
    const auto bundle = bundleRoot();
    return bundle != juce::File() ? bundle.getChildFile (kBundleInstrumentsDir) : libraryDir();
}

juce::String describeActiveRoot()
{
    const auto bundle = bundleRoot();
    if (bundle != juce::File())
        return juce::String::fromUTF8 ("Bundle : ") + bundle.getFullPathName();
    return juce::String::fromUTF8 ("Bibliothèque : ") + libraryDir().getFullPathName();
}

juce::String makeReference (const juce::File& file)
{
    const auto bundle = bundleRoot();
    if (bundle != juce::File() && file.isAChildOf (bundle))
        return kBundlePrefix + relativePath (file, bundle);
    if (file.isAChildOf (libraryDir()))
        return kLibraryPrefix + relativePath (file, libraryDir());
    return file.getFullPathName();
}

juce::File resolve (const juce::String& reference)
{
    if (reference.isEmpty())
        return {};

    const auto bundle = bundleRoot();
    juce::File exact;
    if (reference.startsWith (kBundlePrefix))
    {
        if (bundle != juce::File())
            exact = bundle.getChildFile (reference.fromFirstOccurrenceOf (kBundlePrefix, false, false));
    }
    else if (reference.startsWith (kLibraryPrefix))
    {
        exact = libraryDir().getChildFile (reference.fromFirstOccurrenceOf (kLibraryPrefix, false, false));
    }
    else if (juce::File::isAbsolutePath (reference))
    {
        exact = juce::File (reference);
    }

    const auto fileName = reference.fromLastOccurrenceOf ("/", false, false)
                              .fromLastOccurrenceOf (":", false, false)
                              .fromLastOccurrenceOf ("\\", false, false);

    // Dans un bundle, sa copie prime : la scène ne dépend pas de la bibliothèque.
    if (reference.startsWith (kBundlePrefix) && exact.existsAsFile())
        return exact;
    if (bundle != juce::File())
        if (const auto inBundle = findByName (bundle.getChildFile (kBundleInstrumentsDir), fileName); inBundle != juce::File())
            return inBundle;
    if (exact.existsAsFile())
        return exact;
    return findByName (libraryDir(), fileName);
}

juce::File importIntoActiveRoot (const juce::File& file, juce::String& error)
{
    if (isInsideActiveRoot (file))
        return file;

    const auto dir = activeInstrumentsDir();
    if (! dir.createDirectory())
    {
        error = juce::String::fromUTF8 ("Impossible de créer ") + dir.getFullPathName();
        return {};
    }

    auto target = dir.getChildFile (file.getFileName());
    if (target.existsAsFile())
    {
        if (target.hasIdenticalContentTo (file))
            return target;
        target = target.getNonexistentSibling (false);
    }
    if (! file.copyFileTo (target))
    {
        error = juce::String::fromUTF8 ("Impossible de copier vers ") + target.getFullPathName();
        return {};
    }
    return target;
}

} // namespace tms::library
