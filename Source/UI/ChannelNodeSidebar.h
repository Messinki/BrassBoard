#pragma once

#include "Audio/AudioEngine.h"
#include "UI/Theme.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>

namespace brassboard {

/**
 * Left column of Edit Mode: unified scrollable sidebar containing both
 * Section 1 (Input Channels + inline Default Input HPF) and
 * Section 2 (Selected Node host / routing / delay-sync settings).
 */
class ChannelNodeSidebar : public juce::Component
{
public:
    explicit ChannelNodeSidebar(AudioEngine& engine);
    ~ChannelNodeSidebar() override;

    void setSelection(const juce::String& channelId, const juce::String& nodeId);
    void rebuildChannelControls();
    void rebuildNodeInspector();
    void syncWetMasterSlider(float linearGain);
    void syncDefaultHpfControls(bool enabled, float cutoffHz, int slopeDb);
    void tickUi();

    // Notifications back to EditView coordinator
    std::function<void(const juce::String& newChannelId)> onChannelAdded;
    std::function<void(const juce::String& channelId)> onChannelSelected;
    std::function<void(const juce::String& channelId)> onRequestRemoveChannel;
    std::function<void()> onChannelConfigChanged;
    std::function<void()> onChannelRenamed;
    std::function<void(bool enabled, float cutoffHz, int slopeDb)> onDefaultHpfChanged;
    std::function<void()> onSlotConfigChanged;
    std::function<void()> onSlotRenamed;
    std::function<void(const juce::String& slotId)> onRequestRemoveSlot;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class SidebarContent;

    AudioEngine& audioEngine;

    juce::String selectedChannelId;
    juce::String selectedNodeId = kNodeDryIn;
    bool suppressCallbacks = false;

    juce::Viewport viewport;
    std::unique_ptr<SidebarContent> content;

    // Section 1: Input Channels + Default Input HPF
    juce::Label channelsTitle;
    juce::TextButton addChannelButton { "+ Add" };
    juce::TextButton removeChannelButton { "Del" };
    juce::ComboBox channelPicker;

    juce::Label chNameLbl { {}, "Name" };
    juce::TextEditor chNameEdit;
    juce::Label chInLeftLbl { {}, "In L" };
    juce::ComboBox chInLeftBox;
    juce::Label chInRightLbl { {}, "In R" };
    juce::ComboBox chInRightBox;
    juce::Label chOutLbl { {}, "Out" };
    juce::ComboBox chOutPairBox;
    juce::ToggleButton chDryFlipToggle { "Wet-Only (Direct Dry)" };
    juce::ToggleButton chFeedTunerToggle { "Feed Stage Tuner" };
    juce::Label chWetGainLbl { {}, "Wet" };
    juce::Slider chWetGainSlider;

    juce::ToggleButton chHpfToggle { "Default Input HPF (Pre-FX)" };
    juce::Slider chHpfFreqSlider;
    juce::ComboBox chHpfSlopeBox;

    // Section 2: Selected Node Host Settings
    juce::Label nodeInspectorTitle;
    juce::Label nodeFormatBadge;
    juce::Label nodeInfoSummary;

    juce::TextEditor nodeNameEdit;
    juce::TextButton nodeTestActiveBtn { "OFF" };
    juce::TextButton nodeAutoWetBtn { "100% Wet" };
    juce::TextButton nodeRemoveBtn { "Remove" };
    juce::Label nodeWetGainLbl { {}, "Level" };
    juce::Slider nodeWetGainSlider;
    juce::Label nodeDelaySyncLbl { {}, "Delay Tempo Sync" };
    juce::ComboBox nodeDelayModeBox;
    juce::ComboBox nodeDelayFracBox;
    juce::TextEditor nodeDelayFixedMsEdit;
    juce::ComboBox nodeDelayParamBox;
    juce::Label nodeDelayInfoLbl;

    InputChannelConfig* getSelectedChannelConfig();
    void commitChannelEdits();
    void commitDefaultHpfFromControls();
    void commitSelectedSlotEdits();
    void layoutContent();
};

} // namespace brassboard
