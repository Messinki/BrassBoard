#pragma once

#include <juce_core/juce_core.h>
#include <juce_audio_basics/juce_audio_basics.h>
#include <array>
#include <atomic>
#include <vector>

namespace brassboard {

enum class TunerTransposition
{
    BbTrumpet = 0, // Written pitch is +2 semitones above concert pitch (Concert Bb3 displays as C4)
    ConcertC = 1
};

struct TunerReading
{
    bool hasPitch = false;
    float frequencyHz = 0.0f;
    int concertMidiNote = -1;
    int displayedMidiNote = -1;
    float centsOffset = 0.0f; // -50.0 to +50.0
    float confidence = 0.0f;  // 0.0 to 1.0
    float rmsDb = -100.0f;
    juce::String noteName;    // e.g. "C", "F#", "Bb"
    int octave = 4;
};

/**
 * Lock-free audio-to-UI YIN pitch detector tuned specifically for trumpet (70 Hz - 2000 Hz).
 * Audio thread pushes raw dry samples via pushSamples() without allocating or locking.
 * UI timer thread calls processPendingAudio() and getLatestReading().
 */
class TunerEngine
{
public:
    TunerEngine();

    void prepare(double sampleRate);

    // Real-time safe (audio thread only, single producer)
    void pushSamples(const float* samples, int numSamples) noexcept;

    // Called from UI / analysis thread (single consumer)
    void processPendingAudio();
    TunerReading getLatestReading() const;

    void setTransposition(TunerTransposition mode);
    TunerTransposition getTransposition() const;

    void setReferenceA4Hz(float a4Hz);
    float getReferenceA4Hz() const;

    // Direct stateless YIN helper (useful for unit testing)
    static bool detectPitchYin(const float* buffer, int windowSize, double sampleRate,
                               float& outFreqHz, float& outConfidence);

    static TunerReading frequencyToReading(float freqHz, float confidence, float rmsDb,
                                           TunerTransposition transposition, float referenceA4Hz);

private:
    static constexpr int kFifoCapacity = 16384;
    static constexpr int kWindowSize = 2048;
    static constexpr int kHopSize = 512;

    juce::AbstractFifo fifo { kFifoCapacity };
    std::array<float, kFifoCapacity> fifoData {};

    std::vector<float> analysisRing;
    int analysisWritePos = 0;
    int samplesSinceLastHop = 0;

    std::atomic<double> currentSampleRate { 48000.0 };
    std::atomic<int> transpositionMode { static_cast<int>(TunerTransposition::BbTrumpet) };
    std::atomic<float> referenceA4 { 440.0f };

    // Median smoothing over last 3 detections to eliminate stage jitter
    std::array<float, 3> recentFreqs { 0.0f, 0.0f, 0.0f };
    int recentCount = 0;
    int silentFrames = 0;

    mutable juce::SpinLock readingLock;
    TunerReading latestReading;
};

} // namespace brassboard
