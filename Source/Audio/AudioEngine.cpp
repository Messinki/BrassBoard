#include "Audio/AudioEngine.h"
#include "Audio/PolyPitchShifterProcessor.h"
#include <algorithm>
#include <cmath>

namespace brassboard {

AudioEngine::AudioEngine()
{
    juce::addDefaultFormatsToManager(formatManager);
    activeRuntime = std::make_shared<ActiveRuntime>();
    activeConfig = RigSet::createEmptyDefault("Trumpet Starter");
    for (auto& v : pedalPressed) v.store(false);
    for (auto& v : pedalToggleState) v.store(false);
    expressionValues[0].store(1.0f);
    expressionValues[1].store(0.0f);
    loadCachedPluginList();
    loadStarredPlugins();
}

AudioEngine::~AudioEngine()
{
    cancelScanRequested.store(true, std::memory_order_relaxed);
    if (backgroundScanThread.joinable())
        backgroundScanThread.join();
    shutdownAudio();
}

juce::File AudioEngine::getAppDataDirectory()
{
    auto dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                   .getChildFile("Application Support")
                   .getChildFile("BrassBoard");
    if (!dir.exists())
        dir.createDirectory();
    return dir;
}

void AudioEngine::initialiseAudio(bool autoPreferFocusrite)
{
    // Initialize with generous channel count (16 in / 16 out) to support Clarett 8Pre USB & future multi-input rigs
    auto err = deviceManager.initialise(16, 16, nullptr, true);
    if (err.isNotEmpty())
        DBG("AudioEngine initialise warning: " << err);

    if (autoPreferFocusrite)
    {
        if (auto* type = deviceManager.getCurrentDeviceTypeObject())
        {
            type->scanForDevices();
            const auto inputNames = type->getDeviceNames(true);
            const auto outputNames = type->getDeviceNames(false);

            juce::String preferredIn, preferredOut;
            for (const auto& name : inputNames)
            {
                if (name.containsIgnoreCase("Clarett") || name.containsIgnoreCase("Focusrite") || name.containsIgnoreCase("Scarlett"))
                {
                    preferredIn = name;
                    break;
                }
            }
            for (const auto& name : outputNames)
            {
                if (name.containsIgnoreCase("Clarett") || name.containsIgnoreCase("Focusrite") || name.containsIgnoreCase("Scarlett"))
                {
                    preferredOut = name;
                    break;
                }
            }

            auto setup = deviceManager.getAudioDeviceSetup();
            bool changed = false;
            if (preferredIn.isNotEmpty())
            {
                setup.inputDeviceName = preferredIn;
                setup.useDefaultInputChannels = true;
                changed = true;
            }
            if (preferredOut.isNotEmpty())
            {
                setup.outputDeviceName = preferredOut;
                setup.useDefaultOutputChannels = true;
                changed = true;
            }

            // Target ultra-low latency: 48 kHz / 64 samples (~1.33 ms per buffer)
            setup.sampleRate = 48000.0;
            setup.bufferSize = 64;

            if (changed)
            {
                auto setupErr = deviceManager.setAudioDeviceSetup(setup, true);
                if (setupErr.isNotEmpty())
                    DBG("Preferred Clarett setup fallback: " << setupErr);
            }
            else
            {
                // Still request low-latency buffer on default Mac audio if supported
                if (auto* dev = deviceManager.getCurrentAudioDevice())
                {
                    auto sizes = dev->getAvailableBufferSizes();
                    if (sizes.contains(64))
                    {
                        setup.bufferSize = 64;
                        deviceManager.setAudioDeviceSetup(setup, true);
                    }
                    else if (sizes.contains(128))
                    {
                        setup.bufferSize = 128;
                        deviceManager.setAudioDeviceSetup(setup, true);
                    }
                }
            }
        }
    }

    deviceManager.addAudioCallback(this);
}

void AudioEngine::shutdownAudio()
{
    deviceManager.removeAudioCallback(this);
    {
        const juce::SpinLock::ScopedLockType sl(runtimeSwapLock);
        if (activeRuntime)
        {
            for (auto& ch : activeRuntime->channels)
                if (ch) ch->releaseResources();
            activeRuntime->channels.clear();
        }
    }
    deviceManager.closeAudioDevice();
}

AudioLatencyInfo AudioEngine::getLatencyInfo() const
{
    AudioLatencyInfo info;
    if (auto* dev = deviceManager.getCurrentAudioDevice())
    {
        info.deviceName = dev->getName();
        info.sampleRate = dev->getCurrentSampleRate();
        info.bufferSize = dev->getCurrentBufferSizeSamples();
        const double sr = info.sampleRate > 0.0 ? info.sampleRate : 48000.0;
        info.inputLatencyMs = (static_cast<double>(dev->getInputLatencyInSamples()) / sr) * 1000.0;
        info.outputLatencyMs = (static_cast<double>(dev->getOutputLatencyInSamples()) / sr) * 1000.0;
        info.roundTripMs = ((static_cast<double>(dev->getInputLatencyInSamples()
                           + dev->getOutputLatencyInSamples()
                           + info.bufferSize)) / sr) * 1000.0;
        info.activeInputs = dev->getActiveInputChannels().countNumberOfSetBits();
        info.activeOutputs = dev->getActiveOutputChannels().countNumberOfSetBits();
    }
    return info;
}

juce::StringArray AudioEngine::getInputChannelNames() const
{
    if (auto* dev = deviceManager.getCurrentAudioDevice())
        return dev->getInputChannelNames();
    return { "Input 1", "Input 2", "Input 3", "Input 4", "Input 5", "Input 6", "Input 7", "Input 8" };
}

juce::StringArray AudioEngine::getOutputChannelNames() const
{
    if (auto* dev = deviceManager.getCurrentAudioDevice())
        return dev->getOutputChannelNames();
    return { "Output 1", "Output 2", "Output 3", "Output 4", "Output 5", "Output 6", "Output 7", "Output 8" };
}

void AudioEngine::loadCachedPluginList()
{
    const juce::ScopedLock sl(pluginListLock);
    const auto cacheFile = getAppDataDirectory().getChildFile("plugins_cache.xml");
    if (cacheFile.existsAsFile())
    {
        if (auto xml = juce::XmlDocument::parse(cacheFile))
            knownPlugins.recreateFromXml(*xml);
    }
}

void AudioEngine::saveCachedPluginList() const
{
    const juce::ScopedLock sl(pluginListLock);
    const auto cacheFile = getAppDataDirectory().getChildFile("plugins_cache.xml");
    if (auto xml = knownPlugins.createXml())
        xml->writeTo(cacheFile);
}

juce::String AudioEngine::makePluginStarKey(const juce::PluginDescription& desc)
{
    return desc.pluginFormatName + "::" + desc.name + "::" + desc.fileOrIdentifier;
}

void AudioEngine::loadStarredPlugins()
{
    const juce::ScopedLock sl(pluginListLock);
    starredPluginKeys.clear();
    const auto file = getAppDataDirectory().getChildFile("starred_plugins.json");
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

void AudioEngine::saveStarredPlugins() const
{
    const juce::ScopedLock sl(pluginListLock);
    juce::Array<juce::var> arr;
    for (const auto& k : starredPluginKeys)
        arr.add(k);
    const auto file = getAppDataDirectory().getChildFile("starred_plugins.json");
    file.replaceWithText(juce::JSON::toString(juce::var(arr), true));
}

bool AudioEngine::isPluginStarred(const juce::PluginDescription& desc) const
{
    const juce::ScopedLock sl(pluginListLock);
    return starredPluginKeys.find(makePluginStarKey(desc)) != starredPluginKeys.end();
}

void AudioEngine::setPluginStarred(const juce::PluginDescription& desc, bool starred)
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

bool AudioEngine::togglePluginStarred(const juce::PluginDescription& desc)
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

std::vector<juce::PluginDescription> AudioEngine::getBuiltInPluginDescriptions()
{
    return {
        PolyPitchShifterProcessor::createPluginDescription()
    };
}

std::unique_ptr<juce::AudioProcessor> AudioEngine::createProcessorForDescription(const juce::PluginDescription& desc,
                                                                                 double sampleRate,
                                                                                 int blockSize,
                                                                                 juce::String& outError) const
{
    if (desc.pluginFormatName == PolyPitchShifterProcessor::kBuiltinFormatName ||
        desc.fileOrIdentifier == PolyPitchShifterProcessor::kBuiltinIdentifier)
    {
        return std::make_unique<PolyPitchShifterProcessor>();
    }

    return formatManager.createPluginInstance(desc, sampleRate, blockSize, outError);
}

std::vector<juce::PluginDescription> AudioEngine::getSortedPlugins(bool starredFirst) const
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
                    return aStar; // Starred always first!
            }
            const bool aBuiltin = (a.pluginFormatName == PolyPitchShifterProcessor::kBuiltinFormatName);
            const bool bBuiltin = (b.pluginFormatName == PolyPitchShifterProcessor::kBuiltinFormatName);
            if (aBuiltin != bBuiltin)
                return aBuiltin; // Built-in BrassBoard DSP FX stay easy to find at top of unstarred list
            const int nameCmp = a.name.compareIgnoreCase(b.name);
            if (nameCmp != 0)
                return nameCmp < 0;
            return a.pluginFormatName.compareIgnoreCase(b.pluginFormatName) < 0;
        });
    }
    return list;
}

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

int AudioEngine::scanPlugins(const juce::StringArray& priorityFilter,
                             std::function<void(const juce::String&)> progressCallback)
{
    int newlyAdded = 0;
    const auto deadMansPedal = getAppDataDirectory().getChildFile("scan_crash_guard.txt");
    const auto skippedCacheFile = getAppDataDirectory().getChildFile("scanned_skipped_plugins.txt");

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

void AudioEngine::startBackgroundFullScan(std::function<void(const juce::String&)> onProgress,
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

std::optional<juce::PluginDescription> AudioEngine::findPluginByName(const juce::String& nameContains,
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

std::shared_ptr<AudioEngine::ActiveRuntime> AudioEngine::getRuntimeSnapshot() const
{
    const juce::SpinLock::ScopedLockType sl(runtimeSwapLock);
    return activeRuntime;
}

void AudioEngine::swapRuntime(std::shared_ptr<ActiveRuntime> newRuntime)
{
    std::shared_ptr<ActiveRuntime> oldRuntime;
    {
        // Wait for any in-flight CoreAudio callback to finish before swapping & tearing down old plugins
        const juce::ScopedLock audioLock(deviceManager.getAudioCallbackLock());
        const juce::SpinLock::ScopedLockType sl(runtimeSwapLock);
        oldRuntime = activeRuntime;
        activeRuntime = std::move(newRuntime);
        // Brief 5 ms fade-in to guarantee zero pop/click on Set switch
        postSwapFadeSamples.store(static_cast<int>(currentSampleRate.load() * 0.005), std::memory_order_relaxed);
    }

    // Release old runtime safely now that CoreAudio is guaranteed to be on newRuntime
    if (oldRuntime)
    {
        for (auto& ch : oldRuntime->channels)
            if (ch) ch->releaseResources();
    }
}

bool AudioEngine::loadRigSet(const RigSet& newSet, juce::String* outWarnings)
{
    juce::StringArray warnings;
    const double sr = currentSampleRate.load(std::memory_order_relaxed);
    const int bs = std::max(64, currentBlockSize.load(std::memory_order_relaxed));

    auto newRuntime = std::make_shared<ActiveRuntime>();
    RigSet sanitizedSet = newSet;

    if (sanitizedSet.channels.empty())
    {
        InputChannelConfig ch;
        ch.id = juce::Uuid().toString();
        ch.name = "Trumpet";
        sanitizedSet.channels.push_back(ch);
    }

    tempoClock.setBpm(sanitizedSet.defaultBpm);

    for (auto& chCfg : sanitizedSet.channels)
    {
        chCfg.ensureDefaultPatchConnections();
        auto strip = std::make_shared<ChannelStrip>(chCfg);

        for (auto& slotCfg : chCfg.fxChain)
        {
            juce::String loadErr;
            auto instance = createProcessorForDescription(slotCfg.pluginDesc, sr, bs, loadErr);

            // Fallback: try matching by plugin name if file/identifier changed across scans
            if (instance == nullptr && slotCfg.pluginDesc.name.isNotEmpty())
            {
                if (auto alt = findPluginByName(slotCfg.pluginDesc.name, slotCfg.pluginDesc.pluginFormatName))
                {
                    slotCfg.pluginDesc = *alt;
                    instance = createProcessorForDescription(*alt, sr, bs, loadErr);
                }
            }

            if (instance == nullptr)
            {
                warnings.add("Could not load " + slotCfg.displayName + " (" + slotCfg.pluginDesc.pluginFormatName + "): " + loadErr);
                continue;
            }

            auto slotNode = std::make_shared<FxSlotNode>(slotCfg, std::move(instance));
            slotNode->prepareToPlay(sr, bs, &tempoClock);

            if (slotCfg.pluginStateBase64.isNotEmpty())
            {
                juce::MemoryBlock state;
                if (state.fromBase64Encoding(slotCfg.pluginStateBase64) && state.getSize() > 0)
                    slotNode->getProcessor()->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
            }
            else if (slotCfg.wetMode == WetExtractionMode::Plugin100PercentWet)
            {
                slotNode->autoConfigureWetOnly();
            }

            slotNode->applyDelaySyncForBpm(sanitizedSet.defaultBpm);
            strip->addSlot(slotNode);
        }

        strip->prepareStripOnly(sr, bs);
        newRuntime->channels.push_back(strip);
    }

    {
        const juce::SpinLock::ScopedLockType sl(midiConfigLock);
        activeConfig = sanitizedSet;
    }
    swapRuntime(newRuntime);
    applyInitialPedalStates();

    if (outWarnings != nullptr && !warnings.isEmpty())
        *outWarnings = warnings.joinIntoString("\n");

    if (onRigStructureChanged)
        onRigStructureChanged();
    if (onBpmChanged)
        onBpmChanged(tempoClock.getBpm());

    return warnings.isEmpty();
}

void AudioEngine::applyInitialPedalStates()
{
    for (int i = 0; i < 10; ++i)
    {
        pedalPressed[static_cast<size_t>(i)].store(false, std::memory_order_relaxed);
        const auto& p = activeConfig.fcbPedals[static_cast<size_t>(i)];
        bool initialOn = false;
        if (p.action == PedalActionType::ToggleFxSlot)
        {
            if (auto slot = findLiveSlot(p.targetChannelId, p.targetSlotId))
                initialOn = slot->isEnabled();
        }
        pedalToggleState[static_cast<size_t>(i)].store(initialOn, std::memory_order_relaxed);
    }

    // Initialize expression pedal visual positions to reflect initial rig state
    for (int e = 0; e < 2; ++e)
    {
        expressionOutOfSync[static_cast<size_t>(e)].store(false, std::memory_order_relaxed);
        expressionPreCutValues[static_cast<size_t>(e)].store(0.0f, std::memory_order_relaxed);
        expressionCatchUntilMs[static_cast<size_t>(e)].store(0.0, std::memory_order_relaxed);

        const auto& exp = activeConfig.expressionPedals[static_cast<size_t>(e)];
        if (exp.targetType == ExpressionTargetType::ChannelWetGain)
        {
            expressionValues[static_cast<size_t>(e)].store(1.0f, std::memory_order_relaxed);
        }
        else if (exp.targetType == ExpressionTargetType::SlotSendGain)
        {
            const auto slot = findLiveSlot(exp.targetChannelId, exp.targetSlotId);
            const bool startOn = slot && slot->isEnabled();
            const bool reversed = exp.minValue > exp.maxValue;
            expressionValues[static_cast<size_t>(e)].store(startOn != reversed ? 1.0f : 0.0f, std::memory_order_relaxed);
        }
        else if (exp.targetType == ExpressionTargetType::SlotWetGain)
        {
            if (auto slot = findLiveSlot(exp.targetChannelId, exp.targetSlotId))
                slot->setWetZeroReset(exp.resetTailsOnGateClose);
        }
    }
}

RigSet AudioEngine::captureCurrentRigSet() const
{
    RigSet copy = activeConfig;
    copy.defaultBpm = tempoClock.getBpm();

    auto runtime = getRuntimeSnapshot();
    if (!runtime)
        return copy;

    for (auto& chCfg : copy.channels)
    {
        for (const auto& liveCh : runtime->channels)
        {
            if (liveCh && liveCh->getId() == chCfg.id)
            {
                chCfg.removeDryPolarityFlip = liveCh->getRemoveDryPolarityFlip();
                chCfg.wetMasterGain = liveCh->getWetMasterGain();
                chCfg.hpfEnabled = liveCh->isHpfEnabled();
                chCfg.hpfCutoffHz = liveCh->getHpfCutoffHz();
                chCfg.hpfSlopeDb = liveCh->getHpfSlopeDb();

                for (auto& slotCfg : chCfg.fxChain)
                {
                    if (auto liveSlot = liveCh->findSlotById(slotCfg.id))
                    {
                        liveSlot->captureStateIntoConfig();
                        slotCfg.pluginStateBase64 = liveSlot->getConfig().pluginStateBase64;
                        slotCfg.alwaysOnUtility = liveSlot->isAlwaysOnUtility();
                        slotCfg.cutoffMode = liveSlot->getCutoffMode();
                        slotCfg.resetTailsOnGateClose = liveSlot->getResetTailsOnGateClose();
                        slotCfg.wetMode = liveSlot->getWetExtractionMode();
                        slotCfg.wetGain = liveSlot->getWetGain();
                    }
                }
                break;
            }
        }
    }

    return copy;
}

juce::String AudioEngine::addPluginSlot(const juce::String& channelId,
                                        const juce::PluginDescription& desc,
                                        bool autoSetWetOnly,
                                        juce::String* outError)
{
    const double sr = currentSampleRate.load(std::memory_order_relaxed);
    const int bs = std::max(64, currentBlockSize.load(std::memory_order_relaxed));

    juce::String err;
    auto instance = createProcessorForDescription(desc, sr, bs, err);
    if (instance == nullptr)
    {
        if (outError) *outError = err;
        return {};
    }

    FxSlotConfig cfg;
    cfg.id = juce::Uuid().toString();
    cfg.displayName = desc.name;
    cfg.pluginDesc = desc;
    cfg.startEnabled = false;
    cfg.cutoffMode = CutoffMode::InputGateTails;
    cfg.wetMode = WetExtractionMode::Plugin100PercentWet;
    cfg.wetGain = 1.0f;

    // Auto-detect utility/EQ plugins so they default to Always-On Utility (pre-FX conditioning)
    const auto lowerName = desc.name.toLowerCase();
    const bool looksLikeEqOrUtility = lowerName.contains("pro-q") || lowerName.contains(" eq") ||
                                      lowerName.endsWith("eq") || lowerName.contains("equalizer") ||
                                      lowerName.contains("pro-c") || lowerName.contains("pro-g") ||
                                      lowerName.contains("pro-mb") || lowerName.contains("soothe");
    cfg.alwaysOnUtility = looksLikeEqOrUtility;

    if (lowerName.contains("timeless") || lowerName.contains("delay") || lowerName.contains("echo"))
        cfg.delaySync.mode = DelaySyncMode::HostBpmSync;

    auto newNode = std::make_shared<FxSlotNode>(cfg, std::move(instance));
    newNode->prepareToPlay(sr, bs, &tempoClock);

    if (autoSetWetOnly && !cfg.alwaysOnUtility)
        newNode->autoConfigureWetOnly();

    newNode->captureStateIntoConfig();

    // Add to activeConfig + smart default patch cables
    bool foundChannel = false;
    for (auto& ch : activeConfig.channels)
    {
        if (ch.id == channelId)
        {
            ch.ensureDefaultPatchConnections();
            const float offsetIdx = static_cast<float>(ch.fxChain.size());
            auto slotCopy = newNode->getConfig();
            slotCopy.nodeX = cfg.alwaysOnUtility ? 350.0f : (380.0f + std::fmod(offsetIdx, 2.0f) * 185.0f);
            slotCopy.nodeY = 55.0f + offsetIdx * 82.0f;

            // Choose clean default feed source: existing always-on EQ if present, else HPF
            juce::String feedSrc = kNodeInputHpf;
            for (const auto& existing : ch.fxChain)
                if (existing.alwaysOnUtility)
                    feedSrc = existing.id;

            ch.fxChain.push_back(slotCopy);

            if (slotCopy.alwaysOnUtility)
            {
                ch.patchConnections.push_back({ feedSrc, slotCopy.id });
            }
            else
            {
                ch.patchConnections.push_back({ feedSrc, slotCopy.id });
                ch.patchConnections.push_back({ slotCopy.id, kNodeWetOut });
            }

            foundChannel = true;
            break;
        }
    }
    if (!foundChannel)
        return {};

    // Rebuild lightweight runtime wrapper sharing existing live FxSlotNodes + newNode
    auto oldRuntime = getRuntimeSnapshot();
    auto newRuntime = std::make_shared<ActiveRuntime>();
    for (const auto& chCfg : activeConfig.channels)
    {
        std::shared_ptr<ChannelStrip> oldStrip;
        if (oldRuntime)
        {
            for (const auto& c : oldRuntime->channels)
                if (c && c->getId() == chCfg.id) { oldStrip = c; break; }
        }

        auto newStrip = std::make_shared<ChannelStrip>(chCfg);
        if (oldStrip)
        {
            newStrip->setRemoveDryPolarityFlip(oldStrip->getRemoveDryPolarityFlip());
            newStrip->setWetMasterGain(oldStrip->getWetMasterGain());
            newStrip->setHpfEnabled(oldStrip->isHpfEnabled());
            newStrip->setHpfCutoffHz(oldStrip->getHpfCutoffHz());
            newStrip->setHpfSlopeDb(oldStrip->getHpfSlopeDb());
            for (const auto& existingSlot : oldStrip->getSlots())
                newStrip->addSlot(existingSlot);
        }
        if (chCfg.id == channelId)
            newStrip->addSlot(newNode);

        // Prepare ONLY the new ChannelStrip wrapper & DAG plan — never re-prepare already-live FxSlotNodes!
        newStrip->prepareStripOnly(sr, bs);
        newRuntime->channels.push_back(newStrip);
    }

    {
        const juce::SpinLock::ScopedLockType sl(runtimeSwapLock);
        activeRuntime = newRuntime;
    }

    if (onRigStructureChanged)
        onRigStructureChanged();

    return cfg.id;
}

bool AudioEngine::removePluginSlot(const juce::String& channelId, const juce::String& slotId)
{
    bool removed = false;
    for (auto& ch : activeConfig.channels)
    {
        if (ch.id == channelId)
        {
            auto it = std::remove_if(ch.fxChain.begin(), ch.fxChain.end(),
                                     [&](const FxSlotConfig& s) { return s.id == slotId; });
            if (it != ch.fxChain.end())
            {
                ch.fxChain.erase(it, ch.fxChain.end());
                removed = true;
            }
            // Also remove any patch cables attached to this removed node
            ch.patchConnections.erase(
                std::remove_if(ch.patchConnections.begin(), ch.patchConnections.end(),
                               [&](const PatchConnection& c) { return c.fromNodeId == slotId || c.toNodeId == slotId; }),
                ch.patchConnections.end());
            break;
        }
    }
    if (!removed)
        return false;

    // Clear any pedal/expression references to this slot
    {
        const juce::SpinLock::ScopedLockType sl(midiConfigLock);
        for (auto& p : activeConfig.fcbPedals)
        {
            if (p.targetSlotId == slotId)
            {
                p.action = PedalActionType::Unassigned;
                p.targetSlotId.clear();
            }
        }
        for (auto& e : activeConfig.expressionPedals)
        {
            if (e.targetSlotId == slotId)
            {
                e.targetType = ExpressionTargetType::Unassigned;
                e.targetSlotId.clear();
            }
        }
    }

    const double sr = currentSampleRate.load(std::memory_order_relaxed);
    const int bs = std::max(64, currentBlockSize.load(std::memory_order_relaxed));

    auto oldRuntime = getRuntimeSnapshot();
    auto newRuntime = std::make_shared<ActiveRuntime>();
    std::shared_ptr<FxSlotNode> removedSlot;

    for (const auto& chCfg : activeConfig.channels)
    {
        auto newStrip = std::make_shared<ChannelStrip>(chCfg);
        if (oldRuntime)
        {
            for (const auto& c : oldRuntime->channels)
            {
                if (c && c->getId() == chCfg.id)
                {
                    newStrip->setRemoveDryPolarityFlip(c->getRemoveDryPolarityFlip());
                    newStrip->setWetMasterGain(c->getWetMasterGain());
                    newStrip->setHpfEnabled(c->isHpfEnabled());
                    newStrip->setHpfCutoffHz(c->getHpfCutoffHz());
                    newStrip->setHpfSlopeDb(c->getHpfSlopeDb());
                    for (const auto& s : c->getSlots())
                    {
                        if (s && s->getId() == slotId)
                            removedSlot = s;
                        else if (s)
                            newStrip->addSlot(s);
                    }
                    break;
                }
            }
        }
        // Prepare ONLY the new ChannelStrip wrapper — never re-prepare surviving live FxSlotNodes!
        newStrip->prepareStripOnly(sr, bs);
        newRuntime->channels.push_back(newStrip);
    }

    {
        // Wait for any in-flight CoreAudio callback to exit before releasing removedSlot!
        const juce::ScopedLock audioLock(deviceManager.getAudioCallbackLock());
        const juce::SpinLock::ScopedLockType sl(runtimeSwapLock);
        activeRuntime = newRuntime;
    }

    if (removedSlot)
        removedSlot->releaseResources();

    if (onRigStructureChanged)
        onRigStructureChanged();

    return true;
}

void AudioEngine::rebuildRuntimeTopologyKeepingLiveSlots()
{
    const double sr = currentSampleRate.load(std::memory_order_relaxed);
    const int bs = std::max(64, currentBlockSize.load(std::memory_order_relaxed));

    auto oldRuntime = getRuntimeSnapshot();
    auto newRuntime = std::make_shared<ActiveRuntime>();

    for (const auto& chCfg : activeConfig.channels)
    {
        auto newStrip = std::make_shared<ChannelStrip>(chCfg);
        std::shared_ptr<ChannelStrip> oldStrip;
        if (oldRuntime)
        {
            for (const auto& c : oldRuntime->channels)
                if (c && c->getId() == chCfg.id) { oldStrip = c; break; }
        }
        if (oldStrip)
        {
            newStrip->setRemoveDryPolarityFlip(oldStrip->getRemoveDryPolarityFlip());
            newStrip->setWetMasterGain(oldStrip->getWetMasterGain());
            newStrip->setHpfEnabled(oldStrip->isHpfEnabled());
            newStrip->setHpfCutoffHz(oldStrip->getHpfCutoffHz());
            newStrip->setHpfSlopeDb(oldStrip->getHpfSlopeDb());
            for (const auto& slotCfg : chCfg.fxChain)
            {
                if (auto liveSlot = oldStrip->findSlotById(slotCfg.id))
                    newStrip->addSlot(liveSlot);
            }
        }
        // CRITICAL: Call prepareStripOnly() so we NEVER touch live FxSlotNodes currently executing on CoreAudio!
        newStrip->prepareStripOnly(sr, bs);
        newRuntime->channels.push_back(newStrip);
    }

    const juce::SpinLock::ScopedLockType sl(runtimeSwapLock);
    activeRuntime = newRuntime;
}

bool AudioEngine::addPatchConnection(const juce::String& channelId, const juce::String& fromNodeId, const juce::String& toNodeId)
{
    bool changed = false;
    for (auto& ch : activeConfig.channels)
    {
        if (ch.id != channelId) continue;
        if (ch.hasConnection(fromNodeId, toNodeId))
            return false;
        if (ch.wouldCreateCycle(fromNodeId, toNodeId))
            return false;
        ch.patchConnections.push_back({ fromNodeId, toNodeId });
        changed = true;
        break;
    }
    if (!changed)
        return false;

    rebuildRuntimeTopologyKeepingLiveSlots();
    return true;
}

bool AudioEngine::removePatchConnection(const juce::String& channelId, const juce::String& fromNodeId, const juce::String& toNodeId)
{
    bool changed = false;
    for (auto& ch : activeConfig.channels)
    {
        if (ch.id != channelId) continue;
        auto it = std::remove_if(ch.patchConnections.begin(), ch.patchConnections.end(),
                                 [&](const PatchConnection& c) { return c.fromNodeId == fromNodeId && c.toNodeId == toNodeId; });
        if (it != ch.patchConnections.end())
        {
            ch.patchConnections.erase(it, ch.patchConnections.end());
            changed = true;
        }
        break;
    }
    if (!changed)
        return false;

    rebuildRuntimeTopologyKeepingLiveSlots();
    return true;
}

void AudioEngine::setNodePosition(const juce::String& channelId, const juce::String& nodeId, float x, float y)
{
    const float cx = std::max(8.0f, x);
    const float cy = std::max(8.0f, y);
    for (auto& ch : activeConfig.channels)
    {
        if (ch.id != channelId) continue;
        if (nodeId == kNodeDryIn)        { ch.dryInX = cx; ch.dryInY = cy; }
        else if (nodeId == kNodeInputHpf){ ch.hpfX = cx; ch.hpfY = cy; }
        else if (nodeId == kNodeWetOut)  { ch.wetOutX = cx; ch.wetOutY = cy; }
        else
        {
            for (auto& s : ch.fxChain)
                if (s.id == nodeId) { s.nodeX = cx; s.nodeY = cy; break; }
        }
        break;
    }
}

void AudioEngine::autoLayoutChannelGraph(const juce::String& channelId)
{
    for (auto& ch : activeConfig.channels)
    {
        if (ch.id == channelId)
        {
            ch.autoLayoutNodes();
            break;
        }
    }
}

bool AudioEngine::movePluginSlot(const juce::String& channelId, const juce::String& slotId, int delta)
{
    if (delta == 0)
        return false;

    bool moved = false;
    for (auto& ch : activeConfig.channels)
    {
        if (ch.id == channelId)
        {
            for (size_t i = 0; i < ch.fxChain.size(); ++i)
            {
                if (ch.fxChain[i].id == slotId)
                {
                    const int targetIdx = static_cast<int>(i) + delta;
                    if (targetIdx >= 0 && targetIdx < static_cast<int>(ch.fxChain.size()))
                    {
                        std::swap(ch.fxChain[i], ch.fxChain[static_cast<size_t>(targetIdx)]);
                        moved = true;
                    }
                    break;
                }
            }
            break;
        }
    }

    if (!moved)
        return false;

    rebuildRuntimeTopologyKeepingLiveSlots();

    if (onRigStructureChanged)
        onRigStructureChanged();

    return true;
}

juce::String AudioEngine::addInputChannel(const juce::String& name)
{
    InputChannelConfig ch;
    ch.id = juce::Uuid().toString();
    ch.name = name.isNotEmpty() ? name : ("Input " + juce::String(activeConfig.channels.size() + 1));
    ch.inputChannelLeft = static_cast<int>(activeConfig.channels.size());
    ch.inputChannelRight = -1;
    ch.outputChannelLeft = 0;
    ch.outputChannelRight = 1;
    ch.removeDryPolarityFlip = true;
    ch.wetMasterGain = 1.0f;
    ch.feedTuner = false;
    ch.ensureDefaultPatchConnections();

    activeConfig.channels.push_back(ch);

    const double sr = currentSampleRate.load(std::memory_order_relaxed);
    const int bs = std::max(64, currentBlockSize.load(std::memory_order_relaxed));

    auto oldRuntime = getRuntimeSnapshot();
    auto newRuntime = std::make_shared<ActiveRuntime>();
    if (oldRuntime)
        newRuntime->channels = oldRuntime->channels;

    auto newStrip = std::make_shared<ChannelStrip>(ch);
    newStrip->prepareStripOnly(sr, bs);
    newRuntime->channels.push_back(newStrip);

    {
        const juce::SpinLock::ScopedLockType sl(runtimeSwapLock);
        activeRuntime = newRuntime;
    }

    if (onRigStructureChanged)
        onRigStructureChanged();

    return ch.id;
}

bool AudioEngine::removeInputChannel(const juce::String& channelId)
{
    if (activeConfig.channels.size() <= 1)
        return false;

    auto it = std::remove_if(activeConfig.channels.begin(), activeConfig.channels.end(),
                             [&](const InputChannelConfig& c) { return c.id == channelId; });
    if (it == activeConfig.channels.end())
        return false;

    activeConfig.channels.erase(it, activeConfig.channels.end());

    auto oldRuntime = getRuntimeSnapshot();
    auto newRuntime = std::make_shared<ActiveRuntime>();
    std::shared_ptr<ChannelStrip> removedStrip;

    if (oldRuntime)
    {
        for (const auto& c : oldRuntime->channels)
        {
            if (c && c->getId() == channelId)
                removedStrip = c;
            else if (c)
                newRuntime->channels.push_back(c);
        }
    }

    {
        const juce::ScopedLock audioLock(deviceManager.getAudioCallbackLock());
        const juce::SpinLock::ScopedLockType sl(runtimeSwapLock);
        activeRuntime = newRuntime;
    }

    if (removedStrip)
        removedStrip->releaseResources();

    if (onRigStructureChanged)
        onRigStructureChanged();

    return true;
}

void AudioEngine::syncConfigParametersToRuntime()
{
    auto runtime = getRuntimeSnapshot();
    if (!runtime)
        return;

    for (const auto& chCfg : activeConfig.channels)
    {
        for (auto& liveCh : runtime->channels)
        {
            if (liveCh && liveCh->getId() == chCfg.id)
            {
                liveCh->getMutableConfig().name = chCfg.name;
                liveCh->getMutableConfig().inputChannelLeft = chCfg.inputChannelLeft;
                liveCh->getMutableConfig().inputChannelRight = chCfg.inputChannelRight;
                liveCh->getMutableConfig().outputChannelLeft = chCfg.outputChannelLeft;
                liveCh->getMutableConfig().outputChannelRight = chCfg.outputChannelRight;
                liveCh->getMutableConfig().feedTuner = chCfg.feedTuner;
                liveCh->setRemoveDryPolarityFlip(chCfg.removeDryPolarityFlip);
                liveCh->setWetMasterGain(chCfg.wetMasterGain);
                liveCh->setHpfEnabled(chCfg.hpfEnabled);
                liveCh->setHpfCutoffHz(chCfg.hpfCutoffHz);
                liveCh->setHpfSlopeDb(chCfg.hpfSlopeDb);

                for (const auto& slotCfg : chCfg.fxChain)
                {
                    if (auto liveSlot = liveCh->findSlotById(slotCfg.id))
                    {
                        liveSlot->getMutableConfig().displayName = slotCfg.displayName;
                        liveSlot->getMutableConfig().delaySync = slotCfg.delaySync;
                        liveSlot->getMutableConfig().alwaysOnUtility = slotCfg.alwaysOnUtility;
                        liveSlot->setAlwaysOnUtility(slotCfg.alwaysOnUtility);
                        liveSlot->setCutoffMode(slotCfg.cutoffMode);
                        liveSlot->setResetTailsOnGateClose(slotCfg.resetTailsOnGateClose);
                        liveSlot->setWetExtractionMode(slotCfg.wetMode);
                        liveSlot->setWetGain(slotCfg.wetGain);
                        liveSlot->applyDelaySyncForBpm(tempoClock.getBpm());
                    }
                }
                break;
            }
        }
    }
}

void AudioEngine::triggerPedalPress(int pedalIndex0to9)
{
    if (pedalIndex0to9 < 0 || pedalIndex0to9 >= 10)
        return;

    const size_t idx = static_cast<size_t>(pedalIndex0to9);
    pedalPressed[idx].store(true, std::memory_order_relaxed);

    FcbPedalConfig p;
    {
        const juce::SpinLock::ScopedLockType sl(midiConfigLock);
        p = activeConfig.fcbPedals[idx];
    }
    switch (p.action)
    {
        case PedalActionType::TapTempo:
            registerTapTempo();
            break;

        case PedalActionType::AllFxOff:
            if (p.allOffMode == AllFxOffMode::HardCutAndReset)
                killAllTails();
            else
                returnAllFxToOffDefault();
            break;

        case PedalActionType::ToggleFxSlot:
        {
            auto slot = findLiveSlot(p.targetChannelId, p.targetSlotId);
            if (!slot)
                break;

            const float fadeInMs = p.fadeInEnabled ? p.fadeInMs : 0.0f;
            const float fadeOutMs = p.fadeOutEnabled ? p.fadeOutMs : 0.0f;
            if (p.switchMode == PedalSwitchMode::Momentary)
            {
                pedalToggleState[idx].store(true, std::memory_order_relaxed);
                slot->setEnabled(true, p.releaseCutoffMode, p.resetTailsOnGateClose, fadeInMs);
            }
            else
            {
                const bool nextState = !slot->isEnabled();
                pedalToggleState[idx].store(nextState, std::memory_order_relaxed);
                slot->setEnabled(nextState, p.releaseCutoffMode, p.resetTailsOnGateClose, nextState ? fadeInMs : fadeOutMs);
            }
            break;
        }

        case PedalActionType::Unassigned:
            break;
    }
}

void AudioEngine::triggerPedalRelease(int pedalIndex0to9)
{
    if (pedalIndex0to9 < 0 || pedalIndex0to9 >= 10)
        return;

    const size_t idx = static_cast<size_t>(pedalIndex0to9);
    pedalPressed[idx].store(false, std::memory_order_relaxed);

    FcbPedalConfig p;
    {
        const juce::SpinLock::ScopedLockType sl(midiConfigLock);
        p = activeConfig.fcbPedals[idx];
    }
    if (p.action == PedalActionType::ToggleFxSlot && p.switchMode == PedalSwitchMode::Momentary)
    {
        pedalToggleState[idx].store(false, std::memory_order_relaxed);
        if (auto slot = findLiveSlot(p.targetChannelId, p.targetSlotId))
        {
            const float fadeOutMs = p.fadeOutEnabled ? p.fadeOutMs : 0.0f;
            slot->setEnabled(false, p.releaseCutoffMode, p.resetTailsOnGateClose, fadeOutMs);
        }
    }
}

void AudioEngine::setExpressionPedalValue(int expIndex0to1, float normalized01)
{
    if (expIndex0to1 < 0 || expIndex0to1 >= 2)
        return;

    const float clamped = juce::jlimit(0.0f, 1.0f, normalized01);
    const size_t idx = static_cast<size_t>(expIndex0to1);

    ExpressionPedalConfig cfg;
    {
        const juce::SpinLock::ScopedLockType sl(midiConfigLock);
        cfg = activeConfig.expressionPedals[idx];
    }
    const float effectiveNorm = applyExpressionZeroThreshold(clamped, cfg.zeroThresholdCc);
    const double nowMs = juce::Time::getMillisecondCounterHiRes();
    constexpr double kExpressionCatchRampMs = 120.0;

    float catchRampMs = 0.0f;
    if (expressionOutOfSync[idx].exchange(false, std::memory_order_relaxed))
    {
        if (effectiveNorm > 0.005f)
        {
            expressionCatchUntilMs[idx].store(nowMs + kExpressionCatchRampMs, std::memory_order_relaxed);
            catchRampMs = static_cast<float>(kExpressionCatchRampMs);
        }
        else
        {
            expressionCatchUntilMs[idx].store(0.0, std::memory_order_relaxed);
        }
    }
    else
    {
        const double catchEnd = expressionCatchUntilMs[idx].load(std::memory_order_relaxed);
        if (catchEnd > nowMs)
            catchRampMs = static_cast<float>(std::max(8.0, catchEnd - nowMs));
    }

    expressionValues[idx].store(effectiveNorm, std::memory_order_relaxed);
    const float mapped = mapExpressionConfigValue(cfg, effectiveNorm);

    switch (cfg.targetType)
    {
        case ExpressionTargetType::ChannelWetGain:
            if (auto ch = findLiveChannel(cfg.targetChannelId))
                ch->setWetMasterGain(mapped, catchRampMs);
            break;

        case ExpressionTargetType::SlotSendGain:
            if (auto slot = findLiveSlot(cfg.targetChannelId, cfg.targetSlotId))
                slot->setSendGain(mapped, CutoffMode::InputGateTails, false, catchRampMs);
            break;

        case ExpressionTargetType::SlotWetGain:
            if (auto slot = findLiveSlot(cfg.targetChannelId, cfg.targetSlotId))
            {
                slot->setWetGain(mapped, cfg.resetTailsOnGateClose, catchRampMs);

                // If no FCB button is mapped to this slot, feed the slot automatically when the expression
                // FX Gate opens so expression-only gating works without needing a separate button press.
                bool hasButtonForSlot = false;
                {
                    const juce::SpinLock::ScopedLockType sl(midiConfigLock);
                    for (const auto& p : activeConfig.fcbPedals)
                    {
                        if (p.action == PedalActionType::ToggleFxSlot && p.targetSlotId == cfg.targetSlotId)
                        {
                            hasButtonForSlot = true;
                            break;
                        }
                    }
                }
                if (!hasButtonForSlot && !slot->isAlwaysOnUtility() && mapped > kGainMuteEps)
                    slot->setSendGain(1.0f, CutoffMode::InputGateTails, false, 0.0f);
            }
            break;

        case ExpressionTargetType::PluginParameter:
            if (auto slot = findLiveSlot(cfg.targetChannelId, cfg.targetSlotId))
                slot->setPluginParameterNormalized(cfg.targetParamIndex, mapped);
            break;

        case ExpressionTargetType::Unassigned:
            break;
    }
}

void AudioEngine::killAllTails()
{
    auto runtime = getRuntimeSnapshot();
    if (!runtime)
        return;

    for (auto& ch : runtime->channels)
        if (ch) ch->killAllTails();

    for (int i = 0; i < 10; ++i)
        pedalToggleState[static_cast<size_t>(i)].store(false, std::memory_order_relaxed);

    // Zero all gain expression pedals (matching the hard cut) and flag any non-zero pedal as out-of-sync
    // with the physical hardware treadle so its outline flashes until moved back into sync!
    const auto exps = getExpressionPedalsSnapshot();
    for (int e = 0; e < 2; ++e)
    {
        const size_t idx = static_cast<size_t>(e);
        const auto& cfg = exps[idx];
        if (!isGainExpressionTarget(cfg.targetType))
            continue;

        const float prevVal = expressionValues[idx].load(std::memory_order_relaxed);
        expressionCatchUntilMs[idx].store(0.0, std::memory_order_relaxed);

        if (prevVal > 0.005f)
        {
            expressionPreCutValues[idx].store(prevVal, std::memory_order_relaxed);
            expressionOutOfSync[idx].store(true, std::memory_order_relaxed);
        }
        expressionValues[idx].store(0.0f, std::memory_order_relaxed);

        // Apply matching 10 ms fade-out to ChannelWetGain / SlotWetGain targets as well
        // (SlotSendGain slots are already faded out and flushed by ch->killAllTails() above)
        if (cfg.targetType == ExpressionTargetType::ChannelWetGain)
        {
            if (auto ch = findLiveChannel(cfg.targetChannelId))
                ch->setWetMasterGain(0.0f, 10.0f);
        }
        else if (cfg.targetType == ExpressionTargetType::SlotWetGain)
        {
            if (auto slot = findLiveSlot(cfg.targetChannelId, cfg.targetSlotId))
                slot->setWetGain(0.0f, std::nullopt, 10.0f);
        }
    }
}

void AudioEngine::returnAllFxToOffDefault()
{
    auto runtime = getRuntimeSnapshot();
    if (!runtime)
        return;

    for (auto& ch : runtime->channels)
        if (ch) ch->returnAllToOffDefault();

    for (int i = 0; i < 10; ++i)
        pedalToggleState[static_cast<size_t>(i)].store(false, std::memory_order_relaxed);
}

void AudioEngine::registerTapTempo()
{
    const double nowMs = juce::Time::getMillisecondCounterHiRes();
    lastTapTimestampMs.store(nowMs, std::memory_order_relaxed);
    const double newBpm = tempoClock.registerTap(nowMs);

    if (auto runtime = getRuntimeSnapshot())
    {
        for (auto& ch : runtime->channels)
            if (ch) ch->notifyBpmChanged(newBpm);
    }

    if (onBpmChanged)
        onBpmChanged(newBpm);
}

void AudioEngine::setMasterBpm(double bpm)
{
    tempoClock.setBpm(bpm);
    const double clamped = tempoClock.getBpm();
    activeConfig.defaultBpm = clamped;

    if (auto runtime = getRuntimeSnapshot())
    {
        for (auto& ch : runtime->channels)
            if (ch) ch->notifyBpmChanged(clamped);
    }

    if (onBpmChanged)
        onBpmChanged(clamped);
}

PedalVisualState AudioEngine::getPedalVisualState(int pedalIndex0to9) const
{
    PedalVisualState st;
    if (pedalIndex0to9 < 0 || pedalIndex0to9 >= 10)
        return st;

    const size_t idx = static_cast<size_t>(pedalIndex0to9);
    const auto& p = activeConfig.fcbPedals[idx];

    if (p.action == PedalActionType::TapTempo)
    {
        const double elapsed = juce::Time::getMillisecondCounterHiRes() - lastTapTimestampMs.load(std::memory_order_relaxed);
        st.isActive = pedalPressed[idx].load(std::memory_order_relaxed) || (elapsed >= 0.0 && elapsed < 140.0);
        st.tapFlashing = (elapsed >= 0.0 && elapsed < 180.0);
        return st;
    }

    if (p.action == PedalActionType::AllFxOff)
    {
        st.isActive = pedalPressed[idx].load(std::memory_order_relaxed);
        return st;
    }

    if (p.action == PedalActionType::ToggleFxSlot)
    {
        if (auto slot = findLiveSlot(p.targetChannelId, p.targetSlotId))
        {
            st.isActive = slot->isEnabled();
            st.isTailRinging = slot->isTailAudiblyRinging();
            st.level = slot->getWetOutputPeak();
            return st;
        }
    }

    st.isActive = pedalPressed[idx].load(std::memory_order_relaxed);
    return st;
}

float AudioEngine::getExpressionPedalValue(int expIndex0to1) const noexcept
{
    if (expIndex0to1 < 0 || expIndex0to1 >= 2)
        return 0.0f;
    return expressionValues[static_cast<size_t>(expIndex0to1)].load(std::memory_order_relaxed);
}

bool AudioEngine::isExpressionPedalOutOfSync(int expIndex0to1) const noexcept
{
    if (expIndex0to1 < 0 || expIndex0to1 >= 2)
        return false;
    return expressionOutOfSync[static_cast<size_t>(expIndex0to1)].load(std::memory_order_relaxed);
}

float AudioEngine::getExpressionOutOfSyncHardwareValue(int expIndex0to1) const noexcept
{
    if (expIndex0to1 < 0 || expIndex0to1 >= 2)
        return 0.0f;
    return expressionPreCutValues[static_cast<size_t>(expIndex0to1)].load(std::memory_order_relaxed);
}

float AudioEngine::getChannelInputPeak(const juce::String& channelId) const
{
    if (auto ch = findLiveChannel(channelId))
        return ch->getInputPeak();
    return 0.0f;
}

float AudioEngine::getChannelOutputPeak(const juce::String& channelId) const
{
    if (auto ch = findLiveChannel(channelId))
        return ch->getOutputPeak();
    return 0.0f;
}

std::shared_ptr<ChannelStrip> AudioEngine::findLiveChannel(const juce::String& channelId) const
{
    auto runtime = getRuntimeSnapshot();
    if (!runtime)
        return nullptr;

    for (const auto& ch : runtime->channels)
    {
        if (ch && ch->getId() == channelId)
            return ch;
    }
    // Convenience fallback to first channel if ID was left empty
    if (channelId.isEmpty() && !runtime->channels.empty())
        return runtime->channels.front();
    return nullptr;
}

std::shared_ptr<FxSlotNode> AudioEngine::findLiveSlot(const juce::String& channelId, const juce::String& slotId) const
{
    if (slotId.isEmpty())
        return nullptr;

    auto runtime = getRuntimeSnapshot();
    if (!runtime)
        return nullptr;

    for (const auto& ch : runtime->channels)
    {
        if (!ch)
            continue;
        if (channelId.isEmpty() || ch->getId() == channelId)
        {
            if (auto slot = ch->findSlotById(slotId))
                return slot;
        }
    }
    return nullptr;
}

std::array<FcbPedalConfig, 10> AudioEngine::getFcbPedalsSnapshot() const
{
    const juce::SpinLock::ScopedLockType sl(midiConfigLock);
    return activeConfig.fcbPedals;
}

std::array<ExpressionPedalConfig, 2> AudioEngine::getExpressionPedalsSnapshot() const
{
    const juce::SpinLock::ScopedLockType sl(midiConfigLock);
    return activeConfig.expressionPedals;
}

void AudioEngine::setFcbPedalConfig(int index0to9, const FcbPedalConfig& cfg)
{
    if (index0to9 < 0 || index0to9 >= 10)
        return;
    const juce::SpinLock::ScopedLockType sl(midiConfigLock);
    activeConfig.fcbPedals[static_cast<size_t>(index0to9)] = cfg;
    activeConfig.fcbPedals[static_cast<size_t>(index0to9)].pedalNumber = index0to9 + 1;
}

void AudioEngine::setExpressionPedalConfig(int index0to1, const ExpressionPedalConfig& cfg)
{
    if (index0to1 < 0 || index0to1 >= 2)
        return;

    juce::String prevSlotId;
    juce::String prevChId;
    {
        const juce::SpinLock::ScopedLockType sl(midiConfigLock);
        prevSlotId = activeConfig.expressionPedals[static_cast<size_t>(index0to1)].targetSlotId;
        prevChId = activeConfig.expressionPedals[static_cast<size_t>(index0to1)].targetChannelId;
        activeConfig.expressionPedals[static_cast<size_t>(index0to1)] = cfg;
        activeConfig.expressionPedals[static_cast<size_t>(index0to1)].index = index0to1;
    }

    if (!isGainExpressionTarget(cfg.targetType))
    {
        expressionOutOfSync[static_cast<size_t>(index0to1)].store(false, std::memory_order_relaxed);
        expressionCatchUntilMs[static_cast<size_t>(index0to1)].store(0.0, std::memory_order_relaxed);
    }

    if (prevSlotId.isNotEmpty() && prevSlotId != cfg.targetSlotId)
    {
        if (auto oldSlot = findLiveSlot(prevChId, prevSlotId))
            oldSlot->setWetZeroReset(false);
    }
    if (cfg.targetSlotId.isNotEmpty())
    {
        if (auto slot = findLiveSlot(cfg.targetChannelId, cfg.targetSlotId))
            slot->setWetZeroReset(cfg.targetType == ExpressionTargetType::SlotWetGain && cfg.resetTailsOnGateClose);
    }
}

void AudioEngine::audioDeviceAboutToStart(juce::AudioIODevice* device)
{
    const double sr = (device != nullptr && device->getCurrentSampleRate() > 0.0) ? device->getCurrentSampleRate() : 48000.0;
    const int bs = (device != nullptr && device->getCurrentBufferSizeSamples() > 0) ? device->getCurrentBufferSizeSamples() : 64;

    currentSampleRate.store(sr, std::memory_order_relaxed);
    currentBlockSize.store(bs, std::memory_order_relaxed);

    tempoClock.prepare(sr);
    tunerEngine.prepare(sr);

    auto runtime = getRuntimeSnapshot();
    if (runtime)
    {
        for (auto& ch : runtime->channels)
            if (ch) ch->prepareToPlay(sr, bs, &tempoClock);
    }
}

void AudioEngine::audioDeviceStopped()
{
}

void AudioEngine::audioDeviceIOCallbackWithContext(const float* const* inputChannelData,
                                                   int numInputChannels,
                                                   float* const* outputChannelData,
                                                   int numOutputChannels,
                                                   int numSamples,
                                                   const juce::AudioIODeviceCallbackContext&)
{
    juce::ScopedNoDenormals noDenormals;

    // Zero all output buffers before channels accumulate their wet signals
    for (int ch = 0; ch < numOutputChannels; ++ch)
    {
        if (outputChannelData[ch] != nullptr)
            juce::FloatVectorOperations::clear(outputChannelData[ch], numSamples);
    }

    std::shared_ptr<ActiveRuntime> runtime;
    {
        const juce::SpinLock::ScopedTryLockType tryLock(runtimeSwapLock);
        if (!tryLock.isLocked())
        {
            // Rig swap in progress (brief silence during Set load — completely glitch-free!)
            tempoClock.advanceSamples(numSamples);
            return;
        }
        runtime = activeRuntime;
    }

    const bool auditionDry = globalAuditionDry.load(std::memory_order_relaxed);

    if (runtime)
    {
        for (auto& strip : runtime->channels)
        {
            if (strip)
            {
                strip->processBlock(inputChannelData, numInputChannels,
                                    outputChannelData, numOutputChannels,
                                    numSamples,
                                    auditionDry,
                                    &tunerEngine);
            }
        }
    }

    // Smooth brief fade-in right after a Set swap to eliminate any pop
    int fadeRem = postSwapFadeSamples.load(std::memory_order_relaxed);
    if (fadeRem > 0)
    {
        const int fadeTotal = std::max(1, static_cast<int>(currentSampleRate.load(std::memory_order_relaxed) * 0.005));
        for (int i = 0; i < numSamples && fadeRem > 0; ++i, --fadeRem)
        {
            const float g = 1.0f - (static_cast<float>(fadeRem) / static_cast<float>(fadeTotal));
            for (int ch = 0; ch < numOutputChannels; ++ch)
            {
                if (outputChannelData[ch] != nullptr)
                    outputChannelData[ch][i] *= g;
            }
        }
        postSwapFadeSamples.store(fadeRem, std::memory_order_relaxed);
    }

    tempoClock.advanceSamples(numSamples);
}

} // namespace brassboard
