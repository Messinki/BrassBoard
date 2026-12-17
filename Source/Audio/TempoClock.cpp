#include "Audio/TempoClock.h"
#include <algorithm>
#include <cmath>

namespace brassboard {

TempoClock::TempoClock() = default;

void TempoClock::prepare(double sr)
{
    sampleRate.store(sr > 8000.0 ? sr : 48000.0, std::memory_order_relaxed);
}

void TempoClock::advanceSamples(int numSamples) noexcept
{
    if (numSamples <= 0)
        return;

    const double sr = sampleRate.load(std::memory_order_relaxed);
    const double currentBpm = bpm.load(std::memory_order_relaxed);
    const double beatsPerSecond = currentBpm / 60.0;
    const double deltaPpq = (static_cast<double>(numSamples) / sr) * beatsPerSecond;

    totalSamples.fetch_add(numSamples, std::memory_order_relaxed);

    const double oldPpq = ppqPosition.load(std::memory_order_relaxed);
    ppqPosition.store(oldPpq + deltaPpq, std::memory_order_relaxed);
}

double TempoClock::computeCurrentAverageMs() const noexcept
{
    if (intervalCount <= 0)
        return 60000.0 / bpm.load(std::memory_order_relaxed);

    double sum = 0.0;
    for (int i = 0; i < intervalCount; ++i)
        sum += recentIntervalsMs[static_cast<size_t>(i)];
    return sum / static_cast<double>(intervalCount);
}

void TempoClock::snapBeatPhaseToZero() noexcept
{
    // Advance cleanly to the next integer beat boundary so host playhead stays monotonic
    // while our visual beat pulse snaps immediately to peak brightness on the player's foot!
    const double nextBeat = std::floor(ppqPosition.load(std::memory_order_relaxed)) + 1.0;
    ppqPosition.store(nextBeat, std::memory_order_relaxed);
}

double TempoClock::registerTapNow()
{
    return registerTap(juce::Time::getMillisecondCounterHiRes());
}

double TempoClock::registerTap(double timestampMs)
{
    const juce::SpinLock::ScopedLockType sl(tapLock);

    // 1. First tap ever, timestamp reset, or gap longer than hard cutoff (1.35s) -> fresh Tap #1
    if (lastTapTimeMs < 0.0 || timestampMs <= lastTapTimeMs || (timestampMs - lastTapTimeMs) > kHardTimeoutMs)
    {
        intervalCount = 0;
        pendingShiftIntervalMs = -1.0;
        lastTapTimeMs = timestampMs;
        snapBeatPhaseToZero();
        tapCount.fetch_add(1, std::memory_order_relaxed);
        return bpm.load(std::memory_order_relaxed);
    }

    const double intervalMs = timestampMs - lastTapTimeMs;

    // 2. Ignore accidental mechanical switch bounce (< 150 ms)
    if (intervalMs < kDebounceMinMs)
        return bpm.load(std::memory_order_relaxed);

    lastTapTimeMs = timestampMs;

    // 3. Smart adaptive pause & new-tempo detection when we already have an established tap burst
    if (intervalCount > 0)
    {
        const double avgMs = computeCurrentAverageMs();

        // Adaptive pause cutoff: if the player paused > 1.55x the current beat interval
        // (e.g. > 775 ms after tapping 120 BPM, or > 620 ms after tapping 150 BPM),
        // treat this tap as Tap #1 of a brand-new tempo rather than dragging BPM down!
        const double adaptivePauseCutoff = std::min(kHardTimeoutMs, std::max(550.0, avgMs * 1.55));
        if (intervalMs > adaptivePauseCutoff)
        {
            intervalCount = 0;
            pendingShiftIntervalMs = -1.0;
            snapBeatPhaseToZero();
            tapCount.fetch_add(1, std::memory_order_relaxed);
            return bpm.load(std::memory_order_relaxed);
        }

        // Sudden much-faster tempo shift (< 0.68x previous beat) -> discard stale slow taps immediately
        if (intervalMs < avgMs * 0.68)
        {
            recentIntervalsMs[0] = intervalMs;
            intervalCount = 1;
            pendingShiftIntervalMs = -1.0;
            const double newBpm = juce::jlimit(30.0, 300.0, 60000.0 / intervalMs);
            bpm.store(newBpm, std::memory_order_relaxed);
            snapBeatPhaseToZero();
            tapCount.fetch_add(1, std::memory_order_relaxed);
            return newBpm;
        }

        // Moderate tempo shift (> 22% deviation when already locked): confirm on second consistent tap
        // so one stray uneven tap doesn't throw off tempo, while two taps at a new tempo snap immediately!
        const double relDiff = std::abs(intervalMs - avgMs) / avgMs;
        if (intervalCount >= 2 && relDiff > 0.22)
        {
            if (pendingShiftIntervalMs > 0.0 &&
                (std::abs(intervalMs - pendingShiftIntervalMs) / pendingShiftIntervalMs) <= 0.22)
            {
                // Confirmed new tempo! Replace stale history with these two new intervals
                recentIntervalsMs[0] = pendingShiftIntervalMs;
                recentIntervalsMs[1] = intervalMs;
                intervalCount = 2;
                pendingShiftIntervalMs = -1.0;
                const double newAvg = 0.5 * (recentIntervalsMs[0] + recentIntervalsMs[1]);
                const double newBpm = juce::jlimit(30.0, 300.0, 60000.0 / newAvg);
                bpm.store(newBpm, std::memory_order_relaxed);
                snapBeatPhaseToZero();
                tapCount.fetch_add(1, std::memory_order_relaxed);
                return newBpm;
            }
            else
            {
                // Hold as candidate new tempo without poisoning current average yet
                pendingShiftIntervalMs = intervalMs;
                snapBeatPhaseToZero();
                tapCount.fetch_add(1, std::memory_order_relaxed);
                return bpm.load(std::memory_order_relaxed);
            }
        }
    }

    pendingShiftIntervalMs = -1.0;

    // 4. Normal consistent tap (or Tap #2 right after a fresh Tap #1) -> push to rolling 4-tap window
    if (intervalCount < static_cast<int>(recentIntervalsMs.size()))
    {
        recentIntervalsMs[static_cast<size_t>(intervalCount++)] = intervalMs;
    }
    else
    {
        for (size_t i = 0; i + 1 < recentIntervalsMs.size(); ++i)
            recentIntervalsMs[i] = recentIntervalsMs[i + 1];
        recentIntervalsMs.back() = intervalMs;
    }

    const double avgMs = computeCurrentAverageMs();
    const double newBpm = juce::jlimit(30.0, 300.0, 60000.0 / avgMs);
    bpm.store(newBpm, std::memory_order_relaxed);

    snapBeatPhaseToZero();
    tapCount.fetch_add(1, std::memory_order_relaxed);
    return newBpm;
}

void TempoClock::setBpm(double newBpm)
{
    bpm.store(juce::jlimit(30.0, 300.0, newBpm), std::memory_order_relaxed);
}

double TempoClock::getBeatPhase() const noexcept
{
    const double ppq = ppqPosition.load(std::memory_order_relaxed);
    return ppq - std::floor(ppq);
}

float TempoClock::getBeatPulseBrightness() const noexcept
{
    const double phase = getBeatPhase();
    // Crisp percussive flash right on the beat (phase=0) with smooth exponential decay
    return static_cast<float>(std::exp(-phase * 5.2));
}

juce::Optional<juce::AudioPlayHead::PositionInfo> TempoClock::getPosition() const
{
    PositionInfo info;
    const double currentBpm = bpm.load(std::memory_order_relaxed);
    const double sr = sampleRate.load(std::memory_order_relaxed);
    const int64_t samples = totalSamples.load(std::memory_order_relaxed);
    const double ppq = ppqPosition.load(std::memory_order_relaxed);

    info.setIsPlaying(true);
    info.setBpm(currentBpm);
    info.setTimeInSeconds(static_cast<double>(samples) / sr);
    info.setTimeInSamples(samples);
    info.setPpqPosition(ppq);
    info.setPpqPositionOfLastBarStart(std::floor(ppq / 4.0) * 4.0);

    TimeSignature sig;
    sig.numerator = 4;
    sig.denominator = 4;
    info.setTimeSignature(sig);

    return info;
}

} // namespace brassboard
