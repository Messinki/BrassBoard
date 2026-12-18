#include "Audio/PluginCatalog.h"
#include "Audio/HighPassFilterProcessor.h"
#include "Audio/PolyPitchShifterProcessor.h"
#include <algorithm>

namespace brassboard {

namespace {

// Inspects a VST3 bundle's Contents/Resources/moduleinfo.json without loading its binary,
// so instrument plugins (Kontakt 7, Serum 2, BBC SO, etc.) are never dlopen'd into BrassBoard.
bool vst3ModuleInfoLooksLikeInstrumentOnly(const juce::String& vst3Path)
{
    const juce::File bundle(vst3Path);
    if (!bundle.exists())
        return false;

    const auto modInfo = bundle.getChildFile("Contents").getChildFile("Resources").getChildFile("moduleinfo.json");
    if (!modInfo.existsAsFile())
        return false;

    const auto parsed = juce::JSON::parse(modInfo);
    auto* root = parsed.getDynamicObject();
    if (root == nullptr)
        return false;

    auto* classes = root->getProperty("Classes").getArray();
    if (classes == nullptr || classes->isEmpty())
        return false;

    bool sawAudioEffect = false;
    bool sawInstrument = false;
    for (const auto& clsVar : *classes)
    {
        auto* cls = clsVar.getDynamicObject();
        if (cls == nullptr)
            continue;
        if (cls->getProperty("Category").toString() != "Audio Module Class")
            continue;

        if (auto* subCats = cls->getProperty("Sub Categories").getArray())
        {
            bool isInst = false;
            for (const auto& sc : *subCats)
            {
                const auto s = sc.toString();
                if (s.equalsIgnoreCase("Instrument") || s.equalsIgnoreCase("Synth") || s.equalsIgnoreCase("Sampler"))
                    isInst = true;
            }
            if (isInst)
                sawInstrument = true;
            else
                sawAudioEffect = true;
        }
    }

    return sawInstrument && !sawAudioEffect;
}

} // namespace

PluginCatalog::PluginCatalog(juce::File appDataDirectory)
    : appDataDir(std::move(appDataDirectory))
{
    juce::addDefaultFormatsToManager(formatManager);
    loadCachedPluginList();
    loadStarredPlugins();
}

PluginCatalog::~PluginCatalog()
{
    cancelScanRequested.store(true, std::memory_order_relaxed);
    if (backgroundScanThread.joinable())
        backgroundScanThread.join();
}

void PluginCatalog::loadCachedPluginList()
{
    const juce::ScopedLock sl(pluginListLock);
    const auto cacheFile = appDataDir.getChildFile("plugins_cache.xml");
    if (cacheFile.existsAsFile())
    {
        if (auto xml = juce::XmlDocument::parse(cacheFile))
            knownPlugins.recreateFromXml(*xml);
    }
}

void PluginCatalog::saveCachedPluginList() const
{
    const juce::ScopedLock sl(pluginListLock);
    const auto cacheFile = appDataDir.getChildFile("plugins_cache.xml");
    if (auto xml = knownPlugins.createXml())
        xml->writeTo(cacheFile);
}

juce::String PluginCatalog::makePluginStarKey(const juce::PluginDescription& desc)
{
    return desc.pluginFormatName + "::" + desc.name + "::" + desc.fileOrIdentifier;
}

void PluginCatalog::loadStarredPlugins()
{
    const juce::ScopedLock sl(pluginListLock);
    starredPluginKeys.clear();
    const auto file = appDataDir.getChildFile("starred_plugins.json");
    if (!file.existsAsFile())
    {
        hasSavedStarsFile = false;
        return;
    }

    hasSavedStarsFile = true;
    const auto parsed = juce::JSON::parse(file);
    if (auto* arr = parsed.getArray())
    {
        for (const auto& item : *arr)
        {
            const auto key = item.toString();
            if (key.isNotEmpty())
                starredPluginKeys.insert(key);
        }
    }
}

void PluginCatalog::saveStarredPlugins() const
{
    const juce::ScopedLock sl(pluginListLock);
    juce::Array<juce::var> arr;
    for (const auto& k : starredPluginKeys)
        arr.add(k);
    const auto file = appDataDir.getChildFile("starred_plugins.json");
    file.replaceWithText(juce::JSON::toString(juce::var(arr), true));
}

bool PluginCatalog::isPluginStarred(const juce::PluginDescription& desc) const
{
    const juce::ScopedLock sl(pluginListLock);
    return starredPluginKeys.find(makePluginStarKey(desc)) != starredPluginKeys.end();
}

void PluginCatalog::setPluginStarred(const juce::PluginDescription& desc, bool starred)
{
    {
        const juce::ScopedLock sl(pluginListLock);
        hasSavedStarsFile = true;
        const auto key = makePluginStarKey(desc);
        if (starred)
            starredPluginKeys.insert(key);
        else
            starredPluginKeys.erase(key);
    }
    saveStarredPlugins();
}

bool PluginCatalog::togglePluginStarred(const juce::PluginDescription& desc)
{
    bool nowStarred = false;
    {
        const juce::ScopedLock sl(pluginListLock);
        hasSavedStarsFile = true;
        const auto key = makePluginStarKey(desc);
        if (starredPluginKeys.find(key) != starredPluginKeys.end())
        {
            starredPluginKeys.erase(key);
            nowStarred = false;
        }
        else
        {
            starredPluginKeys.insert(key);
            nowStarred = true;
        }
    }
    saveStarredPlugins();
    return nowStarred;
}

std::vector<juce::PluginDescription> PluginCatalog::getBuiltInPluginDescriptions()
{
    return {
        PolyPitchShifterProcessor::createPluginDescription(),
        HighPassFilterProcessor::createPluginDescription()
    };
}

std::unique_ptr<juce::AudioProcessor> PluginCatalog::createProcessorForDescription(const juce::PluginDescription& desc,
                                                                                   double sampleRate,
                                                                                   int blockSize,
                                                                                   juce::String& outError) const
{
    if (desc.fileOrIdentifier == HighPassFilterProcessor::kBuiltinIdentifier
        || (desc.pluginFormatName == HighPassFilterProcessor::kBuiltinFormatName
            && desc.name.equalsIgnoreCase(HighPassFilterProcessor::kBuiltinName)))
    {
        return std::make_unique<HighPassFilterProcessor>();
    }

    if (desc.fileOrIdentifier == PolyPitchShifterProcessor::kBuiltinIdentifier
        || desc.pluginFormatName == PolyPitchShifterProcessor::kBuiltinFormatName)
    {
        return std::make_unique<PolyPitchShifterProcessor>();
    }

    return formatManager.createPluginInstance(desc, sampleRate, blockSize, outError);
}

std::vector<juce::PluginDescription> PluginCatalog::getSortedPlugins(bool starredFirst) const
{
    std::vector<juce::PluginDescription> list;
    {
        const juce::ScopedLock sl(pluginListLock);
        for (const auto& d : getBuiltInPluginDescriptions())
            list.push_back(d);

        for (const auto& d : knownPlugins.getTypes())
        {
            if (!d.isInstrument)
                list.push_back(d);
        }

        std::sort(list.begin(), list.end(), [&](const juce::PluginDescription& a, const juce::PluginDescription& b)
        {
            if (starredFirst)
            {
                const bool aStar = (starredPluginKeys.find(makePluginStarKey(a)) != starredPluginKeys.end());
                const bool bStar = (starredPluginKeys.find(makePluginStarKey(b)) != starredPluginKeys.end());
                if (aStar != bStar)
                    return aStar;
            }
            const bool aBuiltin = (a.pluginFormatName == PolyPitchShifterProcessor::kBuiltinFormatName);
            const bool bBuiltin = (b.pluginFormatName == PolyPitchShifterProcessor::kBuiltinFormatName);
            if (aBuiltin != bBuiltin)
                return aBuiltin;
            const int nameCmp = a.name.compareIgnoreCase(b.name);
            if (nameCmp != 0)
                return nameCmp < 0;
            return a.pluginFormatName.compareIgnoreCase(b.pluginFormatName) < 0;
        });
    }
    return list;
}

int PluginCatalog::scanPlugins(const juce::StringArray& priorityFilter,
                               std::function<void(const juce::String&)> progressCallback)
{
    int newlyAdded = 0;
    const auto deadMansPedal = appDataDir.getChildFile("scan_crash_guard.txt");
    const auto skippedCacheFile = appDataDir.getChildFile("scanned_skipped_plugins.txt");

    juce::StringArray skippedIds;
    if (skippedCacheFile.existsAsFile())
        skippedIds.addLines(skippedCacheFile.loadFileAsString());
    bool skippedDirty = false;

    // If a previous scan crashed on a broken third-party binary, add it to the blacklist automatically
    if (deadMansPedal.existsAsFile())
    {
        const auto crashedId = deadMansPedal.loadFileAsString().trim();
        if (crashedId.isNotEmpty())
        {
            const juce::ScopedLock sl(pluginListLock);
            knownPlugins.addToBlacklist(crashedId);
        }
        deadMansPedal.deleteFile();
    }

    for (auto* format : formatManager.getFormats())
    {
        if (format == nullptr || cancelScanRequested.load(std::memory_order_relaxed))
            continue;

        const juce::String fmtName = format->getName();
        if (fmtName != "AudioUnit" && fmtName != "VST3")
            continue;

        auto searchPaths = format->getDefaultLocationsToSearch();
        auto foundIds = format->searchPathsForPlugins(searchPaths, true, false);

        for (const auto& idOrPath : foundIds)
        {
            if (cancelScanRequested.load(std::memory_order_relaxed))
                break;

            // Skip previously confirmed instruments/non-FX without loading their binaries again
            const juce::String skipKey = fmtName + "::" + idOrPath;
            if (skippedIds.contains(skipKey))
                continue;

            // Get human-readable plugin name without loading the binary into memory!
            const juce::String pluginDisplayName = format->getNameOfPluginFromIdentifier(idOrPath);

            // Skip pure virtual instruments & offline restoration / ARA hooks before loading their binaries
            if (idOrPath.containsIgnoreCase("ARAAUHook") ||
                idOrPath.containsIgnoreCase("AppleAES3") ||
                idOrPath.containsIgnoreCase("/aumu,") ||
                idOrPath.containsIgnoreCase("Instruments/") ||
                idOrPath.containsIgnoreCase("iZRX") ||
                pluginDisplayName.containsIgnoreCase("RX 10") ||
                pluginDisplayName.containsIgnoreCase("RX 11") ||
                idOrPath.containsIgnoreCase("RX 10") ||
                idOrPath.containsIgnoreCase("RX 11") ||
                idOrPath.containsIgnoreCase("Kontakt") ||
                idOrPath.containsIgnoreCase("BBC Symphony Orchestra") ||
                idOrPath.containsIgnoreCase("SINE Player") ||
                idOrPath.containsIgnoreCase("Serum") ||
                idOrPath.containsIgnoreCase("/XO.vst3") ||
                pluginDisplayName.containsIgnoreCase("Kontakt"))
            {
                continue;
            }

            if (fmtName == "VST3" && vst3ModuleInfoLooksLikeInstrumentOnly(idOrPath))
            {
                skippedIds.addIfNotAlreadyThere(skipKey);
                skippedDirty = true;
                continue;
            }

            if (!priorityFilter.isEmpty())
            {
                bool matches = false;
                for (const auto& kw : priorityFilter)
                {
                    if (pluginDisplayName.containsIgnoreCase(kw) || idOrPath.containsIgnoreCase(kw))
                    {
                        matches = true;
                        break;
                    }
                }
                if (!matches)
                    continue;
            }

            // Skip if already in knownPlugins or blacklisted
            bool alreadyKnown = false;
            {
                const juce::ScopedLock sl(pluginListLock);
                if (knownPlugins.getBlacklistedFiles().contains(idOrPath))
                    alreadyKnown = true;
                else
                {
                    for (const auto& existing : knownPlugins.getTypes())
                    {
                        if (existing.fileOrIdentifier == idOrPath && existing.pluginFormatName == fmtName)
                        {
                            alreadyKnown = true;
                            break;
                        }
                    }
                }
            }
            if (alreadyKnown)
                continue;

            if (progressCallback)
                progressCallback(fmtName + ": " + (pluginDisplayName.isNotEmpty() ? pluginDisplayName : juce::File(idOrPath).getFileName()));

            deadMansPedal.replaceWithText(idOrPath);

            juce::OwnedArray<juce::PluginDescription> results;
            format->findAllTypesForFile(results, idOrPath);
            bool foundAnyFx = false;
            {
                const juce::ScopedLock sl(pluginListLock);
                for (auto* desc : results)
                {
                    if (desc == nullptr || desc->isInstrument)
                        continue;

                    foundAnyFx = true;
                    if (knownPlugins.addType(*desc))
                    {
                        ++newlyAdded;
                        // On very first run before user edits stars, pre-star Pro-R & Timeless 3
                        if (!hasSavedStarsFile &&
                            (desc->name.containsIgnoreCase("Pro-R") || desc->name.containsIgnoreCase("Timeless 3")))
                        {
                            starredPluginKeys.insert(makePluginStarKey(*desc));
                        }
                    }
                }
            }

            if (!foundAnyFx)
            {
                skippedIds.addIfNotAlreadyThere(skipKey);
                skippedDirty = true;
            }

            deadMansPedal.deleteFile();
        }
    }

    if (skippedDirty)
        skippedCacheFile.replaceWithText(skippedIds.joinIntoString("\n"));

    if (newlyAdded > 0)
    {
        saveCachedPluginList();
        if (!hasSavedStarsFile && !starredPluginKeys.empty())
        {
            hasSavedStarsFile = true;
            saveStarredPlugins();
        }
    }

    return newlyAdded;
}

void PluginCatalog::startBackgroundFullScan(std::function<void(const juce::String&)> onProgress,
                                            std::function<void(int)> onFinished)
{
    if (scanningInProgress.exchange(true))
        return;

    if (backgroundScanThread.joinable())
        backgroundScanThread.join();

    cancelScanRequested.store(false, std::memory_order_relaxed);
    backgroundScanThread = std::thread([this, onProgress = std::move(onProgress), onFinished = std::move(onFinished)]()
    {
        const int added = scanPlugins({}, [onProgress](const juce::String& status)
        {
            if (onProgress)
                juce::MessageManager::callAsync([onProgress, status]() { onProgress(status); });
        });

        scanningInProgress.store(false, std::memory_order_relaxed);
        if (onFinished)
            juce::MessageManager::callAsync([onFinished, added]() { onFinished(added); });
    });
}

std::optional<juce::PluginDescription> PluginCatalog::findPluginByName(const juce::String& nameContains,
                                                                       const juce::String& preferredFormat) const
{
    std::optional<juce::PluginDescription> fallback;
    for (const auto& desc : getBuiltInPluginDescriptions())
    {
        if (desc.name.containsIgnoreCase(nameContains) || desc.descriptiveName.containsIgnoreCase(nameContains))
        {
            if (preferredFormat.isEmpty() || desc.pluginFormatName.equalsIgnoreCase(preferredFormat))
                return desc;
            if (!fallback.has_value())
                fallback = desc;
        }
    }

    const juce::ScopedLock sl(pluginListLock);
    for (const auto& desc : knownPlugins.getTypes())
    {
        if (desc.name.containsIgnoreCase(nameContains) && !desc.isInstrument)
        {
            if (preferredFormat.isEmpty() || desc.pluginFormatName.equalsIgnoreCase(preferredFormat))
                return desc;
            if (!fallback.has_value())
                fallback = desc;
        }
    }
    return fallback;
}

} // namespace brassboard
