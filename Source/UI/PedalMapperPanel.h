#pragma once

#include "Audio/AudioEngine.h"
#include "Midi/MidiRouter.h"
#include "UI/FcbBoardComponent.h"
#include "UI/Theme.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>

namespace brassboard {

/**
 * Right column of Edit Mode: interactive FCB1010 selector, live MIDI monitor & toast,
 * 1-click MIDI Learn, and pedal (1..10) / expression (A/B) mapping controls.
 */
class PedalMapperPanel : public juce::Component
{
public:
    PedalMapperPanel(AudioEngine& engine, MidiRouter& midi);
    ~PedalMapperPanel() override;

    void setSelectedChannelId(const juce::String& channelId) { selectedChannelId = channelId; }
    void selectItem(int itemIndex, bool clearNotice = true, bool emitSyncNode = true);
    int getSelectedItem() const noexcept { return selectedFcbItem; }
    void syncSelectionToNode(const juce::String& channelId, const juce::String& nodeId);
    void rebuildMapper();
    void cancelMidiLearn();
    void tickUi();

    // Notifications back to EditView coordinator
    std::function<void()> onRequestPerformanceMode;
    std::function<void(int itemIndex)> onSyncNodeSelectionToPedal;
    std::function<void()> onPedalMappingChanged;

    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;
    void resized() override;

private:
    AudioEngine& audioEngine;
    MidiRouter& midiRouter;

    juce::String selectedChannelId;
    int selectedFcbItem = 0; // -1 = none, 0..9 = pedals 1..10, 10 = Exp A, 11 = Exp B
    bool suppressCallbacks = false;

    juce::String multiPedalNoticeText;
    double multiPedalNoticeExpiresMs = 0.0;

    FcbBoardComponent miniFcbBoard;
    juce::Label midiMonitorLabel;

    juce::Label mapperHeading;
    juce::Label labelLbl { {}, "Stage Name" };
    juce::TextEditor labelEdit;
    juce::Label colorLbl { {}, "Glow Color" };
    juce::OwnedArray<juce::TextButton> colorSwatches;

    juce::TextButton midiLearnButton { "MIDI LEARN" };
    juce::Label trigTypeLbl { {}, "MIDI Type" };
    juce::ComboBox trigTypeBox;
    juce::ComboBox trigChBox;
    juce::Label trigNumLbl { {}, "Note / CC #" };
    juce::ComboBox trigNumBox;

    // Pedal-only controls (0..9)
    juce::Label switchModeLbl { {}, "Switch Mode" };
    juce::ComboBox switchModeBox;
    juce::Label actionLbl { {}, "Action" };
    juce::ComboBox actionBox;
    juce::Label targetChLbl { {}, "Target Channel" };
    juce::ComboBox targetChBox;
    juce::Label targetSlotLbl { {}, "Target FX Node" };
    juce::ComboBox targetSlotBox;
    juce::ToggleButton resetTailsToggle { "Reset Tails on Close" };
    juce::ToggleButton fadeInToggle { "Fade In" };
    juce::Slider fadeInMsSlider;
    juce::ToggleButton fadeOutToggle { "Fade Out" };
    juce::Slider fadeOutMsSlider;
    juce::Label allOffModeLbl { {}, "All FX Behavior" };
    juce::ComboBox allOffModeBox;

    // Expression-only controls (10..11)
    juce::Label expTargetTypeLbl { {}, "Action" };
    juce::ComboBox expTargetTypeBox;
    juce::Label expParamLbl { {}, "Plugin Parameter" };
    juce::ComboBox expParamBox;
    juce::Label expMinLbl { {}, "Heel (Min)" };
    juce::Slider expMinSlider;
    juce::Label expMaxLbl { {}, "Toe (Max)" };
    juce::Slider expMaxSlider;
    juce::Label expZeroThreshLbl { {}, "Zero Thresh" };
    juce::Slider expZeroThreshSlider;

    juce::Rectangle<int> mapperGroupIdentityBounds;
    juce::Rectangle<int> mapperGroupMidiBounds;
    juce::Rectangle<int> mapperGroupActionBounds;

    void setMapperControlsEnabled(bool enabled);
    void showMultiPedalNotice(const juce::String& text);
    void clearMultiPedalNotice();
    void populateTriggerTypeAndControlCombos(bool isExp, const MidiTrigger& trig);
    void populateTargetSlotCombo(const juce::String& channelId, const juce::String& selectedSlotId);
    void populateExpressionParamCombo(const juce::String& channelId, const juce::String& slotId, int selectedParamIndex);
    void configureExpressionRangeSliders(ExpressionTargetType targetType);
    void commitFcbEdits(bool triggerTypeChanged = false,
                        bool expTargetTypeChanged = false,
                        bool targetChannelChanged = false);
};

} // namespace brassboard
