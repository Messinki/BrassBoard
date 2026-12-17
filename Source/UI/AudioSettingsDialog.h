#pragma once

#include "Audio/AudioEngine.h"
#include "Midi/MidiRouter.h"
#include "UI/Theme.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <functional>

namespace brassboard {

/**
 * Preferences Dialog:
 * - macOS CoreAudio (Focusrite Clarett 8Pre USB) device, sample rate, buffer size & live round-trip ms
 * - Multi-device CoreMIDI enable checkboxes + live MIDI monitor
 * - MIDI Pedalboard Templates (.txt files in MidiTemplates/, e.g. "FCB 1") with inline text editor,
 *   New/Reload/Open Folder buttons, and 1-click "Apply to Current Set"
 */
class AudioSettingsDialog : public juce::Component,
                            private juce::Timer
{
public:
    AudioSettingsDialog(AudioEngine& engine,
                        MidiRouter& midi,
                        std::function<void()> onRigTriggersUpdated = nullptr);
    ~AudioSettingsDialog() override;

    static void showModal(AudioEngine& engine,
                          MidiRouter& midi,
                          juce::Component* parent,
                          std::function<void()> onRigTriggersUpdated = nullptr);

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    AudioEngine& audioEngine;
    MidiRouter& midiRouter;
    std::function<void()> rigUpdatedCallback;

    juce::Viewport audioViewport;
    std::unique_ptr<juce::AudioDeviceSelectorComponent> audioSelector;
    juce::Label latencyHeader;
    juce::Label midiHeader;
    juce::ToggleButton ignoreFcbBanksToggle { "Ignore FCB1010 Banks (Banks 00-09 route Buttons 1-10 identically)" };
    juce::Label midiMonitorLabel;
    juce::TextButton refreshMidiButton { "Rescan MIDI" };
    juce::Viewport midiViewport;
    juce::Component midiListContainer;
    juce::OwnedArray<juce::ToggleButton> midiToggles;

    juce::Rectangle<int> audioCardBounds;
    juce::Rectangle<int> midiCardBounds;
    juce::Rectangle<int> templateCardBounds;

    // MIDI Pedalboard Templates (.txt files)
    juce::Label templateHeader;
    juce::ComboBox templateSelector;
    juce::TextButton applyTemplateToSetBtn { "Apply to Set" };
    juce::TextButton newTemplateBtn { "New..." };
    juce::TextButton reloadTemplatesBtn { "Reload" };
    juce::TextButton openTemplatesFolderBtn { "Open Folder" };
    juce::TextEditor templateTextEditor;
    juce::TextButton saveTemplateBtn { "Save Template" };
    juce::TextButton deleteOrResetTemplateBtn { "Reset FCB 1" };
    juce::Label templateStatusLabel;

    std::vector<MidiBoardTemplate> cachedTemplates;
    bool suppressTemplateCallback = false;

    void rebuildMidiList();
    void rebuildTemplateSection();
    void loadSelectedTemplateIntoEditor();
    void saveEditorToActiveTemplate();
    void promptNewTemplate();
    void applyActiveTemplateToCurrentSet();
    void timerCallback() override;
};

} // namespace brassboard
