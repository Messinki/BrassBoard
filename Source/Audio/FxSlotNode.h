#pragma once

#include "Model/RigModels.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <memory>
#include <optional>
#include <vector>

namespace brassboard {

/**
 * Wraps one VST3/AU (or internal built-in/test) AudioProcessor inside a channel's modular FX graph.
 * Supports:
 * - Always-On Utility mode (inline EQ/conditioning, no pedal gate)
 * - Pedal-Controlled Wet FX mode with continuous pre-FX Send (0..2 linear / -inf..+6 dB),
 *   Ableton-style exponential fade-in/fade-out, FX Gate output gating, and real DSP Reset/Flush
 *   (including macOS AudioUnitReset) so re-opening starts 100% fresh with zero tail leak
 * - Lock-free Delay Sync parameter driving on BPM changes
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
     * - Pedal-Controlled Wet FX mode (smooth FX Send / FX Gate + optional Reset/Flush),
     * and writes this node's output cleanly into `outputDest`.
     * Guaranteed real-time safe (no heap allocations or blocking locks).
     */
    void processGraph(const juce::AudioBuffer<float>& inputSum,
                      juce::AudioBuffer<float>& outputDest,
                      int numSamples) noexcept;

    // Control methods (safe from MIDI, UI, or audio thread)
    // Continuous pre-FX input send level (0.0 = muted / -inf dB, 1.0 = unity / 0 dB, up to 2.0 = +6 dB).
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
    void setDelaySyncConfig(const DelaySyncConfig& cfg) noexcept;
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
    enum class GateState
    {
        Open,            // Send active, output gate open (or fading in)
        TailsRinging,    // InputGateTails closed: send muted/fading out, output gate open for natural tails
        ClosingGate,     // HardCutoffFlush or ALL FX CUT: output gate fading to 0
        ClosedSilent,    // HardCutoffFlush closed without reset: gate at 0, plugin still advancing silently
        RetriggerDip,    // HardCutoffFlush + Reset retrigger mid-fade: 3 ms anti-click dip to 0 before flush
        FlushingSilence, // Plugin just reset: feeding N silent blocks before idle or retrigger launch
        IdleFlushed      // Gate closed & plugin flushed clean: audio processing skipped (0% CPU)
    };

    enum class WetFlushState
    {
        Active,          // Expression wet gain > 0, or wetZeroReset disabled
        ClosingForFlush, // Target wet gain == 0 with wetZeroReset: waiting for wetGainRamp to reach 0
        FlushingSilence, // Plugin reset for wet gate zero: running silence blocks
        IdleFlushed      // Wet gate at 0 & plugin flushed clean: eligible for 0% CPU sleep
    };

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
    std::atomic<float> wetGainAtomic { 1.0f };
    std::atomic<float> pendingWetRampMsAtomic { 0.0f };
    std::atomic<bool> wetZeroResetAtomic { false };
    std::atomic<float> wetPeakAtomic { 0.0f };
    std::atomic<bool> killPendingAtomic { false };

    // Lock-free delay-sync snapshot (written on message thread, read on MIDI/audio/message threads)
    std::atomic<int> delaySyncModeAtomic { static_cast<int>(DelaySyncMode::Off) };
    std::atomic<int> delaySyncFractionAtomic { static_cast<int>(BeatFraction::DottedEighth) };
    std::atomic<double> delaySyncFixedMsAtomic { 375.0 };
    std::atomic<int> delaySyncParamIndexAtomic { -1 };
    std::atomic<double> delaySyncParamMinMsAtomic { 0.0 };
    std::atomic<double> delaySyncParamMaxMsAtomic { 2000.0 };

    // Audio-thread state machines (never touched outside audio callback once prepared)
    GateState gateState = GateState::TailsRinging;
    WetFlushState wetFlushState = WetFlushState::Active;
    bool cutSendAtGateZero = false;
    bool resetAtGateZero = false;
    bool retriggerAfterFlush = false;
    float retriggerFadeInMs = 0.0f;
    float retriggerTargetSend = 1.0f;
    bool lastSendActiveAudio = false;
    float lastTargetSendAudio = 0.0f;
    float lastTargetWetAudio = 1.0f;
    int flushSilenceBlocksRemaining = 0;

    ExpGainRamp sendGainRamp;
    ExpGainRamp outputGateRamp;
    ExpGainRamp wetGainRamp;

    juce::AudioBuffer<float> workBuffer;
    juce::MidiBuffer emptyMidi;

    void resetPluginStateAudioThread() noexcept;
};

} // namespace brassboard
