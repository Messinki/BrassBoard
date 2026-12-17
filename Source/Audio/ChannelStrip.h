#pragma once

#include "Model/RigModels.h"
#include "Audio/FxSlotNode.h"
#include "Audio/TunerEngine.h"
#include <juce_dsp/juce_dsp.h>
#include <atomic>
#include <memory>
#include <vector>

namespace brassboard {

/**
 * Multi-input ready audio channel strip executing a full Directed Acyclic Patch Graph:
 *   - Built-in DRY IN node (tapped to Stage Tuner at zero latency)
 *   - Built-in always-on zero-latency Butterworth High-Pass Filter node (12 or 24 dB/oct, 20-400 Hz)
 *   - Arbitrary user AU/VST3 nodes (Always-On Utilities like EQ, or Pedal-Controlled Wet FX)
 *   - Multi-wire summing & fan-out cables (Delays in series -> multiple Reverbs, Dry/EQ -> Octave, etc.)
 *   - Built-in WET OUT node (pure wet output to Focusrite Clarett, plus optional Audition Dry mix)
 */
class ChannelStrip
{
public:
    explicit ChannelStrip(InputChannelConfig cfg);
    ~ChannelStrip() = default;

    void prepareToPlay(double sampleRate, int maxBlockSize, juce::AudioPlayHead* playHead);
    // Prepares only this ChannelStrip's own buffers, HPF, and topological plan without touching already-live FxSlotNodes!
    void prepareStripOnly(double sampleRate, int maxBlockSize);
    void releaseResources();

    // Recompiles integer-indexed topological execution plan (call off audio thread after graph edits)
    void rebuildGraphPlan();

    // Real-time audio callback entry point (zero heap allocations, zero blocking locks)
    void processBlock(const float* const* inputChannelData, int numInputChannels,
                      float* const* outputChannelData, int numOutputChannels,
                      int numSamples,
                      bool globalAuditionDry,
                      TunerEngine* tuner) noexcept;

    void addSlot(std::shared_ptr<FxSlotNode> slot);
    const std::vector<std::shared_ptr<FxSlotNode>>& getSlots() const noexcept { return slots; }
    std::shared_ptr<FxSlotNode> findSlotById(const juce::String& slotId) const;

    void setRemoveDryPolarityFlip(bool shouldRemove) noexcept
    {
        removeDryPolarityFlipAtomic.store(shouldRemove, std::memory_order_relaxed);
    }
    bool getRemoveDryPolarityFlip() const noexcept
    {
        return removeDryPolarityFlipAtomic.load(std::memory_order_relaxed);
    }

    void setWetMasterGain(float gain, float rampMs = 0.0f) noexcept
    {
        pendingMasterRampMsAtomic.store(juce::jlimit(0.0f, 1000.0f, rampMs), std::memory_order_relaxed);
        const float clamped = juce::jlimit(0.0f, kGainMaxLinear, gain);
        wetMasterGainAtomic.store(clamped <= kGainMuteEps ? 0.0f : clamped, std::memory_order_relaxed);
    }
    float getWetMasterGain() const noexcept
    {
        return wetMasterGainAtomic.load(std::memory_order_relaxed);
    }

    // Built-in always-on High-Pass Filter controls (real-time safe)
    void setHpfEnabled(bool enabled) noexcept { hpfEnabledAtomic.store(enabled, std::memory_order_relaxed); }
    bool isHpfEnabled() const noexcept { return hpfEnabledAtomic.load(std::memory_order_relaxed); }
    void setHpfCutoffHz(float hz) noexcept { hpfCutoffHzAtomic.store(juce::jlimit(20.0f, 400.0f, hz), std::memory_order_relaxed); }
    float getHpfCutoffHz() const noexcept { return hpfCutoffHzAtomic.load(std::memory_order_relaxed); }
    void setHpfSlopeDb(int slopeDb) noexcept { hpfSlopeDbAtomic.store(slopeDb == 12 ? 12 : 24, std::memory_order_relaxed); }
    int getHpfSlopeDb() const noexcept { return hpfSlopeDbAtomic.load(std::memory_order_relaxed); }

    void killAllTails() noexcept;
    void returnAllToOffDefault() noexcept;
    void notifyBpmChanged(double bpm) noexcept;

    float getInputPeak() const noexcept { return inputPeakAtomic.load(std::memory_order_relaxed); }
    float getHpfOutputPeak() const noexcept { return hpfPeakAtomic.load(std::memory_order_relaxed); }
    float getOutputPeak() const noexcept { return outputPeakAtomic.load(std::memory_order_relaxed); }
    bool didInputClipRecently() const noexcept { return inputPeakAtomic.load(std::memory_order_relaxed) >= 0.98f; }

    const InputChannelConfig& getConfig() const noexcept { return config; }
    InputChannelConfig& getMutableConfig() noexcept { return config; }
    const juce::String& getId() const noexcept { return config.id; }

private:
    struct GraphStep
    {
        int outputBufferIdx = -1;
        bool isHpf = false;
        FxSlotNode* slot = nullptr;
        std::vector<int> inputBufferIndices;
    };

    InputChannelConfig config;
    std::vector<std::shared_ptr<FxSlotNode>> slots;

    double currentSampleRate = 48000.0;
    int maxBlockSamples = 512;

    // Pre-allocated node output buffers:
    //   [0] = DRY IN, [1] = INPUT HPF, [2 .. 2+N-1] = slots[0..N-1]
    std::vector<juce::AudioBuffer<float>> nodeOutputs;
    juce::AudioBuffer<float> nodeInputScratch;
    juce::AudioBuffer<float> wetOutBuffer;
    std::vector<float> tunerMonoScratch;

    std::vector<GraphStep> compiledSteps;
    std::vector<int> wetOutInputIndices;

    // Zero-latency cascaded 2nd-order StateVariableTPT Butterworth High-Pass Filter (12 or 24 dB/oct)
    juce::dsp::StateVariableTPTFilter<float> hpfStage1;
    juce::dsp::StateVariableTPTFilter<float> hpfStage2;
    float appliedHpfCutoffHz = -1.0f;
    int appliedHpfSlopeDb = -1;

    std::atomic<bool> removeDryPolarityFlipAtomic { true };
    std::atomic<float> wetMasterGainAtomic { 1.0f };
    std::atomic<float> pendingMasterRampMsAtomic { 0.0f };
    std::atomic<bool> hpfEnabledAtomic { true };
    std::atomic<float> hpfCutoffHzAtomic { 100.0f };
    std::atomic<int> hpfSlopeDbAtomic { 24 };

    std::atomic<float> inputPeakAtomic { 0.0f };
    std::atomic<float> hpfPeakAtomic { 0.0f };
    std::atomic<float> outputPeakAtomic { 0.0f };

    float lastMasterGainAudio = 1.0f;
    ExpGainRamp masterGainRamp;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> dryAuditionSmooth;

    void updateHpfFilterIfNeeded() noexcept;
};

} // namespace brassboard
