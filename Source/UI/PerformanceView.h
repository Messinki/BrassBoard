#pragma once

#include "Audio/AudioEngine.h"
#include "UI/FcbBoardComponent.h"
#include "UI/TunerComponent.h"
#include "UI/Theme.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace brassboard {

/**
 * High-contrast, stage-readable Performance Mode:
 *   Top Left  : Giant Bb Trumpet / Concert C Tuner
 *   Top Right : Master Tap Tempo BPM + single pulsing Tap button + Live Dry Input / Wet Out meters
 *   Bottom    : Hero Physical FCB1010 Hardware Pedalboard Avatar (10 switches + 2 expression pedals)
 */
class PerformanceView : public juce::Component
{
public:
    explicit PerformanceView(AudioEngine& engine);
    ~PerformanceView() override = default;

    void tickUi();

    // Forwarded when user double-clicks / right-clicks a pedal avatar to jump straight to editing it
    std::function<void(int fcbItemIndex)> onRequestEditPedal;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& e) override;

private:
    AudioEngine& audioEngine;
    TunerComponent tuner;
    FcbBoardComponent fcbBoard;

    juce::TextButton bpmDownButton { "-" };
    juce::TextButton bpmUpButton { "+" };
    juce::TextButton allOffButton { "ALL CUT" };

    juce::Rectangle<int> tempoCardBounds;
    juce::Rectangle<float> tapPulseButtonBounds;

    void paintTempoAndMetersCard(juce::Graphics& g, juce::Rectangle<float> bounds) const;
};

} // namespace brassboard
