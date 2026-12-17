#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>

namespace brassboard {

/**
 * Global master clock & JUCE AudioPlayHead shared by all VST3/AU plugins.
 * Features smart live Tap Tempo detection:
 * - Short 1.35s inactivity cutoff + adaptive pause detection (>1.55x previous beat)
 *   to cleanly recognize when a player starts tapping a new tempo
 * - Instant stale-history reset on sudden tempo shifts
 * - Single-beat pulse brightness (no bar beat numbering)
 */
class TempoClock : public juce::AudioPlayHead
{
public:
    TempoClock();

    void prepare(double sampleRate);

    // Called once per audio block on the audio thread
    void advanceSamples(int numSamples) noexcept;

    // Called from MIDI or UI thread on Tap Tempo press
    double registerTap(double timestampMs);
    double registerTapNow();

    void setBpm(double newBpm);
    double getBpm() const noexcept { return bpm.load(std::memory_order_relaxed); }

    // 0.0 -> 1.0 progress within current beat, and 0..1 smooth pulse lamp brightness
    double getBeatPhase() const noexcept;
    float getBeatPulseBrightness() const noexcept;
    uint64_t getTapCounter() const noexcept { return tapCount.load(std::memory_order_relaxed); }

    // juce::AudioPlayHead implementation (queried by VST3/AU plugins like FabFilter Timeless 3)
    juce::Optional<PositionInfo> getPosition() const override;

private:
    static constexpr double kDebounceMinMs = 150.0; // Ignore switch bounce (> 400 BPM)
    static constexpr double kHardTimeoutMs = 1350.0; // Short cutoff (< ~44 BPM) -> always starts a fresh tempo

    std::atomic<double> bpm { 120.0 };
    std::atomic<double> sampleRate { 48000.0 };
    std::atomic<int64_t> totalSamples { 0 };
    std::atomic<double> ppqPosition { 0.0 };
    std::atomic<uint64_t> tapCount { 0 };

    juce::SpinLock tapLock;
    std::array<double, 4> recentIntervalsMs {};
    int intervalCount = 0;
    double lastTapTimeMs = -1.0;
    double pendingShiftIntervalMs = -1.0;

    double computeCurrentAverageMs() const noexcept;
    void snapBeatPhaseToZero() noexcept;
};

} // namespace brassboard
