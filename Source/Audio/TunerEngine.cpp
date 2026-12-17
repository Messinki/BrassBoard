#include "Audio/TunerEngine.h"
#include <algorithm>
#include <cmath>

namespace brassboard {

TunerEngine::TunerEngine()
{
    analysisRing.assign(static_cast<size_t>(kWindowSize), 0.0f);
}

void TunerEngine::prepare(double sampleRate)
{
    currentSampleRate.store(sampleRate > 8000.0 ? sampleRate : 48000.0, std::memory_order_relaxed);
    fifo.reset();
    std::fill(analysisRing.begin(), analysisRing.end(), 0.0f);
    analysisWritePos = 0;
    samplesSinceLastHop = 0;
    recentCount = 0;
    silentFrames = 0;
}

void TunerEngine::pushSamples(const float* samples, int numSamples) noexcept
{
    if (samples == nullptr || numSamples <= 0)
        return;

    const auto scope = fifo.write(numSamples);
    if (scope.blockSize1 > 0)
        std::memcpy(fifoData.data() + scope.startIndex1, samples, sizeof(float) * static_cast<size_t>(scope.blockSize1));
    if (scope.blockSize2 > 0)
        std::memcpy(fifoData.data() + scope.startIndex2, samples + scope.blockSize1, sizeof(float) * static_cast<size_t>(scope.blockSize2));
}

void TunerEngine::setTransposition(TunerTransposition mode)
{
    transpositionMode.store(static_cast<int>(mode), std::memory_order_relaxed);

    // Recompute displayed note immediately if holding a pitch
    const juce::SpinLock::ScopedLockType sl(readingLock);
    if (latestReading.hasPitch && latestReading.frequencyHz > 0.0f)
    {
        latestReading = frequencyToReading(latestReading.frequencyHz,
                                           latestReading.confidence,
                                           latestReading.rmsDb,
                                           mode,
                                           referenceA4.load(std::memory_order_relaxed));
    }
}

TunerTransposition TunerEngine::getTransposition() const
{
    return static_cast<TunerTransposition>(transpositionMode.load(std::memory_order_relaxed));
}

void TunerEngine::setReferenceA4Hz(float a4Hz)
{
    referenceA4.store(juce::jlimit(415.0f, 466.0f, a4Hz), std::memory_order_relaxed);
}

float TunerEngine::getReferenceA4Hz() const
{
    return referenceA4.load(std::memory_order_relaxed);
}

TunerReading TunerEngine::getLatestReading() const
{
    const juce::SpinLock::ScopedLockType sl(readingLock);
    return latestReading;
}

void TunerEngine::processPendingAudio()
{
    const int ready = fifo.getNumReady();
    if (ready <= 0)
        return;

    const auto scope = fifo.read(ready);
    auto ingest = [&](const float* ptr, int count)
    {
        for (int i = 0; i < count; ++i)
        {
            analysisRing[static_cast<size_t>(analysisWritePos)] = ptr[i];
            analysisWritePos = (analysisWritePos + 1) % kWindowSize;
            ++samplesSinceLastHop;

            if (samplesSinceLastHop >= kHopSize)
            {
                samplesSinceLastHop = 0;

                // Linearize circular ring buffer into contiguous window
                std::array<float, kWindowSize> linear {};
                const int firstPart = kWindowSize - analysisWritePos;
                std::memcpy(linear.data(), analysisRing.data() + analysisWritePos,
                            sizeof(float) * static_cast<size_t>(firstPart));
                if (analysisWritePos > 0)
                    std::memcpy(linear.data() + firstPart, analysisRing.data(),
                                sizeof(float) * static_cast<size_t>(analysisWritePos));

                // Compute RMS level
                double sumSq = 0.0;
                for (float s : linear)
                    sumSq += static_cast<double>(s) * static_cast<double>(s);
                const float rms = static_cast<float>(std::sqrt(sumSq / static_cast<double>(kWindowSize)));
                const float rmsDb = juce::Decibels::gainToDecibels(rms, -100.0f);

                const double sr = currentSampleRate.load(std::memory_order_relaxed);
                const auto trans = getTransposition();
                const float a4 = referenceA4.load(std::memory_order_relaxed);

                if (rmsDb < -46.0f)
                {
                    ++silentFrames;
                    const juce::SpinLock::ScopedLockType sl(readingLock);
                    latestReading.rmsDb = rmsDb;
                    if (silentFrames > 14) // ~150 ms hold before clearing display
                    {
                        latestReading.hasPitch = false;
                        latestReading.confidence = 0.0f;
                        recentCount = 0;
                    }
                    continue;
                }

                float freqHz = 0.0f;
                float conf = 0.0f;
                if (detectPitchYin(linear.data(), kWindowSize, sr, freqHz, conf))
                {
                    silentFrames = 0;

                    // Reject single-frame octave glitches using median of last 3 readings
                    if (recentCount < 3)
                    {
                        recentFreqs[static_cast<size_t>(recentCount++)] = freqHz;
                    }
                    else
                    {
                        recentFreqs[0] = recentFreqs[1];
                        recentFreqs[1] = recentFreqs[2];
                        recentFreqs[2] = freqHz;
                    }

                    float smoothedFreq = freqHz;
                    if (recentCount == 3)
                    {
                        std::array<float, 3> sorted = recentFreqs;
                        std::sort(sorted.begin(), sorted.end());
                        smoothedFreq = sorted[1];
                    }

                    auto reading = frequencyToReading(smoothedFreq, conf, rmsDb, trans, a4);
                    const juce::SpinLock::ScopedLockType sl(readingLock);
                    latestReading = reading;
                }
                else
                {
                    ++silentFrames;
                    const juce::SpinLock::ScopedLockType sl(readingLock);
                    latestReading.rmsDb = rmsDb;
                    if (silentFrames > 18)
                    {
                        latestReading.hasPitch = false;
                        recentCount = 0;
                    }
                }
            }
        }
    };

    if (scope.blockSize1 > 0)
        ingest(fifoData.data() + scope.startIndex1, scope.blockSize1);
    if (scope.blockSize2 > 0)
        ingest(fifoData.data() + scope.startIndex2, scope.blockSize2);
}

bool TunerEngine::detectPitchYin(const float* buffer, int windowSize, double sampleRate,
                                 float& outFreqHz, float& outConfidence)
{
    if (buffer == nullptr || windowSize < 256 || sampleRate <= 0.0)
        return false;

    // Trumpet full range (pedal tones up to altissimo): 70 Hz - 2000 Hz
    const int minTau = std::max(2, static_cast<int>(std::floor(sampleRate / 2000.0)));
    const int maxTau = std::min(windowSize / 2 - 1, static_cast<int>(std::ceil(sampleRate / 70.0)));
    if (maxTau <= minTau)
        return false;

    const int halfWindow = windowSize / 2;
    std::vector<float> diff(static_cast<size_t>(maxTau + 2), 0.0f);
    std::vector<float> cmnd(static_cast<size_t>(maxTau + 2), 1.0f);

    // Step 1 & 2: Difference function d(tau) and Cumulative Mean Normalized Difference d'(tau)
    float runningSum = 0.0f;
    cmnd[0] = 1.0f;
    for (int tau = 1; tau <= maxTau + 1; ++tau)
    {
        float sum = 0.0f;
        for (int j = 0; j < halfWindow; ++j)
        {
            const float delta = buffer[j] - buffer[j + tau];
            sum += delta * delta;
        }
        diff[static_cast<size_t>(tau)] = sum;
        runningSum += sum;
        cmnd[static_cast<size_t>(tau)] = (runningSum > 1e-12f)
            ? (sum * static_cast<float>(tau) / runningSum)
            : 1.0f;
    }

    // Step 3: Absolute threshold search for first local minimum below threshold
    constexpr float yinThreshold = 0.14f;
    int bestTau = -1;
    for (int tau = minTau; tau <= maxTau; ++tau)
    {
        if (cmnd[static_cast<size_t>(tau)] < yinThreshold)
        {
            while (tau + 1 <= maxTau && cmnd[static_cast<size_t>(tau + 1)] < cmnd[static_cast<size_t>(tau)])
                ++tau;
            bestTau = tau;
            break;
        }
    }

    // Fallback: global minimum if slightly above strict threshold (e.g., muted trumpet / rich harmonics)
    if (bestTau < 0)
    {
        float minVal = 1.0f;
        for (int tau = minTau; tau <= maxTau; ++tau)
        {
            if (cmnd[static_cast<size_t>(tau)] < minVal)
            {
                minVal = cmnd[static_cast<size_t>(tau)];
                bestTau = tau;
            }
        }
        if (minVal > 0.28f || bestTau < minTau)
            return false;
    }

    // Step 4: Parabolic interpolation around bestTau for sub-sample precision (< 0.5 cent accuracy)
    float refinedTau = static_cast<float>(bestTau);
    if (bestTau > 1 && bestTau < maxTau)
    {
        const float s0 = cmnd[static_cast<size_t>(bestTau - 1)];
        const float s1 = cmnd[static_cast<size_t>(bestTau)];
        const float s2 = cmnd[static_cast<size_t>(bestTau + 1)];
        const float denom = 2.0f * (2.0f * s1 - s2 - s0);
        if (std::abs(denom) > 1e-9f)
            refinedTau += (s2 - s0) / denom;
    }

    if (refinedTau <= 0.0f)
        return false;

    outFreqHz = static_cast<float>(sampleRate / static_cast<double>(refinedTau));
    outConfidence = juce::jlimit(0.0f, 1.0f, 1.0f - cmnd[static_cast<size_t>(bestTau)]);
    return (outFreqHz >= 65.0f && outFreqHz <= 2100.0f);
}

TunerReading TunerEngine::frequencyToReading(float freqHz, float confidence, float rmsDb,
                                             TunerTransposition transposition, float referenceA4Hz)
{
    TunerReading r;
    r.hasPitch = true;
    r.frequencyHz = freqHz;
    r.confidence = confidence;
    r.rmsDb = rmsDb;

    const double exactConcertMidi = 69.0 + 12.0 * std::log2(static_cast<double>(freqHz) / static_cast<double>(referenceA4Hz));
    const int nearestConcertMidi = static_cast<int>(std::llround(exactConcertMidi));
    const float cents = static_cast<float>((exactConcertMidi - static_cast<double>(nearestConcertMidi)) * 100.0);

    r.concertMidiNote = nearestConcertMidi;
    const int transposeSemitones = (transposition == TunerTransposition::BbTrumpet) ? 2 : 0;
    r.displayedMidiNote = nearestConcertMidi + transposeSemitones;
    r.centsOffset = juce::jlimit(-50.0f, 50.0f, cents);

    // Brass-friendly note spellings (Bb / Eb / Ab preferred for trumpet players)
    static const char* kNoteNames[12] = {
        "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"
    };

    const int pitchClass = ((r.displayedMidiNote % 12) + 12) % 12;
    r.noteName = kNoteNames[pitchClass];
    r.octave = (r.displayedMidiNote / 12) - 1;
    return r;
}

} // namespace brassboard
