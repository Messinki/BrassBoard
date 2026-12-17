#pragma once

#include "Audio/AudioEngine.h"
#include "UI/Theme.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <functional>

namespace brassboard {

/**
 * Hardware-mirroring Behringer FCB1010 Pedalboard Avatar Component.
 * Physical layout:
 *   Top Row    : Pedals 6, 7, 8, 9, 10 (default Toggle)
 *   Bottom Row : Pedals 1, 2, 3, 4, 5  (default Momentary)
 *   Right Side : Expression Pedal A & Expression Pedal B vertical treadle avatars
 *
 * Designed for crystal-clear stage visibility from far away AND interactive mouse testing/selection.
 */
class FcbBoardComponent : public juce::Component
{
public:
    enum class InteractionMode
    {
        Perform, // Mouse press/release triggers live momentary/toggle/tap/expression
        Select   // Mouse click selects pedal (0..9) or expression (10..11) for editing
    };

    explicit FcbBoardComponent(AudioEngine& engine, InteractionMode mode = InteractionMode::Perform);
    ~FcbBoardComponent() override = default;

    void setInteractionMode(InteractionMode mode);
    void setSelectedItem(int itemIndex); // -1 = none selected, 0..9 = pedals 1..10, 10 = Exp A, 11 = Exp B
    int getSelectedItem() const noexcept { return selectedItem; }

    // Called in Select mode on click, or in Perform mode on right-click
    std::function<void(int itemIndex)> onItemSelectedForEdit;
    // Called when the top title strip is clicked (e.g. jump back to Performance Mode from Edit Rig)
    std::function<void()> onHeaderClicked;

    void paint(juce::Graphics& g) override;
    void resized() override;

    void mouseMove(const juce::MouseEvent& e) override;
    void mouseExit(const juce::MouseEvent& e) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;

private:
    AudioEngine& audioEngine;
    InteractionMode interactionMode;
    int selectedItem = 0;

    juce::Rectangle<float> headerStripBounds;
    bool hoveringHeader = false;
    std::array<juce::Rectangle<float>, 10> pedalBounds;
    std::array<juce::Rectangle<float>, 2> expBounds;

    int activeMousePedal = -1;
    int activeMouseExp = -1;

    int hitTestPedal(juce::Point<float> pt) const;
    int hitTestExpression(juce::Point<float> pt) const;
    void updateExpressionFromY(int expIndex, float y);
    float getOutOfSyncPulseBrightness(bool outOfSync) const;

    void drawPedalAvatar(juce::Graphics& g,
                         const juce::Rectangle<float>& r,
                         const FcbPedalConfig& cfg,
                         const PedalVisualState& state,
                         const RigSet& rig,
                         bool isSelected) const;

    void drawExpressionAvatar(juce::Graphics& g,
                              const juce::Rectangle<float>& r,
                              const ExpressionPedalConfig& cfg,
                              float normValue,
                              bool outOfSync,
                              float hardwareNorm,
                              float syncFlash,
                              const RigSet& rig,
                              bool isSelected) const;

    juce::String buildPedalSubtitle(const FcbPedalConfig& cfg, const PedalVisualState& state, const RigSet& rig) const;
    juce::String buildExpressionTargetSummary(const ExpressionPedalConfig& cfg, const RigSet& rig) const;
};

} // namespace brassboard
