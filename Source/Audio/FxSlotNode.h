#pragma once

#include "Model/RigModels.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <memory>
#include <optional>
#include <vector>

namespace brassboard {

/**
 * Wraps one VST3/AU (or internal test) AudioProcessor inside a channel's series FX chain.
 * Supports:
 * - Unified continuous FX Send (pre-FX input gain, 0..2 linear / -∞..+6 dB) with click-free smoothing
 *   and optional Ableton-style exponential fade-in on button activation
 * - FX Gate (Wet Output) gating with optional real DSP buffer Reset/Flush (including macOS AudioUnitReset)
 *   for both buttons and expression pedals so re-opening starts 100% fresh with zero previous tail
 * - 100% Wet additive mode OR per-slot latency-compensated dry subtraction
 * - Live wet-tail activity metering for stage pedal avatars
 */
class FxSlotNode
{
public:
    FxSlotNode(FxSlotConfig cfg, std::unique_ptr<juce::AudioProcessor> proc);
    ~FxSlotNode() = default;

    void prepareToPlay(double sampleRate, int maxBlockSize, juce::AudioPlayHead* playHead);
    void releaseResources();

    /**
     * Modular patch-graph processing:
     * Reads `inputSum` (sum of all cables connected to this node), runs either:
     * - Always-On Utility mode (inline EQ/conditioning, no pedal gate), OR
     * - Pedal-Controlled Wet FX mode (smooth Input Gate / Hard Cut+Flush + 100% Wet or PDC Subtract Dry),
     * and writes this node's output cleanly into `outputDest`.
     * Guaranteed real-time safe (no heap allocations or blocking locks).
     */
    void processGraph(const juce::AudioBuffer<float>& inputSum,
                      juce::AudioBuffer<float>& outputDest,
                      int numSamples) noexcept;

    /**
     * Convenience series helper: processes `seriesBus` and ADDS wet output back onto `seriesBus`.
     */
    void processAdditive(juce::AudioBuffer<float>& seriesBus, int numSamples) noexcept;

    // Control methods (safe from MIDI, UI, or audio thread)
    // Continuous pre-FX input send level (0.0 = muted / -∞ dB, 1.0 = unity / 0 dB, up to 2.0 = +6 dB).
    // Button on/off gating (`setEnabled`) is the 0.0 / 1.0 special case of `setSendGain`.
    // `fadeMs` applies an Ableton-style exponential fade-in when activating (gain > 0) or fade-out when deactivating (gain == 0).
    void setSendGain(float gain,
                     std::optional<CutoffMode> cutoffOverride = std::nullopt,
                     std::optional<bool> resetOnGateCloseOverride = std::nullopt,
                     float fadeMs = 0.0f) noexcept;
    float getSendGain() const noexcept
    {
        return alwaysOnUtilityAtomic.load(std::memory_order_relaxed)
            ? 1.0f
            : sendGainAtomic.load(std::memory_order_relaxed);
    }

    void setEnabled(bool shouldEnable,
                    std::optional<CutoffMode> cutoffOverride = std::nullopt,
                    std::optional<bool> resetOnGateCloseOverride = std::nullopt,
                    float fadeMs = 0.0f) noexcept;
    bool isEnabled() const noexcept
    {
        return alwaysOnUtilityAtomic.load(std::memory_order_relaxed)
            || sendGainAtomic.load(std::memory_order_relaxed) > kGainMuteEps;
    }

    void setAlwaysOnUtility(bool isUtility) noexcept { alwaysOnUtilityAtomic.store(isUtility, std::memory_order_relaxed); }
    bool isAlwaysOnUtility() const noexcept { return alwaysOnUtilityAtomic.load(std::memory_order_relaxed); }

    void setCutoffMode(CutoffMode mode) noexcept { defaultCutoffMode.store(static_cast<int>(mode), std::memory_order_relaxed); }
    CutoffMode getCutoffMode() const noexcept { return static_cast<CutoffMode>(defaultCutoffMode.load(std::memory_order_relaxed)); }

    void setResetTailsOnGateClose(bool shouldReset) noexcept { defaultResetOnGateClose.store(shouldReset, std::memory_order_relaxed); }
    bool getResetTailsOnGateClose() const noexcept { return defaultResetOnGateClose.load(std::memory_order_relaxed); }

    void setWetExtractionMode(WetExtractionMode mode) noexcept { wetModeAtomic.store(static_cast<int>(mode), std::memory_order_relaxed); }
    WetExtractionMode getWetExtractionMode() const noexcept { return static_cast<WetExtractionMode>(wetModeAtomic.load(std::memory_order_relaxed)); }

    void setWetGain(float gain, std::optional<bool> resetOnZero = std::nullopt, float rampMs = 0.0f) noexcept
    {
        if (resetOnZero.has_value())
            wetZeroResetAtomic.store(*resetOnZero, std::memory_order_relaxed);
        const float clamped = juce::jlimit(0.0f, kGainMaxLinear, gain);
        pendingWetRampMsAtomic.store(juce::jlimit(0.0f, 1000.0f, rampMs), std::memory_order_relaxed);
        wetGainAtomic.store(clamped <= kGainMuteEps ? 0.0f : clamped, std::memory_order_relaxed);
    }
    void setWetZeroReset(bool shouldReset) noexcept { wetZeroResetAtomic.store(shouldReset, std::memory_order_relaxed); }
    float getWetGain() const noexcept { return wetGainAtomic.load(std::memory_order_relaxed); }

    // Immediately fades output to 0 and flushes plugin tails (for Kill All Tails / Panic)
    void killTailsNow() noexcept;

    // Expression pedal or delay-sync parameter control (normalized 0..1)
    void setPluginParameterNormalized(int paramIndex, float normalizedValue) noexcept;
    void applyDelaySyncForBpm(double bpm) noexcept;

    // Auto-sets Mix=100% / Dry=0% for common plugins (e.g. FabFilter Pro-R, Timeless 3) on initial add
    bool autoConfigureWetOnly();

    // Metering for stage UI
    float getWetOutputPeak() const noexcept { return wetPeakAtomic.load(std::memory_order_relaxed); }
    bool isTailAudiblyRinging() const noexcept { return !isEnabled() && getWetOutputPeak() > 0.0008f; }
    int getLatencySamples() const noexcept { return processor ? processor->getLatencySamples() : 0; }

    const FxSlotConfig& getConfig() const noexcept { return config; }
    FxSlotConfig& getMutableConfig() noexcept { return config; }
    const juce::String& getId() const noexcept { return config.id; }

    juce::AudioProcessor* getProcessor() const noexcept { return processor.get(); }
    juce::AudioPluginInstance* getPluginInstance() const noexcept
    {
        return dynamic_cast<juce::AudioPluginInstance*>(processor.get());
    }

    // Capture current plugin binary state into config.pluginStateBase64 (call on message thread)
    void captureStateIntoConfig();

private:
    FxSlotConfig config;
    std::unique_ptr<juce::AudioProcessor> processor;

    double currentSampleRate = 48000.0;
    int maxBlockSamples = 512;
    int workBufferChannels = 2;

    std::atomic<float> sendGainAtomic { 0.0f };
    std::atomic<bool> alwaysOnUtilityAtomic { false };
    std::atomic<int> defaultCutoffMode { static_cast<int>(CutoffMode::InputGateTails) };
    std::atomic<bool> defaultResetOnGateClose { true };
    std::atomic<int> activeCutoffMode { static_cast<int>(CutoffMode::InputGateTails) };
    std::atomic<bool> activeResetOnGateClose { true };
    std::atomic<float> pendingFadeInMsAtomic { 0.0f };
    std::atomic<float> pendingFadeOutMsAtomic { 0.0f };
    std::atomic<int> wetModeAtomic { static_cast<int>(WetExtractionMode::Plugin100PercentWet) };
    std::atomic<float> wetGainAtomic { 1.0f };
    std::atomic<float> pendingWetRampMsAtomic { 0.0f };
    std::atomic<bool> wetZeroResetAtomic { false };
    std::atomic<float> wetPeakAtomic { 0.0f };
    std::atomic<bool> killPendingAtomic { false };

    // Audio-thread state (never touched outside audio callback once prepared)
    bool lastSendActiveAudio = false;
    float lastTargetSendAudio = 0.0f;
    float lastTargetWetAudio = 1.0f;
    bool lastWetGateClosedResetAudio = false;
    bool pendingFlushAudio = false;
    bool pendingWetFlushAudio = false;
    bool pendingCutSendWhenGateClosedAudio = false;
    bool pendingRetriggerAfterDipAudio = false;
    bool pendingStartAfterFlushSilenceAudio = false;
    float pendingRetriggerFadeInMsAudio = 0.0f;
    float pendingRetriggerTargetSendAudio = 1.0f;
    bool flushedCleanIdleAudio = false;
    bool wetFlushedCleanIdleAudio = false;
    int flushSilenceBlocksRemaining = 0;

    ExpGainRamp sendGainRamp;
    ExpGainRamp outputGateRamp;
    ExpGainRamp wetGainRamp;

    juce::AudioBuffer<float> workBuffer;
    juce::AudioBuffer<float> additiveScratchBuffer;
    juce::AudioBuffer<float> dryDelayLine;
    int dryDelayWritePos = 0;
    int dryDelayCapacity = 1;
    juce::MidiBuffer emptyMidi;

    void resetPluginStateAudioThread() noexcept;
};

} // namespace brassboard
