#include "UI/ChannelNodeSidebar.h"
#include "Audio/HighPassFilterProcessor.h"
#include "Audio/PolyPitchShifterProcessor.h"
#include "UI/UiHelpers.h"
#include <algorithm>
#include <cmath>

namespace brassboard {

// ============================================================================
// Inner scrollable container drawing the two grouped cards & divider
// ============================================================================
class ChannelNodeSidebar::SidebarContent : public juce::Component
{
public:
    juce::Rectangle<int> channelGroupBounds;
    juce::Rectangle<int> nodeGroupBounds;
    int dividerY = -1;

    void paint(juce::Graphics& g) override
    {
        if (!channelGroupBounds.isEmpty())
        {
            g.setColour(theme::bgCard.withAlpha(0.75f));
            g.fillRoundedRectangle(channelGroupBounds.toFloat(), 8.0f);
            g.setColour(theme::borderSubtle.withAlpha(0.85f));
            g.drawRoundedRectangle(channelGroupBounds.toFloat().reduced(0.5f), 8.0f, 1.0f);
        }

        if (dividerY > 0)
        {
            g.setColour(theme::borderBright.withAlpha(0.45f));
            g.drawHorizontalLine(dividerY, 4.0f, static_cast<float>(getWidth() - 4));
        }

        if (!nodeGroupBounds.isEmpty())
        {
            g.setColour(theme::bgCard.withAlpha(0.92f));
            g.fillRoundedRectangle(nodeGroupBounds.toFloat(), 8.0f);
            g.setColour(theme::borderBright.withAlpha(0.65f));
            g.drawRoundedRectangle(nodeGroupBounds.toFloat().reduced(0.5f), 8.0f, 1.0f);
        }
    }
};

// ============================================================================
// ChannelNodeSidebar
// ============================================================================
ChannelNodeSidebar::ChannelNodeSidebar(AudioEngine& engine)
    : audioEngine(engine)
{
    content = std::make_unique<SidebarContent>();
    viewport.setViewedComponent(content.get(), false);
    viewport.setScrollBarsShown(true, false);
    addAndMakeVisible(viewport);

    auto addLeft = [this](juce::Component& c) { content->addAndMakeVisible(c); };

    // --- Section 1: Input Channels + Default Input HPF ---
    channelsTitle.setText("INPUT CHANNELS", juce::dontSendNotification);
    channelsTitle.setFont(theme::makeFont(11.5f, true));
    channelsTitle.setColour(juce::Label::textColourId, theme::textSecondary);
    addLeft(channelsTitle);

    addChannelButton.setColour(juce::TextButton::buttonColourId, theme::accentCyan.withAlpha(0.20f));
    addChannelButton.setColour(juce::TextButton::textColourOffId, theme::accentCyan);
    addChannelButton.onClick = [this]()
    {
        const auto newId = audioEngine.addInputChannel("Input " + juce::String(audioEngine.getActiveRigSetConfig().channels.size() + 1));
        if (onChannelAdded)
            onChannelAdded(newId);
    };
    addLeft(addChannelButton);

    removeChannelButton.onClick = [this]()
    {
        if (onRequestRemoveChannel)
            onRequestRemoveChannel(selectedChannelId);
    };
    addLeft(removeChannelButton);

    channelPicker.onChange = [this]()
    {
        if (suppressCallbacks) return;
        const int idx = channelPicker.getSelectedItemIndex();
        const auto& chs = audioEngine.getActiveRigSetConfig().channels;
        if (idx >= 0 && idx < static_cast<int>(chs.size()))
        {
            if (onChannelSelected)
                onChannelSelected(chs[static_cast<size_t>(idx)].id);
        }
    };
    addLeft(channelPicker);

    for (auto* lbl : { &chNameLbl, &chInLeftLbl, &chInRightLbl, &chOutLbl, &chWetGainLbl,
                       &nodeWetGainLbl, &nodeDelaySyncLbl })
    {
        lbl->setFont(theme::makeFont(11.0f, true));
        lbl->setColour(juce::Label::textColourId, theme::textSecondary);
        addLeft(*lbl);
    }

    chNameEdit.onTextChange = [this]() { if (!suppressCallbacks) commitChannelEdits(); };
    addLeft(chNameEdit);

    chInLeftBox.onChange = [this]() { if (!suppressCallbacks) commitChannelEdits(); };
    chInRightBox.onChange = [this]() { if (!suppressCallbacks) commitChannelEdits(); };
    chOutPairBox.onChange = [this]() { if (!suppressCallbacks) commitChannelEdits(); };
    addLeft(chInLeftBox);
    addLeft(chInRightBox);
    addLeft(chOutPairBox);

    chDryFlipToggle.onClick = [this]() { if (!suppressCallbacks) commitChannelEdits(); };
    chFeedTunerToggle.onClick = [this]() { if (!suppressCallbacks) commitChannelEdits(); };
    addLeft(chDryFlipToggle);
    addLeft(chFeedTunerToggle);

    chWetGainSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    chWetGainSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 56, 20);
    ui::configureGainDbSlider(chWetGainSlider, 0.0);
    chWetGainSlider.onValueChange = [this]() { if (!suppressCallbacks) commitChannelEdits(); };
    addLeft(chWetGainSlider);

    chHpfToggle.setColour(juce::ToggleButton::tickColourId, theme::accentAmber);
    chHpfToggle.setTooltip("Always-on pre-FX input High-Pass Filter built into DRY INPUT (post-tuner, pre-FX).");
    chHpfToggle.onClick = [this]() { if (!suppressCallbacks) commitDefaultHpfFromControls(); };
    addLeft(chHpfToggle);

    chHpfFreqSlider.setRange(20.0, 400.0, 1.0);
    chHpfFreqSlider.setSkewFactorFromMidPoint(100.0);
    chHpfFreqSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    chHpfFreqSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 52, 20);
    chHpfFreqSlider.setTextValueSuffix(" Hz");
    chHpfFreqSlider.onValueChange = [this]() { if (!suppressCallbacks) commitDefaultHpfFromControls(); };
    addLeft(chHpfFreqSlider);

    chHpfSlopeBox.addItem("24 dB/oct (Steep)", 1);
    chHpfSlopeBox.addItem("12 dB/oct (Gentle)", 2);
    chHpfSlopeBox.onChange = [this]() { if (!suppressCallbacks) commitDefaultHpfFromControls(); };
    addLeft(chHpfSlopeBox);

    // --- Section 2: Selected Node Host Settings ---
    nodeInspectorTitle.setText("SELECTED NODE", juce::dontSendNotification);
    nodeInspectorTitle.setFont(theme::makeFont(11.5f, true));
    nodeInspectorTitle.setColour(juce::Label::textColourId, theme::textSecondary);
    addLeft(nodeInspectorTitle);

    nodeFormatBadge.setFont(theme::makeFont(9.5f, true, true));
    nodeFormatBadge.setColour(juce::Label::textColourId, theme::accentCyan);
    nodeFormatBadge.setJustificationType(juce::Justification::centredRight);
    addLeft(nodeFormatBadge);

    nodeInfoSummary.setFont(theme::makeFont(11.5f, false));
    nodeInfoSummary.setColour(juce::Label::textColourId, theme::textSecondary);
    nodeInfoSummary.setJustificationType(juce::Justification::topLeft);
    addLeft(nodeInfoSummary);

    nodeNameEdit.setFont(theme::makeFont(13.0f, true));
    nodeNameEdit.onTextChange = [this]() { if (!suppressCallbacks) commitSelectedSlotEdits(); };
    addLeft(nodeNameEdit);

    nodeTestActiveBtn.setClickingTogglesState(true);
    nodeTestActiveBtn.onClick = [this]()
    {
        if (auto live = audioEngine.findLiveSlot(selectedChannelId, selectedNodeId))
            live->setEnabled(nodeTestActiveBtn.getToggleState());
    };
    addLeft(nodeTestActiveBtn);

    nodeAutoWetBtn.setTooltip("Automatically set plugin Mix=100% / Dry=0% where supported");
    nodeAutoWetBtn.onClick = [this]()
    {
        if (auto live = audioEngine.findLiveSlot(selectedChannelId, selectedNodeId))
            live->autoConfigureWetOnly();
    };
    addLeft(nodeAutoWetBtn);

    nodeRemoveBtn.setColour(juce::TextButton::buttonColourId, theme::accentRed.withAlpha(0.22f));
    nodeRemoveBtn.setColour(juce::TextButton::textColourOffId, juce::Colour(0xFFFCA5A5));
    nodeRemoveBtn.onClick = [this]()
    {
        if (onRequestRemoveSlot)
            onRequestRemoveSlot(selectedNodeId);
    };
    addLeft(nodeRemoveBtn);

    nodeWetGainSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    nodeWetGainSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 56, 20);
    ui::configureGainDbSlider(nodeWetGainSlider, 0.0);
    nodeWetGainSlider.onValueChange = [this]() { if (!suppressCallbacks) commitSelectedSlotEdits(); };
    addLeft(nodeWetGainSlider);

    nodeDelayModeBox.addItem("Delay Sync: Off", 1);
    nodeDelayModeBox.addItem("Host BPM Sync", 2);
    nodeDelayModeBox.addItem("Beat Fraction -> Param", 3);
    nodeDelayModeBox.addItem("Fixed ms -> Param", 4);
    nodeDelayModeBox.onChange = [this]()
    {
        if (suppressCallbacks) return;
        commitSelectedSlotEdits();
        rebuildNodeInspector();
    };
    addLeft(nodeDelayModeBox);

    for (int f = 0; f <= static_cast<int>(BeatFraction::TripletSixteenth); ++f)
        nodeDelayFracBox.addItem(beatFractionToString(static_cast<BeatFraction>(f)), f + 1);
    nodeDelayFracBox.onChange = [this]() { if (!suppressCallbacks) commitSelectedSlotEdits(); };
    addLeft(nodeDelayFracBox);

    nodeDelayFixedMsEdit.setInputRestrictions(6, "0123456789.");
    nodeDelayFixedMsEdit.onTextChange = [this]() { if (!suppressCallbacks) commitSelectedSlotEdits(); };
    addLeft(nodeDelayFixedMsEdit);

    nodeDelayParamBox.onChange = [this]() { if (!suppressCallbacks) commitSelectedSlotEdits(); };
    addLeft(nodeDelayParamBox);

    nodeDelayInfoLbl.setFont(theme::makeFont(10.5f, true, true));
    nodeDelayInfoLbl.setColour(juce::Label::textColourId, theme::accentAmber);
    nodeDelayInfoLbl.setJustificationType(juce::Justification::centredRight);
    addLeft(nodeDelayInfoLbl);
}

ChannelNodeSidebar::~ChannelNodeSidebar() = default;

InputChannelConfig* ChannelNodeSidebar::getSelectedChannelConfig()
{
    auto& rig = audioEngine.getMutableRigSetConfig();
    if (auto* ch = rig.findChannel(selectedChannelId))
        return ch;
    if (!rig.channels.empty())
    {
        selectedChannelId = rig.channels.front().id;
        return &rig.channels.front();
    }
    return nullptr;
}

void ChannelNodeSidebar::setSelection(const juce::String& channelId, const juce::String& nodeId)
{
    selectedChannelId = channelId;
    selectedNodeId = (nodeId == kNodeInputHpf) ? juce::String(kNodeDryIn) : nodeId;
}

void ChannelNodeSidebar::syncWetMasterSlider(float linearGain)
{
    suppressCallbacks = true;
    chWetGainSlider.setValue(gainToUiDb(linearGain), juce::dontSendNotification);
    chWetGainSlider.updateText();
    suppressCallbacks = false;
}

void ChannelNodeSidebar::syncDefaultHpfControls(bool enabled, float cutoffHz, int slopeDb)
{
    suppressCallbacks = true;
    chHpfToggle.setToggleState(enabled, juce::dontSendNotification);
    chHpfFreqSlider.setValue(juce::jlimit(20.0f, 400.0f, cutoffHz), juce::dontSendNotification);
    chHpfSlopeBox.setSelectedId(slopeDb == 12 ? 2 : 1, juce::dontSendNotification);
    chHpfFreqSlider.setAlpha(enabled ? 1.0f : 0.45f);
    chHpfSlopeBox.setAlpha(enabled ? 1.0f : 0.45f);
    suppressCallbacks = false;
}

void ChannelNodeSidebar::rebuildChannelControls()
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
        chInRightBox.addItem("R: " + nm, i + 2);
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
        chHpfFreqSlider.setAlpha(ch->hpfEnabled ? 1.0f : 0.45f);
        chHpfSlopeBox.setAlpha(ch->hpfEnabled ? 1.0f : 0.45f);
    }

    suppressCallbacks = false;
}

void ChannelNodeSidebar::commitChannelEdits()
{
    auto* ch = getSelectedChannelConfig();
    if (ch == nullptr)
        return;

    const juce::String prevName = ch->name;
    ch->name = chNameEdit.getText().trim();
    if (ch->name.isEmpty())
        ch->name = "Trumpet";
    ch->inputChannelLeft = std::max(0, chInLeftBox.getSelectedId() - 1);
    ch->inputChannelRight = (chInRightBox.getSelectedId() <= 1) ? -1 : (chInRightBox.getSelectedId() - 2);
    const int outPair = std::max(0, chOutPairBox.getSelectedId() - 1);
    ch->outputChannelLeft = outPair * 2;
    ch->outputChannelRight = outPair * 2 + 1;
    ch->removeDryPolarityFlip = chDryFlipToggle.getToggleState();
    ch->feedTuner = chFeedTunerToggle.getToggleState();
    ch->wetMasterGain = uiDbToGain(static_cast<float>(chWetGainSlider.getValue()));

    // Keep channelPicker label immediately in sync when renaming a channel
    const bool renamed = (ch->name != prevName);
    if (renamed)
    {
        const int selIdx = channelPicker.getSelectedItemIndex();
        if (selIdx >= 0)
            channelPicker.changeItemText(selIdx + 1, juce::String(selIdx + 1) + ": " + ch->name);
    }

    audioEngine.syncConfigParametersToRuntime();

    if (onChannelConfigChanged)
        onChannelConfigChanged();
    if (renamed && onChannelRenamed)
        onChannelRenamed();
}

void ChannelNodeSidebar::commitDefaultHpfFromControls()
{
    const bool enabled = chHpfToggle.getToggleState();
    const float hz = static_cast<float>(chHpfFreqSlider.getValue());
    const int slopeDb = (chHpfSlopeBox.getSelectedId() == 2) ? 12 : 24;

    chHpfFreqSlider.setAlpha(enabled ? 1.0f : 0.45f);
    chHpfSlopeBox.setAlpha(enabled ? 1.0f : 0.45f);

    if (onDefaultHpfChanged)
        onDefaultHpfChanged(enabled, hz, slopeDb);
}

void ChannelNodeSidebar::rebuildNodeInspector()
{
    suppressCallbacks = true;

    auto setSlotVis = [&](bool vis)
    {
        for (auto* c : std::initializer_list<juce::Component*>{
                 &nodeNameEdit, &nodeTestActiveBtn, &nodeAutoWetBtn, &nodeRemoveBtn,
                 &nodeWetGainLbl, &nodeWetGainSlider,
                 &nodeDelaySyncLbl, &nodeDelayModeBox, &nodeDelayFracBox,
                 &nodeDelayFixedMsEdit, &nodeDelayParamBox, &nodeDelayInfoLbl })
            c->setVisible(vis);
    };

    auto* ch = getSelectedChannelConfig();
    if (ch == nullptr)
    {
        setSlotVis(false);
        nodeInfoSummary.setVisible(false);
        nodeFormatBadge.setText("", juce::dontSendNotification);
        suppressCallbacks = false;
        layoutContent();
        return;
    }

    if (selectedNodeId == kNodeInputHpf)
        selectedNodeId = kNodeDryIn;

    if (selectedNodeId.isEmpty())
    {
        nodeInspectorTitle.setText("SELECTED NODE", juce::dontSendNotification);
        nodeFormatBadge.setText("NONE", juce::dontSendNotification);
        nodeFormatBadge.setColour(juce::Label::textColourId, theme::textMuted);
        setSlotVis(false);
        nodeInfoSummary.setVisible(true);
        nodeInfoSummary.setText(
            "No FX node is assigned to the selected pedal. Choose a Target FX Node on the right, "
            "or click any node in the Patch Graph to inspect it.",
            juce::dontSendNotification);
    }
    else if (selectedNodeId == kNodeDryIn)
    {
        nodeInspectorTitle.setText("SELECTED NODE", juce::dontSendNotification);
        nodeFormatBadge.setText("DRY INPUT", juce::dontSendNotification);
        nodeFormatBadge.setColour(juce::Label::textColourId, theme::accentGreen);
        setSlotVis(false);
        nodeInfoSummary.setVisible(true);
        nodeInfoSummary.setText(
            "Captures hardware mic audio, taps the zero-latency Stage Tuner, and runs your Default Input High-Pass "
            "(toggled in Input Channels above) before feeding wired FX nodes.",
            juce::dontSendNotification);
    }
    else if (selectedNodeId == kNodeWetOut)
    {
        nodeInspectorTitle.setText("SELECTED NODE", juce::dontSendNotification);
        nodeFormatBadge.setText("WET OUTPUT", juce::dontSendNotification);
        nodeFormatBadge.setColour(juce::Label::textColourId, theme::accentCyan);
        setSlotVis(false);
        nodeInfoSummary.setVisible(true);
        nodeInfoSummary.setText(
            "Sums all wet FX cables wired into it and sends 100% wet audio to your output pair "
            "(blend with zero-latency Clarett direct dry, or toggle AUDITION DRY in the top bar).",
            juce::dontSendNotification);
    }
    else
    {
        FxSlotConfig* slotCfg = ch->findSlot(selectedNodeId);
        if (slotCfg == nullptr)
        {
            selectedNodeId = kNodeDryIn;
            suppressCallbacks = false;
            rebuildNodeInspector();
            return;
        }

        const bool isAlwaysOn = slotCfg->alwaysOnUtility;
        const bool isBuiltin = (slotCfg->pluginDesc.pluginFormatName == "Built-in");
        auto liveSlot = audioEngine.findLiveSlot(selectedChannelId, selectedNodeId);
        const bool isPitchNode = liveSlot && (dynamic_cast<PolyPitchShifterProcessor*>(liveSlot->getProcessor()) != nullptr);
        const bool isHpfNode = liveSlot && (dynamic_cast<HighPassFilterProcessor*>(liveSlot->getProcessor()) != nullptr);

        const auto vis = ui::resolveSlotVisualAssignment(
            *slotCfg, liveSlot,
            audioEngine.getFcbPedalsSnapshot(),
            audioEngine.getExpressionPedalsSnapshot());

        nodeInspectorTitle.setText("SELECTED NODE", juce::dontSendNotification);
        nodeFormatBadge.setText(slotCfg->pluginDesc.pluginFormatName.toUpperCase(), juce::dontSendNotification);
        nodeFormatBadge.setColour(juce::Label::textColourId, vis.accent);

        nodeInfoSummary.setVisible(false);
        setSlotVis(true);

        nodeNameEdit.setText(slotCfg->displayName, juce::dontSendNotification);
        nodeWetGainSlider.setValue(gainToUiDb(slotCfg->wetGain), juce::dontSendNotification);
        nodeWetGainSlider.updateText();

        nodeTestActiveBtn.setVisible(!isAlwaysOn);
        nodeAutoWetBtn.setVisible(!isBuiltin);

        const bool showDelaySync = (!isBuiltin && !isPitchNode && !isHpfNode);
        nodeDelaySyncLbl.setVisible(showDelaySync);
        nodeDelayModeBox.setVisible(showDelaySync);

        if (showDelaySync)
        {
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
            nodeDelayFracBox.setVisible(dMode == DelaySyncMode::HostBpmSync || dMode == DelaySyncMode::BeatFractionParam);
            nodeDelayFixedMsEdit.setVisible(dMode == DelaySyncMode::FixedMsParam);
            nodeDelayParamBox.setVisible(dMode == DelaySyncMode::BeatFractionParam || dMode == DelaySyncMode::FixedMsParam);
            nodeDelayInfoLbl.setVisible(dMode != DelaySyncMode::Off);
        }
        else
        {
            nodeDelayFracBox.setVisible(false);
            nodeDelayFixedMsEdit.setVisible(false);
            nodeDelayParamBox.setVisible(false);
            nodeDelayInfoLbl.setVisible(false);
        }
    }

    suppressCallbacks = false;
    layoutContent();
}

void ChannelNodeSidebar::commitSelectedSlotEdits()
{
    auto* ch = getSelectedChannelConfig();
    if (ch == nullptr)
        return;

    bool renamed = false;
    if (auto* s = ch->findSlot(selectedNodeId))
    {
        const juce::String newName = nodeNameEdit.getText().trim();
        renamed = (newName != s->displayName);
        s->displayName = newName;
        s->wetGain = uiDbToGain(static_cast<float>(nodeWetGainSlider.getValue()));
        if (nodeDelayModeBox.isVisible())
        {
            s->delaySync.mode = static_cast<DelaySyncMode>(std::max(0, nodeDelayModeBox.getSelectedId() - 1));
            s->delaySync.fraction = static_cast<BeatFraction>(std::max(0, nodeDelayFracBox.getSelectedId() - 1));
            s->delaySync.fixedMs = juce::jlimit(1.0, 5000.0, nodeDelayFixedMsEdit.getText().getDoubleValue());
            s->delaySync.targetParamIndex = nodeDelayParamBox.getSelectedId() - 2;
            s->delaySync.targetParamName = nodeDelayParamBox.getText();
        }
    }

    audioEngine.syncConfigParametersToRuntime();

    if (onSlotConfigChanged)
        onSlotConfigChanged();
    if (renamed && onSlotRenamed)
        onSlotRenamed();
}

void ChannelNodeSidebar::tickUi()
{
    if (selectedNodeId.isEmpty() || selectedNodeId == kNodeDryIn || selectedNodeId == kNodeInputHpf || selectedNodeId == kNodeWetOut)
        return;

    if (auto live = audioEngine.findLiveSlot(selectedChannelId, selectedNodeId))
    {
        const bool active = live->isEnabled();
        if (nodeTestActiveBtn.getToggleState() != active)
            nodeTestActiveBtn.setToggleState(active, juce::dontSendNotification);
        nodeTestActiveBtn.setButtonText(active ? "ACTIVE" : (live->isTailAudiblyRinging() ? "TAILS" : "OFF"));
        nodeTestActiveBtn.setColour(juce::TextButton::buttonOnColourId, theme::accentGreen.withAlpha(0.32f));
    }

    if (nodeDelayModeBox.isVisible())
    {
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

void ChannelNodeSidebar::layoutContent()
{
    const int availW = std::max(180, viewport.getMaximumVisibleWidth());
    const int minH = std::max(1, viewport.getHeight());

    constexpr int kPad = 8;
    constexpr int kLblW = 44;
    constexpr int kRowH = 22;
    constexpr int kGap = 4;

    int y = 0;

    // --- Section 1: Input Channels card ---
    const int chCardTop = y;
    int cy = chCardTop + kPad;
    const int innerX = kPad;
    const int innerW = availW - kPad * 2;

    auto placeFull = [&](juce::Component& c, int h)
    {
        c.setBounds(innerX, cy, innerW, h);
        cy += h + kGap;
    };
    auto placeRow = [&](juce::Label& lbl, juce::Component& comp, int h = kRowH)
    {
        lbl.setBounds(innerX, cy, kLblW, h);
        comp.setBounds(innerX + kLblW, cy, innerW - kLblW, h);
        cy += h + kGap;
    };

    {
        auto hRow = juce::Rectangle<int>(innerX, cy, innerW, 22);
        removeChannelButton.setBounds(hRow.removeFromRight(36));
        hRow.removeFromRight(4);
        addChannelButton.setBounds(hRow.removeFromRight(50));
        hRow.removeFromRight(4);
        channelsTitle.setBounds(hRow);
        cy += 22 + 5;
    }

    placeFull(channelPicker, 24);
    placeRow(chNameLbl, chNameEdit, 22);
    placeRow(chInLeftLbl, chInLeftBox, 22);
    placeRow(chInRightLbl, chInRightBox, 22);
    placeRow(chOutLbl, chOutPairBox, 22);

    cy += 2;
    placeFull(chDryFlipToggle, 20);
    placeFull(chFeedTunerToggle, 20);
    placeRow(chWetGainLbl, chWetGainSlider, 22);

    cy += 3;
    placeFull(chHpfToggle, 20);
    placeFull(chHpfFreqSlider, 22);
    placeFull(chHpfSlopeBox, 22);

    const int chCardBottom = cy - kGap + kPad;
    content->channelGroupBounds = { 0, chCardTop, availW, chCardBottom - chCardTop };
    content->dividerY = chCardBottom + 6;
    y = chCardBottom + 12;

    // --- Section 2: Selected Node Settings card ---
    const int nodeCardTop = y;
    cy = nodeCardTop + kPad;

    {
        auto hRow = juce::Rectangle<int>(innerX, cy, innerW, 18);
        nodeFormatBadge.setBounds(hRow.removeFromRight(84));
        nodeInspectorTitle.setBounds(hRow);
        cy += 18 + 6;
    }

    if (nodeInfoSummary.isVisible())
    {
        nodeInfoSummary.setBounds(innerX, cy, innerW, 74);
        cy += 74 + 6;
    }
    else if (nodeNameEdit.isVisible())
    {
        placeFull(nodeNameEdit, 24);

        {
            auto btnRow = juce::Rectangle<int>(innerX, cy, innerW, 24);
            nodeRemoveBtn.setBounds(btnRow.removeFromRight(58));
            if (nodeAutoWetBtn.isVisible())
            {
                btnRow.removeFromRight(4);
                if (nodeTestActiveBtn.isVisible())
                    nodeAutoWetBtn.setBounds(btnRow.removeFromRight(66));
                else
                    nodeAutoWetBtn.setBounds(btnRow);
            }
            if (nodeTestActiveBtn.isVisible())
            {
                btnRow.removeFromRight(4);
                nodeTestActiveBtn.setBounds(btnRow);
            }
            cy += 24 + 6;
        }

        placeRow(nodeWetGainLbl, nodeWetGainSlider, 22);

        if (nodeDelayModeBox.isVisible())
        {
            cy += 3;
            auto dHead = juce::Rectangle<int>(innerX, cy, innerW, 16);
            if (nodeDelayInfoLbl.isVisible())
                nodeDelayInfoLbl.setBounds(dHead.removeFromRight(92));
            nodeDelaySyncLbl.setBounds(dHead);
            cy += 16 + 3;

            placeFull(nodeDelayModeBox, 22);

            if (nodeDelayFracBox.isVisible())
                placeFull(nodeDelayFracBox, 22);
            if (nodeDelayFixedMsEdit.isVisible())
                placeFull(nodeDelayFixedMsEdit, 22);
            if (nodeDelayParamBox.isVisible())
                placeFull(nodeDelayParamBox, 22);
        }
    }

    const int nodeCardBottom = cy - kGap + kPad;
    content->nodeGroupBounds = { 0, nodeCardTop, availW, std::max(54, nodeCardBottom - nodeCardTop) };

    const int totalContentH = std::max(minH, content->nodeGroupBounds.getBottom() + 2);
    content->setSize(availW, totalContentH);
    content->repaint();
}

void ChannelNodeSidebar::paint(juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    g.setColour(theme::bgPanel);
    g.fillRoundedRectangle(r, 12.0f);
    g.setColour(theme::borderSubtle);
    g.drawRoundedRectangle(r.reduced(0.5f), 12.0f, 1.0f);
}

void ChannelNodeSidebar::resized()
{
    viewport.setBounds(getLocalBounds().reduced(8, 8));
    layoutContent();
    // Second pass if scrollbar appeared/disappeared so inner width stays pixel-accurate
    layoutContent();
}

} // namespace brassboard
