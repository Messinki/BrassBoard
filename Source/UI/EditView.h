#pragma once

#include "Audio/AudioEngine.h"
#include "Midi/MidiRouter.h"
#include "UI/ChannelNodeSidebar.h"
#include "UI/PatchGraphComponent.h"
#include "UI/PedalMapperPanel.h"
#include "UI/PluginBrowserDialog.h"
#include "UI/PluginDockComponent.h"
#include "UI/PluginWindowManager.h"
#include "UI/Theme.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <memory>

namespace brassboard {

/**
 * Rig Edit Mode coordinator:
 *   Left   : ChannelNodeSidebar (Input Channels + Default Input HPF + Selected Node settings)
 *   Center : Modular FX Patch Graph (top) + draggable splitter + Embedded Plugin UI Dock (bottom)
 *   Right  : PedalMapperPanel (FCB1010 selector + MIDI monitor + 1-click MIDI Learn + pedal/expression mapper)
 */
class EditView : public juce::Component
{
public:
    EditView(AudioEngine& engine, MidiRouter& midi, PluginWindowManager& winMgr);
    ~EditView() override;

    void rebuildAll();
    void selectFcbItem(int itemIndex, bool clearNotice = true, bool syncNode = true);
    void clearEmbeddedPluginEditor();
    void tickUi();

    std::function<void()> onRequestPerformanceMode;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    class HorizontalSplitterBar;

    AudioEngine& audioEngine;
    PluginWindowManager& windowManager;

    juce::String selectedChannelId;
    juce::String selectedNodeId = kNodeDryIn;
    bool hasInitializedInitialNode = false;
    float graphSplitRatio = 0.40f;

    // Left Column
    ChannelNodeSidebar leftSidebar;

    // Center Column
    juce::Label patchTitle;
    juce::TextButton addPluginButton { "+ Add FX Plugin" };
    juce::TextButton autoLayoutButton { "Auto-Layout" };
    juce::TextButton scanPluginsButton { "Scan All" };
    juce::Label scanStatusLabel;
    juce::Viewport graphViewport;
    PatchGraphComponent patchGraph;
    std::unique_ptr<HorizontalSplitterBar> centerSplitter;
    PluginDockComponent pluginDock;

    // Right Column
    PedalMapperPanel rightMapper;

    juce::Rectangle<int> centerColBounds;

    void rebuildPluginDock();
    void syncNodeSelectionToPedal(int itemIndex);
    void commitDefaultHpfEdits(bool enabled, float cutoffHz, int slopeDb, bool fromDock);
    void showAddPluginBrowser();
    InputChannelConfig* getSelectedChannelConfig();
};

} // namespace brassboard
