#include "UI/EditView.h"
#include "Audio/PolyPitchShifterProcessor.h"
#include <array>
#include <cmath>

namespace brassboard {

namespace {

static constexpr std::array<float, 13> kInlinePitchPresets = {
    -24.0f, -12.0f, -7.0f, -5.0f, -4.0f, -3.0f, 0.0f, 3.0f, 4.0f, 5.0f, 7.0f, 12.0f, 24.0f
};

int pitchPresetIdForSemitones(float semi)
{
    for (size_t i = 0; i < kInlinePitchPresets.size(); ++i)
    {
        if (std::abs(semi - kInlinePitchPresets[i]) < 0.08f)
            return static_cast<int>(i) + 1;
    }
    return static_cast<int>(kInlinePitchPresets.size()) + 1; // "Custom"
}

} // namespace

EditView::EditView(AudioEngine& engine, MidiRouter& midi, PluginWindowManager& winMgr)
    : audioEngine(engine),
      midiRouter(midi),
      windowManager(winMgr),
      patchGraph(engine, winMgr),
      miniFcbBoard(engine, FcbBoardComponent::InteractionMode::Select)
{
    // --- Left Column: Multi-Input Channels ---
    channelsTitle.setText("INPUT CHANNELS", juce::dontSendNotification);
    channelsTitle.setFont(theme::makeFont(12.0f, true));
    channelsTitle.setColour(juce::Label::textColourId, theme::textSecondary);
    addAndMakeVisible(channelsTitle);

    addChannelButton.setColour(juce::TextButton::buttonColourId, theme::accentCyan.withAlpha(0.20f));
    addChannelButton.setColour(juce::TextButton::textColourOffId, theme::accentCyan);
    addChannelButton.onClick = [this]()
    {
        const auto newId = audioEngine.addInputChannel("Input " + juce::String(audioEngine.getActiveRigSetConfig().channels.size() + 1));
        selectedChannelId = newId;
        selectedNodeId = kNodeInputHpf;
        rebuildAll();
    };
    addAndMakeVisible(addChannelButton);

    removeChannelButton.onClick = [this]()
    {
        if (audioEngine.removeInputChannel(selectedChannelId))
        {
            selectedChannelId.clear();
            selectedNodeId = kNodeInputHpf;
            rebuildAll();
        }
    };
    addAndMakeVisible(removeChannelButton);

    channelPicker.onChange = [this]()
    {
        if (suppressCallbacks) return;
        const int idx = channelPicker.getSelectedItemIndex();
        const auto& chs = audioEngine.getActiveRigSetConfig().channels;
        if (idx >= 0 && idx < static_cast<int>(chs.size()))
        {
            selectedChannelId = chs[static_cast<size_t>(idx)].id;
            selectedNodeId = kNodeInputHpf;
            rebuildAll();
        }
    };
    addAndMakeVisible(channelPicker);

    for (auto* lbl : { &chNameLbl, &chInLbl, &chOutLbl, &chWetGainLbl,
                       &nodeHpfFreqLbl, &nodeHpfSlopeLbl, &nodeWetGainLbl,
                       &labelLbl, &colorLbl, &trigTypeLbl, &trigChLbl, &trigNumLbl,
                       &switchModeLbl, &actionLbl, &targetChLbl, &targetSlotLbl,
                       &releaseModeLbl, &allOffModeLbl,
                       &expTargetTypeLbl, &expParamLbl, &expMinLbl, &expMaxLbl, &expZeroThreshLbl })
    {
        lbl->setFont(theme::makeFont(11.5f, true));
        lbl->setColour(juce::Label::textColourId, theme::textSecondary);
        addAndMakeVisible(*lbl);
    }

    chNameEdit.onTextChange = [this]() { if (!suppressCallbacks) commitChannelEdits(); };
    addAndMakeVisible(chNameEdit);

    chInLeftBox.onChange = [this]() { if (!suppressCallbacks) commitChannelEdits(); };
    chInRightBox.onChange = [this]() { if (!suppressCallbacks) commitChannelEdits(); };
    chOutPairBox.onChange = [this]() { if (!suppressCallbacks) commitChannelEdits(); };
    addAndMakeVisible(chInLeftBox);
    addAndMakeVisible(chInRightBox);
    addAndMakeVisible(chOutPairBox);

    chDryFlipToggle.onClick = [this]() { if (!suppressCallbacks) commitChannelEdits(); };
    chFeedTunerToggle.onClick = [this]() { if (!suppressCallbacks) commitChannelEdits(); };
    addAndMakeVisible(chDryFlipToggle);
    addAndMakeVisible(chFeedTunerToggle);

    chWetGainSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    chWetGainSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 58, 20);
    configureGainDbSlider(chWetGainSlider, 0.0);
    chWetGainSlider.onValueChange = [this]() { if (!suppressCallbacks) commitChannelEdits(); };
    addAndMakeVisible(chWetGainSlider);

    // Quick Always-On Input HPF in left sidebar
    chHpfToggle.setColour(juce::ToggleButton::tickColourId, theme::accentAmber);
    chHpfToggle.onClick = [this]() { if (!suppressCallbacks) commitHpfEdits(false); };
    addAndMakeVisible(chHpfToggle);

    chHpfFreqSlider.setRange(20.0, 400.0, 1.0);
    chHpfFreqSlider.setSkewFactorFromMidPoint(100.0);
    chHpfFreqSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    chHpfFreqSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 52, 20);
    chHpfFreqSlider.setTextValueSuffix(" Hz");
    chHpfFreqSlider.onValueChange = [this]() { if (!suppressCallbacks) commitHpfEdits(false); };
    addAndMakeVisible(chHpfFreqSlider);

    chHpfSlopeBox.addItem("24 dB/oct (Steep)", 1);
    chHpfSlopeBox.addItem("12 dB/oct (Gentle)", 2);
    chHpfSlopeBox.onChange = [this]() { if (!suppressCallbacks) commitHpfEdits(false); };
    addAndMakeVisible(chHpfSlopeBox);

    // --- Center Top: Visual Node Patchbay ---
    patchTitle.setText("MODULAR FX PATCH GRAPH", juce::dontSendNotification);
    patchTitle.setFont(theme::makeFont(12.0f, true));
    patchTitle.setColour(juce::Label::textColourId, theme::textSecondary);
    addAndMakeVisible(patchTitle);

    addPluginButton.setColour(juce::TextButton::buttonColourId, theme::accentGreen.withAlpha(0.24f));
    addPluginButton.setColour(juce::TextButton::textColourOffId, juce::Colour(0xFF86EFAC));
    addPluginButton.onClick = [this]() { showAddPluginBrowser(); };
    addAndMakeVisible(addPluginButton);

    autoLayoutButton.onClick = [this]()
    {
        audioEngine.autoLayoutChannelGraph(selectedChannelId);
        patchGraph.updateCanvasSizeToFitNodes();
        patchGraph.repaint();
    };
    addAndMakeVisible(autoLayoutButton);

    scanPluginsButton.onClick = [this]()
    {
        if (audioEngine.isScanningPlugins())
            return;
        scanPluginsButton.setEnabled(false);
        scanStatusLabel.setText("Scanning AU & VST3...", juce::dontSendNotification);
        juce::Component::SafePointer<EditView> safeThis(this);
        audioEngine.startBackgroundFullScan(
            [safeThis](const juce::String& current)
            {
                if (safeThis != nullptr)
                    safeThis->scanStatusLabel.setText("Scanning: " + current, juce::dontSendNotification);
            },
            [safeThis](int added)
            {
                if (safeThis != nullptr)
                {
                    safeThis->scanPluginsButton.setEnabled(true);
                    safeThis->scanStatusLabel.setText(
                        juce::String(safeThis->audioEngine.getSortedPlugins(false).size()) + " FX (+" + juce::String(added) + ")",
                        juce::dontSendNotification);
                }
            });
    };
    addAndMakeVisible(scanPluginsButton);

    scanStatusLabel.setFont(theme::makeFont(11.0f, false, true));
    scanStatusLabel.setColour(juce::Label::textColourId, theme::textMuted);
    addAndMakeVisible(scanStatusLabel);

    patchGraph.onNodeSelected = [this](const juce::String& nodeId)
    {
        selectedNodeId = nodeId;
        rebuildNodeInspector();
        syncPedalSelectionToNode(nodeId);
        resized();
    };
    patchGraph.onGraphMutated = [this]()
    {
        rebuildChannelControls();
        rebuildNodeInspector();
        rebuildFcbMapper();
        resized();
    };

    graphViewport.setViewedComponent(&patchGraph, false);
    graphViewport.setScrollBarsShown(true, true);
    addAndMakeVisible(graphViewport);

    // --- Center Bottom: Selected Node Inspector ---
    nodeInspectorTitle.setFont(theme::makeFont(13.0f, true));
    nodeInspectorTitle.setColour(juce::Label::textColourId, theme::textPrimary);
    addAndMakeVisible(nodeInspectorTitle);

    nodeInfoSummary.setFont(theme::makeFont(12.0f, false));
    nodeInfoSummary.setColour(juce::Label::textColourId, theme::textSecondary);
    addAndMakeVisible(nodeInfoSummary);

    // HPF Inspector Controls
    nodeHpfToggle.setColour(juce::ToggleButton::tickColourId, theme::accentAmber);
    nodeHpfToggle.onClick = [this]() { if (!suppressCallbacks) commitHpfEdits(true); };
    addAndMakeVisible(nodeHpfToggle);

    nodeHpfFreqSlider.setRange(20.0, 400.0, 1.0);
    nodeHpfFreqSlider.setSkewFactorFromMidPoint(100.0);
    nodeHpfFreqSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    nodeHpfFreqSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 58, 22);
    nodeHpfFreqSlider.setTextValueSuffix(" Hz");
    nodeHpfFreqSlider.onValueChange = [this]() { if (!suppressCallbacks) commitHpfEdits(true); };
    addAndMakeVisible(nodeHpfFreqSlider);

    nodeHpfSlopeBox.addItem("24 dB/oct (Butterworth)", 1);
    nodeHpfSlopeBox.addItem("12 dB/oct (Butterworth)", 2);
    nodeHpfSlopeBox.onChange = [this]() { if (!suppressCallbacks) commitHpfEdits(true); };
    addAndMakeVisible(nodeHpfSlopeBox);

    auto wirePreset = [this](juce::TextButton& btn, float hz)
    {
        btn.onClick = [this, hz]()
        {
            nodeHpfFreqSlider.setValue(hz, juce::sendNotificationSync);
        };
        addAndMakeVisible(btn);
    };
    wirePreset(hpfPreset80, 80.0f);
    wirePreset(hpfPreset100, 100.0f);
    wirePreset(hpfPreset130, 130.0f);
    wirePreset(hpfPreset180, 180.0f);

    // AU/VST3 Slot Node Inspector Controls
    nodeNameEdit.setFont(theme::makeFont(13.5f, true));
    nodeNameEdit.onTextChange = [this]() { if (!suppressCallbacks) commitSelectedSlotEdits(); };
    addAndMakeVisible(nodeNameEdit);

    nodeOpenUiBtn.setColour(juce::TextButton::buttonColourId, theme::accentCyan.withAlpha(0.22f));
    nodeOpenUiBtn.setColour(juce::TextButton::textColourOffId, theme::accentCyan);
    nodeOpenUiBtn.onClick = [this]()
    {
        if (auto live = audioEngine.findLiveSlot(selectedChannelId, selectedNodeId))
            windowManager.openOrFocusEditor(live);
    };
    addAndMakeVisible(nodeOpenUiBtn);

    nodeTestActiveBtn.setClickingTogglesState(true);
    nodeTestActiveBtn.onClick = [this]()
    {
        if (auto live = audioEngine.findLiveSlot(selectedChannelId, selectedNodeId))
            live->setEnabled(nodeTestActiveBtn.getToggleState());
    };
    addAndMakeVisible(nodeTestActiveBtn);

    nodeAutoWetBtn.onClick = [this]()
    {
        if (auto live = audioEngine.findLiveSlot(selectedChannelId, selectedNodeId))
            live->autoConfigureWetOnly();
    };
    addAndMakeVisible(nodeAutoWetBtn);

    nodeRemoveBtn.setColour(juce::TextButton::buttonColourId, theme::accentRed.withAlpha(0.22f));
    nodeRemoveBtn.setColour(juce::TextButton::textColourOffId, juce::Colour(0xFFFCA5A5));
    nodeRemoveBtn.onClick = [this]()
    {
        windowManager.closeEditorForSlot(selectedNodeId);
        audioEngine.removePluginSlot(selectedChannelId, selectedNodeId);
        selectedNodeId = kNodeInputHpf;
        rebuildAll();
        syncPedalSelectionToNode(selectedNodeId);
    };
    addAndMakeVisible(nodeRemoveBtn);

    nodeRoleBox.addItem("Pedal-Controlled Wet FX", 1);
    nodeRoleBox.addItem("Always-On Utility (EQ / Comp)", 2);
    nodeRoleBox.onChange = [this]()
    {
        if (suppressCallbacks) return;
        commitSelectedSlotEdits();
        rebuildNodeInspector();
        resized();
    };
    addAndMakeVisible(nodeRoleBox);

    nodeCutoffBox.addItem("Default: FX Send (Input / Tails)", 1);
    nodeCutoffBox.addItem("Default: FX Gate (Wet Output)", 2);
    nodeCutoffBox.onChange = [this]()
    {
        if (suppressCallbacks) return;
        commitSelectedSlotEdits();
        rebuildNodeInspector();
        resized();
    };
    addAndMakeVisible(nodeCutoffBox);

    nodeResetTailsToggle.setColour(juce::ToggleButton::tickColourId, theme::accentRed);
    nodeResetTailsToggle.setTooltip("Flush plugin reverb/delay buffers when gated closed so re-triggering starts completely fresh.");
    nodeResetTailsToggle.onClick = [this]() { if (!suppressCallbacks) commitSelectedSlotEdits(); };
    addAndMakeVisible(nodeResetTailsToggle);

    nodeWetModeBox.addItem("Plugin is 100% Wet", 1);
    nodeWetModeBox.addItem("Subtract Slot Dry (Polarity Flip)", 2);
    nodeWetModeBox.onChange = [this]() { if (!suppressCallbacks) commitSelectedSlotEdits(); };
    addAndMakeVisible(nodeWetModeBox);

    nodeWetGainSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    nodeWetGainSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 58, 20);
    configureGainDbSlider(nodeWetGainSlider, 0.0);
    nodeWetGainSlider.onValueChange = [this]() { if (!suppressCallbacks) commitSelectedSlotEdits(); };
    addAndMakeVisible(nodeWetGainSlider);

    nodeDelayModeBox.addItem("Delay Sync: Off", 1);
    nodeDelayModeBox.addItem("Host BPM Sync", 2);
    nodeDelayModeBox.addItem("Beat Fraction -> Param", 3);
    nodeDelayModeBox.addItem("Fixed ms -> Param", 4);
    nodeDelayModeBox.onChange = [this]()
    {
        if (suppressCallbacks) return;
        commitSelectedSlotEdits();
        rebuildNodeInspector();
        resized();
    };
    addAndMakeVisible(nodeDelayModeBox);

    for (int f = 0; f <= static_cast<int>(BeatFraction::TripletSixteenth); ++f)
        nodeDelayFracBox.addItem(beatFractionToString(static_cast<BeatFraction>(f)), f + 1);
    nodeDelayFracBox.onChange = [this]() { if (!suppressCallbacks) commitSelectedSlotEdits(); };
    addAndMakeVisible(nodeDelayFracBox);

    nodeDelayFixedMsEdit.setInputRestrictions(6, "0123456789.");
    nodeDelayFixedMsEdit.onTextChange = [this]() { if (!suppressCallbacks) commitSelectedSlotEdits(); };
    addAndMakeVisible(nodeDelayFixedMsEdit);

    nodeDelayParamBox.onChange = [this]() { if (!suppressCallbacks) commitSelectedSlotEdits(); };
    addAndMakeVisible(nodeDelayParamBox);

    nodeDelayInfoLbl.setFont(theme::makeFont(11.0f, true, true));
    nodeDelayInfoLbl.setColour(juce::Label::textColourId, theme::accentAmber);
    addAndMakeVisible(nodeDelayInfoLbl);

    // Inline Pitch Shift Controls (shown when Built-in Poly Pitch Shifter is selected)
    nodePitchLbl.setFont(theme::makeFont(11.5f, true));
    nodePitchLbl.setColour(juce::Label::textColourId, theme::textSecondary);
    addAndMakeVisible(nodePitchLbl);

    for (size_t i = 0; i < kInlinePitchPresets.size(); ++i)
        nodePitchPresetBox.addItem(PolyPitchShifterProcessor::formatPitchSummary(kInlinePitchPresets[i], false),
                                   static_cast<int>(i) + 1);
    nodePitchPresetBox.addItem("Custom Interval", static_cast<int>(kInlinePitchPresets.size()) + 1);
    nodePitchPresetBox.onChange = [this]()
    {
        if (suppressCallbacks) return;
        const int idx = nodePitchPresetBox.getSelectedId() - 1;
        if (idx >= 0 && idx < static_cast<int>(kInlinePitchPresets.size()))
        {
            const float semi = kInlinePitchPresets[static_cast<size_t>(idx)];
            if (auto live = audioEngine.findLiveSlot(selectedChannelId, selectedNodeId))
                if (auto* pitch = dynamic_cast<PolyPitchShifterProcessor*>(live->getProcessor()))
                    pitch->setSemitones(semi);

            suppressCallbacks = true;
            nodePitchSemiSlider.setValue(semi, juce::dontSendNotification);
            nodePitchSemiSlider.updateText();
            suppressCallbacks = false;
            patchGraph.repaint();
            miniFcbBoard.repaint();
        }
    };
    addAndMakeVisible(nodePitchPresetBox);

    nodePitchSemiSlider.setRange(-24.0, 24.0, 1.0);
    nodePitchSemiSlider.setDoubleClickReturnValue(true, -12.0);
    nodePitchSemiSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    nodePitchSemiSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 58, 22);
    nodePitchSemiSlider.textFromValueFunction = [](double v) -> juce::String
    {
        return PolyPitchShifterProcessor::formatPitchSummary(static_cast<float>(v), true);
    };
    nodePitchSemiSlider.valueFromTextFunction = [](const juce::String& text) -> double
    {
        return juce::jlimit(-24.0, 24.0, text.trim().getDoubleValue());
    };
    nodePitchSemiSlider.setTooltip("Pitch shift in semitones (-24 to +24 st). Open Plugin UI for fine cents, stereo spread, and tone.");
    nodePitchSemiSlider.onValueChange = [this]()
    {
        if (suppressCallbacks) return;
        const float semi = static_cast<float>(nodePitchSemiSlider.getValue());
        if (auto live = audioEngine.findLiveSlot(selectedChannelId, selectedNodeId))
            if (auto* pitch = dynamic_cast<PolyPitchShifterProcessor*>(live->getProcessor()))
                pitch->setSemitones(semi);

        suppressCallbacks = true;
        nodePitchPresetBox.setSelectedId(pitchPresetIdForSemitones(semi), juce::dontSendNotification);
        suppressCallbacks = false;
        patchGraph.repaint();
        miniFcbBoard.repaint();
    };
    addAndMakeVisible(nodePitchSemiSlider);

    nodePitchModeBox.addItem("Fast (~12 ms)", 1);
    nodePitchModeBox.addItem("Balanced (~19 ms)", 2);
    nodePitchModeBox.addItem("Smooth (~30 ms)", 3);
    nodePitchModeBox.setTooltip("Pitch tracking latency vs. polyphonic smoothness.");
    nodePitchModeBox.onChange = [this]()
    {
        if (suppressCallbacks) return;
        const int modeIdx = juce::jlimit(0, 2, nodePitchModeBox.getSelectedId() - 1);
        if (auto live = audioEngine.findLiveSlot(selectedChannelId, selectedNodeId))
            if (auto* pitch = dynamic_cast<PolyPitchShifterProcessor*>(live->getProcessor()))
                pitch->setModeIndex(modeIdx);
    };
    addAndMakeVisible(nodePitchModeBox);

    // --- Right Column: FCB1010 & Expression Mapper ---
    miniFcbBoard.onItemSelectedForEdit = [this](int idx) { selectFcbItem(idx); };
    miniFcbBoard.onHeaderClicked = [this]()
    {
        if (onRequestPerformanceMode)
            onRequestPerformanceMode();
    };
    addAndMakeVisible(miniFcbBoard);

    midiMonitorLabel.setFont(theme::makeFont(11.5f, false, true));
    midiMonitorLabel.setColour(juce::Label::textColourId, theme::accentGreen);
    midiMonitorLabel.setColour(juce::Label::backgroundColourId, theme::bgDeep);
    addAndMakeVisible(midiMonitorLabel);

    mapperHeading.setFont(theme::makeFont(14.0f, true));
    mapperHeading.setColour(juce::Label::textColourId, theme::textPrimary);
    addAndMakeVisible(mapperHeading);

    labelEdit.setTextToShowWhenEmpty("Select a pedal above to map...", theme::textMuted);
    labelEdit.onTextChange = [this]() { if (!suppressCallbacks) commitFcbEdits(); };
    addAndMakeVisible(labelEdit);

    static constexpr juce::uint32 palette[8] = {
        0xFF38BDF8, 0xFFA855F7, 0xFFFB7185, 0xFF22C55E,
        0xFFF59E0B, 0xFF22D3EE, 0xFFF472B6, 0xFFEF4444
    };
    for (int i = 0; i < 8; ++i)
    {
        auto* sw = colorSwatches.add(new juce::TextButton(""));
        const juce::uint32 col = palette[i];
        sw->setColour(juce::TextButton::buttonColourId, juce::Colour(col));
        sw->onClick = [this, col]()
        {
            if (selectedFcbItem < 0)
                return;
            if (selectedFcbItem < 10)
            {
                auto p = audioEngine.getFcbPedalsSnapshot()[static_cast<size_t>(selectedFcbItem)];
                p.accentColorArgb = col;
                audioEngine.setFcbPedalConfig(selectedFcbItem, p);
            }
            else
            {
                auto e = audioEngine.getExpressionPedalsSnapshot()[static_cast<size_t>(selectedFcbItem - 10)];
                e.accentColorArgb = col;
                audioEngine.setExpressionPedalConfig(selectedFcbItem - 10, e);
            }
            miniFcbBoard.repaint();
            patchGraph.repaint();
        };
        addAndMakeVisible(sw);
    }

    midiLearnButton.setColour(juce::TextButton::buttonColourId, theme::accentAmber.withAlpha(0.24f));
    midiLearnButton.setColour(juce::TextButton::textColourOffId, juce::Colour(0xFFFDE047));
    midiLearnButton.onClick = [this]()
    {
        if (selectedFcbItem < 0)
            return;

        if (midiRouter.isLearning())
        {
            midiRouter.cancelMidiLearn();
            midiLearnButton.setButtonText("MIDI LEARN");
            return;
        }

        const bool expectCC = (selectedFcbItem >= 10);
        midiLearnButton.setButtonText(expectCC ? "MOVE EXP PEDAL..." : "PRESS FCB PEDAL...");
        const int targetItem = selectedFcbItem;
        midiRouter.startMidiLearn(expectCC, [this, targetItem](const MidiTrigger& learned)
        {
            if (targetItem < 10)
            {
                auto p = audioEngine.getFcbPedalsSnapshot()[static_cast<size_t>(targetItem)];
                p.trigger = learned;
                audioEngine.setFcbPedalConfig(targetItem, p);
            }
            else
            {
                auto e = audioEngine.getExpressionPedalsSnapshot()[static_cast<size_t>(targetItem - 10)];
                e.trigger = learned;
                audioEngine.setExpressionPedalConfig(targetItem - 10, e);
            }
            midiLearnButton.setButtonText("MIDI LEARN");
            rebuildFcbMapper();
            miniFcbBoard.repaint();
        });
    };
    addAndMakeVisible(midiLearnButton);

    trigTypeBox.onChange = [this]()
    {
        if (suppressCallbacks) return;
        commitFcbEdits(true);
        rebuildFcbMapper();
    };
    addAndMakeVisible(trigTypeBox);

    trigChBox.addItem("Any Ch", 1);
    for (int ch = 1; ch <= 16; ++ch)
        trigChBox.addItem("Ch " + juce::String(ch), ch + 1);
    trigChBox.onChange = [this]() { if (!suppressCallbacks) commitFcbEdits(); };
    addAndMakeVisible(trigChBox);

    trigNumBox.onChange = [this]() { if (!suppressCallbacks) commitFcbEdits(); };
    addAndMakeVisible(trigNumBox);

    switchModeBox.addItem("Momentary (Hold ON)", 1);
    switchModeBox.addItem("Toggle (Latch ON/OFF)", 2);
    switchModeBox.onChange = [this]() { if (!suppressCallbacks) commitFcbEdits(); };
    addAndMakeVisible(switchModeBox);

    actionBox.addItem("Unassigned", 1);
    actionBox.addItem("Control FX Node", 2);
    actionBox.addItem("Tap Tempo (Master BPM)", 3);
    actionBox.addItem("All FX Off / Hard Cut", 4);
    actionBox.onChange = [this]()
    {
        if (suppressCallbacks) return;
        commitFcbEdits();
        rebuildFcbMapper();
        syncNodeSelectionToPedal(selectedFcbItem);
    };
    addAndMakeVisible(actionBox);

    targetChBox.onChange = [this]()
    {
        if (suppressCallbacks) return;
        commitFcbEdits();
        rebuildFcbMapper();
    };
    addAndMakeVisible(targetChBox);

    targetSlotBox.onChange = [this]()
    {
        if (suppressCallbacks) return;
        commitFcbEdits();
        if (selectedFcbItem >= 10)
            rebuildFcbMapper();
        syncNodeSelectionToPedal(selectedFcbItem);
        patchGraph.repaint();
    };
    addAndMakeVisible(targetSlotBox);

    releaseModeBox.addItem("FX Send (Input / Tails)", 1);
    releaseModeBox.addItem("FX Gate (Wet Output)", 2);
    releaseModeBox.onChange = [this]()
    {
        if (suppressCallbacks) return;
        commitFcbEdits();
        rebuildFcbMapper();
    };
    addAndMakeVisible(releaseModeBox);

    resetTailsToggle.setColour(juce::ToggleButton::tickColourId, theme::accentRed);
    resetTailsToggle.setTooltip("Flush plugin reverb/delay buffers when gated closed so pressing or opening again has zero previous tail.");
    resetTailsToggle.onClick = [this]() { if (!suppressCallbacks) commitFcbEdits(); };
    addAndMakeVisible(resetTailsToggle);

    fadeInToggle.setColour(juce::ToggleButton::tickColourId, theme::accentCyan);
    fadeInToggle.setTooltip("Fade the effect in exponentially (Ableton Live-style dB curve) when activated.");
    fadeInToggle.onClick = [this]()
    {
        if (suppressCallbacks) return;
        fadeInMsSlider.setAlpha(fadeInToggle.getToggleState() ? 1.0f : 0.45f);
        commitFcbEdits();
    };
    addAndMakeVisible(fadeInToggle);

    fadeInMsSlider.setRange(10.0, 5000.0, 5.0);
    fadeInMsSlider.setSkewFactorFromMidPoint(400.0);
    fadeInMsSlider.setDoubleClickReturnValue(true, 350.0);
    fadeInMsSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    fadeInMsSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 60, 20);
    fadeInMsSlider.textFromValueFunction = [](double ms) -> juce::String
    {
        if (ms >= 1000.0)
            return juce::String(ms * 0.001, 2) + " s";
        return juce::String(static_cast<int>(std::round(ms))) + " ms";
    };
    fadeInMsSlider.valueFromTextFunction = [](const juce::String& text) -> double
    {
        const auto t = text.trim().toLowerCase();
        const double num = t.retainCharacters("0123456789.").getDoubleValue();
        const bool isSec = t.endsWith("s") && !t.endsWith("ms");
        return juce::jlimit(10.0, 5000.0, isSec ? (num * 1000.0) : num);
    };
    fadeInMsSlider.setTooltip("Exponential fade-in time (10 ms to 5.0 s). Dragging automatically enables Fade In.");
    fadeInMsSlider.onValueChange = [this]()
    {
        if (suppressCallbacks) return;
        if (!fadeInToggle.getToggleState())
        {
            fadeInToggle.setToggleState(true, juce::dontSendNotification);
            fadeInMsSlider.setAlpha(1.0f);
        }
        commitFcbEdits();
    };
    addAndMakeVisible(fadeInMsSlider);

    fadeOutToggle.setColour(juce::ToggleButton::tickColourId, theme::accentAmber);
    fadeOutToggle.setTooltip("Fade the effect out exponentially (Ableton Live-style dB curve) on release/off.");
    fadeOutToggle.onClick = [this]()
    {
        if (suppressCallbacks) return;
        fadeOutMsSlider.setAlpha(fadeOutToggle.getToggleState() ? 1.0f : 0.45f);
        commitFcbEdits();
    };
    addAndMakeVisible(fadeOutToggle);

    fadeOutMsSlider.setRange(10.0, 5000.0, 5.0);
    fadeOutMsSlider.setSkewFactorFromMidPoint(400.0);
    fadeOutMsSlider.setDoubleClickReturnValue(true, 350.0);
    fadeOutMsSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    fadeOutMsSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 60, 20);
    fadeOutMsSlider.textFromValueFunction = fadeInMsSlider.textFromValueFunction;
    fadeOutMsSlider.valueFromTextFunction = fadeInMsSlider.valueFromTextFunction;
    fadeOutMsSlider.setTooltip("Exponential fade-out time (10 ms to 5.0 s). Dragging automatically enables Fade Out.");
    fadeOutMsSlider.onValueChange = [this]()
    {
        if (suppressCallbacks) return;
        if (!fadeOutToggle.getToggleState())
        {
            fadeOutToggle.setToggleState(true, juce::dontSendNotification);
            fadeOutMsSlider.setAlpha(1.0f);
        }
        commitFcbEdits();
    };
    addAndMakeVisible(fadeOutMsSlider);

    allOffModeBox.addItem("Hard Cut & Reset All (Kill Tails)", 1);
    allOffModeBox.addItem("Return All FX to Off Default", 2);
    allOffModeBox.onChange = [this]() { if (!suppressCallbacks) commitFcbEdits(); };
    addAndMakeVisible(allOffModeBox);

    expTargetTypeBox.addItem("Unassigned",                 static_cast<int>(ExpressionTargetType::Unassigned) + 1);
    expTargetTypeBox.addItem("Channel Master Wet",         static_cast<int>(ExpressionTargetType::ChannelWetGain) + 1);
    expTargetTypeBox.addItem("FX Send (Input / Tails)",    static_cast<int>(ExpressionTargetType::SlotSendGain) + 1);
    expTargetTypeBox.addItem("FX Gate (Wet Output)",       static_cast<int>(ExpressionTargetType::SlotWetGain) + 1);
    expTargetTypeBox.addItem("Plugin Parameter (AU/VST3)", static_cast<int>(ExpressionTargetType::PluginParameter) + 1);
    expTargetTypeBox.onChange = [this]()
    {
        if (suppressCallbacks) return;
        commitFcbEdits(false, true);
        rebuildFcbMapper();
        syncNodeSelectionToPedal(selectedFcbItem);
    };
    addAndMakeVisible(expTargetTypeBox);

    expParamBox.onChange = [this]() { if (!suppressCallbacks) commitFcbEdits(); };
    addAndMakeVisible(expParamBox);

    expMinSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    expMinSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 58, 20);
    expMinSlider.onValueChange = [this]() { if (!suppressCallbacks) commitFcbEdits(); };
    addAndMakeVisible(expMinSlider);

    expMaxSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    expMaxSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 58, 20);
    expMaxSlider.onValueChange = [this]() { if (!suppressCallbacks) commitFcbEdits(); };
    addAndMakeVisible(expMaxSlider);
    configureExpressionRangeSliders(ExpressionTargetType::ChannelWetGain);

    expZeroThreshSlider.setRange(0.0, 30.0, 1.0);
    expZeroThreshSlider.setDoubleClickReturnValue(true, 4.0);
    expZeroThreshSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    expZeroThreshSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 58, 20);
    expZeroThreshSlider.textFromValueFunction = [](double v) -> juce::String
    {
        const int cc = static_cast<int>(std::round(v));
        return cc <= 0 ? "Off (0)" : (juce::String(cc) + " / 127");
    };
    expZeroThreshSlider.valueFromTextFunction = [](const juce::String& text) -> double
    {
        const auto t = text.trim().toLowerCase();
        if (t.contains("off"))
            return 0.0;
        return juce::jlimit(0.0, 30.0, std::round(t.upToFirstOccurrenceOf("/", false, false).retainCharacters("0123456789").getDoubleValue()));
    };
    expZeroThreshSlider.setTooltip("Heel deadzone: MIDI CC values at or below this threshold map cleanly to 0 (default 4 / 127).");
    expZeroThreshSlider.onValueChange = [this]() { if (!suppressCallbacks) commitFcbEdits(); };
    addAndMakeVisible(expZeroThreshSlider);

    rebuildAll();
}

EditView::~EditView()
{
    midiRouter.cancelMidiLearn();
}

void EditView::configureGainDbSlider(juce::Slider& slider, double defaultReturnDb)
{
    slider.setRange(static_cast<double>(kGainSilenceDb), static_cast<double>(kGainMaxDb), 0.1);
    slider.setSkewFactorFromMidPoint(-18.0);
    slider.setDoubleClickReturnValue(true, defaultReturnDb);
    slider.setTextValueSuffix("");
    slider.textFromValueFunction = [](double v) -> juce::String
    {
        if (v <= static_cast<double>(kGainSilenceDb) + 0.05)
            return juce::String::fromUTF8("-\xE2\x88\x9E dB");
        if (std::abs(v) < 0.05)
            return "0.0 dB";
        return (v > 0.0 ? "+" : "") + juce::String(v, 1) + " dB";
    };
    slider.valueFromTextFunction = [](const juce::String& text) -> double
    {
        const auto t = text.trim().toLowerCase();
        if (t.contains("inf") || t.contains(juce::String::fromUTF8("\xE2\x88\x9E")) || t == "off" || t == "mute")
            return static_cast<double>(kGainSilenceDb);
        return juce::jlimit(static_cast<double>(kGainSilenceDb), static_cast<double>(kGainMaxDb), t.getDoubleValue());
    };
    slider.updateText();
}

void EditView::configureExpressionRangeSliders(ExpressionTargetType targetType)
{
    if (isGainExpressionTarget(targetType))
    {
        configureGainDbSlider(expMinSlider, static_cast<double>(kGainSilenceDb));
        configureGainDbSlider(expMaxSlider, 0.0);
    }
    else
    {
        auto configurePercentSlider = [](juce::Slider& s, double defaultReturn)
        {
            s.setRange(0.0, 1.0, 0.01);
            s.setSkewFactor(1.0);
            s.setDoubleClickReturnValue(true, defaultReturn);
            s.setTextValueSuffix("");
            s.textFromValueFunction = [](double v) -> juce::String
            {
                return juce::String(static_cast<int>(std::round(v * 100.0))) + "%";
            };
            s.valueFromTextFunction = [](const juce::String& text) -> double
            {
                const auto cleaned = text.trim().retainCharacters("0123456789.-");
                const double val = cleaned.getDoubleValue();
                return juce::jlimit(0.0, 1.0, val / 100.0);
            };
            s.updateText();
        };
        configurePercentSlider(expMinSlider, 0.0);
        configurePercentSlider(expMaxSlider, 1.0);
    }
}

InputChannelConfig* EditView::getSelectedChannelConfig()
{
    auto& chs = audioEngine.getMutableRigSetConfig().channels;
    if (chs.empty()) return nullptr;
    for (auto& c : chs)
        if (c.id == selectedChannelId)
            return &c;
    selectedChannelId = chs.front().id;
    return &chs.front();
}

void EditView::rebuildAll()
{
    const auto& chs = audioEngine.getActiveRigSetConfig().channels;
    if (selectedChannelId.isEmpty() && !chs.empty())
        selectedChannelId = chs.front().id;

    if (!audioEngine.isScanningPlugins())
    {
        scanStatusLabel.setText(juce::String(audioEngine.getSortedPlugins(false).size()) + " FX cached",
                                juce::dontSendNotification);
    }

    patchGraph.setChannelId(selectedChannelId);
    patchGraph.setSelectedNodeId(selectedNodeId);

    rebuildChannelControls();
    rebuildNodeInspector();
    rebuildFcbMapper();
    resized();
}

void EditView::selectFcbItem(int itemIndex, bool clearNotice, bool syncNode)
{
    midiRouter.cancelMidiLearn();
    midiLearnButton.setButtonText("MIDI LEARN");
    if (clearNotice)
        clearMultiPedalNotice();
    selectedFcbItem = (itemIndex < 0) ? -1 : juce::jlimit(0, 11, itemIndex);
    miniFcbBoard.setSelectedItem(selectedFcbItem);
    rebuildFcbMapper();
    if (syncNode && selectedFcbItem >= 0)
        syncNodeSelectionToPedal(selectedFcbItem);
    resized();
}

void EditView::syncNodeSelectionToPedal(int itemIndex)
{
    if (itemIndex < 0 || itemIndex > 11)
        return;

    juce::String targetChId;
    juce::String targetNodeId;

    if (itemIndex < 10)
    {
        const auto p = audioEngine.getFcbPedalsSnapshot()[static_cast<size_t>(itemIndex)];
        if (p.action == PedalActionType::ToggleFxSlot && p.targetSlotId.isNotEmpty())
        {
            targetChId = p.targetChannelId;
            targetNodeId = p.targetSlotId;
        }
    }
    else
    {
        const auto e = audioEngine.getExpressionPedalsSnapshot()[static_cast<size_t>(itemIndex - 10)];
        if (e.targetType == ExpressionTargetType::ChannelWetGain)
        {
            targetChId = e.targetChannelId;
            targetNodeId = kNodeWetOut;
        }
        else if ((e.targetType == ExpressionTargetType::SlotSendGain
                  || e.targetType == ExpressionTargetType::SlotWetGain
                  || e.targetType == ExpressionTargetType::PluginParameter)
                 && e.targetSlotId.isNotEmpty())
        {
            targetChId = e.targetChannelId;
            targetNodeId = e.targetSlotId;
        }
    }

    // Switch channel if pedal targets a different input channel
    if (targetChId.isNotEmpty() && targetChId != selectedChannelId)
    {
        for (const auto& ch : audioEngine.getActiveRigSetConfig().channels)
        {
            if (ch.id == targetChId)
            {
                selectedChannelId = targetChId;
                patchGraph.setChannelId(selectedChannelId);
                rebuildChannelControls();
                break;
            }
        }
    }

    selectedNodeId = targetNodeId; // Empty string cleanly deselects node when pedal has no node target
    patchGraph.setSelectedNodeId(selectedNodeId);
    rebuildNodeInspector();
    resized();
}

void EditView::showMultiPedalNotice(const juce::String& text)
{
    multiPedalNoticeText = text;
    multiPedalNoticeExpiresMs = juce::Time::getMillisecondCounterHiRes() + 3400.0;
    repaint(rightColBounds);
}

void EditView::clearMultiPedalNotice()
{
    if (multiPedalNoticeText.isNotEmpty())
    {
        multiPedalNoticeText.clear();
        multiPedalNoticeExpiresMs = 0.0;
        repaint(rightColBounds);
    }
}

void EditView::syncPedalSelectionToNode(const juce::String& nodeId)
{
    const auto pedals = audioEngine.getFcbPedalsSnapshot();
    const auto exps = audioEngine.getExpressionPedalsSnapshot();

    std::vector<int> matches;
    juce::StringArray matchNames;

    // 1. Buttons (0..9) assigned to this FX slot take first priority
    if (nodeId != kNodeDryIn && nodeId != kNodeInputHpf && nodeId != kNodeWetOut)
    {
        for (int i = 0; i < 10; ++i)
        {
            const auto& p = pedals[static_cast<size_t>(i)];
            if (p.action == PedalActionType::ToggleFxSlot &&
                p.targetSlotId == nodeId &&
                (p.targetChannelId.isEmpty() || p.targetChannelId == selectedChannelId))
            {
                matches.push_back(i);
                matchNames.add("P" + juce::String(p.pedalNumber));
            }
        }
    }

    // 2. Expression pedals (10..11) associated with this node
    for (int e = 0; e < 2; ++e)
    {
        const auto& exp = exps[static_cast<size_t>(e)];
        const bool chMatch = exp.targetChannelId.isEmpty() || exp.targetChannelId == selectedChannelId;
        bool nodeMatch = false;

        if (nodeId == kNodeWetOut)
        {
            nodeMatch = (exp.targetType == ExpressionTargetType::ChannelWetGain) && chMatch;
        }
        else if (nodeId != kNodeDryIn && nodeId != kNodeInputHpf)
        {
            nodeMatch = (exp.targetType == ExpressionTargetType::SlotSendGain
                         || exp.targetType == ExpressionTargetType::SlotWetGain
                         || exp.targetType == ExpressionTargetType::PluginParameter)
                        && exp.targetSlotId == nodeId && chMatch;
        }

        if (nodeMatch)
        {
            matches.push_back(10 + e);
            matchNames.add(e == 0 ? "EXP A" : "EXP B");
        }
    }

    if (matches.empty())
    {
        selectFcbItem(-1, true, false);
    }
    else if (matches.size() == 1)
    {
        selectFcbItem(matches.front(), true, false);
    }
    else
    {
        selectFcbItem(matches.front(), false, false);
        showMultiPedalNotice("Multiple pedals (" + matchNames.joinIntoString(", ")
                             + ") - selected " + matchNames[0]);
    }
}

void EditView::setMapperControlsEnabled(bool enabled)
{
    const float alpha = enabled ? 1.0f : 0.35f;
    for (auto* c : std::initializer_list<juce::Component*>{
             &midiLearnButton, &labelLbl, &labelEdit, &colorLbl,
             &trigTypeLbl, &trigTypeBox, &trigChLbl, &trigChBox, &trigNumLbl, &trigNumBox,
             &switchModeLbl, &switchModeBox, &actionLbl, &actionBox,
             &targetChLbl, &targetChBox, &targetSlotLbl, &targetSlotBox,
             &releaseModeLbl, &releaseModeBox, &resetTailsToggle,
             &fadeInToggle, &fadeInMsSlider, &fadeOutToggle, &fadeOutMsSlider,
             &allOffModeLbl, &allOffModeBox,
             &expTargetTypeLbl, &expTargetTypeBox, &expParamLbl, &expParamBox,
             &expMinLbl, &expMinSlider, &expMaxLbl, &expMaxSlider,
             &expZeroThreshLbl, &expZeroThreshSlider })
    {
        c->setEnabled(enabled);
        c->setAlpha(alpha);
    }
    for (auto* sw : colorSwatches)
    {
        sw->setEnabled(enabled);
        sw->setAlpha(alpha);
    }
    mapperHeading.setColour(juce::Label::textColourId, enabled ? theme::textPrimary : theme::textMuted);
}

void EditView::tickUi()
{
    midiMonitorLabel.setText("  MIDI IN: " + midiRouter.getLastMidiMessageSummary(), juce::dontSendNotification);
    miniFcbBoard.repaint();
    patchGraph.repaint();

    // Auto-fade and clear transient multi-pedal warning notice
    if (multiPedalNoticeText.isNotEmpty())
    {
        const double remaining = multiPedalNoticeExpiresMs - juce::Time::getMillisecondCounterHiRes();
        if (remaining <= 0.0)
            clearMultiPedalNotice();
        else if (remaining < 700.0)
            repaint(rightColBounds);
    }

    // Keep live TEST ON button & delay ms readout fresh when an FX node is selected
    if (selectedNodeId.isNotEmpty() && selectedNodeId != kNodeDryIn && selectedNodeId != kNodeInputHpf && selectedNodeId != kNodeWetOut)
    {
        if (auto live = audioEngine.findLiveSlot(selectedChannelId, selectedNodeId))
        {
            const bool active = live->isEnabled();
            if (nodeTestActiveBtn.getToggleState() != active)
                nodeTestActiveBtn.setToggleState(active, juce::dontSendNotification);
            nodeTestActiveBtn.setButtonText(active ? "ACTIVE" : (live->isTailAudiblyRinging() ? "TAILS" : "OFF"));
            nodeTestActiveBtn.setColour(juce::TextButton::buttonOnColourId, theme::accentGreen.withAlpha(0.32f));

            // Keep inline Poly Pitch Shifter controls synced if edited in Open Plugin UI or via Expression Pedal
            if (nodePitchSemiSlider.isVisible() && !nodePitchSemiSlider.isMouseButtonDown())
            {
                if (auto* pitch = dynamic_cast<PolyPitchShifterProcessor*>(live->getProcessor()))
                {
                    const float semi = pitch->getCurrentSemitones();
                    if (std::abs(static_cast<float>(nodePitchSemiSlider.getValue()) - semi) > 0.05f)
                    {
                        suppressCallbacks = true;
                        nodePitchSemiSlider.setValue(semi, juce::dontSendNotification);
                        nodePitchSemiSlider.updateText();
                        nodePitchPresetBox.setSelectedId(pitchPresetIdForSemitones(semi), juce::dontSendNotification);
                        suppressCallbacks = false;
                    }
                    const int modeId = pitch->getCurrentModeIndex() + 1;
                    if (nodePitchModeBox.getSelectedId() != modeId)
                    {
                        suppressCallbacks = true;
                        nodePitchModeBox.setSelectedId(modeId, juce::dontSendNotification);
                        suppressCallbacks = false;
                    }
                }
            }
        }

        const auto dMode = static_cast<DelaySyncMode>(std::max(0, nodeDelayModeBox.getSelectedId() - 1));
        if (dMode == DelaySyncMode::HostBpmSync || dMode == DelaySyncMode::BeatFractionParam)
        {
            const auto frac = static_cast<BeatFraction>(std::max(0, nodeDelayFracBox.getSelectedId() - 1));
            const double ms = computeDelayMs(audioEngine.getTempoClock().getBpm(), frac);
            nodeDelayInfoLbl.setText(beatFractionToString(frac) + " = " + juce::String(std::round(ms), 0) + " ms",
                                     juce::dontSendNotification);
        }
        else if (dMode == DelaySyncMode::FixedMsParam)
        {
            nodeDelayInfoLbl.setText("Fixed " + nodeDelayFixedMsEdit.getText() + " ms", juce::dontSendNotification);
        }
        else
        {
            nodeDelayInfoLbl.setText("", juce::dontSendNotification);
        }
    }
}

void EditView::rebuildChannelControls()
{
    suppressCallbacks = true;

    channelPicker.clear(juce::dontSendNotification);
    const auto& chs = audioEngine.getActiveRigSetConfig().channels;
    int selectedIdx = 0;
    for (int i = 0; i < static_cast<int>(chs.size()); ++i)
    {
        channelPicker.addItem(juce::String(i + 1) + ": " + chs[static_cast<size_t>(i)].name, i + 1);
        if (chs[static_cast<size_t>(i)].id == selectedChannelId)
            selectedIdx = i;
    }
    if (!chs.empty())
        channelPicker.setSelectedItemIndex(selectedIdx, juce::dontSendNotification);
    removeChannelButton.setEnabled(chs.size() > 1);

    const auto inNames = audioEngine.getInputChannelNames();
    const auto outNames = audioEngine.getOutputChannelNames();
    const int inCount = std::max(8, inNames.size());
    const int outCount = std::max(8, outNames.size());

    chInLeftBox.clear(juce::dontSendNotification);
    chInRightBox.clear(juce::dontSendNotification);
    chInRightBox.addItem("Mono (Mirror L->R)", 1);
    for (int i = 0; i < inCount; ++i)
    {
        const juce::String nm = (i < inNames.size()) ? ("In " + juce::String(i + 1) + " (" + inNames[i] + ")") : ("In " + juce::String(i + 1));
        chInLeftBox.addItem(nm, i + 1);
        chInRightBox.addItem("Stereo R: " + nm, i + 2);
    }

    chOutPairBox.clear(juce::dontSendNotification);
    for (int p = 0; p + 1 < outCount; p += 2)
        chOutPairBox.addItem("Out " + juce::String(p + 1) + "-" + juce::String(p + 2), (p / 2) + 1);

    if (auto* ch = getSelectedChannelConfig())
    {
        chNameEdit.setText(ch->name, juce::dontSendNotification);
        chInLeftBox.setSelectedId(juce::jlimit(1, inCount, ch->inputChannelLeft + 1), juce::dontSendNotification);
        chInRightBox.setSelectedId(ch->inputChannelRight >= 0 ? (ch->inputChannelRight + 2) : 1, juce::dontSendNotification);
        chOutPairBox.setSelectedId((ch->outputChannelLeft / 2) + 1, juce::dontSendNotification);
        chDryFlipToggle.setToggleState(ch->removeDryPolarityFlip, juce::dontSendNotification);
        chFeedTunerToggle.setToggleState(ch->feedTuner, juce::dontSendNotification);
        chWetGainSlider.setValue(gainToUiDb(ch->wetMasterGain), juce::dontSendNotification);
        chWetGainSlider.updateText();

        chHpfToggle.setToggleState(ch->hpfEnabled, juce::dontSendNotification);
        chHpfFreqSlider.setValue(ch->hpfCutoffHz, juce::dontSendNotification);
        chHpfSlopeBox.setSelectedId(ch->hpfSlopeDb == 12 ? 2 : 1, juce::dontSendNotification);
    }

    suppressCallbacks = false;
}

void EditView::commitChannelEdits()
{
    if (auto* ch = getSelectedChannelConfig())
    {
        ch->name = chNameEdit.getText().trim();
        if (ch->name.isEmpty()) ch->name = "Trumpet";
        ch->inputChannelLeft = std::max(0, chInLeftBox.getSelectedId() - 1);
        ch->inputChannelRight = (chInRightBox.getSelectedId() <= 1) ? -1 : (chInRightBox.getSelectedId() - 2);
        const int outPair = std::max(0, chOutPairBox.getSelectedId() - 1);
        ch->outputChannelLeft = outPair * 2;
        ch->outputChannelRight = outPair * 2 + 1;
        ch->removeDryPolarityFlip = chDryFlipToggle.getToggleState();
        ch->feedTuner = chFeedTunerToggle.getToggleState();
        ch->wetMasterGain = uiDbToGain(static_cast<float>(chWetGainSlider.getValue()));
        audioEngine.syncConfigParametersToRuntime();
        patchGraph.repaint();
    }
}

void EditView::commitHpfEdits(bool fromNodeInspector)
{
    if (auto* ch = getSelectedChannelConfig())
    {
        if (fromNodeInspector)
        {
            ch->hpfEnabled = nodeHpfToggle.getToggleState();
            ch->hpfCutoffHz = static_cast<float>(nodeHpfFreqSlider.getValue());
            ch->hpfSlopeDb = (nodeHpfSlopeBox.getSelectedId() == 2) ? 12 : 24;
        }
        else
        {
            ch->hpfEnabled = chHpfToggle.getToggleState();
            ch->hpfCutoffHz = static_cast<float>(chHpfFreqSlider.getValue());
            ch->hpfSlopeDb = (chHpfSlopeBox.getSelectedId() == 2) ? 12 : 24;
        }

        suppressCallbacks = true;
        chHpfToggle.setToggleState(ch->hpfEnabled, juce::dontSendNotification);
        chHpfFreqSlider.setValue(ch->hpfCutoffHz, juce::dontSendNotification);
        chHpfSlopeBox.setSelectedId(ch->hpfSlopeDb == 12 ? 2 : 1, juce::dontSendNotification);
        nodeHpfToggle.setToggleState(ch->hpfEnabled, juce::dontSendNotification);
        nodeHpfFreqSlider.setValue(ch->hpfCutoffHz, juce::dontSendNotification);
        nodeHpfSlopeBox.setSelectedId(ch->hpfSlopeDb == 12 ? 2 : 1, juce::dontSendNotification);
        suppressCallbacks = false;

        audioEngine.syncConfigParametersToRuntime();
        patchGraph.repaint();
    }
}

void EditView::rebuildNodeInspector()
{
    suppressCallbacks = true;

    auto setHpfVis = [&](bool vis)
    {
        for (auto* c : std::initializer_list<juce::Component*>{
                 &nodeHpfToggle, &nodeHpfFreqLbl, &nodeHpfFreqSlider, &nodeHpfSlopeLbl, &nodeHpfSlopeBox,
                 &hpfPreset80, &hpfPreset100, &hpfPreset130, &hpfPreset180 })
            c->setVisible(vis);
    };

    auto setSlotVis = [&](bool vis)
    {
        for (auto* c : std::initializer_list<juce::Component*>{
                 &nodeNameEdit, &nodeOpenUiBtn, &nodeTestActiveBtn, &nodeAutoWetBtn, &nodeRemoveBtn,
                 &nodeRoleBox, &nodeCutoffBox, &nodeResetTailsToggle, &nodeWetModeBox, &nodeWetGainLbl, &nodeWetGainSlider,
                 &nodeDelayModeBox, &nodeDelayFracBox, &nodeDelayFixedMsEdit, &nodeDelayParamBox, &nodeDelayInfoLbl,
                 &nodePitchLbl, &nodePitchPresetBox, &nodePitchSemiSlider, &nodePitchModeBox })
            c->setVisible(vis);
    };

    auto* ch = getSelectedChannelConfig();
    if (ch == nullptr)
    {
        setHpfVis(false);
        setSlotVis(false);
        nodeInfoSummary.setVisible(false);
        suppressCallbacks = false;
        return;
    }

    if (selectedNodeId.isEmpty())
    {
        nodeInspectorTitle.setText("SELECTED NODE:  NONE", juce::dontSendNotification);
        setHpfVis(false);
        setSlotVis(false);
        nodeInfoSummary.setVisible(true);
        nodeInfoSummary.setText(
            "No FX node is assigned to the selected pedal. Choose a Target FX Node in the pedal settings on the right, "
            "or click any node in the Patch Graph above to inspect it.",
            juce::dontSendNotification);
    }
    else if (selectedNodeId == kNodeInputHpf)
    {
        nodeInspectorTitle.setText("SELECTED NODE:  HIGH-PASS FILTER  (ALWAYS ON | NOT ON A PEDAL)", juce::dontSendNotification);
        nodeInfoSummary.setVisible(false);
        setSlotVis(false);
        setHpfVis(true);

        nodeHpfToggle.setToggleState(ch->hpfEnabled, juce::dontSendNotification);
        nodeHpfFreqSlider.setValue(ch->hpfCutoffHz, juce::dontSendNotification);
        nodeHpfSlopeBox.setSelectedId(ch->hpfSlopeDb == 12 ? 2 : 1, juce::dontSendNotification);
    }
    else if (selectedNodeId == kNodeDryIn)
    {
        nodeInspectorTitle.setText("SELECTED NODE:  DRY INPUT  (CLARETT HARDWARE MIC)", juce::dontSendNotification);
        setHpfVis(false);
        setSlotVis(false);
        nodeInfoSummary.setVisible(true);
        nodeInfoSummary.setText(
            "Feeds the zero-latency Stage Tuner directly and outputs raw trumpet audio to any node you wire to it "
            "(usually HIGH-PASS -> EQ -> Delays/Reverbs, or directly into an Octave/Reverb). Your live dry trumpet "
            "goes straight out of Focusrite Control at zero latency.",
            juce::dontSendNotification);
    }
    else if (selectedNodeId == kNodeWetOut)
    {
        nodeInspectorTitle.setText("SELECTED NODE:  WET OUTPUT  (TO FOCUSRITE CLARETT PLAYBACK)", juce::dontSendNotification);
        setHpfVis(false);
        setSlotVis(false);
        nodeInfoSummary.setVisible(true);
        nodeInfoSummary.setText(
            "Sums every wet FX cable wired into it and sends 100% wet audio to Focusrite Control to blend with your "
            "direct dry trumpet. Wire Delays, Reverbs, and Octave outputs here (toggle AUDITION DRY in the top bar for "
            "headphone testing without the Clarett).",
            juce::dontSendNotification);
    }
    else
    {
        FxSlotConfig* slotCfg = nullptr;
        for (auto& s : ch->fxChain)
            if (s.id == selectedNodeId) { slotCfg = &s; break; }

        if (slotCfg == nullptr)
        {
            selectedNodeId = kNodeInputHpf;
            suppressCallbacks = false;
            rebuildNodeInspector();
            return;
        }

        nodeInspectorTitle.setText(
            "SELECTED NODE:  " + slotCfg->displayName.toUpperCase() + "  [" + slotCfg->pluginDesc.pluginFormatName.toUpperCase() + "]",
            juce::dontSendNotification);
        nodeInfoSummary.setVisible(false);
        setHpfVis(false);
        setSlotVis(true);

        nodeNameEdit.setText(slotCfg->displayName, juce::dontSendNotification);
        nodeRoleBox.setSelectedId(slotCfg->alwaysOnUtility ? 2 : 1, juce::dontSendNotification);
        nodeCutoffBox.setSelectedId(slotCfg->cutoffMode == CutoffMode::HardCutoffFlush ? 2 : 1, juce::dontSendNotification);
        nodeResetTailsToggle.setToggleState(slotCfg->resetTailsOnGateClose, juce::dontSendNotification);
        nodeWetModeBox.setSelectedId(slotCfg->wetMode == WetExtractionMode::SubtractSlotDry ? 2 : 1, juce::dontSendNotification);
        nodeWetGainSlider.setValue(gainToUiDb(slotCfg->wetGain), juce::dontSendNotification);
        nodeWetGainSlider.updateText();

        const bool isUtility = slotCfg->alwaysOnUtility;
        auto liveSlot = audioEngine.findLiveSlot(selectedChannelId, selectedNodeId);
        auto* pitchProc = liveSlot ? dynamic_cast<PolyPitchShifterProcessor*>(liveSlot->getProcessor()) : nullptr;
        const bool isPitchNode = (pitchProc != nullptr);

        nodeTestActiveBtn.setVisible(!isUtility);
        nodeAutoWetBtn.setVisible(!isUtility);
        nodeCutoffBox.setVisible(!isUtility);
        nodeResetTailsToggle.setVisible(!isUtility && slotCfg->cutoffMode == CutoffMode::HardCutoffFlush);
        nodeWetModeBox.setVisible(!isUtility);

        nodePitchLbl.setVisible(isPitchNode);
        nodePitchPresetBox.setVisible(isPitchNode);
        nodePitchSemiSlider.setVisible(isPitchNode);
        nodePitchModeBox.setVisible(isPitchNode);

        if (isPitchNode)
        {
            const float semi = pitchProc->getCurrentSemitones();
            nodePitchPresetBox.setSelectedId(pitchPresetIdForSemitones(semi), juce::dontSendNotification);
            nodePitchSemiSlider.setValue(semi, juce::dontSendNotification);
            nodePitchSemiSlider.updateText();
            nodePitchModeBox.setSelectedId(pitchProc->getCurrentModeIndex() + 1, juce::dontSendNotification);

            nodeDelayModeBox.setVisible(false);
            nodeDelayFracBox.setVisible(false);
            nodeDelayFixedMsEdit.setVisible(false);
            nodeDelayParamBox.setVisible(false);
            nodeDelayInfoLbl.setVisible(false);
        }
        else
        {
            nodeDelayModeBox.setVisible(!isUtility);
            nodeDelayModeBox.setSelectedId(static_cast<int>(slotCfg->delaySync.mode) + 1, juce::dontSendNotification);
            nodeDelayFracBox.setSelectedId(static_cast<int>(slotCfg->delaySync.fraction) + 1, juce::dontSendNotification);
            nodeDelayFixedMsEdit.setText(juce::String(slotCfg->delaySync.fixedMs, 0), juce::dontSendNotification);

            nodeDelayParamBox.clear(juce::dontSendNotification);
            nodeDelayParamBox.addItem("(No param target)", 1);
            if (liveSlot)
            {
                if (auto* proc = liveSlot->getProcessor())
                {
                    const auto& params = proc->getParameters();
                    for (int p = 0; p < params.size(); ++p)
                        if (auto* param = params[p])
                            nodeDelayParamBox.addItem(juce::String(p) + ": " + param->getName(48), p + 2);
                }
            }
            nodeDelayParamBox.setSelectedId(slotCfg->delaySync.targetParamIndex >= 0 ? (slotCfg->delaySync.targetParamIndex + 2) : 1,
                                            juce::dontSendNotification);

            const auto dMode = slotCfg->delaySync.mode;
            nodeDelayFracBox.setVisible(!isUtility && (dMode == DelaySyncMode::HostBpmSync || dMode == DelaySyncMode::BeatFractionParam));
            nodeDelayFixedMsEdit.setVisible(!isUtility && dMode == DelaySyncMode::FixedMsParam);
            nodeDelayParamBox.setVisible(!isUtility && (dMode == DelaySyncMode::BeatFractionParam || dMode == DelaySyncMode::FixedMsParam));
            nodeDelayInfoLbl.setVisible(!isUtility && dMode != DelaySyncMode::Off);
        }
    }

    suppressCallbacks = false;
}

void EditView::commitSelectedSlotEdits()
{
    auto* ch = getSelectedChannelConfig();
    if (ch == nullptr)
        return;

    for (auto& s : ch->fxChain)
    {
        if (s.id != selectedNodeId)
            continue;
        s.displayName = nodeNameEdit.getText().trim();
        s.alwaysOnUtility = (nodeRoleBox.getSelectedId() == 2);
        s.cutoffMode = (nodeCutoffBox.getSelectedId() == 2) ? CutoffMode::HardCutoffFlush : CutoffMode::InputGateTails;
        s.resetTailsOnGateClose = nodeResetTailsToggle.getToggleState();
        s.wetMode = (nodeWetModeBox.getSelectedId() == 2) ? WetExtractionMode::SubtractSlotDry : WetExtractionMode::Plugin100PercentWet;
        s.wetGain = uiDbToGain(static_cast<float>(nodeWetGainSlider.getValue()));
        s.delaySync.mode = static_cast<DelaySyncMode>(std::max(0, nodeDelayModeBox.getSelectedId() - 1));
        s.delaySync.fraction = static_cast<BeatFraction>(std::max(0, nodeDelayFracBox.getSelectedId() - 1));
        s.delaySync.fixedMs = juce::jlimit(1.0, 5000.0, nodeDelayFixedMsEdit.getText().getDoubleValue());
        s.delaySync.targetParamIndex = nodeDelayParamBox.getSelectedId() - 2;
        s.delaySync.targetParamName = nodeDelayParamBox.getText();
        break;
    }

    audioEngine.syncConfigParametersToRuntime();
    patchGraph.repaint();
}

void EditView::populateTargetSlotCombo(const juce::String& channelId, const juce::String& selectedSlotId)
{
    targetSlotBox.clear(juce::dontSendNotification);
    targetSlotBox.addItem("(None)", 1);
    int selId = 1;
    int nextId = 2;
    for (const auto& ch : audioEngine.getActiveRigSetConfig().channels)
    {
        if (channelId.isNotEmpty() && ch.id != channelId)
            continue;
        for (const auto& s : ch.fxChain)
        {
            targetSlotBox.addItem(s.displayName + " [" + s.pluginDesc.pluginFormatName + "]", nextId);
            if (s.id == selectedSlotId)
                selId = nextId;
            ++nextId;
        }
    }
    targetSlotBox.setSelectedId(selId, juce::dontSendNotification);
}

void EditView::populateExpressionParamCombo(const juce::String& channelId, const juce::String& slotId, int selectedParamIndex)
{
    expParamBox.clear(juce::dontSendNotification);
    expParamBox.addItem("(Choose Plugin Parameter)", 1);
    int selId = 1;
    if (auto live = audioEngine.findLiveSlot(channelId, slotId))
    {
        if (auto* proc = live->getProcessor())
        {
            const auto& params = proc->getParameters();
            for (int i = 0; i < params.size(); ++i)
            {
                if (auto* p = params[i])
                {
                    expParamBox.addItem(juce::String(i) + ": " + p->getName(64), i + 2);
                    if (i == selectedParamIndex)
                        selId = i + 2;
                }
            }
        }
    }
    expParamBox.setSelectedId(selId, juce::dontSendNotification);
}

void EditView::populateTriggerTypeAndControlCombos(bool isExp, const MidiTrigger& trig)
{
    const auto activeTpl = midiRouter.getActiveTemplate();

    trigTypeBox.clear(juce::dontSendNotification);
    // "FCB" (active board template) is first and the default!
    const juce::String fcbOptionLabel = activeTpl.name.isNotEmpty()
        ? ("FCB  (" + activeTpl.name + ")")
        : "FCB";
    trigTypeBox.addItem(fcbOptionLabel, static_cast<int>(MidiTriggerType::BoardTemplate) + 1);
    if (!isExp)
    {
        trigTypeBox.addItem("MIDI Note", static_cast<int>(MidiTriggerType::Note) + 1);
        trigTypeBox.addItem("MIDI CC", static_cast<int>(MidiTriggerType::CC) + 1);
        trigTypeBox.addItem("Program Change", static_cast<int>(MidiTriggerType::ProgramChange) + 1);
    }
    else
    {
        trigTypeBox.addItem("MIDI CC", static_cast<int>(MidiTriggerType::CC) + 1);
    }

    const MidiTriggerType effectiveType = (isExp && trig.type != MidiTriggerType::BoardTemplate)
        ? MidiTriggerType::CC
        : trig.type;
    trigTypeBox.setSelectedId(static_cast<int>(effectiveType) + 1, juce::dontSendNotification);

    trigNumBox.clear(juce::dontSendNotification);

    if (effectiveType == MidiTriggerType::BoardTemplate)
    {
        trigNumLbl.setText("FCB Control", juce::dontSendNotification);
        trigChBox.setVisible(false);

        int selIdx = 0;
        for (int i = 0; i < static_cast<int>(activeTpl.controls.size()); ++i)
        {
            const auto& ctrl = activeTpl.controls[static_cast<size_t>(i)];
            trigNumBox.addItem(ctrl.name, i + 1);
            if (ctrl.name.equalsIgnoreCase(trig.templateControl))
                selIdx = i;
        }

        if (!activeTpl.controls.empty())
        {
            trigNumBox.setSelectedItemIndex(selIdx, juce::dontSendNotification);
            const auto& chosen = activeTpl.controls[static_cast<size_t>(selIdx)];
            trigNumBox.setTooltip(activeTpl.name + ": " + chosen.name + " -> " + chosen.toMidiDetailString());
        }
        else
        {
            trigNumBox.setTooltip("");
        }
    }
    else
    {
        trigNumLbl.setText(effectiveType == MidiTriggerType::Note ? "Note #"
                         : (effectiveType == MidiTriggerType::CC ? "CC #" : "Program #"),
                           juce::dontSendNotification);
        trigChBox.setVisible(true);
        trigChBox.setSelectedId(juce::jlimit(1, 17, trig.midiChannel + 1), juce::dontSendNotification);

        for (int n = 0; n < 128; ++n)
        {
            if (effectiveType == MidiTriggerType::Note)
                trigNumBox.addItem(juce::String(n) + " (" + juce::MidiMessage::getMidiNoteName(n, true, true, 4) + ")", n + 1);
            else
                trigNumBox.addItem(juce::String(n), n + 1);
        }
        trigNumBox.setSelectedId(juce::jlimit(1, 128, trig.number + 1), juce::dontSendNotification);
        trigNumBox.setTooltip("");
    }
}

void EditView::rebuildFcbMapper()
{
    suppressCallbacks = true;

    const bool hasSelection = (selectedFcbItem >= 0 && selectedFcbItem <= 11);
    const bool isExp = (selectedFcbItem >= 10);

    targetChBox.clear(juce::dontSendNotification);
    const auto& chs = audioEngine.getActiveRigSetConfig().channels;
    for (int i = 0; i < static_cast<int>(chs.size()); ++i)
        targetChBox.addItem(chs[static_cast<size_t>(i)].name, i + 1);

    for (auto* c : std::initializer_list<juce::Component*>{ &switchModeLbl, &switchModeBox, &actionLbl, &actionBox, &releaseModeLbl, &releaseModeBox, &fadeInToggle, &fadeInMsSlider, &fadeOutToggle, &fadeOutMsSlider, &allOffModeLbl, &allOffModeBox })
        c->setVisible(!isExp);
    for (auto* c : std::initializer_list<juce::Component*>{ &expTargetTypeLbl, &expTargetTypeBox, &expParamLbl, &expParamBox, &expMinLbl, &expMinSlider, &expMaxLbl, &expMaxSlider, &expZeroThreshLbl, &expZeroThreshSlider })
        c->setVisible(isExp);
    resetTailsToggle.setVisible(false);

    if (!hasSelection)
    {
        setMapperControlsEnabled(false);
        mapperHeading.setText("NO PEDAL ASSIGNED", juce::dontSendNotification);
        labelEdit.setText("", juce::dontSendNotification);
        MidiTrigger emptyTrig;
        populateTriggerTypeAndControlCombos(false, emptyTrig);
        actionBox.setSelectedId(1, juce::dontSendNotification);
        switchModeBox.setSelectedId(1, juce::dontSendNotification);
        if (!chs.empty())
            targetChBox.setSelectedItemIndex(0, juce::dontSendNotification);
        populateTargetSlotCombo(selectedChannelId, {});
        releaseModeBox.setSelectedId(1, juce::dontSendNotification);
        fadeInToggle.setToggleState(false, juce::dontSendNotification);
        fadeInMsSlider.setValue(350.0, juce::dontSendNotification);
        fadeInMsSlider.updateText();
        fadeOutToggle.setToggleState(false, juce::dontSendNotification);
        fadeOutMsSlider.setValue(350.0, juce::dontSendNotification);
        fadeOutMsSlider.updateText();

        switchModeLbl.setVisible(true);
        switchModeBox.setVisible(true);
        targetChLbl.setVisible(true);
        targetChBox.setVisible(true);
        targetSlotLbl.setVisible(true);
        targetSlotBox.setVisible(true);
        releaseModeLbl.setVisible(true);
        releaseModeBox.setVisible(true);
        fadeInToggle.setVisible(true);
        fadeInMsSlider.setVisible(true);
        fadeOutToggle.setVisible(true);
        fadeOutMsSlider.setVisible(true);
        allOffModeLbl.setVisible(false);
        allOffModeBox.setVisible(false);
    }
    else if (!isExp)
    {
        setMapperControlsEnabled(true);
        const auto p = audioEngine.getFcbPedalsSnapshot()[static_cast<size_t>(selectedFcbItem)];
        mapperHeading.setText("FCB1010 PEDAL " + juce::String(p.pedalNumber) +
                              (p.pedalNumber <= 5 ? "  (Bottom Row)" : "  (Top Row)"),
                              juce::dontSendNotification);

        labelEdit.setText(p.label, juce::dontSendNotification);
        populateTriggerTypeAndControlCombos(false, p.trigger);
        switchModeBox.setSelectedId(p.switchMode == PedalSwitchMode::Toggle ? 2 : 1, juce::dontSendNotification);
        actionBox.setSelectedId(static_cast<int>(p.action) + 1, juce::dontSendNotification);

        int chIdx = 0;
        juce::String effChId = p.targetChannelId;
        for (int i = 0; i < static_cast<int>(chs.size()); ++i)
            if (chs[static_cast<size_t>(i)].id == p.targetChannelId) chIdx = i;
        if (!chs.empty())
        {
            targetChBox.setSelectedItemIndex(chIdx, juce::dontSendNotification);
            effChId = chs[static_cast<size_t>(chIdx)].id;
        }
        populateTargetSlotCombo(effChId, p.targetSlotId);

        const bool showTarget = (p.action == PedalActionType::ToggleFxSlot);
        const bool showGateReset = showTarget && (p.releaseCutoffMode == CutoffMode::HardCutoffFlush);
        const bool showAllOff = (p.action == PedalActionType::AllFxOff);

        switchModeLbl.setVisible(showTarget);
        switchModeBox.setVisible(showTarget);
        targetChLbl.setVisible(showTarget);
        targetChBox.setVisible(showTarget);
        targetSlotLbl.setVisible(showTarget);
        targetSlotBox.setVisible(showTarget);
        releaseModeLbl.setVisible(showTarget);
        releaseModeBox.setVisible(showTarget);
        resetTailsToggle.setVisible(showGateReset);
        fadeInToggle.setVisible(showTarget);
        fadeInMsSlider.setVisible(showTarget);
        fadeOutToggle.setVisible(showTarget);
        fadeOutMsSlider.setVisible(showTarget);

        allOffModeLbl.setVisible(showAllOff);
        allOffModeBox.setVisible(showAllOff);

        releaseModeBox.setSelectedId(p.releaseCutoffMode == CutoffMode::HardCutoffFlush ? 2 : 1, juce::dontSendNotification);
        resetTailsToggle.setToggleState(p.resetTailsOnGateClose, juce::dontSendNotification);
        fadeInToggle.setToggleState(p.fadeInEnabled, juce::dontSendNotification);
        fadeInMsSlider.setValue(juce::jlimit(10.0f, 5000.0f, p.fadeInMs), juce::dontSendNotification);
        fadeInMsSlider.updateText();
        fadeInMsSlider.setAlpha(p.fadeInEnabled ? 1.0f : 0.45f);
        fadeOutToggle.setToggleState(p.fadeOutEnabled, juce::dontSendNotification);
        fadeOutMsSlider.setValue(juce::jlimit(10.0f, 5000.0f, p.fadeOutMs), juce::dontSendNotification);
        fadeOutMsSlider.updateText();
        fadeOutMsSlider.setAlpha(p.fadeOutEnabled ? 1.0f : 0.45f);
        allOffModeBox.setSelectedId(p.allOffMode == AllFxOffMode::ReturnToOffDefault ? 2 : 1, juce::dontSendNotification);
    }
    else
    {
        setMapperControlsEnabled(true);
        const int eIdx = selectedFcbItem - 10;
        const auto e = audioEngine.getExpressionPedalsSnapshot()[static_cast<size_t>(eIdx)];
        mapperHeading.setText(eIdx == 0 ? "EXPRESSION PEDAL A" : "EXPRESSION PEDAL B", juce::dontSendNotification);

        labelEdit.setText(e.label, juce::dontSendNotification);
        populateTriggerTypeAndControlCombos(true, e.trigger);

        expTargetTypeBox.setSelectedId(static_cast<int>(e.targetType) + 1, juce::dontSendNotification);

        int chIdx = 0;
        juce::String effChId = e.targetChannelId;
        for (int i = 0; i < static_cast<int>(chs.size()); ++i)
            if (chs[static_cast<size_t>(i)].id == e.targetChannelId) chIdx = i;
        if (!chs.empty())
        {
            targetChBox.setSelectedItemIndex(chIdx, juce::dontSendNotification);
            effChId = chs[static_cast<size_t>(chIdx)].id;
        }
        populateTargetSlotCombo(effChId, e.targetSlotId);
        populateExpressionParamCombo(effChId, e.targetSlotId, e.targetParamIndex);

        const bool needCh       = (e.targetType != ExpressionTargetType::Unassigned);
        const bool needSlot     = (e.targetType == ExpressionTargetType::SlotSendGain
                                || e.targetType == ExpressionTargetType::SlotWetGain
                                || e.targetType == ExpressionTargetType::PluginParameter);
        const bool needParam    = (e.targetType == ExpressionTargetType::PluginParameter);
        const bool showExpReset = (e.targetType == ExpressionTargetType::SlotWetGain);
        const bool showRange    = (e.targetType != ExpressionTargetType::Unassigned);

        targetChLbl.setVisible(needCh);
        targetChBox.setVisible(needCh);
        targetSlotLbl.setVisible(needSlot);
        targetSlotBox.setVisible(needSlot);
        expParamLbl.setVisible(needParam);
        expParamBox.setVisible(needParam);
        resetTailsToggle.setVisible(showExpReset);
        resetTailsToggle.setToggleState(e.resetTailsOnGateClose, juce::dontSendNotification);
        expMinLbl.setVisible(showRange);
        expMinSlider.setVisible(showRange);
        expMaxLbl.setVisible(showRange);
        expMaxSlider.setVisible(showRange);
        expZeroThreshLbl.setVisible(showRange);
        expZeroThreshSlider.setVisible(showRange);

        configureExpressionRangeSliders(e.targetType);
        if (isGainExpressionTarget(e.targetType))
        {
            expMinSlider.setValue(gainToUiDb(e.minValue), juce::dontSendNotification);
            expMaxSlider.setValue(gainToUiDb(e.maxValue), juce::dontSendNotification);
        }
        else
        {
            expMinSlider.setValue(juce::jlimit(0.0f, 1.0f, e.minValue), juce::dontSendNotification);
            expMaxSlider.setValue(juce::jlimit(0.0f, 1.0f, e.maxValue), juce::dontSendNotification);
        }
        expMinSlider.updateText();
        expMaxSlider.updateText();
        expZeroThreshSlider.setValue(juce::jlimit(0, 30, e.zeroThresholdCc), juce::dontSendNotification);
        expZeroThreshSlider.updateText();
    }

    suppressCallbacks = false;
    resized();
    repaint(rightColBounds);
}

void EditView::commitFcbEdits(bool triggerTypeChanged, bool expTargetTypeChanged)
{
    if (selectedFcbItem < 0 || selectedFcbItem > 11)
        return;

    const auto& chs = audioEngine.getActiveRigSetConfig().channels;
    juce::String chosenChId;
    const int chIdx = targetChBox.getSelectedItemIndex();
    if (chIdx >= 0 && chIdx < static_cast<int>(chs.size()))
        chosenChId = chs[static_cast<size_t>(chIdx)].id;

    juce::String chosenSlotId;
    const int slotItemIdx = targetSlotBox.getSelectedId() - 2;
    if (slotItemIdx >= 0 && chIdx >= 0 && chIdx < static_cast<int>(chs.size()))
    {
        const auto& chain = chs[static_cast<size_t>(chIdx)].fxChain;
        if (slotItemIdx < static_cast<int>(chain.size()))
            chosenSlotId = chain[static_cast<size_t>(slotItemIdx)].id;
    }

    const auto activeTpl = midiRouter.getActiveTemplate();
    const auto selectedType = static_cast<MidiTriggerType>(std::max(0, trigTypeBox.getSelectedId() - 1));

    auto updateTriggerFromUi = [&](MidiTrigger& trig, const juce::String& defaultControlName)
    {
        const auto prevType = trig.type;
        trig.type = selectedType;

        if (selectedType == MidiTriggerType::BoardTemplate)
        {
            if (triggerTypeChanged && prevType != MidiTriggerType::BoardTemplate)
            {
                // Keep existing templateControl if valid in active template, else match current raw MIDI, else default
                if (activeTpl.findControlByName(trig.templateControl) == nullptr)
                {
                    if (const auto* match = activeTpl.findControlMatchingMidi(prevType, trig.midiChannel, trig.number))
                        trig.templateControl = match->name;
                    else if (activeTpl.findControlByName(defaultControlName) != nullptr)
                        trig.templateControl = defaultControlName;
                    else if (!activeTpl.controls.empty())
                        trig.templateControl = activeTpl.controls.front().name;
                }
            }
            else
            {
                const int ctrlIdx = trigNumBox.getSelectedItemIndex();
                if (ctrlIdx >= 0 && ctrlIdx < static_cast<int>(activeTpl.controls.size()))
                    trig.templateControl = activeTpl.controls[static_cast<size_t>(ctrlIdx)].name;
            }

            if (const auto* ctrl = activeTpl.findControlByName(trig.templateControl))
            {
                trig.midiChannel = ctrl->midiChannel;
                trig.number = ctrl->number;
                trigNumBox.setTooltip(activeTpl.name + ": " + ctrl->name + " -> " + ctrl->toMidiDetailString());
            }
        }
        else
        {
            if (triggerTypeChanged && prevType == MidiTriggerType::BoardTemplate)
            {
                // Seed manual channel/number from the previously resolved template control
                if (const auto* ctrl = activeTpl.findControlByName(trig.templateControl))
                {
                    trig.midiChannel = ctrl->midiChannel;
                    trig.number = ctrl->number;
                }
            }
            else
            {
                trig.midiChannel = std::max(0, trigChBox.getSelectedId() - 1);
                trig.number = juce::jlimit(0, 127, trigNumBox.getSelectedId() - 1);
            }
        }
    };

    if (selectedFcbItem < 10)
    {
        auto p = audioEngine.getFcbPedalsSnapshot()[static_cast<size_t>(selectedFcbItem)];
        p.label = labelEdit.getText().trim();
        updateTriggerFromUi(p.trigger, "Button " + juce::String(selectedFcbItem + 1));
        p.switchMode = (switchModeBox.getSelectedId() == 2) ? PedalSwitchMode::Toggle : PedalSwitchMode::Momentary;
        p.action = static_cast<PedalActionType>(std::max(0, actionBox.getSelectedId() - 1));
        p.targetChannelId = chosenChId;
        p.targetSlotId = chosenSlotId;
        p.releaseCutoffMode = (releaseModeBox.getSelectedId() == 2) ? CutoffMode::HardCutoffFlush : CutoffMode::InputGateTails;
        p.resetTailsOnGateClose = resetTailsToggle.getToggleState();
        p.fadeInEnabled = fadeInToggle.getToggleState();
        p.fadeInMs = juce::jlimit(10.0f, 5000.0f, static_cast<float>(fadeInMsSlider.getValue()));
        p.fadeOutEnabled = fadeOutToggle.getToggleState();
        p.fadeOutMs = juce::jlimit(10.0f, 5000.0f, static_cast<float>(fadeOutMsSlider.getValue()));
        p.allOffMode = (allOffModeBox.getSelectedId() == 2) ? AllFxOffMode::ReturnToOffDefault : AllFxOffMode::HardCutAndReset;
        audioEngine.setFcbPedalConfig(selectedFcbItem, p);
    }
    else
    {
        setMapperControlsEnabled(true);
        const int eIdx = selectedFcbItem - 10;
        auto e = audioEngine.getExpressionPedalsSnapshot()[static_cast<size_t>(eIdx)];
        const auto prevTargetType = e.targetType;
        const auto newTargetType = static_cast<ExpressionTargetType>(std::max(0, expTargetTypeBox.getSelectedId() - 1));

        e.label = labelEdit.getText().trim();
        updateTriggerFromUi(e.trigger, (eIdx == 0) ? "Expr A" : "Expr B");
        if (e.trigger.type != MidiTriggerType::BoardTemplate)
            e.trigger.type = MidiTriggerType::CC;
        e.targetType = newTargetType;
        e.targetChannelId = chosenChId;
        e.targetSlotId = chosenSlotId;
        e.targetParamIndex = expParamBox.getSelectedId() - 2;
        e.targetParamName = expParamBox.getText();

        const bool prevWasGain = isGainExpressionTarget(prevTargetType);
        const bool newIsGain   = isGainExpressionTarget(newTargetType);

        if (expTargetTypeChanged && prevWasGain != newIsGain)
        {
            // Switching between Gain (dB) and PluginParameter/Unassigned -> reset cleanly to -∞..0 dB or 0%..100%
            e.minValue = 0.0f;
            e.maxValue = 1.0f;
        }
        else if (!expTargetTypeChanged)
        {
            e.resetTailsOnGateClose = resetTailsToggle.getToggleState();
            e.zeroThresholdCc = juce::jlimit(0, 30, static_cast<int>(std::round(expZeroThreshSlider.getValue())));
            if (newIsGain)
            {
                e.minValue = uiDbToGain(static_cast<float>(expMinSlider.getValue()));
                e.maxValue = uiDbToGain(static_cast<float>(expMaxSlider.getValue()));
            }
            else if (newTargetType == ExpressionTargetType::PluginParameter)
            {
                e.minValue = juce::jlimit(0.0f, 1.0f, static_cast<float>(expMinSlider.getValue()));
                e.maxValue = juce::jlimit(0.0f, 1.0f, static_cast<float>(expMaxSlider.getValue()));
            }
        }
        audioEngine.setExpressionPedalConfig(eIdx, e);
    }

    miniFcbBoard.repaint();
    patchGraph.repaint();
}

void EditView::showAddPluginBrowser()
{
    juce::Component::SafePointer<EditView> safeThis(this);
    PluginBrowserDialog::show(audioEngine, this, [safeThis](const juce::PluginDescription& desc)
    {
        if (safeThis == nullptr)
            return;

        juce::String err;
        auto newSlotId = safeThis->audioEngine.addPluginSlot(safeThis->selectedChannelId, desc, true, &err);
        if (newSlotId.isEmpty() && err.isNotEmpty())
        {
            juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::WarningIcon, "Plugin Load Failed", err);
        }
        else
        {
            safeThis->selectedNodeId = newSlotId;
            safeThis->rebuildAll();
            safeThis->syncPedalSelectionToNode(newSlotId);
        }
    });
}

void EditView::paint(juce::Graphics& g)
{
    g.fillAll(theme::bgDeep);

    for (const auto& box : { leftColBounds, centerColBounds, rightColBounds })
    {
        g.setColour(theme::bgPanel);
        g.fillRoundedRectangle(box.toFloat(), 12.0f);
        g.setColour(theme::borderSubtle);
        g.drawRoundedRectangle(box.toFloat().reduced(0.5f), 12.0f, 1.0f);
    }

    // Elevated card for Selected Node Inspector inside Center column
    g.setColour(theme::bgCard);
    g.fillRoundedRectangle(inspectorCardBounds.toFloat(), 10.0f);
    g.setColour(theme::borderBright.withAlpha(0.65f));
    g.drawRoundedRectangle(inspectorCardBounds.toFloat().reduced(0.5f), 10.0f, 1.0f);

    // Visual groups inside Right column (Identity | MIDI Trigger | Action & Behavior)
    const float groupAlpha = (selectedFcbItem < 0) ? 0.48f : 1.0f;
    for (const auto& grp : { mapperGroupIdentityBounds, mapperGroupMidiBounds, mapperGroupActionBounds })
    {
        if (grp.isEmpty())
            continue;
        g.setColour(theme::bgCard.withAlpha(0.88f * groupAlpha));
        g.fillRoundedRectangle(grp.toFloat(), 8.0f);
        g.setColour(theme::borderSubtle.withAlpha(0.95f * groupAlpha));
        g.drawRoundedRectangle(grp.toFloat().reduced(0.5f), 8.0f, 1.0f);
    }
}

void EditView::paintOverChildren(juce::Graphics& g)
{
    if (multiPedalNoticeText.isEmpty())
        return;

    const double remainingMs = multiPedalNoticeExpiresMs - juce::Time::getMillisecondCounterHiRes();
    if (remainingMs <= 0.0)
        return;

    const float fadeAlpha = static_cast<float>(juce::jlimit(0.0, 1.0, remainingMs / 600.0));
    auto banner = midiMonitorLabel.getBounds().toFloat().expanded(0.0f, 3.0f);
    if (banner.isEmpty())
        return;

    // Crisp amber transient warning banner floating neatly over the MIDI monitor strip
    g.setColour(juce::Colour(0xFF2B1F09).withAlpha(0.96f * fadeAlpha));
    g.fillRoundedRectangle(banner, 6.0f);
    g.setColour(theme::accentAmber.withAlpha(0.92f * fadeAlpha));
    g.drawRoundedRectangle(banner.reduced(0.5f), 6.0f, 1.3f);

    g.setColour(juce::Colour(0xFFFDE68A).withAlpha(fadeAlpha));
    g.setFont(theme::makeFont(11.5f, true));
    g.drawFittedText(juce::String::fromUTF8("\xE2\x9A\xA0  ") + multiPedalNoticeText,
                     banner.reduced(8.0f, 1.0f).toNearestInt(),
                     juce::Justification::centredLeft, 1, 0.78f);
}

void EditView::resized()
{
    auto area = getLocalBounds().reduced(12, 10);

    const int leftW = juce::jlimit(215, 250, static_cast<int>(static_cast<float>(area.getWidth()) * 0.19f));
    const int rightW = juce::jlimit(350, 420, static_cast<int>(static_cast<float>(area.getWidth()) * 0.31f));

    leftColBounds = area.removeFromLeft(leftW);
    area.removeFromLeft(10);
    rightColBounds = area.removeFromRight(rightW);
    area.removeFromRight(10);
    centerColBounds = area;

    // --- Left Column (Input Channels + Quick HPF) ---
    {
        auto l = leftColBounds.reduced(12, 12);
        channelsTitle.setBounds(l.removeFromTop(18));
        l.removeFromTop(6);

        auto chBtns = l.removeFromTop(26);
        removeChannelButton.setBounds(chBtns.removeFromRight(64));
        chBtns.removeFromRight(6);
        addChannelButton.setBounds(chBtns);

        l.removeFromTop(6);
        channelPicker.setBounds(l.removeFromTop(26));
        l.removeFromTop(10);

        chNameLbl.setBounds(l.removeFromTop(16));
        chNameEdit.setBounds(l.removeFromTop(24));
        l.removeFromTop(8);

        chInLbl.setBounds(l.removeFromTop(16));
        chInLeftBox.setBounds(l.removeFromTop(24));
        l.removeFromTop(4);
        chInRightBox.setBounds(l.removeFromTop(24));
        l.removeFromTop(8);

        chOutLbl.setBounds(l.removeFromTop(16));
        chOutPairBox.setBounds(l.removeFromTop(24));
        l.removeFromTop(10);

        chDryFlipToggle.setBounds(l.removeFromTop(24));
        l.removeFromTop(4);
        chFeedTunerToggle.setBounds(l.removeFromTop(22));
        l.removeFromTop(8);

        chWetGainLbl.setBounds(l.removeFromTop(16));
        chWetGainSlider.setBounds(l.removeFromTop(24));
        l.removeFromTop(14);

        // Quick Always-On Input HPF controls
        chHpfToggle.setBounds(l.removeFromTop(24));
        l.removeFromTop(4);
        chHpfFreqSlider.setBounds(l.removeFromTop(24));
        l.removeFromTop(4);
        chHpfSlopeBox.setBounds(l.removeFromTop(24));
    }

    // --- Center Column (Visual Node Patchbay + Selected Node Inspector) ---
    {
        auto c = centerColBounds.reduced(12, 10);

        auto topBar = c.removeFromTop(28);
        patchTitle.setBounds(topBar.removeFromLeft(175));
        scanPluginsButton.setBounds(topBar.removeFromRight(76));
        topBar.removeFromRight(6);
        autoLayoutButton.setBounds(topBar.removeFromRight(92));
        topBar.removeFromRight(6);
        addPluginButton.setBounds(topBar.removeFromRight(130));
        topBar.removeFromRight(8);
        scanStatusLabel.setBounds(topBar);

        c.removeFromTop(8);

        const int inspectorH = 192;
        inspectorCardBounds = c.removeFromBottom(inspectorH);
        c.removeFromBottom(8);

        graphViewport.setBounds(c);
        patchGraph.updateCanvasSizeToFitNodes();

        // Layout Selected Node Inspector
        auto ins = inspectorCardBounds.reduced(12, 10);
        nodeInspectorTitle.setBounds(ins.removeFromTop(22));
        ins.removeFromTop(8);

        if (selectedNodeId == kNodeInputHpf)
        {
            nodeHpfToggle.setBounds(ins.removeFromTop(26));
            ins.removeFromTop(8);

            auto freqRow = ins.removeFromTop(28);
            nodeHpfFreqLbl.setBounds(freqRow.removeFromLeft(78));
            nodeHpfFreqSlider.setBounds(freqRow);
            ins.removeFromTop(8);

            auto bottomRow = ins.removeFromTop(26);
            nodeHpfSlopeLbl.setBounds(bottomRow.removeFromLeft(50));
            nodeHpfSlopeBox.setBounds(bottomRow.removeFromLeft(185));
            bottomRow.removeFromLeft(12);
            hpfPreset80.setBounds(bottomRow.removeFromLeft(56));
            bottomRow.removeFromLeft(4);
            hpfPreset100.setBounds(bottomRow.removeFromLeft(60));
            bottomRow.removeFromLeft(4);
            hpfPreset130.setBounds(bottomRow.removeFromLeft(60));
            bottomRow.removeFromLeft(4);
            hpfPreset180.setBounds(bottomRow.removeFromLeft(60));
        }
        else if (selectedNodeId.isEmpty() || selectedNodeId == kNodeDryIn || selectedNodeId == kNodeWetOut)
        {
            nodeInfoSummary.setBounds(ins);
        }
        else
        {
            // Row 1: Name | Open UI | Test Active | Auto 100% Wet | Remove
            auto r1 = ins.removeFromTop(26);
            nodeRemoveBtn.setBounds(r1.removeFromRight(68));
            r1.removeFromRight(6);
            if (nodeAutoWetBtn.isVisible())
            {
                nodeAutoWetBtn.setBounds(r1.removeFromRight(92));
                r1.removeFromRight(6);
            }
            if (nodeTestActiveBtn.isVisible())
            {
                nodeTestActiveBtn.setBounds(r1.removeFromRight(68));
                r1.removeFromRight(6);
            }
            nodeOpenUiBtn.setBounds(r1.removeFromRight(108));
            r1.removeFromRight(8);
            nodeNameEdit.setBounds(r1);
            ins.removeFromTop(8);

            // Row 2: Role | Default Off Mode (+ Reset Tails) | Wet Mode
            auto r2 = ins.removeFromTop(26);
            if (nodeCutoffBox.isVisible())
            {
                const int resetW = nodeResetTailsToggle.isVisible() ? 98 : 0;
                const int avail = r2.getWidth() - 12 - (resetW > 0 ? (resetW + 6) : 0);
                const int thirdW = std::max(90, avail / 3);
                nodeRoleBox.setBounds(r2.removeFromLeft(thirdW));
                r2.removeFromLeft(6);
                nodeCutoffBox.setBounds(r2.removeFromLeft(thirdW + 18));
                if (nodeResetTailsToggle.isVisible())
                {
                    r2.removeFromLeft(6);
                    nodeResetTailsToggle.setBounds(r2.removeFromLeft(resetW));
                }
                r2.removeFromLeft(6);
                nodeWetModeBox.setBounds(r2);
            }
            else
            {
                nodeRoleBox.setBounds(r2.removeFromLeft(std::max(160, r2.getWidth() / 3)));
            }
            ins.removeFromTop(8);

            // Row 3: Node Wet / Output Level
            auto r3 = ins.removeFromTop(24);
            nodeWetGainLbl.setBounds(r3.removeFromLeft(84));
            nodeWetGainSlider.setBounds(r3);
            ins.removeFromTop(8);

            // Row 4: Inline Pitch Shift (for Built-in Poly Pitch Shifter) OR Delay Tempo Sync
            if (nodePitchPresetBox.isVisible())
            {
                auto r4 = ins.removeFromTop(26);
                nodePitchLbl.setBounds(r4.removeFromLeft(40));
                const int presetW = juce::jlimit(124, 166, static_cast<int>(static_cast<float>(r4.getWidth()) * 0.30f));
                nodePitchPresetBox.setBounds(r4.removeFromLeft(presetW));
                r4.removeFromLeft(6);
                const int modeW = juce::jlimit(112, 136, static_cast<int>(static_cast<float>(r4.getWidth()) * 0.34f));
                nodePitchModeBox.setBounds(r4.removeFromRight(modeW));
                r4.removeFromRight(6);
                nodePitchSemiSlider.setBounds(r4);
            }
            else if (nodeDelayModeBox.isVisible())
            {
                auto r4 = ins.removeFromTop(26);
                nodeDelayModeBox.setBounds(r4.removeFromLeft(155));
                r4.removeFromLeft(6);
                if (nodeDelayFracBox.isVisible())
                {
                    nodeDelayFracBox.setBounds(r4.removeFromLeft(72));
                    r4.removeFromLeft(6);
                }
                if (nodeDelayFixedMsEdit.isVisible())
                {
                    nodeDelayFixedMsEdit.setBounds(r4.removeFromLeft(62));
                    r4.removeFromLeft(6);
                }
                if (nodeDelayParamBox.isVisible())
                {
                    nodeDelayParamBox.setBounds(r4.removeFromLeft(140));
                    r4.removeFromLeft(6);
                }
                nodeDelayInfoLbl.setBounds(r4);
            }
        }
    }

    // --- Right Column (FCB1010 Selector + Grouped Mapper) ---
    {
        auto r = rightColBounds.reduced(12, 10);
        miniFcbBoard.setBounds(r.removeFromTop(156));
        r.removeFromTop(6);
        midiMonitorLabel.setBounds(r.removeFromTop(20));
        r.removeFromTop(7);

        auto headRow = r.removeFromTop(24);
        midiLearnButton.setBounds(headRow.removeFromRight(136));
        mapperHeading.setBounds(headRow);
        r.removeFromTop(7);

        constexpr int kLblW = 96;
        constexpr int kRowH = 24;
        constexpr int kRowGap = 5;
        constexpr int kPadX = 8;
        constexpr int kPadY = 7;
        constexpr int kGroupGap = 8;

        auto layoutRow = [&](juce::Rectangle<int>& box, juce::Label& lbl, juce::Component& comp, int h = kRowH)
        {
            auto line = box.removeFromTop(h);
            lbl.setBounds(line.removeFromLeft(kLblW));
            comp.setBounds(line);
            box.removeFromTop(kRowGap);
        };

        // Group 1: Stage Name + Glow Color
        {
            const int groupH = kPadY * 2 + kRowH + kRowGap + 22;
            mapperGroupIdentityBounds = r.removeFromTop(groupH);
            auto inner = mapperGroupIdentityBounds.reduced(kPadX, kPadY);

            layoutRow(inner, labelLbl, labelEdit);

            auto colorLine = inner.removeFromTop(22);
            colorLbl.setBounds(colorLine.removeFromLeft(kLblW));
            for (auto* sw : colorSwatches)
            {
                sw->setBounds(colorLine.removeFromLeft(22).reduced(2));
                colorLine.removeFromLeft(4);
            }
            r.removeFromTop(kGroupGap);
        }

        // Group 2: MIDI Type + FCB Control / Note # / CC #
        {
            const int groupH = kPadY * 2 + kRowH + kRowGap + kRowH;
            mapperGroupMidiBounds = r.removeFromTop(groupH);
            auto inner = mapperGroupMidiBounds.reduced(kPadX, kPadY);

            layoutRow(inner, trigTypeLbl, trigTypeBox);

            auto line = inner.removeFromTop(kRowH);
            trigNumLbl.setBounds(line.removeFromLeft(kLblW));
            if (trigChBox.isVisible())
            {
                trigChBox.setBounds(line.removeFromLeft(72));
                line.removeFromLeft(6);
            }
            trigNumBox.setBounds(line);
            trigChLbl.setBounds(0, 0, 0, 0);
            r.removeFromTop(kGroupGap);
        }

        // Group 3: Action (or Expression Target Type) + everything below it
        {
            // Measure exact visible rows so the card wraps cleanly around active controls
            int contentH = kRowH; // Action / Target Type row is always first
            auto addRowHeight = [&](bool visible, int h = kRowH)
            {
                if (visible)
                    contentH += kRowGap + h;
            };

            if (selectedFcbItem < 10)
            {
                addRowHeight(switchModeBox.isVisible());
                addRowHeight(targetChBox.isVisible());
                addRowHeight(targetSlotBox.isVisible());
                addRowHeight(releaseModeBox.isVisible());
                addRowHeight(resetTailsToggle.isVisible(), 22);
                addRowHeight(fadeInToggle.isVisible());
                addRowHeight(fadeOutToggle.isVisible());
                addRowHeight(allOffModeBox.isVisible());
            }
            else
            {
                addRowHeight(targetChBox.isVisible());
                addRowHeight(targetSlotBox.isVisible());
                addRowHeight(expParamBox.isVisible());
                addRowHeight(resetTailsToggle.isVisible(), 22);
                addRowHeight(expMinSlider.isVisible());
                addRowHeight(expMaxSlider.isVisible());
                addRowHeight(expZeroThreshSlider.isVisible());
            }

            const int groupH = std::min(r.getHeight(), kPadY * 2 + contentH);
            mapperGroupActionBounds = r.removeFromTop(std::max(0, groupH));
            auto inner = mapperGroupActionBounds.reduced(kPadX, kPadY);

            if (selectedFcbItem < 10)
            {
                layoutRow(inner, actionLbl, actionBox);
                if (switchModeBox.isVisible())
                    layoutRow(inner, switchModeLbl, switchModeBox);
                if (targetChBox.isVisible())
                    layoutRow(inner, targetChLbl, targetChBox);
                if (targetSlotBox.isVisible())
                    layoutRow(inner, targetSlotLbl, targetSlotBox);
                if (releaseModeBox.isVisible())
                    layoutRow(inner, releaseModeLbl, releaseModeBox);
                if (resetTailsToggle.isVisible())
                {
                    auto line = inner.removeFromTop(22);
                    line.removeFromLeft(kLblW);
                    resetTailsToggle.setBounds(line);
                    inner.removeFromTop(kRowGap);
                }
                if (fadeInToggle.isVisible())
                {
                    auto line = inner.removeFromTop(kRowH);
                    fadeInToggle.setBounds(line.removeFromLeft(kLblW));
                    fadeInMsSlider.setBounds(line);
                    inner.removeFromTop(kRowGap);
                }
                if (fadeOutToggle.isVisible())
                {
                    auto line = inner.removeFromTop(kRowH);
                    fadeOutToggle.setBounds(line.removeFromLeft(kLblW));
                    fadeOutMsSlider.setBounds(line);
                    inner.removeFromTop(kRowGap);
                }
                if (allOffModeBox.isVisible())
                    layoutRow(inner, allOffModeLbl, allOffModeBox);
            }
            else
            {
                layoutRow(inner, expTargetTypeLbl, expTargetTypeBox);
                if (targetChBox.isVisible())
                    layoutRow(inner, targetChLbl, targetChBox);
                if (targetSlotBox.isVisible())
                    layoutRow(inner, targetSlotLbl, targetSlotBox);
                if (expParamBox.isVisible())
                    layoutRow(inner, expParamLbl, expParamBox);
                if (resetTailsToggle.isVisible())
                {
                    auto line = inner.removeFromTop(22);
                    line.removeFromLeft(kLblW);
                    resetTailsToggle.setBounds(line);
                    inner.removeFromTop(kRowGap);
                }
                if (expMinSlider.isVisible())
                    layoutRow(inner, expMinLbl, expMinSlider);
                if (expMaxSlider.isVisible())
                    layoutRow(inner, expMaxLbl, expMaxSlider);
                if (expZeroThreshSlider.isVisible())
                    layoutRow(inner, expZeroThreshLbl, expZeroThreshSlider);
            }
        }
    }
}

} // namespace brassboard
