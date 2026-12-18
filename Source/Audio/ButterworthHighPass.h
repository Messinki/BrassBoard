#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>

namespace brassboard {

/**
 * Shared zero-latency stereo Butterworth State-Variable TPT High-Pass Filter (12 or 24 dB/oct).
 * Used identically by both ChannelStrip's inline Default Input HPF and the Built-in High-Pass Filter node.
 */
class ButterworthHighPass
{
public:
    void prepare(double sampleRate, int maxBlockSize)
    {
        currentSampleRate = sampleRate > 8000.0 ? sampleRate : 48000.0;
        juce::dsp::ProcessSpec spec;
        spec.sampleRate = currentSampleRate;
        spec.maximumBlockSize = static_cast<juce::uint32>(std::max(64, maxBlockSize));
        spec.numChannels = 2;

        stage1.prepare(spec);
        stage1.setType(juce::dsp::StateVariableTPTFilterType::highpass);
        stage2.prepare(spec);
        stage2.setType(juce::dsp::StateVariableTPTFilterType::highpass);
        reset();
    }

    void reset() noexcept
    {
        stage1.reset();
        stage2.reset();
        appliedCutoffHz = -1.0f;
        appliedSlopeDb = -1;
    }

    void updateIfNeeded(float cutoffHz, int slopeDb) noexcept
    {
        const float maxSafeHz = static_cast<float>(std::min(2000.0, currentSampleRate * 0.45));
        const float clampedHz = juce::jlimit(20.0f, maxSafeHz, cutoffHz);
        const int clampedSlope = (slopeDb == 12) ? 12 : 24;

        if (std::abs(clampedHz - appliedCutoffHz) < 0.05f && clampedSlope == appliedSlopeDb)
            return;

        appliedCutoffHz = clampedHz;
        appliedSlopeDb = clampedSlope;

        stage1.setCutoffFrequency(clampedHz);
        stage2.setCutoffFrequency(clampedHz);

        if (clampedSlope == 24)
        {
            // Exact 4th-order maximally flat Butterworth Q values (zero resonant peak)
            stage1.setResonance(0.5411961f);
            stage2.setResonance(1.3065630f);
        }
        else
        {
            // Exact 2nd-order Butterworth Q = 1 / sqrt(2)
            stage1.setResonance(0.70710678f);
        }
    }

    void processInPlace(juce::AudioBuffer<float>& buffer, int numChannels, int numSamples,
                        float cutoffHz, int slopeDb) noexcept
    {
        if (numChannels <= 0 || numSamples <= 0)
            return;

        updateIfNeeded(cutoffHz, slopeDb);

        juce::AudioBuffer<float> view(buffer.getArrayOfWritePointers(), std::min(2, numChannels), numSamples);
        juce::dsp::AudioBlock<float> block(view);
        juce::dsp::ProcessContextReplacing<float> ctx(block);
        stage1.process(ctx);
        if (appliedSlopeDb == 24)
            stage2.process(ctx);
    }

private:
    double currentSampleRate = 48000.0;
    juce::dsp::StateVariableTPTFilter<float> stage1;
    juce::dsp::StateVariableTPTFilter<float> stage2;
    float appliedCutoffHz = -1.0f;
    int appliedSlopeDb = -1;
};

} // namespace brassboard
