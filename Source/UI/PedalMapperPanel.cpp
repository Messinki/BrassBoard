#include "UI/PedalMapperPanel.h"
#include "UI/UiHelpers.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace brassboard {

PedalMapperPanel::PedalMapperPanel(AudioEngine& engine, MidiRouter& midi)
    : audioEngine(engine),
      midiRouter(midi),
      miniFcbBoard(engine, FcbBoardComponent::InteractionMode::Select)
{
    for (auto* lbl : { &labelLbl, &colorLbl, &trigTypeLbl, &trigNumLbl,
                       &switchModeLbl, &actionLbl, &targetChLbl, &targetSlotLbl,
                       &allOffModeLbl,
                       &expTargetTypeLbl, &expParamLbl, &expMinLbl, &expMaxLbl, &expZeroThreshLbl })
    {
        lbl->setFont(theme::makeFont(11.5f, true));
        lbl->setColour(juce::Label::textColourId, theme::textSecondary);
        addAndMakeVisible(*lbl);
    }

    miniFcbBoard.onItemSelectedForEdit = [this](int idx) { selectItem(idx); };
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
            if (onPedalMappingChanged)
                onPedalMappingChanged();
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
        juce::Component::SafePointer<PedalMapperPanel> safeThis(this);
        midiRouter.startMidiLearn(expectCC, [safeThis, targetItem](const MidiTrigger& learned)
        {
            if (safeThis == nullptr)
                return;

            if (targetItem < 10)
            {
                auto p = safeThis->audioEngine.getFcbPedalsSnapshot()[static_cast<size_t>(targetItem)];
                p.trigger = learned;
                safeThis->audioEngine.setFcbPedalConfig(targetItem, p);
            }
            else
            {
                auto e = safeThis->audioEngine.getExpressionPedalsSnapshot()[static_cast<size_t>(targetItem - 10)];
                e.trigger = learned;
                safeThis->audioEngine.setExpressionPedalConfig(targetItem - 10, e);
            }
            safeThis->midiLearnButton.setButtonText("MIDI LEARN");
            safeThis->rebuildMapper();
            safeThis->miniFcbBoard.repaint();
        });
    };
    addAndMakeVisible(midiLearnButton);

    trigTypeBox.onChange = [this]()
    {
        if (suppressCallbacks) return;
        commitFcbEdits(true);
        rebuildMapper();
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
    actionBox.addItem("Control Input Volume", 2);
    actionBox.addItem("Control Output Volume", 3);
    actionBox.addItem("Tap Tempo (Master BPM)", 4);
    actionBox.addItem("All FX Off / Hard Cut", 5);
    actionBox.onChange = [this]()
    {
        if (suppressCallbacks) return;
        commitFcbEdits();
        rebuildMapper();
        if (onSyncNodeSelectionToPedal)
            onSyncNodeSelectionToPedal(selectedFcbItem);
    };
    addAndMakeVisible(actionBox);

    targetChBox.onChange = [this]()
    {
        if (suppressCallbacks) return;
        // Pass targetChannelChanged=true so we clear targetSlotId instead of indexing the new channel with an old slot index!
        commitFcbEdits(false, false, true);
        rebuildMapper();
        if (onSyncNodeSelectionToPedal)
            onSyncNodeSelectionToPedal(selectedFcbItem);
    };
    addAndMakeVisible(targetChBox);

    targetSlotBox.onChange = [this]()
    {
        if (suppressCallbacks) return;
        commitFcbEdits();
        if (selectedFcbItem >= 10)
            rebuildMapper();
        if (onSyncNodeSelectionToPedal)
            onSyncNodeSelectionToPedal(selectedFcbItem);
    };
    addAndMakeVisible(targetSlotBox);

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
    expTargetTypeBox.addItem("Control Input Volume",       static_cast<int>(ExpressionTargetType::SlotSendGain) + 1);
    expTargetTypeBox.addItem("Control Output Volume",      static_cast<int>(ExpressionTargetType::SlotWetGain) + 1);
    expTargetTypeBox.addItem("Plugin Parameter (AU/VST3)", static_cast<int>(ExpressionTargetType::PluginParameter) + 1);
    expTargetTypeBox.onChange = [this]()
    {
        if (suppressCallbacks) return;
        commitFcbEdits(false, true);
        rebuildMapper();
        if (onSyncNodeSelectionToPedal)
            onSyncNodeSelectionToPedal(selectedFcbItem);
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
}

PedalMapperPanel::~PedalMapperPanel()
{
    midiRouter.cancelMidiLearn();
}

void PedalMapperPanel::cancelMidiLearn()
{
    midiRouter.cancelMidiLearn();
    midiLearnButton.setButtonText("MIDI LEARN");
}

void PedalMapperPanel::configureExpressionRangeSliders(ExpressionTargetType targetType)
{
    if (isGainExpressionTarget(targetType))
    {
        ui::configureGainDbSlider(expMinSlider, static_cast<double>(kGainSilenceDb));
        ui::configureGainDbSlider(expMaxSlider, 0.0);
    }
    else
    {
        ui::configurePercentSlider(expMinSlider, 0.0);
        ui::configurePercentSlider(expMaxSlider, 1.0);
    }
}

void PedalMapperPanel::selectItem(int itemIndex, bool clearNotice, bool emitSyncNode)
{
    cancelMidiLearn();
    if (clearNotice)
        clearMultiPedalNotice();
    selectedFcbItem = (itemIndex < 0) ? -1 : juce::jlimit(0, 11, itemIndex);
    miniFcbBoard.setSelectedItem(selectedFcbItem);
    rebuildMapper();
    if (emitSyncNode && selectedFcbItem >= 0 && onSyncNodeSelectionToPedal)
        onSyncNodeSelectionToPedal(selectedFcbItem);
}

void PedalMapperPanel::showMultiPedalNotice(const juce::String& text)
{
    multiPedalNoticeText = text;
    multiPedalNoticeExpiresMs = juce::Time::getMillisecondCounterHiRes() + 3400.0;
    repaint();
}

void PedalMapperPanel::clearMultiPedalNotice()
{
    if (multiPedalNoticeText.isNotEmpty())
    {
        multiPedalNoticeText.clear();
        multiPedalNoticeExpiresMs = 0.0;
        repaint();
    }
}

void PedalMapperPanel::syncSelectionToNode(const juce::String& channelId, const juce::String& nodeId)
{
    selectedChannelId = channelId;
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
                (p.targetChannelId.isEmpty() || p.targetChannelId == channelId))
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
        const bool chMatch = exp.targetChannelId.isEmpty() || exp.targetChannelId == channelId;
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
        selectItem(-1, true, false);
    }
    else if (matches.size() == 1)
    {
        selectItem(matches.front(), true, false);
    }
    else
    {
        selectItem(matches.front(), false, false);
        showMultiPedalNotice("Multiple pedals (" + matchNames.joinIntoString(", ")
                             + ") - selected " + matchNames[0]);
    }
}

void PedalMapperPanel::setMapperControlsEnabled(bool enabled)
{
    const float alpha = enabled ? 1.0f : 0.35f;
    for (auto* c : std::initializer_list<juce::Component*>{
             &midiLearnButton, &labelLbl, &labelEdit, &colorLbl,
             &trigTypeLbl, &trigTypeBox, &trigChBox, &trigNumLbl, &trigNumBox,
             &switchModeLbl, &switchModeBox, &actionLbl, &actionBox,
             &targetChLbl, &targetChBox, &targetSlotLbl, &targetSlotBox,
             &resetTailsToggle,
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

void PedalMapperPanel::populateTargetSlotCombo(const juce::String& channelId, const juce::String& selectedSlotId)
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

void PedalMapperPanel::populateExpressionParamCombo(const juce::String& channelId, const juce::String& slotId, int selectedParamIndex)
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

void PedalMapperPanel::populateTriggerTypeAndControlCombos(bool isExp, const MidiTrigger& trig)
{
    const auto activeTpl = midiRouter.getActiveTemplate();

    trigTypeBox.clear(juce::dontSendNotification);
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

void PedalMapperPanel::rebuildMapper()
{
    suppressCallbacks = true;

    const bool hasSelection = (selectedFcbItem >= 0 && selectedFcbItem <= 11);
    const bool isExp = (selectedFcbItem >= 10);

    targetChBox.clear(juce::dontSendNotification);
    const auto& chs = audioEngine.getActiveRigSetConfig().channels;
    for (int i = 0; i < static_cast<int>(chs.size()); ++i)
        targetChBox.addItem(chs[static_cast<size_t>(i)].name, i + 1);

    for (auto* c : std::initializer_list<juce::Component*>{ &switchModeLbl, &switchModeBox, &actionLbl, &actionBox, &fadeInToggle, &fadeInMsSlider, &fadeOutToggle, &fadeOutMsSlider, &allOffModeLbl, &allOffModeBox })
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

        int actionComboId = 1;
        if (p.action == PedalActionType::ToggleFxSlot)
            actionComboId = (p.releaseCutoffMode == CutoffMode::HardCutoffFlush) ? 3 : 2;
        else if (p.action == PedalActionType::TapTempo)
            actionComboId = 4;
        else if (p.action == PedalActionType::AllFxOff)
            actionComboId = 5;
        actionBox.setSelectedId(actionComboId, juce::dontSendNotification);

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
        const bool showTargetCh = (p.action == PedalActionType::ToggleFxSlot || p.action == PedalActionType::Unassigned);
        const bool showGateReset = showTarget && (p.releaseCutoffMode == CutoffMode::HardCutoffFlush);
        const bool showAllOff = (p.action == PedalActionType::AllFxOff);

        targetChLbl.setVisible(showTargetCh);
        targetChBox.setVisible(showTargetCh);
        switchModeLbl.setVisible(showTarget);
        switchModeBox.setVisible(showTarget);
        targetSlotLbl.setVisible(showTarget);
        targetSlotBox.setVisible(showTarget);
        resetTailsToggle.setVisible(showGateReset);
        fadeInToggle.setVisible(showTarget);
        fadeInMsSlider.setVisible(showTarget);
        fadeOutToggle.setVisible(showTarget);
        fadeOutMsSlider.setVisible(showTarget);

        allOffModeLbl.setVisible(showAllOff);
        allOffModeBox.setVisible(showAllOff);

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

        const bool needSlot     = (e.targetType == ExpressionTargetType::SlotSendGain
                                || e.targetType == ExpressionTargetType::SlotWetGain
                                || e.targetType == ExpressionTargetType::PluginParameter);
        const bool needParam    = (e.targetType == ExpressionTargetType::PluginParameter);
        const bool showExpReset = (e.targetType == ExpressionTargetType::SlotWetGain);
        const bool showRange    = (e.targetType != ExpressionTargetType::Unassigned);

        targetChLbl.setVisible(true);
        targetChBox.setVisible(true);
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
    repaint();
}

void PedalMapperPanel::commitFcbEdits(bool triggerTypeChanged,
                                      bool expTargetTypeChanged,
                                      bool targetChannelChanged)
{
    if (selectedFcbItem < 0 || selectedFcbItem > 11)
        return;

    const auto& chs = audioEngine.getActiveRigSetConfig().channels;
    juce::String chosenChId;
    const int chIdx = targetChBox.getSelectedItemIndex();
    if (chIdx >= 0 && chIdx < static_cast<int>(chs.size()))
        chosenChId = chs[static_cast<size_t>(chIdx)].id;

    // When Target Channel changes, clear targetSlotId cleanly rather than reading the stale slot index from the previous channel!
    juce::String chosenSlotId;
    if (!targetChannelChanged)
    {
        const int slotItemIdx = targetSlotBox.getSelectedId() - 2;
        if (slotItemIdx >= 0 && chIdx >= 0 && chIdx < static_cast<int>(chs.size()))
        {
            const auto& chain = chs[static_cast<size_t>(chIdx)].fxChain;
            if (slotItemIdx < static_cast<int>(chain.size()))
                chosenSlotId = chain[static_cast<size_t>(slotItemIdx)].id;
        }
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

        const int actId = actionBox.getSelectedId();
        if (actId == 2)
        {
            p.action = PedalActionType::ToggleFxSlot;
            p.releaseCutoffMode = CutoffMode::InputGateTails;
        }
        else if (actId == 3)
        {
            p.action = PedalActionType::ToggleFxSlot;
            p.releaseCutoffMode = CutoffMode::HardCutoffFlush;
        }
        else if (actId == 4)
        {
            p.action = PedalActionType::TapTempo;
        }
        else if (actId == 5)
        {
            p.action = PedalActionType::AllFxOff;
        }
        else
        {
            p.action = PedalActionType::Unassigned;
        }

        p.targetChannelId = chosenChId;
        p.targetSlotId = chosenSlotId;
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
        const auto prevSlotId = e.targetSlotId;
        const auto newTargetType = static_cast<ExpressionTargetType>(std::max(0, expTargetTypeBox.getSelectedId() - 1));

        e.label = labelEdit.getText().trim();
        updateTriggerFromUi(e.trigger, (eIdx == 0) ? "Expr A" : "Expr B");
        if (e.trigger.type != MidiTriggerType::BoardTemplate)
            e.trigger.type = MidiTriggerType::CC;
        e.targetType = newTargetType;
        e.targetChannelId = chosenChId;
        e.targetSlotId = chosenSlotId;
        if (targetChannelChanged || chosenSlotId != prevSlotId)
        {
            e.targetParamIndex = -1;
            e.targetParamName.clear();
        }
        else
        {
            e.targetParamIndex = expParamBox.getSelectedId() - 2;
            e.targetParamName = expParamBox.getText();
        }

        const bool prevWasGain = isGainExpressionTarget(prevTargetType);
        const bool newIsGain   = isGainExpressionTarget(newTargetType);

        if (expTargetTypeChanged && prevWasGain != newIsGain)
        {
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
    if (onPedalMappingChanged)
        onPedalMappingChanged();
}

void PedalMapperPanel::tickUi()
{
    midiMonitorLabel.setText("  MIDI IN: " + midiRouter.getLastMidiMessageSummary(), juce::dontSendNotification);
    miniFcbBoard.repaint();

    if (multiPedalNoticeText.isNotEmpty())
    {
        const double remaining = multiPedalNoticeExpiresMs - juce::Time::getMillisecondCounterHiRes();
        if (remaining <= 0.0)
            clearMultiPedalNotice();
        else if (remaining < 700.0)
            repaint();
    }
}

void PedalMapperPanel::paint(juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    g.setColour(theme::bgPanel);
    g.fillRoundedRectangle(r, 12.0f);
    g.setColour(theme::borderSubtle);
    g.drawRoundedRectangle(r.reduced(0.5f), 12.0f, 1.0f);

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

void PedalMapperPanel::paintOverChildren(juce::Graphics& g)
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

void PedalMapperPanel::resized()
{
    auto r = getLocalBounds().reduced(12, 10);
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
        r.removeFromTop(kGroupGap);
    }

    // Group 3: Target Channel ABOVE Action + behavior controls
    {
        int visibleRowCount = 0;
        int contentH = 0;
        auto addRowHeight = [&](bool visible, int h = kRowH)
        {
            if (!visible)
                return;
            if (visibleRowCount > 0)
                contentH += kRowGap;
            contentH += h;
            ++visibleRowCount;
        };

        if (selectedFcbItem < 10)
        {
            addRowHeight(targetChBox.isVisible());
            addRowHeight(actionBox.isVisible());
            addRowHeight(switchModeBox.isVisible());
            addRowHeight(targetSlotBox.isVisible());
            addRowHeight(resetTailsToggle.isVisible(), 22);
            addRowHeight(fadeInToggle.isVisible());
            addRowHeight(fadeOutToggle.isVisible());
            addRowHeight(allOffModeBox.isVisible());
        }
        else
        {
            addRowHeight(targetChBox.isVisible());
            addRowHeight(expTargetTypeBox.isVisible());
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
            if (targetChBox.isVisible())
                layoutRow(inner, targetChLbl, targetChBox);
            layoutRow(inner, actionLbl, actionBox);
            if (switchModeBox.isVisible())
                layoutRow(inner, switchModeLbl, switchModeBox);
            if (targetSlotBox.isVisible())
                layoutRow(inner, targetSlotLbl, targetSlotBox);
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
            if (targetChBox.isVisible())
                layoutRow(inner, targetChLbl, targetChBox);
            layoutRow(inner, expTargetTypeLbl, expTargetTypeBox);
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

} // namespace brassboard
