#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>

namespace brassboard {

/**
 * Low-latency, ultra-low-CPU polyphonic stage pitch shifter built directly into BrassBoard.
 * Uses a stereo-linked dual-grain Hann rotating-tap engine with WSOLA cross-correlation
 * splice alignment, 4-point Hermite cubic interpolation, automatic anti-aliasing pre-filtering
 * for upward shifts, smooth expression-pedal Whammy gliding, and optional MicroPitch stereo spread.
 *
 * Works cleanly on polyphonic chords, live trumpet with stage bleed, and reverb/delay chains.
 */
class PolyPitchShifterProcessor : public juce::AudioProcessor
{
public:
    static constexpr const char* kBuiltinIdentifier = "brassboard://builtin/poly-pitch-shifter";
    static constexpr const char* kBuiltinFormatName = "Built-in";
    static constexpr const char* kBuiltinName       = "Poly Pitch Shifter";

    static juce::PluginDescription createPluginDescription();

    PolyPitchShifterProcessor();
    ~PolyPitchShifterProcessor() override = default;

    // juce::AudioProcessor
    const juce::String getName() const override { return kBuiltinName; }
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    void reset() override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    double getTailLengthSeconds() const override { return 0.04; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState& getAPVTS() noexcept { return apvts; }
    double getEstimatedLatencyMs() const noexcept;

    float getCurrentSemitones() const noexcept;
    int getCurrentModeIndex() const noexcept;
    void setSemitones(float semi);
    void setModeIndex(int modeIdx);
    static juce::String formatPitchSummary(float semitones, bool shortForm = false);

private:
    static constexpr int kRingSize = 32768;
    static constexpr int kRingMask = kRingSize - 1;

    struct BiquadLPF
    {
        float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f;
        float a1 = 0.0f, a2 = 0.0f;
        float z1 = 0.0f, z2 = 0.0f;

        void reset() noexcept { z1 = 0.0f; z2 = 0.0f; }

        void setButterworthLPF(double sampleRate, double cutoffHz) noexcept;

        inline float process(float x) noexcept
        {
            const float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };

    struct VoiceState
    {
        float phase = 0.0f;
        float delay[2] { 1024.0f, 1024.0f };
    };

    juce::AudioProcessorValueTreeState apvts;
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    std::atomic<float>* semitonesParam = nullptr;
    std::atomic<float>* fineParam      = nullptr;
    std::atomic<float>* snapParam      = nullptr;
    std::atomic<float>* modeParam      = nullptr;
    std::atomic<float>* spreadParam    = nullptr;
    std::atomic<float>* toneParam      = nullptr;
    std::atomic<float>* mixParam       = nullptr;

    double currentSampleRate = 48000.0;
    int activeModeIndex = 1; // 0 = Fast (~12ms), 1 = Balanced (~19ms), 2 = Smooth (~30ms)
    float windowSamples = 1248.0f;
    int searchHalfSamples = 312;
    int corrLengthSamples = 288;

    std::array<float, kRingSize> ringL {};
    std::array<float, kRingSize> ringR {};
    std::array<float, kRingSize> ringMono {};
    std::array<float, kRingSize> dryDelayL {};
    std::array<float, kRingSize> dryDelayR {};
    int writePos = 0;

    VoiceState voiceL;
    VoiceState voiceR;

    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> semiSmoothL;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> semiSmoothR;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> mixSmooth;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> unisonBypassSmooth;

    BiquadLPF aaFilterL, aaFilterR;
    BiquadLPF toneFilterL, toneFilterR;
    float lastAaCutoff = -1.0f;
    float lastToneCutoff = -1.0f;

    void configureLatencyMode(int modeIdx) noexcept;
    void resetTapWithWsola(VoiceState& voice,
                           int resetTap,
                           int activeTap,
                           float ratio,
                           const float* searchBuf) noexcept;

    static inline float readCubic(const float* buf, float readPos) noexcept;
};

} // namespace brassboard
