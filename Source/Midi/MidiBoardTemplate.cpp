#include "Midi/MidiBoardTemplate.h"
#include "Audio/AudioEngine.h"
#include <algorithm>

namespace brassboard {

namespace {

juce::String sanitizeTemplateFileName(const juce::String& name)
{
    auto safe = juce::File::createLegalFileName(name.trim());
    if (safe.isEmpty())
        safe = "FCB 1";
    return safe;
}

bool parseTypeToken(const juce::String& token, MidiTriggerType& outType)
{
    const auto t = token.trim().toLowerCase();
    if (t == "note" || t == "noteon" || t == "midi note")
    {
        outType = MidiTriggerType::Note;
        return true;
    }
    if (t == "cc" || t == "control" || t == "controlchange" || t == "midi cc")
    {
        outType = MidiTriggerType::CC;
        return true;
    }
    if (t == "pc" || t == "program" || t == "programchange" || t == "program change")
    {
        outType = MidiTriggerType::ProgramChange;
        return true;
    }
    return false;
}

juce::String typeToToken(MidiTriggerType t)
{
    switch (t)
    {
        case MidiTriggerType::Note:          return "Note";
        case MidiTriggerType::CC:            return "CC";
        case MidiTriggerType::ProgramChange: return "PC";
        case MidiTriggerType::BoardTemplate: break;
    }
    return "Note";
}

} // namespace

const MidiTemplateControl* MidiBoardTemplate::findControlByName(const juce::String& controlName) const
{
    const auto trimmed = controlName.trim();
    for (const auto& c : controls)
    {
        if (c.name.equalsIgnoreCase(trimmed))
            return &c;
    }
    return nullptr;
}

const MidiTemplateControl* MidiBoardTemplate::findControlMatchingMidi(MidiTriggerType type, int channel, int number) const
{
    // Prefer exact channel match first, then Any-channel match
    const MidiTemplateControl* anyChFallback = nullptr;
    for (const auto& c : controls)
    {
        if (c.type != type || c.number != number)
            continue;
        if (c.midiChannel == channel)
            return &c;
        if (c.midiChannel == 0 && anyChFallback == nullptr)
            anyChFallback = &c;
    }
    return anyChFallback;
}

juce::String MidiBoardTemplate::toText() const
{
    juce::String out;
    out << "# BrassBoard MIDI Pedalboard Template: " << name << "\n";
    out << "# Format: Control Name = Type, Channel, Number\n";
    out << "#   Type   : Note, CC, or PC\n";
    out << "#   Channel: 1-16 (or Any)\n";
    out << "#   Number : 0-127\n\n";

    for (const auto& c : controls)
    {
        const juce::String chStr = (c.midiChannel > 0) ? juce::String(c.midiChannel) : "Any";
        out << c.name << " = " << typeToToken(c.type) << ", " << chStr << ", " << juce::String(c.number) << "\n";
    }
    return out;
}

juce::String MidiBoardTemplate::toCompactSummary() const
{
    juce::StringArray parts;
    for (const auto& c : controls)
        parts.add(c.name + ": " + c.toMidiDetailString());
    return parts.joinIntoString("  |  ");
}

bool MidiBoardTemplate::parseFromText(const juce::String& templateName,
                                      const juce::String& text,
                                      MidiBoardTemplate& outTemplate,
                                      juce::String* outError)
{
    MidiBoardTemplate tpl;
    tpl.name = templateName.trim().isNotEmpty() ? templateName.trim() : "Untitled Board";

    juce::StringArray lines;
    lines.addLines(text);

    for (int lineIdx = 0; lineIdx < lines.size(); ++lineIdx)
    {
        auto line = lines[lineIdx].trim();
        if (line.isEmpty() || line.startsWith("#") || line.startsWith("//") || line.startsWith(";"))
            continue;

        // Strip inline comments after '#'
        const int commentPos = line.indexOfChar('#');
        if (commentPos >= 0)
            line = line.substring(0, commentPos).trim();
        if (line.isEmpty())
            continue;

        const int eqPos = line.indexOfChar('=');
        if (eqPos <= 0)
        {
            if (outError)
                *outError = "Line " + juce::String(lineIdx + 1) + ": expected 'Control Name = Type, Channel, Number'";
            return false;
        }

        const juce::String ctrlName = line.substring(0, eqPos).trim();
        const juce::String rhs = line.substring(eqPos + 1).trim();

        juce::StringArray tokens;
        tokens.addTokens(rhs, ",", "");
        tokens.trim();
        tokens.removeEmptyStrings();

        if (tokens.size() != 3)
        {
            if (outError)
                *outError = "Line " + juce::String(lineIdx + 1) + " ('" + ctrlName + "'): expected 3 comma-separated fields: Type, Channel, Number";
            return false;
        }

        MidiTemplateControl ctrl;
        ctrl.name = ctrlName;

        if (!parseTypeToken(tokens[0], ctrl.type))
        {
            if (outError)
                *outError = "Line " + juce::String(lineIdx + 1) + " ('" + ctrlName + "'): unknown type '" + tokens[0] + "' (use Note, CC, or PC)";
            return false;
        }

        const auto chTok = tokens[1].toLowerCase();
        if (chTok == "any" || chTok == "0" || chTok == "*")
        {
            ctrl.midiChannel = 0;
        }
        else
        {
            const juce::String digits = chTok.startsWith("ch") ? chTok.substring(2).trim() : chTok;
            const int ch = digits.getIntValue();
            if (ch < 1 || ch > 16)
            {
                if (outError)
                    *outError = "Line " + juce::String(lineIdx + 1) + " ('" + ctrlName + "'): channel must be 1-16 or Any";
                return false;
            }
            ctrl.midiChannel = ch;
        }

        const int num = tokens[2].getIntValue();
        if (num < 0 || num > 127)
        {
            if (outError)
                *outError = "Line " + juce::String(lineIdx + 1) + " ('" + ctrlName + "'): MIDI number must be 0-127";
            return false;
        }
        ctrl.number = num;

        tpl.controls.push_back(std::move(ctrl));
    }

    if (tpl.controls.empty())
    {
        if (outError)
            *outError = "Template contains no control mappings.";
        return false;
    }

    outTemplate = std::move(tpl);
    return true;
}

MidiBoardTemplate MidiBoardTemplate::createFcb1Default()
{
    MidiBoardTemplate tpl;
    tpl.name = "FCB 1";
    tpl.controls = {
        { "Button 1",  MidiTriggerType::Note, 6, 1 },
        { "Button 2",  MidiTriggerType::Note, 6, 2 },
        { "Button 3",  MidiTriggerType::Note, 6, 3 },
        { "Button 4",  MidiTriggerType::Note, 6, 4 },
        { "Button 5",  MidiTriggerType::Note, 6, 5 },
        { "Button 6",  MidiTriggerType::Note, 6, 6 },
        { "Button 7",  MidiTriggerType::Note, 6, 7 },
        { "Button 8",  MidiTriggerType::Note, 6, 8 },
        { "Button 9",  MidiTriggerType::Note, 6, 9 },
        { "Button 10", MidiTriggerType::Note, 6, 0 },
        { "Expr A",    MidiTriggerType::CC,   6, 1 },
        { "Expr B",    MidiTriggerType::CC,   6, 2 }
    };
    return tpl;
}

juce::File MidiTemplateManager::getTemplatesDirectory()
{
    auto dir = AudioEngine::getAppDataDirectory().getChildFile("MidiTemplates");
    if (!dir.exists())
        dir.createDirectory();
    return dir;
}

void MidiTemplateManager::ensureDefaultTemplatesExist()
{
    const auto fcb1File = getTemplatesDirectory().getChildFile("FCB 1.txt");
    if (!fcb1File.existsAsFile())
    {
        auto fcb1 = MidiBoardTemplate::createFcb1Default();
        fcb1.sourceFile = fcb1File;
        fcb1File.replaceWithText(fcb1.toText());
    }
}

std::vector<MidiBoardTemplate> MidiTemplateManager::loadAllTemplates()
{
    ensureDefaultTemplatesExist();

    std::vector<MidiBoardTemplate> list;
    const auto dir = getTemplatesDirectory();

    for (const auto& f : dir.findChildFiles(juce::File::findFiles, false, "*.txt"))
    {
        const auto name = f.getFileNameWithoutExtension().trim();
        MidiBoardTemplate tpl;
        if (MidiBoardTemplate::parseFromText(name, f.loadFileAsString(), tpl))
        {
            tpl.sourceFile = f;
            list.push_back(std::move(tpl));
        }
    }

    if (list.empty())
    {
        auto fallback = MidiBoardTemplate::createFcb1Default();
        fallback.sourceFile = dir.getChildFile("FCB 1.txt");
        list.push_back(std::move(fallback));
    }

    std::sort(list.begin(), list.end(), [](const MidiBoardTemplate& a, const MidiBoardTemplate& b)
    {
        const bool aIsFcb1 = a.name.equalsIgnoreCase("FCB 1");
        const bool bIsFcb1 = b.name.equalsIgnoreCase("FCB 1");
        if (aIsFcb1 != bIsFcb1)
            return aIsFcb1;
        return a.name.compareIgnoreCase(b.name) < 0;
    });

    return list;
}

bool MidiTemplateManager::saveTemplate(const MidiBoardTemplate& tpl)
{
    const auto file = getTemplatesDirectory().getChildFile(sanitizeTemplateFileName(tpl.name) + ".txt");
    return file.replaceWithText(tpl.toText());
}

bool MidiTemplateManager::saveTemplateText(const juce::String& name,
                                           const juce::String& rawText,
                                           juce::String* outError)
{
    MidiBoardTemplate parsed;
    if (!MidiBoardTemplate::parseFromText(name, rawText, parsed, outError))
        return false;

    const auto file = getTemplatesDirectory().getChildFile(sanitizeTemplateFileName(name) + ".txt");
    if (!file.replaceWithText(rawText))
    {
        if (outError)
            *outError = "Could not write template file to disk.";
        return false;
    }
    return true;
}

bool MidiTemplateManager::deleteTemplateByName(const juce::String& name)
{
    if (name.equalsIgnoreCase("FCB 1"))
        return false; // Always preserve built-in FCB 1 default template
    const auto file = getTemplatesDirectory().getChildFile(sanitizeTemplateFileName(name) + ".txt");
    return file.existsAsFile() && file.deleteFile();
}

juce::String MidiTemplateManager::loadActiveTemplateName()
{
    const auto f = AudioEngine::getAppDataDirectory().getChildFile("active_midi_template.txt");
    if (f.existsAsFile())
    {
        const auto s = f.loadFileAsString().trim();
        if (s.isNotEmpty())
            return s;
    }
    return "FCB 1";
}

void MidiTemplateManager::saveActiveTemplateName(const juce::String& name)
{
    const auto f = AudioEngine::getAppDataDirectory().getChildFile("active_midi_template.txt");
    f.replaceWithText(name.trim().isNotEmpty() ? name.trim() : "FCB 1");
}

bool MidiTemplateManager::loadIgnoreFcbBanks()
{
    const auto f = AudioEngine::getAppDataDirectory().getChildFile("ignore_fcb_banks.txt");
    if (f.existsAsFile())
    {
        const auto s = f.loadFileAsString().trim().toLowerCase();
        if (s == "0" || s == "false" || s == "off")
            return false;
        if (s == "1" || s == "true" || s == "on")
            return true;
    }
    return true; // Default ON: Buttons 1-10 behave identically across FCB1010 Banks 00-09
}

void MidiTemplateManager::saveIgnoreFcbBanks(bool ignore)
{
    const auto f = AudioEngine::getAppDataDirectory().getChildFile("ignore_fcb_banks.txt");
    f.replaceWithText(ignore ? "1" : "0");
}

} // namespace brassboard
