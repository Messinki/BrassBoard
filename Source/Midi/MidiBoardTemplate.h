#pragma once

#include "Model/RigModels.h"
#include <juce_core/juce_core.h>
#include <vector>

namespace brassboard {

struct MidiTemplateControl
{
    juce::String name;                         // e.g. "Button 1".."Button 10", "Expr A", "Expr B"
    MidiTriggerType type = MidiTriggerType::Note; // Underlying wire type: Note, CC, or ProgramChange
    int midiChannel = 6;                       // 0 = Any, 1..16 = specific MIDI channel
    int number = 1;                            // 0..127

    juce::String toMidiDetailString() const
    {
        juce::String ch = (midiChannel > 0) ? ("Ch" + juce::String(midiChannel) + " ") : "AnyCh ";
        switch (type)
        {
            case MidiTriggerType::Note:          return ch + "Note " + juce::String(number);
            case MidiTriggerType::CC:            return ch + "CC " + juce::String(number);
            case MidiTriggerType::ProgramChange: return ch + "PC " + juce::String(number);
            case MidiTriggerType::BoardTemplate: break;
        }
        return ch + juce::String(number);
    }
};

/**
 * Small human-readable text template mapping logical floorboard control names
 * (e.g. "Button 1".."Button 10", "Expr A", "Expr B") to concrete MIDI messages.
 *
 * Stored as .txt files in ~/Library/Application Support/BrassBoard/MidiTemplates/
 * Format per line:
 *   Control Name = Type, Channel, Number
 *   e.g.:
 *   Button 1 = Note, 6, 1
 *   Button 10 = Note, 6, 0
 *   Expr A = CC, 6, 1
 *   Expr B = CC, 6, 2
 */
struct MidiBoardTemplate
{
    juce::String name = "FCB 1";
    juce::File sourceFile;
    std::vector<MidiTemplateControl> controls;

    const MidiTemplateControl* findControlByName(const juce::String& controlName) const;
    const MidiTemplateControl* findControlMatchingMidi(MidiTriggerType type, int channel, int number) const;

    juce::String toText() const;
    juce::String toCompactSummary() const;

    static bool parseFromText(const juce::String& templateName,
                              const juce::String& text,
                              MidiBoardTemplate& outTemplate,
                              juce::String* outError = nullptr);

    // Built-in default recorded from user's Behringer FCB1010 ("FCB 1")
    static MidiBoardTemplate createFcb1Default();
};

/**
 * Manages MIDI controller template .txt files in BrassBoard's application data folder
 * and persists the user's selected active template across restarts.
 */
class MidiTemplateManager
{
public:
    static juce::File getTemplatesDirectory();
    static void ensureDefaultTemplatesExist();

    static std::vector<MidiBoardTemplate> loadAllTemplates();
    static bool saveTemplate(const MidiBoardTemplate& tpl);
    static bool saveTemplateText(const juce::String& name,
                                 const juce::String& rawText,
                                 juce::String* outError = nullptr);
    static bool deleteTemplateByName(const juce::String& name);

    static juce::String loadActiveTemplateName();
    static void saveActiveTemplateName(const juce::String& name);

    static bool loadIgnoreFcbBanks();
    static void saveIgnoreFcbBanks(bool ignore);
};

} // namespace brassboard
