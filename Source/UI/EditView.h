#pragma once

#include "Audio/AudioEngine.h"
#include "Midi/MidiRouter.h"
#include "UI/FcbBoardComponent.h"
#include "UI/PatchGraphComponent.h"
#include "UI/PluginBrowserDialog.h"
#include "UI/PluginWindowManager.h"
#include "UI/Theme.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <memory>

namespace brassboard {

/**
 * Rig Edit Mode:
 *   Left   : Multi-input Channels list + Channel I/O + quick HPF summary
 *   Center : Visual Node-Based Patch Editor (DRY IN -> HPF -> EQ -> Delays -> Reverbs / Octave -> WET OUT)
 *            + Selected Node Inspector below the canvas (HPF settings or AU/VST3 slot controls)
 *   Right  : Interactive FCB1010 selector + 1-click MIDI Learn + Pedal (1..10) & Expression (A/B) mapper
 */
class EditView : public juce::Component
{
public:
    EditView(AudioEngine& engine, MidiRouter& midi, PluginWindowManager& winMgr);
    ~EditView() override;

    void rebuildAll();
    void selectFcbItem(int itemIndex, bool clearNotice = true, bool syncNode = true);
    void tickUi();

    std::function<void()> onRequestPerformanceMode;

    void paint(juce::Graphics& g) override;
    void paintOverChildren(juce::Graphics& g) override;
    void resized() override;

private:
    AudioEngine& audioEngine;
    MidiRouter& midiRouter;
    PluginWindowManager& windowManager;

    juce::String selectedChannelId;
    juce::String selectedNodeId = kNodeInputHpf;
    int selectedFcbItem = 0; // -1 = none selected, 0..9 = pedals 1..10, 10 = Exp A, 11 = Exp B

    // Auto-dismissing warning toast when clicking a node associated with multiple pedals
    juce::String multiPedalNoticeText;
    double multiPedalNoticeExpiresMs = 0.0;

    // --- Left: Multi-Input Channel Sidebar ---
    juce::Label channelsTitle;
    juce::TextButton addChannelButton { "+ Add Input" };
    juce::TextButton removeChannelButton { "Remove" };
    juce::ComboBox channelPicker;

    juce::Label chNameLbl { {}, "Channel Name" };
    juce::TextEditor chNameEdit;
    juce::Label chInLbl { {}, "Hardware Input" };
    juce::ComboBox chInLeftBox;
    juce::ComboBox chInRightBox;
    juce::Label chOutLbl { {}, "Hardware Output Pair" };
    juce::ComboBox chOutPairBox;
    juce::ToggleButton chDryFlipToggle { "Wet-Only Mode (Clarett Direct Dry)" };
    juce::ToggleButton chFeedTunerToggle { "Feed Stage Tuner" };
    juce::Label chWetGainLbl { {}, "Channel Wet Master" };
    juce::Slider chWetGainSlider;

    // Quick Always-On Input HPF controls in Channel Sidebar (mirrored with HPF Node Inspector!)
    juce::ToggleButton chHpfToggle { "Input High-Pass Filter (Always On)" };
    juce::Slider chHpfFreqSlider;
    juce::ComboBox chHpfSlopeBox;

    // --- Center Top: Visual Node Patchbay ---
    juce::Label patchTitle;
    juce::TextButton addPluginButton { "+ Add FX Plugin" };
    juce::TextButton autoLayoutButton { "Auto-Layout" };
    juce::TextButton scanPluginsButton { "Scan All" };
    juce::Label scanStatusLabel;
    juce::Viewport graphViewport;
    PatchGraphComponent patchGraph;

    // --- Center Bottom: Selected Node Inspector ---
    juce::Label nodeInspectorTitle;
    juce::Label nodeInfoSummary;

    // Built-in HPF Node controls
    juce::ToggleButton nodeHpfToggle { "High-Pass Filter Enabled (Always On, Not On Pedal)" };
    juce::Label nodeHpfFreqLbl { {}, "Cutoff (Hz)" };
    juce::Slider nodeHpfFreqSlider;
    juce::Label nodeHpfSlopeLbl { {}, "Slope" };
    juce::ComboBox nodeHpfSlopeBox;
    juce::TextButton hpfPreset80  { "80 Hz" };
    juce::TextButton hpfPreset100 { "100 Hz" };
    juce::TextButton hpfPreset130 { "130 Hz" };
    juce::TextButton hpfPreset180 { "180 Hz" };

    // AU/VST3 Slot Node controls
    juce::TextEditor nodeNameEdit;
    juce::TextButton nodeOpenUiBtn { "Open Plugin UI" };
    juce::TextButton nodeTestActiveBtn { "TEST ON" };
    juce::TextButton nodeAutoWetBtn { "Set 100% Wet" };
    juce::TextButton nodeRemoveBtn { "Remove" };
    juce::ComboBox nodeRoleBox;       // Pedal-Controlled Wet FX vs Always-On Utility (EQ / Comp)
    juce::ComboBox nodeCutoffBox;     // Default: FX Send (Input / Tails) vs FX Gate (Wet Output)
    juce::ToggleButton nodeResetTailsToggle { "Reset Tails" };
    juce::ComboBox nodeWetModeBox;    // 100% Wet vs Subtract Slot Dry (-Ø)
    juce::Label nodeWetGainLbl { {}, "Output Level" };
    juce::Slider nodeWetGainSlider;
    juce::ComboBox nodeDelayModeBox;
    juce::ComboBox nodeDelayFracBox;
    juce::TextEditor nodeDelayFixedMsEdit;
    juce::ComboBox nodeDelayParamBox;
    juce::Label nodeDelayInfoLbl;

    // Inline pitch shift controls (shown when selected node is Built-in Poly Pitch Shifter)
    juce::Label nodePitchLbl { {}, "Pitch" };
    juce::ComboBox nodePitchPresetBox;
    juce::Slider nodePitchSemiSlider;
    juce::ComboBox nodePitchModeBox;

    // --- Right: FCB1010 & Expression MIDI Mapper ---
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
    juce::Label trigChLbl { {}, "MIDI Ch" };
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
    juce::Label releaseModeLbl { {}, "On Release / Off" };
    juce::ComboBox releaseModeBox;
    juce::ToggleButton resetTailsToggle { "Reset Tails on Close" };
    juce::ToggleButton fadeInToggle { "Fade In" };
    juce::Slider fadeInMsSlider;
    juce::ToggleButton fadeOutToggle { "Fade Out" };
    juce::Slider fadeOutMsSlider;
    juce::Label allOffModeLbl { {}, "All FX Behavior" };
    juce::ComboBox allOffModeBox;

    // Expression-only controls (10..11)
    juce::Label expTargetTypeLbl { {}, "Target Type" };
    juce::ComboBox expTargetTypeBox;
    juce::Label expParamLbl { {}, "Plugin Parameter" };
    juce::ComboBox expParamBox;
    juce::Label expMinLbl { {}, "Heel (Min)" };
    juce::Slider expMinSlider;
    juce::Label expMaxLbl { {}, "Toe (Max)" };
    juce::Slider expMaxSlider;
    juce::Label expZeroThreshLbl { {}, "Zero Thresh" };
    juce::Slider expZeroThreshSlider;

    juce::Rectangle<int> leftColBounds;
    juce::Rectangle<int> centerColBounds;
    juce::Rectangle<int> inspectorCardBounds;
    juce::Rectangle<int> rightColBounds;
    juce::Rectangle<int> mapperGroupIdentityBounds;
    juce::Rectangle<int> mapperGroupMidiBounds;
    juce::Rectangle<int> mapperGroupActionBounds;

    bool suppressCallbacks = false;

    void rebuildChannelControls();
    void rebuildNodeInspector();
    void rebuildFcbMapper();
    void syncPedalSelectionToNode(const juce::String& nodeId);
    void syncNodeSelectionToPedal(int itemIndex);
    void setMapperControlsEnabled(bool enabled);
    void showMultiPedalNotice(const juce::String& text);
    void clearMultiPedalNotice();
    void populateTriggerTypeAndControlCombos(bool isExp, const MidiTrigger& trig);
    void populateTargetSlotCombo(const juce::String& channelId, const juce::String& selectedSlotId);
    void populateExpressionParamCombo(const juce::String& channelId, const juce::String& slotId, int selectedParamIndex);

    void configureGainDbSlider(juce::Slider& slider, double defaultReturnDb = 0.0);
    void configureExpressionRangeSliders(ExpressionTargetType targetType);
    void commitChannelEdits();
    void commitHpfEdits(bool fromNodeInspector);
    void commitSelectedSlotEdits();
    void commitFcbEdits(bool triggerTypeChanged = false, bool expTargetTypeChanged = false);
    void showAddPluginBrowser();
    InputChannelConfig* getSelectedChannelConfig();
};

} // namespace brassboard
