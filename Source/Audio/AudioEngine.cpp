#include "Audio/AudioEngine.h"
#include <algorithm>
#include <cmath>

namespace brassboard {

AudioEngine::AudioEngine()
    : pluginCatalog(getAppDataDirectory())
{
    activeRuntime = std::make_shared<ActiveRuntime>();
    activeConfig = RigSet::createEmptyDefault("Trumpet Starter");
    tunerAccumScratch.assign(4096, 0.0f);
    for (auto& v : pedalPressed) v.store(false);
    for (auto& v : pedalToggleState) v.store(false);
    expressionValues[0].store(1.0f);
    expressionValues[1].store(0.0f);
}

AudioEngine::~AudioEngine()
{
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

std::shared_ptr<AudioEngine::ActiveRuntime> AudioEngine::getRuntimeSnapshot() const
{
    const juce::SpinLock::ScopedLockType sl(runtimeSwapLock);
    return activeRuntime;
}

void AudioEngine::swapRuntime(std::shared_ptr<ActiveRuntime> newRuntime,
                              bool releaseOldChannels,
                              bool applyFadeIn)
{
    std::shared_ptr<ActiveRuntime> oldRuntime;
    {
        // Always hold CoreAudio callback lock while replacing activeRuntime so:
        // 1. audioDeviceIOCallbackWithContext needs zero locks and zero shared_ptr refcounting, and
        // 2. oldRuntime (and any old ChannelStrip buffers/plugins) is ALWAYS destroyed here on the message thread.
        const juce::ScopedLock audioLock(deviceManager.getAudioCallbackLock());
        const juce::SpinLock::ScopedLockType sl(runtimeSwapLock);
        oldRuntime = std::move(activeRuntime);
        activeRuntime = std::move(newRuntime);
        if (applyFadeIn)
            postSwapFadeSamples.store(static_cast<int>(currentSampleRate.load(std::memory_order_relaxed) * 0.005),
                                      std::memory_order_relaxed);
    }

    if (releaseOldChannels && oldRuntime)
    {
        for (auto& ch : oldRuntime->channels)
            if (ch) ch->releaseResources();
    }
}

void AudioEngine::rebuildRuntimeKeepingLiveSlots(const juce::String& addToChannelId,
                                                 std::shared_ptr<FxSlotNode> addedSlot,
                                                 const juce::String& removeSlotId,
                                                 std::shared_ptr<FxSlotNode>* outRemovedSlot)
{
    const double sr = currentSampleRate.load(std::memory_order_relaxed);
    const int bs = std::max(64, currentBlockSize.load(std::memory_order_relaxed));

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

            if (outRemovedSlot != nullptr && removeSlotId.isNotEmpty())
            {
                if (auto rem = oldStrip->findSlotById(removeSlotId))
                    *outRemovedSlot = std::move(rem);
            }

            for (const auto& slotCfg : chCfg.fxChain)
            {
                if (slotCfg.id == removeSlotId)
                    continue;
                if (addedSlot && chCfg.id == addToChannelId && slotCfg.id == addedSlot->getId())
                    newStrip->addSlot(addedSlot);
                else if (auto liveSlot = oldStrip->findSlotById(slotCfg.id))
                    newStrip->addSlot(liveSlot);
            }
        }
        else if (addedSlot && chCfg.id == addToChannelId)
        {
            newStrip->addSlot(addedSlot);
        }

        // Prepare ONLY the new ChannelStrip wrapper & DAG plan — never re-prepare surviving live FxSlotNodes!
        newStrip->prepareStripOnly(sr, bs);
        newRuntime->channels.push_back(std::move(newStrip));
    }

    swapRuntime(std::move(newRuntime), false, false);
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
        chCfg.migrateLegacyInputHpfConnections();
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
            else if (!isPreFxUtilityPluginName(slotCfg.pluginDesc.name))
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
    swapRuntime(newRuntime, true, true);
    syncDerivedSlotRoles(false);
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
            {
                slot->setWetZeroReset(exp.resetTailsOnGateClose);

                bool hasButtonForSlot = false;
                for (const auto& p : activeConfig.fcbPedals)
                {
                    if (p.action == PedalActionType::ToggleFxSlot && p.targetSlotId == exp.targetSlotId)
                    {
                        hasButtonForSlot = true;
                        break;
                    }
                }
                if (!hasButtonForSlot && !slot->isAlwaysOnUtility())
                    slot->setSendGain(1.0f, CutoffMode::InputGateTails, false, 0.0f);
            }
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
    auto* ch = activeConfig.findChannel(channelId);
    if (ch == nullptr)
        return {};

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
    cfg.wetGain = 1.0f;

    // Auto-detect pre-FX utility/EQ/High-Pass plugins so default wiring keeps them inline (not straight to WET OUT)
    // and skips forcing Mix=100%. Note: actual Always-On vs Pedal-Controlled role is derived automatically
    // from whether any button or expression pedal controls the slot's input or output volume.
    const bool looksLikePreFxUtility = isPreFxUtilityPluginName(desc.name);
    cfg.alwaysOnUtility = true; // Newly added node has no pedal assigned yet -> always-on until mapped

    const auto lowerName = desc.name.toLowerCase();
    if (lowerName.contains("timeless") || lowerName.contains("delay") || lowerName.contains("echo"))
        cfg.delaySync.mode = DelaySyncMode::HostBpmSync;

    auto newNode = std::make_shared<FxSlotNode>(cfg, std::move(instance));
    newNode->prepareToPlay(sr, bs, &tempoClock);

    if (autoSetWetOnly && !looksLikePreFxUtility)
        newNode->autoConfigureWetOnly();

    newNode->captureStateIntoConfig();

    ch->ensureDefaultPatchConnections();
    const float offsetIdx = static_cast<float>(ch->fxChain.size());
    auto slotCopy = newNode->getConfig();
    slotCopy.nodeX = looksLikePreFxUtility ? 230.0f : (300.0f + std::fmod(offsetIdx, 2.0f) * 185.0f);
    slotCopy.nodeY = 42.0f + offsetIdx * 82.0f;

    // Choose clean default feed source: existing pre-FX utility if present, else DRY IN (with default HPF)
    juce::String feedSrc = kNodeDryIn;
    for (const auto& existing : ch->fxChain)
    {
        if (isPreFxUtilityPluginName(existing.pluginDesc.name))
            feedSrc = existing.id;
    }

    ch->fxChain.push_back(slotCopy);
    ch->patchConnections.push_back({ feedSrc, slotCopy.id });
    if (!looksLikePreFxUtility)
        ch->patchConnections.push_back({ slotCopy.id, kNodeWetOut });

    rebuildRuntimeKeepingLiveSlots(channelId, newNode);

    if (onRigStructureChanged)
        onRigStructureChanged();

    return cfg.id;
}

bool AudioEngine::removePluginSlot(const juce::String& channelId, const juce::String& slotId)
{
    auto* ch = activeConfig.findChannel(channelId);
    if (ch == nullptr)
        return false;

    auto it = std::remove_if(ch->fxChain.begin(), ch->fxChain.end(),
                             [&](const FxSlotConfig& s) { return s.id == slotId; });
    if (it == ch->fxChain.end())
        return false;

    ch->fxChain.erase(it, ch->fxChain.end());
    ch->patchConnections.erase(
        std::remove_if(ch->patchConnections.begin(), ch->patchConnections.end(),
                       [&](const PatchConnection& c) { return c.fromNodeId == slotId || c.toNodeId == slotId; }),
        ch->patchConnections.end());

    // Clear any pedal/expression references to this removed slot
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
                e.targetParamIndex = -1;
                e.targetParamName.clear();
            }
        }
    }

    std::shared_ptr<FxSlotNode> removedSlot;
    rebuildRuntimeKeepingLiveSlots({}, nullptr, slotId, &removedSlot);

    if (removedSlot)
        removedSlot->releaseResources();

    if (onRigStructureChanged)
        onRigStructureChanged();

    return true;
}

bool AudioEngine::addPatchConnection(const juce::String& channelId, const juce::String& fromNodeId, const juce::String& toNodeId)
{
    auto* ch = activeConfig.findChannel(channelId);
    if (ch == nullptr || ch->hasConnection(fromNodeId, toNodeId) || ch->wouldCreateCycle(fromNodeId, toNodeId))
        return false;

    ch->patchConnections.push_back({ fromNodeId, toNodeId });
    rebuildRuntimeKeepingLiveSlots();
    return true;
}

bool AudioEngine::removePatchConnection(const juce::String& channelId, const juce::String& fromNodeId, const juce::String& toNodeId)
{
    auto* ch = activeConfig.findChannel(channelId);
    if (ch == nullptr)
        return false;

    auto it = std::remove_if(ch->patchConnections.begin(), ch->patchConnections.end(),
                             [&](const PatchConnection& c) { return c.fromNodeId == fromNodeId && c.toNodeId == toNodeId; });
    if (it == ch->patchConnections.end())
        return false;

    ch->patchConnections.erase(it, ch->patchConnections.end());
    rebuildRuntimeKeepingLiveSlots();
    return true;
}

void AudioEngine::setNodePosition(const juce::String& channelId, const juce::String& nodeId, float x, float y)
{
    auto* ch = activeConfig.findChannel(channelId);
    if (ch == nullptr)
        return;

    const float cx = std::max(8.0f, x);
    const float cy = std::max(8.0f, y);
    if (nodeId == kNodeDryIn)        { ch->dryInX = cx; ch->dryInY = cy; }
    else if (nodeId == kNodeWetOut)  { ch->wetOutX = cx; ch->wetOutY = cy; }
    else if (auto* s = ch->findSlot(nodeId))
    {
        s->nodeX = cx;
        s->nodeY = cy;
    }
}

void AudioEngine::autoLayoutChannelGraph(const juce::String& channelId)
{
    if (auto* ch = activeConfig.findChannel(channelId))
        ch->autoLayoutNodes();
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
    rebuildRuntimeKeepingLiveSlots();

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

    // Clear any pedal or expression references pointing to the removed channel
    {
        const juce::SpinLock::ScopedLockType sl(midiConfigLock);
        for (auto& p : activeConfig.fcbPedals)
        {
            if (p.targetChannelId == channelId)
            {
                if (p.action == PedalActionType::ToggleFxSlot)
                    p.action = PedalActionType::Unassigned;
                p.targetChannelId.clear();
                p.targetSlotId.clear();
            }
        }
        for (auto& e : activeConfig.expressionPedals)
        {
            if (e.targetChannelId == channelId)
            {
                e.targetType = ExpressionTargetType::Unassigned;
                e.targetChannelId.clear();
                e.targetSlotId.clear();
                e.targetParamIndex = -1;
                e.targetParamName.clear();
            }
        }
    }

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

    swapRuntime(std::move(newRuntime), false, false);

    if (removedStrip)
        removedStrip->releaseResources();

    syncDerivedSlotRoles(true);

    if (onRigStructureChanged)
        onRigStructureChanged();

    return true;
}

void AudioEngine::syncDerivedSlotRoles(bool applyTransitionsToLiveSlots)
{
    const auto pedals = getFcbPedalsSnapshot();
    const auto exps = getExpressionPedalsSnapshot();
    auto runtime = getRuntimeSnapshot();

    for (auto& chCfg : activeConfig.channels)
    {
        std::shared_ptr<ChannelStrip> liveCh;
        if (runtime)
        {
            for (const auto& c : runtime->channels)
                if (c && c->getId() == chCfg.id) { liveCh = c; break; }
        }

        for (auto& slotCfg : chCfg.fxChain)
        {
            bool hasButtonControl = false;
            bool hasExpInputControl = false;
            bool hasExpOutputControl = false;
            CutoffMode derivedCutoff = CutoffMode::InputGateTails;
            bool derivedResetOnGate = true;

            for (const auto& p : pedals)
            {
                const bool chMatch = p.targetChannelId.isEmpty() || p.targetChannelId == chCfg.id;
                if (p.action == PedalActionType::ToggleFxSlot && p.targetSlotId == slotCfg.id && chMatch)
                {
                    if (!hasButtonControl)
                    {
                        derivedCutoff = p.releaseCutoffMode;
                        derivedResetOnGate = p.resetTailsOnGateClose;
                    }
                    hasButtonControl = true;
                }
            }

            for (const auto& e : exps)
            {
                const bool chMatch = e.targetChannelId.isEmpty() || e.targetChannelId == chCfg.id;
                if (e.targetSlotId == slotCfg.id && chMatch)
                {
                    if (e.targetType == ExpressionTargetType::SlotSendGain)
                        hasExpInputControl = true;
                    else if (e.targetType == ExpressionTargetType::SlotWetGain)
                        hasExpOutputControl = true;
                }
            }

            const bool prevAlwaysOn = slotCfg.alwaysOnUtility;
            const bool derivedAlwaysOn = (!hasButtonControl && !hasExpInputControl && !hasExpOutputControl);

            slotCfg.alwaysOnUtility = derivedAlwaysOn;
            slotCfg.cutoffMode = derivedCutoff;
            slotCfg.resetTailsOnGateClose = derivedResetOnGate;

            if (auto liveSlot = liveCh ? liveCh->findSlotById(slotCfg.id) : nullptr)
            {
                liveSlot->getMutableConfig().alwaysOnUtility = derivedAlwaysOn;
                liveSlot->getMutableConfig().cutoffMode = derivedCutoff;
                liveSlot->getMutableConfig().resetTailsOnGateClose = derivedResetOnGate;
                liveSlot->setAlwaysOnUtility(derivedAlwaysOn);
                liveSlot->setCutoffMode(derivedCutoff);
                liveSlot->setResetTailsOnGateClose(derivedResetOnGate);

                if (applyTransitionsToLiveSlots)
                {
                    if (hasExpOutputControl && !hasButtonControl && !hasExpInputControl)
                    {
                        // Output-volume-only expression control: keep input open so treadle directly gates output
                        liveSlot->setSendGain(1.0f, CutoffMode::InputGateTails, false, 0.0f);
                    }
                    else if (prevAlwaysOn && !derivedAlwaysOn)
                    {
                        // Newly controlled by a pedal/input-expression: start cleanly OFF waiting for trigger
                        liveSlot->setEnabled(false, derivedCutoff, derivedResetOnGate, 0.0f);
                    }
                }
            }
        }
    }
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

                // Push all audio-thread-read routing & DSP parameters atomically
                liveCh->setInputChannels(chCfg.inputChannelLeft, chCfg.inputChannelRight);
                liveCh->setOutputChannels(chCfg.outputChannelLeft, chCfg.outputChannelRight);
                liveCh->setFeedTuner(chCfg.feedTuner);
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
                        liveSlot->setDelaySyncConfig(slotCfg.delaySync);
                        liveSlot->setAlwaysOnUtility(slotCfg.alwaysOnUtility);
                        liveSlot->setCutoffMode(slotCfg.cutoffMode);
                        liveSlot->setResetTailsOnGateClose(slotCfg.resetTailsOnGateClose);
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
    FcbPedalConfig p;
    {
        const juce::SpinLock::ScopedLockType sl(midiConfigLock);
        p = activeConfig.fcbPedals[idx];
    }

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
    {
        const juce::SpinLock::ScopedLockType sl(midiConfigLock);
        activeConfig.fcbPedals[static_cast<size_t>(index0to9)] = cfg;
        activeConfig.fcbPedals[static_cast<size_t>(index0to9)].pedalNumber = index0to9 + 1;
    }
    syncDerivedSlotRoles(true);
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

    syncDerivedSlotRoles(true);
}

void AudioEngine::audioDeviceAboutToStart(juce::AudioIODevice* device)
{
    const double sr = (device != nullptr && device->getCurrentSampleRate() > 0.0) ? device->getCurrentSampleRate() : 48000.0;
    const int bs = (device != nullptr && device->getCurrentBufferSizeSamples() > 0) ? device->getCurrentBufferSizeSamples() : 64;

    currentSampleRate.store(sr, std::memory_order_relaxed);
    currentBlockSize.store(bs, std::memory_order_relaxed);

    const size_t requiredScratch = static_cast<size_t>(std::max(4096, bs * 4));
    if (tunerAccumScratch.size() < requiredScratch)
        tunerAccumScratch.assign(requiredScratch, 0.0f);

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

    // Grab runtime snapshot: under CoreAudio, swapRuntime() holds audioCallbackLock so tryLock is
    // uncontended and activeRuntime always outlives this callback (zero audio-thread deallocation);
    // under direct synthetic test threads, the shared_ptr still guarantees full memory safety.
    std::shared_ptr<ActiveRuntime> runtime;
    {
        const juce::SpinLock::ScopedTryLockType tryLock(runtimeSwapLock);
        if (!tryLock.isLocked())
        {
            tempoClock.advanceSamples(numSamples);
            return;
        }
        runtime = activeRuntime;
    }
    const bool auditionDry = globalAuditionDry.load(std::memory_order_relaxed);

    float* const tunerBuf = (numSamples > 0 && numSamples <= static_cast<int>(tunerAccumScratch.size()))
        ? tunerAccumScratch.data()
        : nullptr;
    bool tunerHasData = false;

    if (runtime != nullptr)
    {
        for (auto& strip : runtime->channels)
        {
            if (strip)
            {
                strip->processBlock(inputChannelData, numInputChannels,
                                    outputChannelData, numOutputChannels,
                                    numSamples,
                                    auditionDry,
                                    tunerBuf,
                                    &tunerHasData);
            }
        }
    }

    // Push summed raw mono audio to the Stage Tuner once per block (safe for multi-channel rigs)
    if (tunerHasData && tunerBuf != nullptr)
        tunerEngine.pushSamples(tunerBuf, numSamples);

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
