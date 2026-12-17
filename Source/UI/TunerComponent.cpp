#include "UI/TunerComponent.h"
#include <cmath>

namespace brassboard {

TunerComponent::TunerComponent(TunerEngine& engine)
    : tunerEngine(engine)
{
    addAndMakeVisible(transposeButton);
    transposeButton.onClick = [this]()
    {
        const auto next = (tunerEngine.getTransposition() == TunerTransposition::BbTrumpet)
            ? TunerTransposition::ConcertC
            : TunerTransposition::BbTrumpet;
        tunerEngine.setTransposition(next);
        updateTransposeButtonStyle();
        refreshFromEngine();
    };
    updateTransposeButtonStyle();
}

void TunerComponent::updateTransposeButtonStyle()
{
    const bool isBb = (tunerEngine.getTransposition() == TunerTransposition::BbTrumpet);
    transposeButton.setButtonText(isBb ? "Bb TRUMPET" : "CONCERT C");
    transposeButton.setColour(juce::TextButton::buttonColourId,
                              isBb ? theme::accentBrass.withAlpha(0.24f) : theme::accentCyan.withAlpha(0.20f));
    transposeButton.setColour(juce::TextButton::textColourOffId,
                              isBb ? juce::Colour(0xFFFDE047) : theme::accentCyan);
}

void TunerComponent::refreshFromEngine()
{
    currentReading = tunerEngine.getLatestReading();
    if (currentReading.hasPitch)
    {
        heldReading = currentReading;
        smoothedCents += (currentReading.centsOffset - smoothedCents) * 0.28f;
        smoothedActivity += (1.0f - smoothedActivity) * 0.42f;
        const float targetInTune = (std::abs(smoothedCents) <= 5.0f) ? 1.0f : 0.0f;
        smoothedInTune += (targetInTune - smoothedInTune) * 0.22f;
    }
    else
    {
        smoothedCents *= 0.86f;
        smoothedActivity *= 0.86f;
        smoothedInTune *= 0.85f;
        if (smoothedActivity < 0.01f)
            smoothedActivity = 0.0f;
    }

    repaint();
}

void TunerComponent::resized()
{
    auto area = getLocalBounds().reduced(14, 12);
    transposeButton.setBounds(area.getRight() - 126, area.getY(), 126, 30);
}

void TunerComponent::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();

    // Clean, steady card background and border (no flashy whole-card border)
    g.setColour(theme::bgPanel);
    g.fillRoundedRectangle(bounds, 12.0f);
    g.setColour(theme::borderSubtle);
    g.drawRoundedRectangle(bounds.reduced(0.5f), 12.0f, 1.0f);

    const float act = smoothedActivity;
    const bool showPitch = (act > 0.04f && heldReading.hasPitch);

    // Clear, high-contrast studio palette: crisp emerald in-tune, clear amber when slightly off, coral when far off
    const juce::Colour clearGreen(0xFF34D399);
    const juce::Colour clearAmber(0xFFFBBF24);
    const juce::Colour clearCoral(0xFFF87171);

    const float absCents = std::abs(smoothedCents);
    const float farOff = juce::jlimit(0.0f, 1.0f, (absCents - 16.0f) / 18.0f);
    const juce::Colour offCol = clearAmber.interpolatedWith(clearCoral, farOff);
    const juce::Colour needleCol = offCol.interpolatedWith(clearGreen, smoothedInTune);
    const juce::Colour noteCol = theme::textPrimary.interpolatedWith(clearGreen, smoothedInTune * 0.72f);

    auto inner = bounds.reduced(16.0f, 12.0f);

    // Header label
    g.setColour(theme::textSecondary);
    g.setFont(theme::makeFont(11.5f, true));
    g.drawText("STAGE TUNER  (DRY TRUMPET INPUT)",
               juce::Rectangle<float>(inner.getX(), inner.getY(), 260.0f, 18.0f),
               juce::Justification::centredLeft);

    // Left section: Crisp, immediately readable Note Display
    auto content = inner.withTrimmedTop(24.0f);
    auto noteBox = content.removeFromLeft(std::max(170.0f, content.getWidth() * 0.30f));

    if (showPitch)
    {
        const float noteFontSize = juce::jlimit(46.0f, 80.0f, noteBox.getHeight() * 0.72f);
        g.setColour(noteCol.withAlpha(0.45f + 0.55f * act));
        g.setFont(theme::makeFont(noteFontSize, true));

        const juce::String fullNote = heldReading.noteName + juce::String(heldReading.octave);
        g.drawText(fullNote, noteBox.withTrimmedBottom(20.0f), juce::Justification::centred, false);

        g.setColour(theme::textSecondary.withAlpha(0.45f + 0.55f * act));
        g.setFont(theme::makeFont(13.0f, false, true));
        const juce::String hzStr = juce::String(heldReading.frequencyHz, 1) + " Hz";
        g.drawText(hzStr, noteBox.removeFromBottom(20.0f), juce::Justification::centred, false);
    }
    else
    {
        g.setColour(theme::textMuted.withAlpha(0.42f));
        g.setFont(theme::makeFont(54.0f, true));
        g.drawText("--", noteBox.withTrimmedBottom(20.0f), juce::Justification::centred, false);

        g.setColour(theme::textMuted.withAlpha(0.70f));
        g.setFont(theme::makeFont(11.5f, false));
        g.drawText("Play a note...", noteBox.removeFromBottom(20.0f), juce::Justification::centred, false);
    }

    // Right section: Crisp Precision Tuning Bar
    auto meterArea = content.reduced(12.0f, 4.0f);

    // Flat / Cents / Sharp header
    auto topRow = meterArea.removeFromTop(26.0f);
    const bool isFlat  = showPitch && smoothedCents < -5.0f;
    const bool isSharp = showPitch && smoothedCents >  5.0f;

    g.setFont(theme::makeFont(13.0f, true));
    g.setColour(isFlat ? offCol.withAlpha(0.55f + 0.45f * act) : theme::textMuted.withAlpha(0.35f));
    g.drawText(juce::String::fromUTF8("\xE2\x99\xAD  FLAT"),
               juce::Rectangle<float>(topRow.getX(), topRow.getY(), 86.0f, topRow.getHeight()),
               juce::Justification::centredLeft);

    g.setColour(isSharp ? offCol.withAlpha(0.55f + 0.45f * act) : theme::textMuted.withAlpha(0.35f));
    g.drawText(juce::String::fromUTF8("SHARP  \xE2\x99\xAF"),
               juce::Rectangle<float>(topRow.getRight() - 94.0f, topRow.getY(), 94.0f, topRow.getHeight()),
               juce::Justification::centredRight);

    if (showPitch)
    {
        g.setColour(needleCol.withAlpha(0.50f + 0.50f * act));
        g.setFont(theme::makeFont(15.5f, true, true));
        const juce::String centsText = (absCents <= 5.0f)
            ? "IN TUNE"
            : ((smoothedCents >= 0.0f ? "+" : "") + juce::String(std::round(smoothedCents), 0) + juce::String::fromUTF8("\xC2\xA2"));
        g.drawText(centsText, topRow, juce::Justification::centred);
    }

    // Main horizontal tuning track
    auto track = meterArea.reduced(0.0f, std::max(5.0f, meterArea.getHeight() * 0.22f));
    track = track.withHeight(juce::jlimit(22.0f, 32.0f, track.getHeight()));

    g.setColour(theme::bgDeep);
    g.fillRoundedRectangle(track, 7.0f);
    g.setColour(theme::borderBright.withAlpha(0.65f));
    g.drawRoundedRectangle(track, 7.0f, 1.0f);

    const float centerX = track.getCentreX();
    const float halfW = track.getWidth() * 0.5f - 8.0f;

    // Clear in-tune target zone (±5 cents)
    const float targetHalfPx = (5.0f / 50.0f) * halfW;
    g.setColour(clearGreen.withAlpha(0.11f + smoothedInTune * 0.18f * act));
    g.fillRect(centerX - targetHalfPx, track.getY() + 2.0f, targetHalfPx * 2.0f, track.getHeight() - 4.0f);

    // Tick marks at -50, -25, -10, 0, +10, +25, +50 cents
    static constexpr float ticks[] = { -50.0f, -25.0f, -10.0f, 0.0f, 10.0f, 25.0f, 50.0f };
    for (float c : ticks)
    {
        const float tx = centerX + (c / 50.0f) * halfW;
        const bool isCenter = (c == 0.0f);
        g.setColour(isCenter ? theme::textPrimary.withAlpha(0.75f) : theme::borderBright.withAlpha(0.70f));
        g.drawLine(tx, track.getY() + (isCenter ? 2.0f : 6.0f),
                   tx, track.getBottom() - (isCenter ? 2.0f : 6.0f),
                   isCenter ? 1.8f : 1.1f);
    }

    // Crisp precision needle (clear colored deflection fill + sharp white-core indicator)
    if (showPitch)
    {
        const float norm = juce::jlimit(-1.0f, 1.0f, smoothedCents / 50.0f);
        const float needleX = centerX + norm * halfW;

        const float fillLeft = std::min(centerX, needleX);
        const float fillW = std::abs(needleX - centerX);
        if (fillW > 1.0f)
        {
            g.setColour(needleCol.withAlpha(0.34f * act));
            g.fillRoundedRectangle(fillLeft, track.getY() + 4.0f, fillW, track.getHeight() - 8.0f, 3.0f);
        }

        g.setColour(needleCol.withAlpha(0.96f * act));
        g.fillRoundedRectangle(needleX - 3.0f, track.getY() + 1.0f, 6.0f, track.getHeight() - 2.0f, 2.5f);
        g.setColour(juce::Colours::white.withAlpha(0.90f * act));
        g.fillRoundedRectangle(needleX - 1.0f, track.getY() + 3.0f, 2.0f, track.getHeight() - 6.0f, 1.0f);
    }

    // Scale legend below track
    auto legend = juce::Rectangle<float>(track.getX(), track.getBottom() + 4.0f, track.getWidth(), 16.0f);
    g.setColour(theme::textSecondary.withAlpha(0.8f));
    g.setFont(theme::makeFont(10.5f, false, true));
    g.drawText("-50", juce::Rectangle<float>(legend.getX(), legend.getY(), 36.0f, 16.0f), juce::Justification::centredLeft);
    g.drawText("0", juce::Rectangle<float>(centerX - 15.0f, legend.getY(), 30.0f, 16.0f), juce::Justification::centred);
    g.drawText("+50", juce::Rectangle<float>(legend.getRight() - 36.0f, legend.getY(), 36.0f, 16.0f), juce::Justification::centredRight);
}

} // namespace brassboard
