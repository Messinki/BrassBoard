#include "Audio/ChannelStrip.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <queue>

namespace brassboard {

ChannelStrip::ChannelStrip(InputChannelConfig cfg)
    : config(std::move(cfg))
{
    removeDryPolarityFlipAtomic.store(config.removeDryPolarityFlip, std::memory_order_relaxed);
    wetMasterGainAtomic.store(config.wetMasterGain, std::memory_order_relaxed);
    hpfEnabledAtomic.store(config.hpfEnabled, std::memory_order_relaxed);
    hpfCutoffHzAtomic.store(juce::jlimit(20.0f, 400.0f, config.hpfCutoffHz), std::memory_order_relaxed);
    hpfSlopeDbAtomic.store(config.hpfSlopeDb == 12 ? 12 : 24, std::memory_order_relaxed);
}

void ChannelStrip::prepareStripOnly(double sampleRate, int maxBlockSize)
{
    currentSampleRate = sampleRate > 8000.0 ? sampleRate : 48000.0;
    maxBlockSamples = std::max(64, maxBlockSize);

    nodeInputScratch.setSize(2, maxBlockSamples, false, true, true);
    wetOutBuffer.setSize(2, maxBlockSamples, false, true, true);
    tunerMonoScratch.assign(static_cast<size_t>(maxBlockSamples), 0.0f);

    // Prepare zero-latency Butterworth TPT High-Pass Filter stages
    juce::dsp::ProcessSpec spec;
    spec.sampleRate = currentSampleRate;
    spec.maximumBlockSize = static_cast<juce::uint32>(maxBlockSamples);
    spec.numChannels = 2;

    hpfStage1.prepare(spec);
    hpfStage1.setType(juce::dsp::StateVariableTPTFilterType::highpass);
    hpfStage1.reset();

    hpfStage2.prepare(spec);
    hpfStage2.setType(juce::dsp::StateVariableTPTFilterType::highpass);
    hpfStage2.reset();

    appliedHpfCutoffHz = -1.0f;
    appliedHpfSlopeDb = -1;
    updateHpfFilterIfNeeded();

    lastMasterGainAudio = wetMasterGainAtomic.load(std::memory_order_relaxed);
    masterGainRamp.setImmediate(lastMasterGainAudio);

    dryAuditionSmooth.reset(currentSampleRate, 0.005);
    dryAuditionSmooth.setCurrentAndTargetValue(removeDryPolarityFlipAtomic.load(std::memory_order_relaxed) ? 0.0f : 1.0f);

    rebuildGraphPlan();
}

void ChannelStrip::prepareToPlay(double sampleRate, int maxBlockSize, juce::AudioPlayHead* playHead)
{
    prepareStripOnly(sampleRate, maxBlockSize);

    for (auto& slot : slots)
    {
        if (slot)
            slot->prepareToPlay(currentSampleRate, maxBlockSamples, playHead);
    }

    rebuildGraphPlan();
}

void ChannelStrip::rebuildGraphPlan()
{
    // If no explicit connections were provided (e.g. unit test or legacy set), auto-wire default wet-only series graph
    auto connections = config.patchConnections;
    if (connections.empty())
    {
        connections.push_back({ kNodeDryIn, kNodeInputHpf });
        juce::String feedSrc = kNodeInputHpf;
        std::vector<juce::String> upstreamWet;
        for (const auto& s : slots)
        {
            if (!s) continue;
            if (s->isAlwaysOnUtility())
            {
                connections.push_back({ feedSrc, s->getId() });
                feedSrc = s->getId();
            }
            else
            {
                connections.push_back({ feedSrc, s->getId() });
                for (const auto& prev : upstreamWet)
                    connections.push_back({ prev, s->getId() });
                connections.push_back({ s->getId(), kNodeWetOut });
                upstreamWet.push_back(s->getId());
            }
        }
    }

    // Assign buffer indices: 0 = DRY IN, 1 = HPF, 2..N+1 = slots[0..N-1]
    const int numBuffers = 2 + static_cast<int>(slots.size());
    nodeOutputs.resize(static_cast<size_t>(numBuffers));
    for (auto& buf : nodeOutputs)
        buf.setSize(2, maxBlockSamples, false, true, true);

    std::map<juce::String, int> idToIdx;
    idToIdx[kNodeDryIn] = 0;
    idToIdx[kNodeInputHpf] = 1;
    for (size_t i = 0; i < slots.size(); ++i)
    {
        if (slots[i])
            idToIdx[slots[i]->getId()] = static_cast<int>(i) + 2;
    }

    // Build adjacency + in-degrees for Kahn's topological sort (over processing nodes 1..numBuffers-1)
    std::vector<std::vector<int>> incoming(static_cast<size_t>(numBuffers));
    std::vector<std::vector<int>> outgoing(static_cast<size_t>(numBuffers));
    std::vector<int> inDegree(static_cast<size_t>(numBuffers), 0);
    wetOutInputIndices.clear();

    for (const auto& c : connections)
    {
        auto itFrom = idToIdx.find(c.fromNodeId);
        if (itFrom == idToIdx.end())
            continue;
        const int fromIdx = itFrom->second;

        if (c.toNodeId == kNodeWetOut)
        {
            if (std::find(wetOutInputIndices.begin(), wetOutInputIndices.end(), fromIdx) == wetOutInputIndices.end())
                wetOutInputIndices.push_back(fromIdx);
            continue;
        }

        auto itTo = idToIdx.find(c.toNodeId);
        if (itTo == idToIdx.end())
            continue;
        const int toIdx = itTo->second;
        if (toIdx == 0 || fromIdx == toIdx)
            continue;

        auto& inc = incoming[static_cast<size_t>(toIdx)];
        if (std::find(inc.begin(), inc.end(), fromIdx) == inc.end())
        {
            inc.push_back(fromIdx);
            outgoing[static_cast<size_t>(fromIdx)].push_back(toIdx);
            if (fromIdx != 0) // DRY IN (0) is already computed before topological steps
                ++inDegree[static_cast<size_t>(toIdx)];
        }
    }

    std::queue<int> ready;
    for (int idx = 1; idx < numBuffers; ++idx)
    {
        if (inDegree[static_cast<size_t>(idx)] == 0)
            ready.push(idx);
    }

    compiledSteps.clear();
    compiledSteps.reserve(static_cast<size_t>(numBuffers - 1));
    std::vector<bool> scheduled(static_cast<size_t>(numBuffers), false);

    while (!ready.empty())
    {
        const int u = ready.front();
        ready.pop();
        scheduled[static_cast<size_t>(u)] = true;

        GraphStep step;
        step.outputBufferIdx = u;
        step.isHpf = (u == 1);
        step.slot = (u >= 2) ? slots[static_cast<size_t>(u - 2)].get() : nullptr;
        step.inputBufferIndices = incoming[static_cast<size_t>(u)];
        compiledSteps.push_back(std::move(step));

        for (int v : outgoing[static_cast<size_t>(u)])
        {
            if (--inDegree[static_cast<size_t>(v)] == 0)
                ready.push(v);
        }
    }

    // Safety fallback if any cycle ever crept in via hand-edited JSON: append remaining unscheduled nodes cleanly
    for (int idx = 1; idx < numBuffers; ++idx)
    {
        if (!scheduled[static_cast<size_t>(idx)])
        {
            GraphStep step;
            step.outputBufferIdx = idx;
            step.isHpf = (idx == 1);
            step.slot = (idx >= 2) ? slots[static_cast<size_t>(idx - 2)].get() : nullptr;
            step.inputBufferIndices = incoming[static_cast<size_t>(idx)];
            compiledSteps.push_back(std::move(step));
        }
    }
}

void ChannelStrip::updateHpfFilterIfNeeded() noexcept
{
    const float targetHz = hpfCutoffHzAtomic.load(std::memory_order_relaxed);
    const int targetSlope = hpfSlopeDbAtomic.load(std::memory_order_relaxed);

    if (std::abs(targetHz - appliedHpfCutoffHz) < 0.05f && targetSlope == appliedHpfSlopeDb)
        return;

    appliedHpfCutoffHz = targetHz;
    appliedHpfSlopeDb = targetSlope;

    hpfStage1.setCutoffFrequency(targetHz);
    hpfStage2.setCutoffFrequency(targetHz);

    if (targetSlope == 24)
    {
        // Exact 4th-order maximally flat Butterworth Q values (no resonant peak!)
        hpfStage1.setResonance(0.5411961f);
        hpfStage2.setResonance(1.3065630f);
    }
    else
    {
        // Exact 2nd-order Butterworth Q = 1 / sqrt(2)
        hpfStage1.setResonance(0.70710678f);
    }
}

void ChannelStrip::releaseResources()
{
    for (auto& slot : slots)
    {
        if (slot)
            slot->releaseResources();
    }
}

void ChannelStrip::addSlot(std::shared_ptr<FxSlotNode> slot)
{
    if (slot)
        slots.push_back(std::move(slot));
}

std::shared_ptr<FxSlotNode> ChannelStrip::findSlotById(const juce::String& slotId) const
{
    for (const auto& s : slots)
    {
        if (s && s->getId() == slotId)
            return s;
    }
    return nullptr;
}

void ChannelStrip::killAllTails() noexcept
{
    for (const auto& s : slots)
    {
        if (s && !s->isAlwaysOnUtility())
            s->killTailsNow();
    }
}

void ChannelStrip::returnAllToOffDefault() noexcept
{
    for (const auto& s : slots)
    {
        if (s && !s->isAlwaysOnUtility())
            s->setEnabled(false); // Uses each slot's default CutoffMode (e.g. keeps tails)
    }
}

void ChannelStrip::notifyBpmChanged(double bpm) noexcept
{
    for (const auto& s : slots)
    {
        if (s)
            s->applyDelaySyncForBpm(bpm);
    }
}

void ChannelStrip::processBlock(const float* const* inputChannelData, int numInputChannels,
                                float* const* outputChannelData, int numOutputChannels,
                                int numSamples,
                                bool globalAuditionDry,
                                TunerEngine* tuner) noexcept
{
    if (numSamples <= 0 || nodeOutputs.size() < 2)
        return;

    const int n = std::min(numSamples, maxBlockSamples);

    // 1. DRY IN node (Buffer 0): capture hardware trumpet input + feed zero-latency Tuner
    const int inL = config.inputChannelLeft;
    const int inR = config.inputChannelRight;

    const float* srcL = (inputChannelData != nullptr && inL >= 0 && inL < numInputChannels) ? inputChannelData[inL] : nullptr;
    const float* srcR = (inR >= 0 && inputChannelData != nullptr && inR < numInputChannels) ? inputChannelData[inR] : srcL;

    auto* dryL = nodeOutputs[0].getWritePointer(0);
    auto* dryR = nodeOutputs[0].getWritePointer(1);

    float inPeak = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        const float l = srcL ? srcL[i] : 0.0f;
        const float r = srcR ? srcR[i] : 0.0f;
        dryL[i] = l;
        dryR[i] = r;
        tunerMonoScratch[static_cast<size_t>(i)] = 0.5f * (l + r);
        const float mag = std::max(std::abs(l), std::abs(r));
        if (mag > inPeak)
            inPeak = mag;
    }

    const float prevIn = inputPeakAtomic.load(std::memory_order_relaxed);
    inputPeakAtomic.store(inPeak > prevIn ? inPeak : (prevIn * 0.85f + inPeak * 0.15f), std::memory_order_relaxed);

    if (config.feedTuner && tuner != nullptr)
        tuner->pushSamples(tunerMonoScratch.data(), n);

    // 2. Execute topological DAG nodes (HPF, Always-On EQ/Utilities, Pedal-Controlled Wet FX)
    for (const auto& step : compiledSteps)
    {
        auto* inScratchL = nodeInputScratch.getWritePointer(0);
        auto* inScratchR = nodeInputScratch.getWritePointer(1);
        juce::FloatVectorOperations::clear(inScratchL, n);
        juce::FloatVectorOperations::clear(inScratchR, n);

        for (int upstreamIdx : step.inputBufferIndices)
        {
            if (upstreamIdx >= 0 && upstreamIdx < static_cast<int>(nodeOutputs.size()))
            {
                juce::FloatVectorOperations::add(inScratchL, nodeOutputs[static_cast<size_t>(upstreamIdx)].getReadPointer(0), n);
                juce::FloatVectorOperations::add(inScratchR, nodeOutputs[static_cast<size_t>(upstreamIdx)].getReadPointer(1), n);
            }
        }

        auto& outBuf = nodeOutputs[static_cast<size_t>(step.outputBufferIdx)];

        if (step.isHpf)
        {
            outBuf.copyFrom(0, 0, nodeInputScratch, 0, 0, n);
            outBuf.copyFrom(1, 0, nodeInputScratch, 1, 0, n);

            if (hpfEnabledAtomic.load(std::memory_order_relaxed))
            {
                updateHpfFilterIfNeeded();
                juce::AudioBuffer<float> hpfView(outBuf.getArrayOfWritePointers(), 2, n);
                juce::dsp::AudioBlock<float> block(hpfView);
                juce::dsp::ProcessContextReplacing<float> ctx(block);
                hpfStage1.process(ctx);
                if (appliedHpfSlopeDb == 24)
                    hpfStage2.process(ctx);
            }

            float hPeak = std::max(outBuf.getMagnitude(0, 0, n), outBuf.getMagnitude(1, 0, n));
            const float prevH = hpfPeakAtomic.load(std::memory_order_relaxed);
            hpfPeakAtomic.store(hPeak > prevH ? hPeak : (prevH * 0.85f + hPeak * 0.15f), std::memory_order_relaxed);
        }
        else if (step.slot != nullptr)
        {
            step.slot->processGraph(nodeInputScratch, outBuf, n);
        }
    }

    // 3. WET OUT node: sum all wired outputs destined for Clarett playback
    const bool wetOnlyMode = removeDryPolarityFlipAtomic.load(std::memory_order_relaxed) && !globalAuditionDry;
    auto* wetL = wetOutBuffer.getWritePointer(0);
    auto* wetR = wetOutBuffer.getWritePointer(1);
    juce::FloatVectorOperations::clear(wetL, n);
    juce::FloatVectorOperations::clear(wetR, n);

    for (int srcIdx : wetOutInputIndices)
    {
        if (srcIdx < 0 || srcIdx >= static_cast<int>(nodeOutputs.size()))
            continue;
        // Guard: in Wet-Only Clarett mode, never leak direct DRY IN (0) or raw HPF (1) straight into WET OUT!
        if (wetOnlyMode && (srcIdx == 0 || srcIdx == 1))
            continue;

        juce::FloatVectorOperations::add(wetL, nodeOutputs[static_cast<size_t>(srcIdx)].getReadPointer(0), n);
        juce::FloatVectorOperations::add(wetR, nodeOutputs[static_cast<size_t>(srcIdx)].getReadPointer(1), n);
    }

    // 4. Apply Channel Wet Master Gain (with optional smooth expression catch ramp) + smooth Audition Dry mix
    const float targetMaster = wetMasterGainAtomic.load(std::memory_order_relaxed);
    if (std::abs(targetMaster - lastMasterGainAudio) > 1e-6f)
    {
        lastMasterGainAudio = targetMaster;
        const float customMs = pendingMasterRampMsAtomic.exchange(0.0f, std::memory_order_relaxed);
        const int fastSamples = std::max(1, static_cast<int>(std::round(currentSampleRate * 0.008)));
        const int rampSamples = (customMs > 8.0f)
            ? static_cast<int>(std::round(currentSampleRate * static_cast<double>(customMs) * 0.001))
            : fastSamples;
        masterGainRamp.startRamp(targetMaster, rampSamples, customMs > 8.0f);
    }
    dryAuditionSmooth.setTargetValue(wetOnlyMode ? 0.0f : 1.0f);

    float outPeak = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        const float mGain = masterGainRamp.getNextValue();
        const float dryAdd = dryAuditionSmooth.getNextValue();

        const float outL = wetL[i] * mGain + dryL[i] * dryAdd;
        const float outR = wetR[i] * mGain + dryR[i] * dryAdd;

        wetL[i] = outL;
        wetR[i] = outR;

        const float mag = std::max(std::abs(outL), std::abs(outR));
        if (mag > outPeak)
            outPeak = mag;
    }

    const float prevOut = outputPeakAtomic.load(std::memory_order_relaxed);
    outputPeakAtomic.store(outPeak > prevOut ? outPeak : (prevOut * 0.85f + outPeak * 0.15f), std::memory_order_relaxed);

    // 5. Accumulate onto hardware output pair
    if (outputChannelData != nullptr && numOutputChannels > 0)
    {
        const int outLIdx = config.outputChannelLeft;
        const int outRIdx = config.outputChannelRight;

        if (outLIdx >= 0 && outLIdx < numOutputChannels && outputChannelData[outLIdx] != nullptr)
            juce::FloatVectorOperations::add(outputChannelData[outLIdx], wetL, n);
        if (outRIdx >= 0 && outRIdx < numOutputChannels && outputChannelData[outRIdx] != nullptr)
            juce::FloatVectorOperations::add(outputChannelData[outRIdx], wetR, n);
    }
}

} // namespace brassboard
