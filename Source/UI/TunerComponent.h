#pragma once

#include "Audio/TunerEngine.h"
#include "UI/Theme.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace brassboard {

/**
 * Large-format, high-contrast stage tuner readable from across a dark stage.
 * Features a 1-click Bb Trumpet / Concert C transposition toggle (defaulting to Bb Trumpet).
 */
class TunerComponent : public juce::Component
{
public:
    explicit TunerComponent(TunerEngine& engine);
    ~TunerComponent() override = default;

    void refreshFromEngine();

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    TunerEngine& tunerEngine;
    TunerReading currentReading;
    TunerReading heldReading;
    float smoothedCents = 0.0f;
    float smoothedActivity = 0.0f;
    float smoothedInTune = 0.0f;

    juce::TextButton transposeButton;

    void updateTransposeButtonStyle();
};

} // namespace brassboard
