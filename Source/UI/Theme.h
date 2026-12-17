#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace brassboard::theme {

inline const juce::Colour bgDeep        { 0xFF090B10 };
inline const juce::Colour bgHeader      { 0xFF0E121B };
inline const juce::Colour bgPanel       { 0xFF121723 };
inline const juce::Colour bgCard        { 0xFF181F2E };
inline const juce::Colour bgCardHover   { 0xFF20293D };
inline const juce::Colour borderSubtle  { 0xFF253047 };
inline const juce::Colour borderBright  { 0xFF3A4B6C };

inline const juce::Colour textPrimary   { 0xFFF4F7FC };
inline const juce::Colour textSecondary { 0xFF94A3B8 };
inline const juce::Colour textMuted     { 0xFF64748B };

inline const juce::Colour accentCyan    { 0xFF38BDF8 };
inline const juce::Colour accentViolet  { 0xFFA855F7 };
inline const juce::Colour accentAmber   { 0xFFF59E0B };
inline const juce::Colour accentGreen   { 0xFF22C55E };
inline const juce::Colour accentRed     { 0xFFEF4444 };
inline const juce::Colour accentBrass   { 0xFFEAB308 };

inline juce::Font makeFont(float height, bool bold = false, bool mono = false)
{
    auto opts = juce::FontOptions(height);
    if (mono)
        opts = opts.withName(juce::Font::getDefaultMonospacedFontName());
    if (bold)
        opts = opts.withStyle("Bold");
    return juce::Font(opts);
}

class BrassLookAndFeel : public juce::LookAndFeel_V4
{
public:
    BrassLookAndFeel()
    {
        setColour(juce::ResizableWindow::backgroundColourId, bgDeep);
        setColour(juce::DocumentWindow::backgroundColourId, bgDeep);
        setColour(juce::Label::textColourId, textPrimary);
        setColour(juce::TextButton::buttonColourId, bgCard);
        setColour(juce::TextButton::buttonOnColourId, accentCyan.withAlpha(0.28f));
        setColour(juce::TextButton::textColourOffId, textPrimary);
        setColour(juce::TextButton::textColourOnId, textPrimary);
        setColour(juce::ComboBox::backgroundColourId, bgCard);
        setColour(juce::ComboBox::textColourId, textPrimary);
        setColour(juce::ComboBox::outlineColourId, borderSubtle);
        setColour(juce::ComboBox::arrowColourId, textSecondary);
        setColour(juce::PopupMenu::backgroundColourId, bgPanel);
        setColour(juce::PopupMenu::textColourId, textPrimary);
        setColour(juce::PopupMenu::highlightedBackgroundColourId, accentCyan.withAlpha(0.25f));
        setColour(juce::PopupMenu::highlightedTextColourId, textPrimary);
        setColour(juce::TextEditor::backgroundColourId, bgDeep);
        setColour(juce::TextEditor::textColourId, textPrimary);
        setColour(juce::TextEditor::outlineColourId, borderSubtle);
        setColour(juce::TextEditor::focusedOutlineColourId, accentCyan);
        setColour(juce::Slider::backgroundColourId, bgDeep);
        setColour(juce::Slider::trackColourId, accentCyan);
        setColour(juce::Slider::thumbColourId, textPrimary);
        setColour(juce::ToggleButton::textColourId, textPrimary);
        setColour(juce::ToggleButton::tickColourId, accentCyan);
        setColour(juce::ScrollBar::thumbColourId, borderBright);
        setColour(juce::ListBox::backgroundColourId, bgPanel);
        setColour(juce::ListBox::outlineColourId, borderSubtle);
    }

    void drawButtonBackground(juce::Graphics& g,
                              juce::Button& button,
                              const juce::Colour& backgroundColour,
                              bool isHighlighted,
                              bool isDown) override
    {
        auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
        auto base = backgroundColour;
        if (isDown)
            base = base.brighter(0.18f);
        else if (isHighlighted)
            base = base.brighter(0.08f);

        g.setColour(base);
        g.fillRoundedRectangle(bounds, 6.0f);

        g.setColour(button.getToggleState() ? accentCyan.withAlpha(0.75f) : borderSubtle);
        g.drawRoundedRectangle(bounds, 6.0f, 1.0f);
    }

    void drawComboBox(juce::Graphics& g, int width, int height, bool,
                      int, int, int, int, juce::ComboBox& box) override
    {
        auto bounds = juce::Rectangle<float>(0.5f, 0.5f, static_cast<float>(width) - 1.0f, static_cast<float>(height) - 1.0f);
        g.setColour(box.findColour(juce::ComboBox::backgroundColourId));
        g.fillRoundedRectangle(bounds, 6.0f);
        g.setColour(box.hasKeyboardFocus(true) ? accentCyan : borderSubtle);
        g.drawRoundedRectangle(bounds, 6.0f, 1.0f);

        juce::Path arrow;
        const float cx = static_cast<float>(width) - 14.0f;
        const float cy = static_cast<float>(height) * 0.5f;
        arrow.addTriangle(cx - 4.0f, cy - 2.0f, cx + 4.0f, cy - 2.0f, cx, cy + 3.0f);
        g.setColour(textSecondary);
        g.fillPath(arrow);
    }

    juce::Font getTextButtonFont(juce::TextButton&, int buttonHeight) override
    {
        return makeFont(juce::jlimit(11.0f, 15.0f, static_cast<float>(buttonHeight) * 0.48f), true);
    }

    juce::Font getComboBoxFont(juce::ComboBox& box) override
    {
        return makeFont(juce::jlimit(12.0f, 15.0f, static_cast<float>(box.getHeight()) * 0.48f), false);
    }
};

} // namespace brassboard::theme
