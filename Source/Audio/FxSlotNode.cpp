#include "Audio/FxSlotNode.h"
#include <algorithm>
#include <cmath>
#if JUCE_MAC && JUCE_PLUGINHOST_AU
 #include <AudioToolbox/AudioToolbox.h>
#endif

namespace brassboard {

FxSlotNode::FxSlotNode(FxSlotConfig cfg, std::unique_ptr<juce::AudioProcessor> proc)
    : config(std::move(cfg)), processor(std::move(proc))
{
    sendGainAtomic.store(config.startEnabled ? 1.0f : 0.0f, std::memory_order_relaxed);
    alwaysOnUtilityAtomic.store(config.alwaysOnUtility, std::memory_order_relaxed);
    defaultCutoffMode.store(static_cast<int>(config.cutoffMode), std::memory_order_relaxed);
    defaultResetOnGateClose.store(config.resetTailsOnGateClose, std::memory_order_relaxed);
    activeCutoffMode.store(static_cast<int>(config.cutoffMode), std::memory_order_relaxed);
    activeResetOnGateClose.store(config.resetTailsOnGateClose, std::memory_order_relaxed);
    wetModeAtomic.store(static_cast<int>(config.wetMode), std::memory_order_relaxed);
    wetGainAtomic.store(config.wetGain, std::memory_order_relaxed);
}

void FxSlotNode::prepareToPlay(double sampleRate, int maxBlockSize, juce::AudioPlayHead* playHead)
{
    currentSampleRate = sampleRate > 8000.0 ? sampleRate : 48000.0;
    maxBlockSamples = std::max(64, maxBlockSize);

    workBuffer.setSize(2, maxBlockSamples, false, true, true);

    // Pre-allocate generous PDC ring buffer (up to 1 second of latency compensation) so we never allocate on audio thread
    dryDelayCapacity = std::max(maxBlockSamples * 4, static_cast<int>(currentSampleRate));
    dryDelayLine.setSize(2, dryDelayCapacity, false, true, true);
    dryDelayWritePos = 0;

    const float startSend = sendGainAtomic.load(std::memory_order_relaxed);
    const float startWet = wetGainAtomic.load(std::memory_order_relaxed);
    const bool startActive = (startSend > kGainMuteEps);
    lastSendActiveAudio = startActive;
    lastTargetSendAudio = startSend;
    lastTargetWetAudio = startWet;
    lastWetGateClosedResetAudio = false;
    pendingFlushAudio = false;
    pendingWetFlushAudio = false;
    pendingCutSendWhenGateClosedAudio = false;
    pendingRetriggerAfterDipAudio = false;
    pendingStartAfterFlushSilenceAudio = false;
    pendingRetriggerFadeInMsAudio = 0.0f;
    pendingRetriggerTargetSendAudio = 1.0f;
    flushedCleanIdleAudio = !startActive && (getCutoffMode() == CutoffMode::HardCutoffFlush) && getResetTailsOnGateClose();
    wetFlushedCleanIdleAudio = false;
    flushSilenceBlocksRemaining = 0;

    sendGainRamp.setImmediate(startSend);
    outputGateRamp.setImmediate(startActive ? 1.0f : (getCutoffMode() == CutoffMode::HardCutoffFlush ? 0.0f : 1.0f));
    wetGainRamp.setImmediate(startWet);

    if (processor != nullptr)
    {
        processor->setPlayHead(playHead);
        processor->setRateAndBufferSizeDetails(currentSampleRate, maxBlockSamples);

        // Configure stereo main bus (keep any optional sidechain bus disabled if allowed, or match its channel count)
        if (processor->getBusCount(true) > 1)
            processor->disableNonMainBuses();

        juce::AudioProcessor::BusesLayout layout = processor->getBusesLayout();
        if (layout.inputBuses.size() > 0)
            layout.inputBuses.getReference(0) = juce::AudioChannelSet::stereo();
        if (layout.outputBuses.size() > 0)
            layout.outputBuses.getReference(0) = juce::AudioChannelSet::stereo();
        if (processor->checkBusesLayoutSupported(layout))
            processor->setBusesLayout(layout);

        processor->prepareToPlay(currentSampleRate, maxBlockSamples);

        workBufferChannels = std::max(2, std::max(processor->getTotalNumInputChannels(),
                                                  processor->getTotalNumOutputChannels()));
    }
    else
    {
        workBufferChannels = 2;
    }

    workBuffer.setSize(workBufferChannels, maxBlockSamples, false, true, true);
    additiveScratchBuffer.setSize(2, maxBlockSamples, false, true, true);
}

void FxSlotNode::releaseResources()
{
    if (processor != nullptr)
        processor->releaseResources();
}

void FxSlotNode::setSendGain(float gain,
                             std::optional<CutoffMode> cutoffOverride,
                             std::optional<bool> resetOnGateCloseOverride,
                             float fadeMs) noexcept
{
    if (cutoffOverride.has_value())
        activeCutoffMode.store(static_cast<int>(*cutoffOverride), std::memory_order_relaxed);
    else
        activeCutoffMode.store(defaultCutoffMode.load(std::memory_order_relaxed), std::memory_order_relaxed);

    if (resetOnGateCloseOverride.has_value())
        activeResetOnGateClose.store(*resetOnGateCloseOverride, std::memory_order_relaxed);
    else
        activeResetOnGateClose.store(defaultResetOnGateClose.load(std::memory_order_relaxed), std::memory_order_relaxed);

    const float clamped = juce::jlimit(0.0f, kGainMaxLinear, gain);
    const float finalSend = (clamped <= kGainMuteEps) ? 0.0f : clamped;
    const float clampedFadeMs = juce::jlimit(0.0f, 5000.0f, fadeMs);
    if (finalSend > kGainMuteEps)
    {
        pendingFadeInMsAtomic.store(clampedFadeMs, std::memory_order_relaxed);
        pendingFadeOutMsAtomic.store(0.0f, std::memory_order_relaxed);
    }
    else
    {
        pendingFadeInMsAtomic.store(0.0f, std::memory_order_relaxed);
        pendingFadeOutMsAtomic.store(clampedFadeMs, std::memory_order_relaxed);
    }
    sendGainAtomic.store(finalSend, std::memory_order_relaxed);
}

void FxSlotNode::setEnabled(bool shouldEnable,
                            std::optional<CutoffMode> cutoffOverride,
                            std::optional<bool> resetOnGateCloseOverride,
                            float fadeMs) noexcept
{
    setSendGain(shouldEnable ? 1.0f : 0.0f, cutoffOverride, resetOnGateCloseOverride, fadeMs);
}

void FxSlotNode::killTailsNow() noexcept
{
    pendingFadeInMsAtomic.store(0.0f, std::memory_order_relaxed);
    pendingFadeOutMsAtomic.store(0.0f, std::memory_order_relaxed);
    sendGainAtomic.store(0.0f, std::memory_order_relaxed);
    activeCutoffMode.store(static_cast<int>(CutoffMode::HardCutoffFlush), std::memory_order_relaxed);
    activeResetOnGateClose.store(true, std::memory_order_relaxed);
    killPendingAtomic.store(true, std::memory_order_relaxed);
}

void FxSlotNode::setPluginParameterNormalized(int paramIndex, float normalizedValue) noexcept
{
    if (processor == nullptr || paramIndex < 0)
        return;

    const auto& params = processor->getParameters();
    if (paramIndex < params.size())
    {
        if (auto* p = params.getUnchecked(paramIndex))
            p->setValue(juce::jlimit(0.0f, 1.0f, normalizedValue));
    }
}

void FxSlotNode::applyDelaySyncForBpm(double bpm) noexcept
{
    if (processor == nullptr)
        return;

    if (config.delaySync.mode != DelaySyncMode::BeatFractionParam &&
        config.delaySync.mode != DelaySyncMode::FixedMsParam)
        return;

    if (config.delaySync.targetParamIndex < 0)
        return;

    const double targetMs = (config.delaySync.mode == DelaySyncMode::BeatFractionParam)
        ? computeDelayMs(bpm, config.delaySync.fraction)
        : config.delaySync.fixedMs;

    const double range = std::max(1.0, config.delaySync.paramMaxMs - config.delaySync.paramMinMs);
    const float norm = static_cast<float>(juce::jlimit(0.0, 1.0, (targetMs - config.delaySync.paramMinMs) / range));
    setPluginParameterNormalized(config.delaySync.targetParamIndex, norm);
}

bool FxSlotNode::autoConfigureWetOnly()
{
    if (processor == nullptr)
        return false;

    bool changed = false;
    const auto& params = processor->getParameters();
    const juce::String pluginName = config.pluginDesc.name.toLowerCase();

    for (auto* p : params)
    {
        if (p == nullptr)
            continue;

        const juce::String name = p->getName(64).trim().toLowerCase();

        // FabFilter Pro-R ("Mix" -> 100% wet) & generic Mix / Dry/Wet knobs
        if (name == "mix" || name == "dry/wet" || name == "wet/dry" || name == "dry / wet")
        {
            p->setValue(1.0f);
            changed = true;
        }
        // FabFilter Pro-R & Timeless 3 "Lock Mix" -> lock at 100% wet so preset browsing never leaks dry!
        else if (name == "lock mix" || name == "mix lock")
        {
            p->setValue(1.0f);
            changed = true;
        }
        // Separate Dry Level / Wet Level knobs
        else if (name == "dry level" || name == "dry gain" || name == "dry")
        {
            p->setValue(0.0f);
            changed = true;
        }
        else if (name == "wet level" || name == "wet gain")
        {
            if (p->getValue() < 0.25f)
            {
                p->setValue(0.75f);
                changed = true;
            }
        }
        // Generic boolean host sync toggle (skip Timeless 3's stepped Delay Sync subdivision selector)
        else if (!pluginName.contains("timeless") && name == "sync")
        {
            p->setValue(1.0f);
            changed = true;
        }
    }

    return changed;
}

void FxSlotNode::captureStateIntoConfig()
{
    if (processor == nullptr)
        return;

    juce::MemoryBlock state;
    processor->getStateInformation(state);
    config.pluginStateBase64 = state.toBase64Encoding();
    config.alwaysOnUtility = isAlwaysOnUtility();
    config.cutoffMode = getCutoffMode();
    config.resetTailsOnGateClose = getResetTailsOnGateClose();
    config.wetMode = getWetExtractionMode();
    config.wetGain = getWetGain();
}

void FxSlotNode::resetPluginStateAudioThread() noexcept
{
    if (processor != nullptr)
    {
        processor->reset();

#if JUCE_MAC && JUCE_PLUGINHOST_AU
        // JUCE's AudioUnitPluginInstance does not override AudioProcessor::reset(), so we invoke
        // CoreAudio's AudioUnitReset() directly on Global/Input/Output scopes to flush AU reverb/delay buffers!
        if (auto* pluginInst = dynamic_cast<juce::AudioPluginInstance*>(processor.get()))
        {
            if (auto* auClient = pluginInst->getAudioUnitClient())
            {
                if (AudioUnit au = auClient->getAudioUnitHandle())
                {
                    AudioUnitReset(au, kAudioUnitScope_Global, 0);
                    for (int i = 0; i < processor->getBusCount(true); ++i)
                        AudioUnitReset(au, kAudioUnitScope_Input, static_cast<UInt32>(i));
                    for (int i = 0; i < processor->getBusCount(false); ++i)
                        AudioUnitReset(au, kAudioUnitScope_Output, static_cast<UInt32>(i));
                }
            }
        }
#endif
    }

    dryDelayLine.clear();
}

void FxSlotNode::processGraph(const juce::AudioBuffer<float>& inputSum,
                              juce::AudioBuffer<float>& outputDest,
                              int numSamples) noexcept
{
    if (numSamples <= 0)
        return;

    const int n = std::min(numSamples, std::min(maxBlockSamples, workBuffer.getNumSamples()));
    const int safeWorkCh = std::min(workBufferChannels, workBuffer.getNumChannels());
    if (n <= 0 || safeWorkCh < 2 || outputDest.getNumChannels() < 1 || outputDest.getNumSamples() < n)
    {
        wetPeakAtomic.store(0.0f, std::memory_order_relaxed);
        return;
    }

    auto* destL = outputDest.getWritePointer(0);
    auto* destR = (outputDest.getNumChannels() > 1) ? outputDest.getWritePointer(1) : nullptr;

    if (processor == nullptr)
    {
        juce::FloatVectorOperations::clear(destL, n);
        if (destR) juce::FloatVectorOperations::clear(destR, n);
        wetPeakAtomic.store(0.0f, std::memory_order_relaxed);
        return;
    }

    const int numInCh = std::min(2, inputSum.getNumChannels());
    const int fastWetRampSamples = std::max(1, static_cast<int>(std::round(currentSampleRate * 0.008)));
    const float targetWet = wetGainAtomic.load(std::memory_order_relaxed);
    if (std::abs(targetWet - lastTargetWetAudio) > 1e-6f)
    {
        lastTargetWetAudio = targetWet;
        const float customWetRampMs = pendingWetRampMsAtomic.exchange(0.0f, std::memory_order_relaxed);
        const int wetSamples = (customWetRampMs > 8.0f)
            ? static_cast<int>(std::round(currentSampleRate * static_cast<double>(customWetRampMs) * 0.001))
            : fastWetRampSamples;
        wetGainRamp.startRamp(targetWet, wetSamples, customWetRampMs > 8.0f);
    }

    // --- Fast path for Always-On Utility Nodes (e.g., pre-FX Input EQ like FabFilter Pro-Q 3) ---
    if (alwaysOnUtilityAtomic.load(std::memory_order_relaxed))
    {
        for (int ch = 0; ch < 2; ++ch)
        {
            const int srcCh = std::min(ch, numInCh - 1);
            workBuffer.copyFrom(ch, 0, inputSum, srcCh, 0, n);
        }
        for (int ch = 2; ch < safeWorkCh; ++ch)
            juce::FloatVectorOperations::clear(workBuffer.getWritePointer(ch), n);

        juce::AudioBuffer<float> procView(workBuffer.getArrayOfWritePointers(), safeWorkCh, n);
        emptyMidi.clear();
        processor->processBlock(procView, emptyMidi);

        float peak = 0.0f;
        const auto* outL = workBuffer.getReadPointer(0);
        const auto* outR = workBuffer.getReadPointer(1);
        for (int i = 0; i < n; ++i)
        {
            const float g = wetGainRamp.getNextValue();
            const float sL = outL[i] * g;
            const float sR = outR[i] * g;
            destL[i] = sL;
            if (destR) destR[i] = sR;
            const float mag = std::max(std::abs(sL), std::abs(sR));
            if (mag > peak) peak = mag;
        }
        const float prevPeak = wetPeakAtomic.load(std::memory_order_relaxed);
        wetPeakAtomic.store((peak > prevPeak) ? peak : (prevPeak * 0.88f + peak * 0.12f), std::memory_order_relaxed);
        return;
    }

    // --- Standard Pedal-Controlled Wet FX Node ---
    const int fastSendRampSamples = std::max(1, static_cast<int>(std::round(currentSampleRate * 0.005)));
    const int fastOutRampSamples  = std::max(1, static_cast<int>(std::round(currentSampleRate * 0.004)));
    const int antiClickDipSamples = std::max(1, static_cast<int>(std::round(currentSampleRate * 0.003))); // Tiny 3 ms click-free dip before mid-fade reset
    const int allCutFadeSamples   = std::max(1, static_cast<int>(std::round(currentSampleRate * 0.010))); // Tiny hardcoded 10 ms fade-out on ALL FX CUT

    const float targetSend = sendGainAtomic.load(std::memory_order_relaxed);
    const bool wantSendActive = (targetSend > kGainMuteEps);
    const auto mode = static_cast<CutoffMode>(activeCutoffMode.load(std::memory_order_relaxed));
    const bool resetOnGateClose = activeResetOnGateClose.load(std::memory_order_relaxed);
    const bool killNow = killPendingAtomic.exchange(false, std::memory_order_relaxed);

    const bool wetGateClosedReset = (targetWet <= kGainMuteEps) && wetZeroResetAtomic.load(std::memory_order_relaxed);

    // Track Expression FX Gate (Wet Output) + Reset Tails transitions
    if (wetGateClosedReset != lastWetGateClosedResetAudio)
    {
        lastWetGateClosedResetAudio = wetGateClosedReset;
        if (wetGateClosedReset)
        {
            pendingWetFlushAudio = true;
            wetFlushedCleanIdleAudio = false;
        }
        else
        {
            if (pendingWetFlushAudio)
            {
                resetPluginStateAudioThread();
                pendingWetFlushAudio = false;
                flushSilenceBlocksRemaining = 0;
            }
            wetFlushedCleanIdleAudio = false;
        }
    }

    if (killNow)
    {
        lastSendActiveAudio = false;
        lastTargetSendAudio = 0.0f;
        pendingFadeInMsAtomic.store(0.0f, std::memory_order_relaxed);
        pendingFadeOutMsAtomic.store(0.0f, std::memory_order_relaxed);
        // Tiny hardcoded 10 ms fade-out on output gate for zero-click ALL FX CUT, then cut send & flush plugin!
        outputGateRamp.startRamp(0.0f, allCutFadeSamples, true);
        pendingCutSendWhenGateClosedAudio = true;
        pendingRetriggerAfterDipAudio = false;
        pendingStartAfterFlushSilenceAudio = false;
        pendingFlushAudio = true;
        flushedCleanIdleAudio = false;
    }
    else
    {
        if (wantSendActive != lastSendActiveAudio)
        {
            lastSendActiveAudio = wantSendActive;
            lastTargetSendAudio = targetSend;
            if (wantSendActive)
            {
                const float fadeInMs = pendingFadeInMsAtomic.exchange(0.0f, std::memory_order_relaxed);
                pendingCutSendWhenGateClosedAudio = false;

                // If retriggering mid-fade-out (or over an active tail) with FX Gate + Reset Tails enabled:
                // perform a tiny hardcoded 3 ms anti-click dip to 0.0 -> flush plugin -> restart fresh from 0.0!
                const bool needAntiClickDipReset =
                    (mode == CutoffMode::HardCutoffFlush) && resetOnGateClose &&
                    !flushedCleanIdleAudio && (outputGateRamp.getCurrentValue() > 1e-4f);

                if (needAntiClickDipReset)
                {
                    outputGateRamp.startRamp(0.0f, antiClickDipSamples, false);
                    pendingFlushAudio = false;
                    pendingRetriggerAfterDipAudio = true;
                    pendingStartAfterFlushSilenceAudio = false;
                    pendingRetriggerFadeInMsAudio = fadeInMs;
                    pendingRetriggerTargetSendAudio = targetSend;
                }
                else
                {
                    pendingRetriggerAfterDipAudio = false;
                    pendingStartAfterFlushSilenceAudio = false;
                    if (pendingFlushAudio)
                    {
                        resetPluginStateAudioThread();
                        pendingFlushAudio = false;
                        flushSilenceBlocksRemaining = 0;
                    }
                    flushedCleanIdleAudio = false;

                    const int fullFadeInSamples = (fadeInMs > 5.0f)
                        ? static_cast<int>(std::round(currentSampleRate * static_cast<double>(fadeInMs) * 0.001))
                        : 0;

                    if (mode == CutoffMode::HardCutoffFlush && fullFadeInSamples > 0)
                    {
                        // FX Gate + Exponential Fade-In: open input quickly, bloom wet output exponentially
                        // (if reversing mid-fade-out with Reset OFF, scale remaining duration proportionally!)
                        const float curU = resetOnGateClose ? 0.0f : inverseExpressionGainProgress(outputGateRamp.getCurrentValue(), 1.0f);
                        const int remSamples = std::max(fastOutRampSamples, static_cast<int>(std::round((1.0f - curU) * static_cast<float>(fullFadeInSamples))));
                        sendGainRamp.startRamp(targetSend, fastSendRampSamples, false);
                        outputGateRamp.startRamp(1.0f, remSamples, true);
                    }
                    else if (fullFadeInSamples > 0)
                    {
                        // FX Send + Exponential Fade-In: swell input send exponentially from current level
                        const float curU = inverseExpressionGainProgress(sendGainRamp.getCurrentValue(), targetSend);
                        const int remSamples = std::max(fastSendRampSamples, static_cast<int>(std::round((1.0f - curU) * static_cast<float>(fullFadeInSamples))));
                        sendGainRamp.startRamp(targetSend, remSamples, true);
                        outputGateRamp.startRamp(1.0f, fastOutRampSamples, false);
                    }
                    else
                    {
                        sendGainRamp.startRamp(targetSend, fastSendRampSamples, false);
                        outputGateRamp.startRamp(1.0f, fastOutRampSamples, false);
                    }
                }
            }
            else
            {
                pendingFadeInMsAtomic.store(0.0f, std::memory_order_relaxed);
                const float fadeOutMs = pendingFadeOutMsAtomic.exchange(0.0f, std::memory_order_relaxed);
                const bool wasWaitingForPostResetStart = pendingStartAfterFlushSilenceAudio;
                pendingRetriggerAfterDipAudio = false;
                pendingStartAfterFlushSilenceAudio = false;

                if (wasWaitingForPostResetStart)
                {
                    // Button was released during the 1-block post-reset silence: already clean and silent!
                    sendGainRamp.setImmediate(0.0f);
                    outputGateRamp.setImmediate(0.0f);
                    pendingCutSendWhenGateClosedAudio = false;
                    pendingFlushAudio = false;
                    flushedCleanIdleAudio = true;
                }
                else
                {
                    const int fullFadeOutSamples = (fadeOutMs > 5.0f)
                        ? static_cast<int>(std::round(currentSampleRate * static_cast<double>(fadeOutMs) * 0.001))
                        : 0;

                    if (mode == CutoffMode::HardCutoffFlush)
                    {
                        if (fullFadeOutSamples > 0)
                        {
                            // FX Gate + Exponential Fade-Out: keep send open while wet output fades exponentially to 0,
                            // then cut send cleanly once output reaches 0 (supports pitch/octave as well as reverb/delay!)
                            const float curU = inverseExpressionGainProgress(outputGateRamp.getCurrentValue(), 1.0f);
                            const int remSamples = std::max(fastOutRampSamples, static_cast<int>(std::round(curU * static_cast<float>(fullFadeOutSamples))));
                            outputGateRamp.startRamp(0.0f, remSamples, true);
                            pendingCutSendWhenGateClosedAudio = true;
                        }
                        else
                        {
                            sendGainRamp.startRamp(0.0f, fastSendRampSamples, false);
                            outputGateRamp.startRamp(0.0f, fastOutRampSamples, false);
                            pendingCutSendWhenGateClosedAudio = false;
                        }
                        pendingFlushAudio = resetOnGateClose;
                        flushedCleanIdleAudio = false;
                    }
                    else
                    {
                        outputGateRamp.startRamp(1.0f, fastOutRampSamples, false);
                        if (fullFadeOutSamples > 0)
                        {
                            // FX Send + Exponential Fade-Out: smoothly pull trumpet out of send while tails ring out
                            const float curU = inverseExpressionGainProgress(sendGainRamp.getCurrentValue(), 1.0f);
                            const int remSamples = std::max(fastSendRampSamples, static_cast<int>(std::round(curU * static_cast<float>(fullFadeOutSamples))));
                            sendGainRamp.startRamp(0.0f, remSamples, true);
                        }
                        else
                        {
                            sendGainRamp.startRamp(0.0f, fastSendRampSamples, false);
                        }
                        pendingCutSendWhenGateClosedAudio = false;
                        pendingFlushAudio = false;
                        flushedCleanIdleAudio = false;
                    }
                }
            }
        }
        else if (std::abs(targetSend - lastTargetSendAudio) > 1e-6f)
        {
            lastTargetSendAudio = targetSend;
            if (!pendingRetriggerAfterDipAudio && !pendingStartAfterFlushSilenceAudio)
            {
                const float catchMs = pendingFadeInMsAtomic.exchange(0.0f, std::memory_order_relaxed);
                const int rampSmp = (catchMs > 5.0f)
                    ? static_cast<int>(std::round(currentSampleRate * static_cast<double>(catchMs) * 0.001))
                    : fastSendRampSamples;
                sendGainRamp.startRamp(targetSend, rampSmp, catchMs > 5.0f);
            }
        }
    }

    // Complete Phase 1 -> Phase 2 of mid-fade-out retrigger: once 3 ms anti-click dip reaches 0.0, flush plugin!
    if (pendingRetriggerAfterDipAudio && wantSendActive && !outputGateRamp.isSmoothing() && outputGateRamp.getCurrentValue() <= 1e-5f)
    {
        resetPluginStateAudioThread();
        pendingRetriggerAfterDipAudio = false;
        flushedCleanIdleAudio = false;
        flushSilenceBlocksRemaining = 1;
        pendingStartAfterFlushSilenceAudio = true;
    }

    // Complete Phase 3 of mid-fade-out retrigger: after the 1 silent flush block, launch fresh from 0.0!
    if (pendingStartAfterFlushSilenceAudio && wantSendActive && flushSilenceBlocksRemaining == 0)
    {
        pendingStartAfterFlushSilenceAudio = false;
        sendGainRamp.setImmediate(0.0f);
        outputGateRamp.setImmediate(0.0f);
        sendGainRamp.startRamp(pendingRetriggerTargetSendAudio, fastSendRampSamples, false);

        const int fadeSamples = (pendingRetriggerFadeInMsAudio > 5.0f)
            ? static_cast<int>(std::round(currentSampleRate * static_cast<double>(pendingRetriggerFadeInMsAudio) * 0.001))
            : 0;
        if (fadeSamples > 0)
            outputGateRamp.startRamp(1.0f, fadeSamples, true);
        else
            outputGateRamp.startRamp(1.0f, fastOutRampSamples, false);
    }

    // Once FX Gate fade-out reaches 0.0, cut send input cleanly (inaudible since outputGate == 0.0)
    if (pendingCutSendWhenGateClosedAudio && !wantSendActive && !outputGateRamp.isSmoothing() && outputGateRamp.getCurrentValue() <= 1e-5f)
    {
        sendGainRamp.setImmediate(0.0f);
        pendingCutSendWhenGateClosedAudio = false;
    }

    // Complete deferred flush once button output gate finishes fading to 0
    if (pendingFlushAudio && !wantSendActive && !outputGateRamp.isSmoothing() && outputGateRamp.getCurrentValue() <= 1e-5f)
    {
        resetPluginStateAudioThread();
        pendingFlushAudio = false;
        flushedCleanIdleAudio = true;
        flushSilenceBlocksRemaining = 2;
    }

    // Complete deferred flush once expression FX Gate finishes fading to 0 (when Reset Tails is enabled)
    if (pendingWetFlushAudio && wetGateClosedReset && !wetGainRamp.isSmoothing() && wetGainRamp.getCurrentValue() <= 1e-5f)
    {
        resetPluginStateAudioThread();
        pendingWetFlushAudio = false;
        wetFlushedCleanIdleAudio = true;
        flushSilenceBlocksRemaining = 2;
    }

    // Sleep cleanly ONLY when a reset/flush completed while closed; non-reset gates keep advancing tails silently
    const bool buttonIdleClean = !wantSendActive && flushedCleanIdleAudio && !pendingFlushAudio &&
                                 flushSilenceBlocksRemaining == 0 && !outputGateRamp.isSmoothing() &&
                                 outputGateRamp.getCurrentValue() <= 1e-5f;
    const bool wetIdleClean    = wetGateClosedReset && wetFlushedCleanIdleAudio && !pendingWetFlushAudio &&
                                 flushSilenceBlocksRemaining == 0 && !wetGainRamp.isSmoothing() &&
                                 wetGainRamp.getCurrentValue() <= 1e-5f;
    if (buttonIdleClean || wetIdleClean)
    {
        juce::FloatVectorOperations::clear(destL, n);
        if (destR) juce::FloatVectorOperations::clear(destR, n);
        wetPeakAtomic.store(0.0f, std::memory_order_relaxed);
        return;
    }

    // 1. Copy inputSum into workBuffer ch 0-1 and clear sidechain channels (2+)
    if (flushSilenceBlocksRemaining > 0)
    {
        for (int ch = 0; ch < safeWorkCh; ++ch)
            juce::FloatVectorOperations::clear(workBuffer.getWritePointer(ch), n);
    }
    else
    {
        for (int ch = 0; ch < 2; ++ch)
        {
            const int srcCh = std::min(ch, numInCh - 1);
            workBuffer.copyFrom(ch, 0, inputSum, srcCh, 0, n);
        }
        for (int ch = 2; ch < safeWorkCh; ++ch)
            juce::FloatVectorOperations::clear(workBuffer.getWritePointer(ch), n);

        if (sendGainRamp.isSmoothing())
        {
            for (int i = 0; i < n; ++i)
            {
                const float g = sendGainRamp.getNextValue();
                workBuffer.getWritePointer(0)[i] *= g;
                workBuffer.getWritePointer(1)[i] *= g;
            }
        }
        else
        {
            const float g = sendGainRamp.getCurrentValue();
            if (g == 0.0f)
            {
                juce::FloatVectorOperations::clear(workBuffer.getWritePointer(0), n);
                juce::FloatVectorOperations::clear(workBuffer.getWritePointer(1), n);
            }
            else if (g != 1.0f)
            {
                juce::FloatVectorOperations::multiply(workBuffer.getWritePointer(0), g, n);
                juce::FloatVectorOperations::multiply(workBuffer.getWritePointer(1), g, n);
            }
        }
    }

    // 2. If SubtractSlotDry mode, store gated input into PDC delay line BEFORE running plugin
    const auto wetMode = static_cast<WetExtractionMode>(wetModeAtomic.load(std::memory_order_relaxed));
    const int pluginLatency = std::clamp(processor->getLatencySamples(), 0, dryDelayCapacity - n - 1);
    const int writeStart = dryDelayWritePos;

    if (wetMode == WetExtractionMode::SubtractSlotDry)
    {
        for (int i = 0; i < n; ++i)
        {
            const int wp = (dryDelayWritePos + i) % dryDelayCapacity;
            dryDelayLine.getWritePointer(0)[wp] = workBuffer.getReadPointer(0)[i];
            dryDelayLine.getWritePointer(1)[wp] = workBuffer.getReadPointer(1)[i];
        }
        dryDelayWritePos = (dryDelayWritePos + n) % dryDelayCapacity;
    }

    // 3. Process plugin
    juce::AudioBuffer<float> procView(workBuffer.getArrayOfWritePointers(), safeWorkCh, n);
    emptyMidi.clear();
    processor->processBlock(procView, emptyMidi);

    if (flushSilenceBlocksRemaining > 0)
    {
        --flushSilenceBlocksRemaining;
        juce::FloatVectorOperations::clear(destL, n);
        if (destR) juce::FloatVectorOperations::clear(destR, n);
        wetPeakAtomic.store(0.0f, std::memory_order_relaxed);
        return;
    }

    // 4. Optional per-slot polarity-flipped dry subtraction
    if (wetMode == WetExtractionMode::SubtractSlotDry)
    {
        for (int i = 0; i < n; ++i)
        {
            int rp = writeStart + i - pluginLatency;
            if (rp < 0)
                rp += dryDelayCapacity;
            rp %= dryDelayCapacity;
            workBuffer.getWritePointer(0)[i] -= dryDelayLine.getReadPointer(0)[rp];
            workBuffer.getWritePointer(1)[i] -= dryDelayLine.getReadPointer(1)[rp];
        }
    }

    // 5. Apply smooth output gate * wet gain, measure peak, and write pure wet into outputDest
    float peak = 0.0f;
    const auto* wetL = workBuffer.getReadPointer(0);
    const auto* wetR = workBuffer.getReadPointer(1);

    for (int i = 0; i < n; ++i)
    {
        const float outG = outputGateRamp.getNextValue() * wetGainRamp.getNextValue();
        const float sL = wetL[i] * outG;
        const float sR = wetR[i] * outG;
        destL[i] = sL;
        if (destR) destR[i] = sR;

        const float mag = std::max(std::abs(sL), std::abs(sR));
        if (mag > peak)
            peak = mag;
    }

    const float prevPeak = wetPeakAtomic.load(std::memory_order_relaxed);
    const float smoothedPeak = (peak > prevPeak) ? peak : (prevPeak * 0.88f + peak * 0.12f);
    wetPeakAtomic.store(smoothedPeak, std::memory_order_relaxed);
}

void FxSlotNode::processAdditive(juce::AudioBuffer<float>& seriesBus, int numSamples) noexcept
{
    const int n = std::min(numSamples, maxBlockSamples);
    processGraph(seriesBus, additiveScratchBuffer, n);
    juce::FloatVectorOperations::add(seriesBus.getWritePointer(0), additiveScratchBuffer.getReadPointer(0), n);
    if (seriesBus.getNumChannels() > 1)
        juce::FloatVectorOperations::add(seriesBus.getWritePointer(1), additiveScratchBuffer.getReadPointer(1), n);
}

} // namespace brassboard
