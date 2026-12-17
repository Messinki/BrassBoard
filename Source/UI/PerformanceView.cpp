#include "UI/PerformanceView.h"
#include <cmath>

namespace brassboard {

PerformanceView::PerformanceView(AudioEngine& engine)
    : audioEngine(engine),
      tuner(engine.getTunerEngine()),
      fcbBoard(engine, FcbBoardComponent::InteractionMode::Perform)
{
    addAndMakeVisible(tuner);
    addAndMakeVisible(fcbBoard);

    fcbBoard.onItemSelectedForEdit = [this](int idx)
    {
        if (onRequestEditPedal)
            onRequestEditPedal(idx);
    };

    bpmDownButton.onClick = [this]() { audioEngine.setMasterBpm(std::round(audioEngine.getTempoClock().getBpm()) - 1.0); };
    bpmUpButton.onClick = [this]() { audioEngine.setMasterBpm(std::round(audioEngine.getTempoClock().getBpm()) + 1.0); };
    addAndMakeVisible(bpmDownButton);
    addAndMakeVisible(bpmUpButton);

    allOffButton.setColour(juce::TextButton::buttonColourId, theme::accentRed.withAlpha(0.22f));
    allOffButton.setColour(juce::TextButton::textColourOffId, juce::Colour(0xFFFCA5A5));
    allOffButton.onClick = [this]() { audioEngine.killAllTails(); };
    addAndMakeVisible(allOffButton);
}

void PerformanceView::tickUi()
{
    tuner.refreshFromEngine();
    fcbBoard.repaint();
    repaint(tempoCardBounds);
}

void PerformanceView::mouseDown(const juce::MouseEvent& e)
{
    if (tapPulseButtonBounds.contains(e.position))
    {
        audioEngine.registerTapTempo();
        repaint(tempoCardBounds);
    }
}

void PerformanceView::resized()
{
    auto area = getLocalBounds().reduced(12, 10);

    const int topHeight = juce::jlimit(168, 230, static_cast<int>(static_cast<float>(area.getHeight()) * 0.30f));
    auto topStrip = area.removeFromTop(topHeight);
    area.removeFromTop(10);

    const int tempoW = juce::jlimit(300, 420, static_cast<int>(static_cast<float>(topStrip.getWidth()) * 0.33f));
    tempoCardBounds = topStrip.removeFromRight(tempoW);
    topStrip.removeFromRight(12);
    tuner.setBounds(topStrip);

    // Top controls inside tempoCardBounds
    auto cardInner = tempoCardBounds.reduced(14, 12);
    auto btnRow = cardInner.removeFromTop(28);
    allOffButton.setBounds(btnRow.removeFromRight(80));
    btnRow.removeFromRight(6);
    bpmUpButton.setBounds(btnRow.removeFromRight(28));
    btnRow.removeFromRight(4);
    bpmDownButton.setBounds(btnRow.removeFromRight(28));

    // Single pulsing TAP button bounds on right side of BPM row
    auto bpmRow = tempoCardBounds.toFloat().reduced(14.0f, 12.0f).withTrimmedTop(32.0f).removeFromTop(62.0f);
    tapPulseButtonBounds = bpmRow.removeFromRight(116.0f).reduced(2.0f, 3.0f);

    fcbBoard.setBounds(area);
}

void PerformanceView::paint(juce::Graphics& g)
{
    g.fillAll(theme::bgDeep);
    paintTempoAndMetersCard(g, tempoCardBounds.toFloat());
}

void PerformanceView::paintTempoAndMetersCard(juce::Graphics& g, juce::Rectangle<float> bounds) const
{
    g.setColour(theme::bgPanel);
    g.fillRoundedRectangle(bounds, 12.0f);
    g.setColour(theme::borderSubtle);
    g.drawRoundedRectangle(bounds.reduced(0.5f), 12.0f, 1.0f);

    auto inner = bounds.reduced(14.0f, 12.0f);

    // Header title
    g.setColour(theme::textMuted);
    g.setFont(theme::makeFont(11.5f, true));
    g.drawText("TEMPO & WET BUS",
               juce::Rectangle<float>(inner.getX(), inner.getY(), 145.0f, 18.0f),
               juce::Justification::centredLeft);

    inner.removeFromTop(32.0f);

    // Big BPM readout + ONE single pulsing Tap button (no bar beat numbering!)
    auto bpmRow = inner.removeFromTop(62.0f);
    const double bpm = audioEngine.getTempoClock().getBpm();
    const float pulse = audioEngine.getTempoClock().getBeatPulseBrightness();

    auto bpmTextBox = bpmRow.withTrimmedRight(120.0f);
    g.setColour(theme::textPrimary);
    g.setFont(theme::makeFont(40.0f, true, true));
    g.drawText(juce::String(bpm, 1), bpmTextBox.removeFromLeft(126.0f), juce::Justification::centredLeft, false);

    g.setColour(theme::accentAmber);
    g.setFont(theme::makeFont(13.0f, true));
    g.drawText("BPM", bpmTextBox.withTrimmedTop(16.0f), juce::Justification::centredLeft, false);

    // Single pulsing TAP button (clickable!)
    {
        const auto r = tapPulseButtonBounds;
        const auto amber = theme::accentAmber;

        // Soft outer glow synced to single beat pulse
        if (pulse > 0.05f)
        {
            g.setColour(amber.withAlpha(pulse * 0.28f));
            g.fillRoundedRectangle(r.expanded(3.0f), 12.0f);
        }

        // Button fill brightening with beat pulse
        g.setColour(theme::bgCard.interpolatedWith(amber, 0.14f + pulse * 0.42f));
        g.fillRoundedRectangle(r, 10.0f);

        g.setColour(amber.withAlpha(0.45f + pulse * 0.55f));
        g.drawRoundedRectangle(r, 10.0f, 1.4f + pulse * 1.2f);

        // Single pulse LED lamp on left side of button
        const float ledCx = r.getX() + 24.0f;
        const float ledCy = r.getCentreY();
        const float ledR = 7.5f + pulse * 2.5f;
        g.setColour(amber.withAlpha(0.25f + pulse * 0.55f));
        g.fillEllipse(ledCx - ledR * 1.6f, ledCy - ledR * 1.6f, ledR * 3.2f, ledR * 3.2f);
        g.setColour(amber.interpolatedWith(juce::Colours::white, pulse * 0.75f));
        g.fillEllipse(ledCx - ledR, ledCy - ledR, ledR * 2.0f, ledR * 2.0f);

        g.setColour(pulse > 0.55f ? juce::Colours::white : juce::Colour(0xFFFDE047));
        g.setFont(theme::makeFont(16.0f, true));
        g.drawText("TAP", r.withTrimmedLeft(36.0f), juce::Justification::centred, false);
    }

    inner.removeFromTop(4.0f);

    // Live Dry Input & Wet Output meters (for primary / first channel)
    const auto& channels = audioEngine.getActiveRigSetConfig().channels;
    float inPeak = 0.0f;
    float outPeak = 0.0f;
    bool dryRemoved = true;
    if (!channels.empty())
    {
        inPeak = audioEngine.getChannelInputPeak(channels.front().id);
        outPeak = audioEngine.getChannelOutputPeak(channels.front().id);
        dryRemoved = channels.front().removeDryPolarityFlip && !audioEngine.isGlobalAuditionDry();
    }

    auto drawMeter = [&](juce::Rectangle<float> row, const juce::String& label, float peak, juce::Colour col)
    {
        g.setColour(theme::textSecondary);
        g.setFont(theme::makeFont(10.5f, true, true));
        g.drawText(label, row.removeFromLeft(58.0f), juce::Justification::centredLeft, false);

        auto clipBox = row.removeFromRight(36.0f);
        const bool clipped = peak >= 0.96f;
        if (clipped)
        {
            g.setColour(theme::accentRed);
            g.fillRoundedRectangle(clipBox.reduced(2.0f), 3.0f);
            g.setColour(juce::Colours::white);
            g.setFont(theme::makeFont(9.5f, true));
            g.drawText("CLIP", clipBox, juce::Justification::centred, false);
        }

        auto track = row.reduced(4.0f, 3.0f);
        g.setColour(theme::bgDeep);
        g.fillRoundedRectangle(track, 4.0f);

        const float db = juce::Decibels::gainToDecibels(peak, -60.0f);
        const float norm = juce::jlimit(0.0f, 1.0f, (db + 60.0f) / 60.0f);
        if (norm > 0.01f)
        {
            g.setColour(clipped ? theme::accentRed : col);
            g.fillRoundedRectangle(track.withWidth(track.getWidth() * norm), 4.0f);
        }
    };

    drawMeter(inner.removeFromTop(18.0f), "DRY IN", inPeak, theme::accentGreen);
    inner.removeFromTop(4.0f);
    drawMeter(inner.removeFromTop(18.0f), "WET OUT", outPeak, theme::accentCyan);

    inner.removeFromTop(6.0f);

    // Polarity Dry-Kill status pill
    auto statusPill = inner.removeFromTop(20.0f);
    g.setColour(dryRemoved ? theme::accentGreen.withAlpha(0.16f) : theme::accentAmber.withAlpha(0.22f));
    g.fillRoundedRectangle(statusPill, 5.0f);
    g.setColour(dryRemoved ? theme::accentGreen : theme::accentAmber);
    g.setFont(theme::makeFont(10.5f, true, true));
    g.drawText(dryRemoved ? "WET-ONLY MODE  (DRY REMOVED FOR CLARETT)"
                          : "DRY AUDITION ACTIVE  (DRY + WET MIXED)",
               statusPill, juce::Justification::centred, false);
}

} // namespace brassboard
