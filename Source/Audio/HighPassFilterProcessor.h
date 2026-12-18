#pragma once

#include "Audio/ButterworthHighPass.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <functional>

namespace brassboard {

/**
 * Reusable interactive Butterworth High-Pass Filter magnitude curve visualiser
 * (20 Hz .. 20 kHz log frequency scale, -36 dB .. +6 dB magnitude grid).
 * Clicking or dragging horizontally sets the cutoff frequency cleanly.
 */
class HighPassResponseGraph : public juce::Component
{
public:
    HighPassResponseGraph(float minHz = 20.0f, float maxHz = 2000.0f);

    void setFilterState(bool active, float cutoffHz, int slopeDb);

    std::function<void(float newCutoffHz)> onCutoffDragged;

    void paint(juce::Graphics& g) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;

private:
    float minCutoffHz = 20.0f;
    float maxCutoffHz = 2000.0f;
    bool filterActive = true;
    float currentCutoffHz = 100.0f;
    int currentSlopeDb = 24;

    float freqToX(float hz, juce::Rectangle<float> plot) const noexcept;
    float xToFreq(float x, juce::Rectangle<float> plot) const noexcept;
    void handlePointerX(float x);
};

/**
 * Zero-latency Butterworth High-Pass Filter built directly into BrassBoard
 * so users can place one or more independent High-Pass Filter nodes anywhere
 * in the modular Patch Graph (in addition to each channel's built-in default
 * input high-pass filter).
 */
class HighPassFilterProcessor : public juce::AudioProcessor
{
public:
    static constexpr const char* kBuiltinIdentifier = "brassboard://builtin/high-pass-filter";
    static constexpr const char* kBuiltinFormatName = "Built-in";
    static constexpr const char* kBuiltinName       = "High-Pass Filter";

    static juce::PluginDescription createPluginDescription();

    HighPassFilterProcessor();
    ~HighPassFilterProcessor() override = default;

    // juce::AudioProcessor
    const juce::String getName() const override { return kBuiltinName; }
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    void reset() override;

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    double getTailLengthSeconds() const override { return 0.0; }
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

    bool isFilterActive() const noexcept;
    float getCutoffHz() const noexcept;
    int getSlopeDb() const noexcept;

    void setFilterActive(bool active);
    void setCutoffHz(float hz);
    void setSlopeDb(int slopeDb);

    static juce::String formatSummary(bool active, float cutoffHz, int slopeDb);

private:
    juce::AudioProcessorValueTreeState apvts;
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    std::atomic<float>* activeParam = nullptr;
    std::atomic<float>* cutoffParam = nullptr;
    std::atomic<float>* slopeParam  = nullptr;

    double currentSampleRate = 48000.0;
    int maxBlockSamples = 512;

    ButterworthHighPass filter;
    juce::AudioBuffer<float> dryScratch;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> activeMixSmooth;
};

} // namespace brassboard
