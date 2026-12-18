#pragma once

#include "Audio/AudioEngine.h"
#include "Audio/HighPassFilterProcessor.h"
#include "Model/RigModels.h"
#include "UI/Theme.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <cmath>

namespace brassboard::ui {

inline void configureGainDbSlider(juce::Slider& slider, double defaultReturnDb = 0.0)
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

inline void configurePercentSlider(juce::Slider& slider, double defaultReturn = 0.0)
{
    slider.setRange(0.0, 1.0, 0.01);
    slider.setSkewFactor(1.0);
    slider.setDoubleClickReturnValue(true, defaultReturn);
    slider.setTextValueSuffix("");
    slider.textFromValueFunction = [](double v) -> juce::String
    {
        return juce::String(static_cast<int>(std::round(v * 100.0))) + "%";
    };
    slider.valueFromTextFunction = [](const juce::String& text) -> double
    {
        const auto cleaned = text.trim().retainCharacters("0123456789.-");
        return juce::jlimit(0.0, 1.0, cleaned.getDoubleValue() / 100.0);
    };
    slider.updateText();
}

struct SlotVisualAssignment
{
    juce::Colour accent = theme::accentViolet;
    juce::StringArray assignedPedals;
};

/**
 * Single source of truth for a slot's accent color & assigned pedal tags across
 * PatchGraphComponent, ChannelNodeSidebar, and PluginDockComponent.
 */
inline SlotVisualAssignment resolveSlotVisualAssignment(const FxSlotConfig& slotCfg,
                                                        const std::shared_ptr<FxSlotNode>& liveSlot,
                                                        const std::array<FcbPedalConfig, 10>& pedals,
                                                        const std::array<ExpressionPedalConfig, 2>& exps)
{
    SlotVisualAssignment out;
    bool pickedColor = false;

    for (const auto& p : pedals)
    {
        if (p.action == PedalActionType::ToggleFxSlot && p.targetSlotId == slotCfg.id)
        {
            out.assignedPedals.add("P" + juce::String(p.pedalNumber));
            if (!pickedColor)
            {
                out.accent = juce::Colour(p.accentColorArgb);
                pickedColor = true;
            }
        }
    }

    for (const auto& e : exps)
    {
        if ((e.targetType == ExpressionTargetType::SlotSendGain
             || e.targetType == ExpressionTargetType::SlotWetGain
             || e.targetType == ExpressionTargetType::PluginParameter)
            && e.targetSlotId == slotCfg.id)
        {
            out.assignedPedals.add(e.index == 0 ? "EXP A" : "EXP B");
            if (!pickedColor)
            {
                out.accent = juce::Colour(e.accentColorArgb);
                pickedColor = true;
            }
        }
    }

    if (!pickedColor)
    {
        const bool isHpf = liveSlot && (dynamic_cast<HighPassFilterProcessor*>(liveSlot->getProcessor()) != nullptr);
        const auto ln = (slotCfg.displayName.isNotEmpty() ? slotCfg.displayName : slotCfg.pluginDesc.name).toLowerCase();
        if (isHpf || ln.contains("high-pass") || ln.contains("highpass") || ln.contains("hpf"))
            out.accent = theme::accentAmber;
        else if (isPreFxUtilityPluginName(slotCfg.pluginDesc.name))
            out.accent = juce::Colour(0xFF14B8A6);
        else if (ln.contains("timeless") || ln.contains("delay") || ln.contains("echo"))
            out.accent = theme::accentCyan;
        else if (ln.contains("pitch") || ln.contains("oct"))
            out.accent = juce::Colour(0xFFFB7185);
        else
            out.accent = theme::accentViolet;
    }

    return out;
}

} // namespace brassboard::ui
