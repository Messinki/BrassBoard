#include "UI/FcbBoardComponent.h"
#include "Audio/PolyPitchShifterProcessor.h"
#include <cmath>

namespace brassboard {

FcbBoardComponent::FcbBoardComponent(AudioEngine& engine, InteractionMode mode)
    : audioEngine(engine), interactionMode(mode)
{
}

void FcbBoardComponent::setInteractionMode(InteractionMode mode)
{
    interactionMode = mode;
    repaint();
}

void FcbBoardComponent::setSelectedItem(int itemIndex)
{
    selectedItem = (itemIndex < 0) ? -1 : juce::jlimit(0, 11, itemIndex);
    repaint();
}

void FcbBoardComponent::resized()
{
    const auto outer = getLocalBounds().toFloat().reduced(4.0f);
    headerStripBounds = outer.reduced(10.0f, 5.0f).removeFromTop(24.0f);

    const auto inner = outer.withTrimmedTop(28.0f).reduced(10.0f, 8.0f);

    const bool isPerform = (interactionMode == InteractionMode::Perform);
    const float gap = isPerform ? 12.0f : 6.0f;
    const float expSectionW = isPerform
        ? std::max(148.0f, inner.getWidth() * 0.22f)
        : std::max(112.0f, inner.getWidth() * 0.24f);
    auto pedalGrid = inner.withTrimmedRight(expSectionW + gap * 1.4f);
    auto expArea = inner.withLeft(pedalGrid.getRight() + gap * 1.4f);

    const float rowH = (pedalGrid.getHeight() - gap) * 0.5f;
    if (isPerform)
    {
        // Physical Behringer FCB1010 staggered layout in Performance Mode:
        // Top row (6..10) is shifted right by half a button pitch relative to bottom row (1..5),
        // spanning 5.5 button widths + 4.5 gaps end-to-end so 6..9 sit centered halfway between 1..5.
        const float colW = (pedalGrid.getWidth() - gap * 4.5f) / 5.5f;
        const float halfStep = 0.5f * (colW + gap);

        for (int col = 0; col < 5; ++col)
        {
            const float bottomX = pedalGrid.getX() + static_cast<float>(col) * (colW + gap);
            const float topX    = bottomX + halfStep;
            pedalBounds[static_cast<size_t>(5 + col)] = { topX,    pedalGrid.getY(),              colW, rowH };
            pedalBounds[static_cast<size_t>(col)]     = { bottomX, pedalGrid.getY() + rowH + gap, colW, rowH };
        }
    }
    else
    {
        // Compact aligned 5x2 grid in Edit Rig mini pedalboard selector
        const float colW = (pedalGrid.getWidth() - gap * 4.0f) / 5.0f;
        for (int col = 0; col < 5; ++col)
        {
            const float x = pedalGrid.getX() + static_cast<float>(col) * (colW + gap);
            pedalBounds[static_cast<size_t>(5 + col)] = { x, pedalGrid.getY(),              colW, rowH };
            pedalBounds[static_cast<size_t>(col)]     = { x, pedalGrid.getY() + rowH + gap, colW, rowH };
        }
    }

    const float expW = (expArea.getWidth() - gap) * 0.5f;
    expBounds[0] = { expArea.getX(), expArea.getY(), expW, expArea.getHeight() };
    expBounds[1] = { expArea.getX() + expW + gap, expArea.getY(), expW, expArea.getHeight() };
}

int FcbBoardComponent::hitTestPedal(juce::Point<float> pt) const
{
    for (int i = 0; i < 10; ++i)
        if (pedalBounds[static_cast<size_t>(i)].contains(pt))
            return i;
    return -1;
}

int FcbBoardComponent::hitTestExpression(juce::Point<float> pt) const
{
    for (int i = 0; i < 2; ++i)
        if (expBounds[static_cast<size_t>(i)].contains(pt))
            return i;
    return -1;
}

void FcbBoardComponent::updateExpressionFromY(int expIndex, float y)
{
    const auto& r = expBounds[static_cast<size_t>(expIndex)];
    const float trackTop = r.getY() + 44.0f;
    const float trackBot = r.getBottom() - 48.0f;
    const float norm = 1.0f - juce::jlimit(0.0f, 1.0f, (y - trackTop) / std::max(10.0f, trackBot - trackTop));
    audioEngine.setExpressionPedalValue(expIndex, norm);
    repaint();
}

float FcbBoardComponent::getOutOfSyncPulseBrightness(bool outOfSync) const
{
    if (!outOfSync)
        return 0.0f;

    // Smooth, calm breathing red outline pulse (~0.95 Hz) — clear without random strobing
    const double tSec = juce::Time::getMillisecondCounterHiRes() * 0.001;
    return 0.5f + 0.5f * std::sin(static_cast<float>(tSec * 2.0 * juce::MathConstants<double>::pi * 0.95));
}

void FcbBoardComponent::mouseMove(const juce::MouseEvent& e)
{
    const bool over = (onHeaderClicked != nullptr && headerStripBounds.contains(e.position));
    if (over != hoveringHeader)
    {
        hoveringHeader = over;
        setMouseCursor(over ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void FcbBoardComponent::mouseExit(const juce::MouseEvent&)
{
    if (hoveringHeader)
    {
        hoveringHeader = false;
        setMouseCursor(juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void FcbBoardComponent::mouseDown(const juce::MouseEvent& e)
{
    const auto pt = e.position;

    if (onHeaderClicked != nullptr && headerStripBounds.contains(pt) && !e.mods.isPopupMenu())
    {
        onHeaderClicked();
        return;
    }

    const int pIdx = hitTestPedal(pt);
    const int eIdx = hitTestExpression(pt);

    if (interactionMode == InteractionMode::Select || e.mods.isPopupMenu())
    {
        if (pIdx >= 0)
        {
            selectedItem = pIdx;
            if (onItemSelectedForEdit) onItemSelectedForEdit(pIdx);
            repaint();
        }
        else if (eIdx >= 0)
        {
            selectedItem = 10 + eIdx;
            if (onItemSelectedForEdit) onItemSelectedForEdit(10 + eIdx);
            repaint();
        }
        return;
    }

    // Perform mode: live trigger!
    if (pIdx >= 0)
    {
        activeMousePedal = pIdx;
        audioEngine.triggerPedalPress(pIdx);
        repaint();
    }
    else if (eIdx >= 0)
    {
        activeMouseExp = eIdx;
        updateExpressionFromY(eIdx, pt.y);
    }
}

void FcbBoardComponent::mouseDrag(const juce::MouseEvent& e)
{
    if (interactionMode == InteractionMode::Perform && activeMouseExp >= 0)
        updateExpressionFromY(activeMouseExp, e.position.y);
}

void FcbBoardComponent::mouseUp(const juce::MouseEvent&)
{
    if (interactionMode == InteractionMode::Perform && activeMousePedal >= 0)
    {
        audioEngine.triggerPedalRelease(activeMousePedal);
        activeMousePedal = -1;
        repaint();
    }
    activeMouseExp = -1;
}

juce::String FcbBoardComponent::buildPedalSubtitle(const FcbPedalConfig& cfg,
                                                   const PedalVisualState& state,
                                                   const RigSet& rig) const
{
    if (cfg.action == PedalActionType::TapTempo)
        return juce::String(audioEngine.getTempoClock().getBpm(), 1) + " BPM";

    if (cfg.action == PedalActionType::AllFxOff)
        return (cfg.allOffMode == AllFxOffMode::HardCutAndReset) ? "HARD CUT ALL" : "ALL TO DEFAULT OFF";

    if (cfg.action == PedalActionType::Unassigned)
        return "UNASSIGNED";

    // Find target FX slot to show delay sync / plugin name
    for (const auto& ch : rig.channels)
    {
        if (cfg.targetChannelId.isNotEmpty() && ch.id != cfg.targetChannelId)
            continue;
        for (const auto& slot : ch.fxChain)
        {
            if (slot.id == cfg.targetSlotId)
            {
                if (state.isTailRinging)
                    return "TAILS RINGING...";

                if (auto liveSlot = audioEngine.findLiveSlot(ch.id, slot.id))
                {
                    if (auto* pitch = dynamic_cast<PolyPitchShifterProcessor*>(liveSlot->getProcessor()))
                        return PolyPitchShifterProcessor::formatPitchSummary(pitch->getCurrentSemitones(), false);
                }

                if (slot.delaySync.mode == DelaySyncMode::HostBpmSync ||
                    slot.delaySync.mode == DelaySyncMode::BeatFractionParam)
                {
                    const double ms = computeDelayMs(audioEngine.getTempoClock().getBpm(), slot.delaySync.fraction);
                    return beatFractionToString(slot.delaySync.fraction) + "  (" + juce::String(std::round(ms), 0) + " ms)";
                }
                if (slot.delaySync.mode == DelaySyncMode::FixedMsParam)
                    return juce::String(std::round(slot.delaySync.fixedMs), 0) + " ms FIXED";

                return slot.displayName;
            }
        }
    }

    return "NO TARGET FX";
}

juce::String FcbBoardComponent::buildExpressionTargetSummary(const ExpressionPedalConfig& cfg, const RigSet& rig) const
{
    switch (cfg.targetType)
    {
        case ExpressionTargetType::Unassigned:
            return "Unassigned";
        case ExpressionTargetType::ChannelWetGain:
            for (const auto& ch : rig.channels)
                if (ch.id == cfg.targetChannelId)
                    return ch.name + " Wet";
            return "Master Wet";
        case ExpressionTargetType::SlotSendGain:
            for (const auto& ch : rig.channels)
                for (const auto& s : ch.fxChain)
                    if (s.id == cfg.targetSlotId)
                    {
                        if (auto liveSlot = audioEngine.findLiveSlot(ch.id, s.id))
                            if (auto* pitch = dynamic_cast<PolyPitchShifterProcessor*>(liveSlot->getProcessor()))
                                return s.displayName + " (" + PolyPitchShifterProcessor::formatPitchSummary(pitch->getCurrentSemitones(), true) + ") Send";
                        return s.displayName + " Send";
                    }
            return "FX Send";
        case ExpressionTargetType::SlotWetGain:
            for (const auto& ch : rig.channels)
                for (const auto& s : ch.fxChain)
                    if (s.id == cfg.targetSlotId)
                    {
                        if (auto liveSlot = audioEngine.findLiveSlot(ch.id, s.id))
                            if (auto* pitch = dynamic_cast<PolyPitchShifterProcessor*>(liveSlot->getProcessor()))
                                return s.displayName + " (" + PolyPitchShifterProcessor::formatPitchSummary(pitch->getCurrentSemitones(), true) + ") Gate";
                        return s.displayName + " Gate";
                    }
            return "FX Gate";
        case ExpressionTargetType::PluginParameter:
            return cfg.targetParamName.isNotEmpty() ? cfg.targetParamName : "Plugin Param";
    }
    return "Unassigned";
}

void FcbBoardComponent::drawPedalAvatar(juce::Graphics& g,
                                        const juce::Rectangle<float>& r,
                                        const FcbPedalConfig& cfg,
                                        const PedalVisualState& state,
                                        const RigSet& rig,
                                        bool isSelected) const
{
    const bool compact = (interactionMode == InteractionMode::Select);
    const bool isUnassigned = (cfg.action == PedalActionType::Unassigned);
    const bool isTapTempo = (cfg.action == PedalActionType::TapTempo);
    const juce::Colour accent(cfg.accentColorArgb);

    const float tapPulse = isTapTempo ? audioEngine.getTempoClock().getBeatPulseBrightness() : 0.0f;
    const bool lit = state.isActive;
    const bool tails = state.isTailRinging;

    // Effective per-pedal release cutoff mode
    const CutoffMode effectiveCutoff = cfg.releaseCutoffMode;

    // Outer glow when ON, ringing tails, or pulsing on Tap Tempo beat
    if (lit && !compact)
    {
        g.setColour(accent.withAlpha(0.22f));
        g.fillRoundedRectangle(r.expanded(4.0f), 14.0f);
    }
    else if (isTapTempo && !compact && tapPulse > 0.05f)
    {
        g.setColour(accent.withAlpha(tapPulse * 0.18f));
        g.fillRoundedRectangle(r.expanded(3.0f), 13.0f);
    }
    else if (tails && !compact)
    {
        g.setColour(accent.withAlpha(0.11f));
        g.fillRoundedRectangle(r.expanded(2.5f), 13.0f);
    }

    // Metallic hardware pedal housing
    juce::ColourGradient bgGrad(
        lit ? accent.withMultipliedAlpha(0.32f).overlaidWith(theme::bgCard.withAlpha(0.65f))
            : (isTapTempo ? juce::Colour(0xFF161D2C).interpolatedWith(accent, tapPulse * 0.22f)
                          : (isUnassigned ? juce::Colour(0xFF10141D) : juce::Colour(0xFF161D2C))),
        r.getX(), r.getY(),
        lit ? accent.withMultipliedAlpha(0.14f).overlaidWith(theme::bgDeep.withAlpha(0.85f))
            : juce::Colour(0xFF0E121B),
        r.getX(), r.getBottom(),
        false);
    g.setGradientFill(bgGrad);
    g.fillRoundedRectangle(r, compact ? 8.0f : 12.0f);

    // Top luminous accent strip
    auto topBar = r.withHeight(compact ? 3.5f : 5.0f).reduced(10.0f, 0.0f);
    g.setColour(lit ? accent
                    : (isTapTempo ? accent.withAlpha(0.28f + tapPulse * 0.72f)
                                  : (isUnassigned ? theme::borderSubtle.withAlpha(0.4f) : accent.withAlpha(tails ? 0.65f : 0.30f))));
    g.fillRoundedRectangle(topBar, 2.5f);

    // Border
    if (isSelected && compact)
    {
        g.setColour(theme::accentCyan);
        g.drawRoundedRectangle(r.reduced(0.5f), 8.0f, 2.2f);
    }
    else
    {
        const auto borderCol = lit ? accent
                                   : (isTapTempo ? accent.withAlpha(0.35f + tapPulse * 0.65f)
                                                 : (tails ? accent.withAlpha(0.55f) : theme::borderSubtle));
        g.setColour(borderCol);
        g.drawRoundedRectangle(r.reduced(0.5f), compact ? 8.0f : 12.0f, (lit || (isTapTempo && tapPulse > 0.5f)) ? 2.4f : 1.1f);
    }

    auto inner = r.reduced(compact ? 6.0f : 12.0f, compact ? 5.0f : 10.0f);

    // Top meta row: Pedal # badge, Hardware LED jewel, Mode + Cut badges
    auto headerRow = inner.removeFromTop(compact ? 16.0f : 26.0f);

    // Number badge
    const float badgeW = compact ? 18.0f : 28.0f;
    auto numBadge = headerRow.removeFromLeft(badgeW);
    g.setColour(lit ? accent : theme::bgDeep);
    g.fillRoundedRectangle(numBadge, 4.0f);
    g.setColour(lit ? theme::bgDeep : theme::textSecondary);
    g.setFont(theme::makeFont(compact ? 10.5f : 14.0f, true, true));
    g.drawText(juce::String(cfg.pedalNumber), numBadge, juce::Justification::centred, false);

    // Right badges (Mode + Hard Cut)
    if (!compact)
    {
        juce::String modeText = "MOM";
        if (cfg.action == PedalActionType::TapTempo)
            modeText = "TAP";
        else if (cfg.action == PedalActionType::AllFxOff)
            modeText = (cfg.allOffMode == AllFxOffMode::HardCutAndReset) ? "ALL CUT" : "ALL OFF";
        else if (cfg.switchMode == PedalSwitchMode::Toggle)
            modeText = "TOG";

        const float pillW = (cfg.action == PedalActionType::AllFxOff) ? 58.0f : 46.0f;
        auto modePill = headerRow.removeFromRight(pillW).reduced(0.0f, 3.0f);
        g.setColour(theme::bgDeep.withAlpha(0.85f));
        g.fillRoundedRectangle(modePill, 5.0f);
        g.setColour(theme::borderBright);
        g.drawRoundedRectangle(modePill, 5.0f, 0.8f);
        g.setColour(lit ? theme::textPrimary : theme::textSecondary);
        g.setFont(theme::makeFont(10.5f, true, true));
        g.drawText(modeText, modePill, juce::Justification::centred, false);

        if (cfg.action == PedalActionType::ToggleFxSlot && effectiveCutoff == CutoffMode::HardCutoffFlush)
        {
            headerRow.removeFromRight(4.0f);
            const juce::String gateTag = cfg.resetTailsOnGateClose ? "GATE+R" : "GATE";
            const float gateW = cfg.resetTailsOnGateClose ? 48.0f : 38.0f;
            auto cutPill = headerRow.removeFromRight(gateW).reduced(0.0f, 3.0f);
            g.setColour(theme::accentRed.withAlpha(0.24f));
            g.fillRoundedRectangle(cutPill, 5.0f);
            g.setColour(theme::accentRed);
            g.setFont(theme::makeFont(9.5f, true, true));
            g.drawText(gateTag, cutPill, juce::Justification::centred, false);
        }

        if (cfg.action == PedalActionType::ToggleFxSlot && (cfg.fadeInEnabled || cfg.fadeOutEnabled) && headerRow.getWidth() > 54.0f)
        {
            headerRow.removeFromRight(4.0f);
            auto fadePill = headerRow.removeFromRight(36.0f).reduced(0.0f, 3.0f);
            g.setColour(theme::accentCyan.withAlpha(0.22f));
            g.fillRoundedRectangle(fadePill, 5.0f);
            g.setColour(theme::accentCyan);
            g.setFont(theme::makeFont(9.5f, true, true));
            g.drawText("FADE", fadePill, juce::Justification::centred, false);
        }
    }

    // Glowing hardware LED indicator (pulses smoothly with single beat on Tap Tempo pedal!)
    const float ledR = compact ? 3.5f : 6.5f;
    const float ledCx = compact ? (headerRow.getRight() - 5.0f) : (headerRow.getX() + 14.0f);
    const float ledCy = headerRow.getCentreY();
    if (lit)
    {
        g.setColour(accent.withAlpha(0.40f));
        g.fillEllipse(ledCx - ledR * 1.9f, ledCy - ledR * 1.9f, ledR * 3.8f, ledR * 3.8f);
        g.setColour(accent.brighter(0.55f));
        g.fillEllipse(ledCx - ledR, ledCy - ledR, ledR * 2.0f, ledR * 2.0f);
    }
    else if (isTapTempo)
    {
        if (tapPulse > 0.06f)
        {
            g.setColour(accent.withAlpha(tapPulse * 0.45f));
            g.fillEllipse(ledCx - ledR * 2.0f, ledCy - ledR * 2.0f, ledR * 4.0f, ledR * 4.0f);
        }
        g.setColour(juce::Colour(0xFF222A3A).interpolatedWith(accent.brighter(0.45f), tapPulse));
        g.fillEllipse(ledCx - ledR, ledCy - ledR, ledR * 2.0f, ledR * 2.0f);
    }
    else if (tails)
    {
        g.setColour(accent.withAlpha(0.65f));
        g.fillEllipse(ledCx - ledR, ledCy - ledR, ledR * 2.0f, ledR * 2.0f);
    }
    else
    {
        g.setColour(juce::Colour(0xFF222A3A));
        g.fillEllipse(ledCx - ledR, ledCy - ledR, ledR * 2.0f, ledR * 2.0f);
    }

    // Bottom footer: MIDI trigger + ON/OFF state pill + hardware footswitch tread line
    auto footer = inner.removeFromBottom(compact ? 14.0f : 26.0f);
    if (!compact)
    {
        // Wet level micro-bar right above footer
        if (state.level > 0.002f)
        {
            const float barW = inner.getWidth() * juce::jlimit(0.0f, 1.0f, std::sqrt(state.level));
            g.setColour(accent.withAlpha(0.65f));
            g.fillRoundedRectangle(inner.getX(), footer.getY() - 5.0f, barW, 3.0f, 1.5f);
        }

        // State pill on left (ON / OFF / TAILS)
        juce::String stateLabel = lit ? "ACTIVE" : (tails ? "TAILS" : "OFF");
        auto statePill = footer.removeFromLeft(62.0f).reduced(0.0f, 3.0f);
        g.setColour(lit ? accent.withAlpha(0.9f) : (tails ? accent.withAlpha(0.25f) : theme::bgDeep));
        g.fillRoundedRectangle(statePill, 5.0f);
        g.setColour(lit ? theme::bgDeep : (tails ? accent : theme::textMuted));
        g.setFont(theme::makeFont(10.5f, true, true));
        g.drawText(stateLabel, statePill, juce::Justification::centred, false);

        // MIDI note/CC tag on right
        g.setColour(theme::textMuted);
        g.setFont(theme::makeFont(11.0f, false, true));
        g.drawText(cfg.trigger.toShortString(), footer, juce::Justification::centredRight, true);
    }
    else
    {
        juce::String tinyMidi;
        if (cfg.trigger.type == MidiTriggerType::BoardTemplate)
        {
            const auto ctrl = cfg.trigger.templateControl.trim();
            if (ctrl.startsWithIgnoreCase("Button "))
                tinyMidi = "B" + ctrl.substring(7).trim();
            else if (ctrl.startsWithIgnoreCase("Expr "))
                tinyMidi = "E" + ctrl.substring(5).trim();
            else
                tinyMidi = ctrl.isNotEmpty() ? ctrl.substring(0, 6) : "FCB";
        }
        else if (cfg.trigger.type == MidiTriggerType::Note)      tinyMidi = "N" + juce::String(cfg.trigger.number);
        else if (cfg.trigger.type == MidiTriggerType::CC)        tinyMidi = "CC" + juce::String(cfg.trigger.number);
        else                                                     tinyMidi = "PC" + juce::String(cfg.trigger.number);

        g.setColour(theme::textMuted);
        g.setFont(theme::makeFont(9.5f, false, true));
        g.drawText(tinyMidi, footer, juce::Justification::centred, false);
    }

    // Center Hero Area: BIG Stage-Readable Pedal Name + Subtitle
    const juce::String displayTitle = cfg.label.isNotEmpty() ? cfg.label.toUpperCase() : ("PEDAL " + juce::String(cfg.pedalNumber));
    const float titleSize = compact
        ? juce::jlimit(11.0f, 14.0f, inner.getHeight() * 0.42f)
        : juce::jlimit(18.0f, 30.0f, inner.getHeight() * 0.34f);

    auto titleBox = compact ? inner : inner.withTrimmedBottom(20.0f);
    g.setColour(lit ? juce::Colours::white : (isUnassigned ? theme::textMuted.withAlpha(0.55f) : theme::textPrimary));
    g.setFont(theme::makeFont(titleSize, true));
    g.drawFittedText(displayTitle, titleBox.toNearestInt(), juce::Justification::centred, 2, 0.72f);

    if (!compact)
    {
        auto subBox = inner.removeFromBottom(20.0f);
        g.setColour(lit ? accent.brighter(0.5f) : (tails ? accent : theme::textSecondary));
        g.setFont(theme::makeFont(12.5f, tails || lit, false));
        g.drawText(buildPedalSubtitle(cfg, state, rig), subBox, juce::Justification::centred, true);
    }
}

void FcbBoardComponent::drawExpressionAvatar(juce::Graphics& g,
                                             const juce::Rectangle<float>& r,
                                             const ExpressionPedalConfig& cfg,
                                             float normValue,
                                             bool outOfSync,
                                             float hardwareNorm,
                                             float syncFlash,
                                             const RigSet& rig,
                                             bool isSelected) const
{
    const bool compact = (interactionMode == InteractionMode::Select);
    const juce::Colour accent(cfg.accentColorArgb);
    const bool assigned = (cfg.targetType != ExpressionTargetType::Unassigned);
    const juce::Colour syncCol = theme::accentRed;

    // Hardware rocker shell (keep clean dark shell; indicate out-of-sync with pulsing red outline)
    g.setColour(juce::Colour(0xFF131926));
    g.fillRoundedRectangle(r, compact ? 8.0f : 12.0f);

    if (isSelected && compact)
    {
        g.setColour(theme::accentCyan);
        g.drawRoundedRectangle(r.reduced(0.5f), 8.0f, 2.2f);
        if (outOfSync)
        {
            g.setColour(syncCol.withAlpha(0.28f + syncFlash * 0.72f));
            g.drawRoundedRectangle(r.reduced(2.5f), 6.5f, 1.5f);
        }
    }
    else if (outOfSync)
    {
        // Soft pulsing red halo strictly on the outline
        if (!compact && syncFlash > 0.05f)
        {
            g.setColour(syncCol.withAlpha(syncFlash * 0.22f));
            g.drawRoundedRectangle(r.expanded(1.5f), 13.0f, 3.0f);
        }
        g.setColour(syncCol.withAlpha(0.28f + syncFlash * 0.72f));
        g.drawRoundedRectangle(r.reduced(0.5f), compact ? 8.0f : 12.0f,
                               compact ? (1.4f + syncFlash * 0.7f) : (1.6f + syncFlash * 1.2f));
    }
    else
    {
        g.setColour(assigned ? accent.withAlpha(0.45f) : theme::borderSubtle);
        g.drawRoundedRectangle(r.reduced(0.5f), compact ? 8.0f : 12.0f, 1.3f);
    }

    auto inner = r.reduced(compact ? 6.0f : 10.0f, compact ? 6.0f : 10.0f);

    // Label at top
    auto header = inner.removeFromTop(compact ? 22.0f : 36.0f);
    g.setColour(assigned ? theme::textPrimary : theme::textMuted);
    g.setFont(theme::makeFont(compact ? 11.5f : 15.0f, true));
    g.drawFittedText(cfg.label.isNotEmpty() ? cfg.label.toUpperCase() : (cfg.index == 0 ? "EXP A" : "EXP B"),
                     header.removeFromTop(compact ? 13.0f : 20.0f).toNearestInt(),
                     juce::Justification::centred, 1);

    if (!compact)
    {
        g.setColour(outOfSync ? syncCol.interpolatedWith(juce::Colours::white, syncFlash * 0.45f) : theme::textSecondary);
        g.setFont(theme::makeFont(11.0f, outOfSync));
        g.drawText(outOfSync ? "OUT OF SYNC" : buildExpressionTargetSummary(cfg, rig),
                   header, juce::Justification::centred, true);
    }

    // Bottom readout (dB for gain targets, % for plugin params + MIDI trigger)
    auto footer = inner.removeFromBottom(compact ? 18.0f : 42.0f);
    if (!compact)
    {
        juce::String readout;
        if (isGainExpressionTarget(cfg.targetType))
        {
            const float mappedGain = mapExpressionConfigValue(cfg, normValue);
            readout = formatGainDb(mappedGain, 1);
        }
        else
        {
            readout = juce::String(static_cast<int>(std::round(normValue * 100.0f))) + "%";
        }

        g.setColour(outOfSync ? syncCol.withAlpha(0.65f + syncFlash * 0.35f)
                              : (assigned ? accent.brighter(0.25f) : theme::textMuted));
        g.setFont(theme::makeFont(19.0f, true, true));
        g.drawFittedText(readout, footer.removeFromTop(24.0f).toNearestInt(), juce::Justification::centred, 1, 0.72f);
    }
    g.setColour(theme::textMuted);
    g.setFont(theme::makeFont(compact ? 9.5f : 11.0f, false, true));
    g.drawText(cfg.trigger.toShortString(), footer, juce::Justification::centred, true);

    // Vertical treadle gauge in center
    auto track = inner.reduced(compact ? 4.0f : 8.0f, 4.0f);
    g.setColour(theme::bgDeep);
    g.fillRoundedRectangle(track, 7.0f);
    g.setColour(outOfSync ? syncCol.withAlpha(0.30f + syncFlash * 0.45f) : theme::borderSubtle);
    g.drawRoundedRectangle(track, 7.0f, 1.0f);

    // Subtle pedal grip ridges
    g.setColour(theme::borderSubtle.withAlpha(0.35f));
    const int ridges = compact ? 5 : 9;
    for (int i = 1; i < ridges; ++i)
    {
        const float y = track.getY() + (track.getHeight() * static_cast<float>(i) / static_cast<float>(ridges));
        g.drawLine(track.getX() + 5.0f, y, track.getRight() - 5.0f, y, 1.0f);
    }

    // Ghost hardware treadle marker when out of sync (shows where the physical pedal is parked!)
    if (outOfSync && hardwareNorm > 0.01f)
    {
        const float ghostY = track.getBottom() - 2.0f - (track.getHeight() - 4.0f) * juce::jlimit(0.0f, 1.0f, hardwareNorm);
        g.setColour(syncCol.withAlpha(0.35f + syncFlash * 0.50f));
        const float dashLen = compact ? 3.0f : 5.0f;
        for (float x = track.getX() + 4.0f; x < track.getRight() - 4.0f; x += dashLen * 2.0f)
            g.drawLine(x, ghostY, std::min(x + dashLen, track.getRight() - 4.0f), ghostY, compact ? 1.5f : 2.0f);
    }

    // Luminous vertical fill
    const float fillH = std::max(0.0f, (track.getHeight() - 4.0f) * juce::jlimit(0.0f, 1.0f, normValue));
    if (fillH > 1.0f)
    {
        auto fillRect = juce::Rectangle<float>(track.getX() + 2.0f,
                                               track.getBottom() - 2.0f - fillH,
                                               track.getWidth() - 4.0f,
                                               fillH);
        juce::ColourGradient grad(accent.brighter(0.2f), fillRect.getX(), fillRect.getY(),
                                  accent.withAlpha(0.35f), fillRect.getX(), fillRect.getBottom(), false);
        g.setGradientFill(grad);
        g.fillRoundedRectangle(fillRect, 5.0f);

        // Bright top cap bar
        g.setColour(juce::Colours::white.withAlpha(0.9f));
        g.fillRoundedRectangle(fillRect.getX() + 2.0f, fillRect.getY(), fillRect.getWidth() - 4.0f, 3.0f, 1.5f);
    }
    else if (outOfSync && !compact)
    {
        auto pill = track.withSizeKeepingCentre(std::max(44.0f, track.getWidth() - 8.0f), 20.0f);
        g.setColour(syncCol.withAlpha(0.14f + syncFlash * 0.18f));
        g.fillRoundedRectangle(pill, 4.0f);
        g.setColour(syncCol.withAlpha(0.65f + syncFlash * 0.35f));
        g.setFont(theme::makeFont(9.5f, true, true));
        g.drawFittedText("MOVE TO SYNC", pill.reduced(3.0f, 1.0f).toNearestInt(), juce::Justification::centred, 1, 0.72f);
    }
}

void FcbBoardComponent::paint(juce::Graphics& g)
{
    const auto outer = getLocalBounds().toFloat().reduced(4.0f);

    // Hardware floorboard chassis
    g.setColour(theme::bgPanel);
    g.fillRoundedRectangle(outer, 14.0f);
    g.setColour(theme::borderSubtle);
    g.drawRoundedRectangle(outer, 14.0f, 1.2f);

    // Top chassis header strip
    auto header = headerStripBounds;
    if (interactionMode == InteractionMode::Perform)
    {
        g.setColour(theme::textMuted);
        g.setFont(theme::makeFont(11.5f, true));
        g.drawText("FCB1010 FLOORBOARD  |  TOP ROW (6-10) TOGGLE  |  BOTTOM ROW (1-5) MOMENTARY   (CLICK TO TRIGGER | RIGHT-CLICK TO EDIT)",
                   header, juce::Justification::centredLeft, true);
    }
    else
    {
        // Clickable header bar in Edit Rig view -> returns directly to Performance Mode!
        if (hoveringHeader)
        {
            g.setColour(theme::accentCyan.withAlpha(0.14f));
            g.fillRoundedRectangle(header, 6.0f);
        }

        auto leftTitle = header.reduced(4.0f, 0.0f);
        auto backPill = leftTitle.removeFromRight(176.0f).reduced(0.0f, 2.0f);

        g.setColour(hoveringHeader ? theme::accentCyan.withAlpha(0.30f) : theme::accentCyan.withAlpha(0.15f));
        g.fillRoundedRectangle(backPill, 5.0f);
        g.setColour(hoveringHeader ? theme::accentCyan : theme::accentCyan.withAlpha(0.55f));
        g.drawRoundedRectangle(backPill, 5.0f, 1.0f);
        g.setColour(hoveringHeader ? juce::Colours::white : theme::accentCyan);
        g.setFont(theme::makeFont(11.0f, true));
        g.drawText(juce::String::fromUTF8("\xE2\x86\x90  Performance Mode"), backPill, juce::Justification::centred, false);

        g.setColour(theme::textSecondary);
        g.setFont(theme::makeFont(11.5f, true));
        g.drawText("FCB1010 PEDALS (SELECT TO MAP)", leftTitle, juce::Justification::centredLeft, true);
    }

    const auto& rig = audioEngine.getActiveRigSetConfig();
    const auto pedals = audioEngine.getFcbPedalsSnapshot();
    const auto exps = audioEngine.getExpressionPedalsSnapshot();

    for (int i = 0; i < 10; ++i)
    {
        const auto vis = audioEngine.getPedalVisualState(i);
        drawPedalAvatar(g,
                        pedalBounds[static_cast<size_t>(i)],
                        pedals[static_cast<size_t>(i)],
                        vis,
                        rig,
                        selectedItem == i);
    }

    for (int e = 0; e < 2; ++e)
    {
        const float val = audioEngine.getExpressionPedalValue(e);
        const bool outOfSync = audioEngine.isExpressionPedalOutOfSync(e);
        const float hwNorm = audioEngine.getExpressionOutOfSyncHardwareValue(e);
        const float syncFlash = getOutOfSyncPulseBrightness(outOfSync);
        drawExpressionAvatar(g,
                             expBounds[static_cast<size_t>(e)],
                             exps[static_cast<size_t>(e)],
                             val,
                             outOfSync,
                             hwNorm,
                             syncFlash,
                             rig,
                             selectedItem == (10 + e));
    }
}

} // namespace brassboard
