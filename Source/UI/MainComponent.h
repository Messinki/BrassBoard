#pragma once

#include "Audio/AudioEngine.h"
#include "Midi/MidiRouter.h"
#include "Model/RigSerializer.h"
#include "UI/AudioSettingsDialog.h"
#include "UI/EditView.h"
#include "UI/PerformanceView.h"
#include "UI/PluginWindowManager.h"
#include "UI/Theme.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <vector>

namespace brassboard {

class MainComponent : public juce::Component,
                      private juce::Timer
{
public:
    MainComponent();
    ~MainComponent() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    bool keyPressed(const juce::KeyPress& key) override;

private:
    theme::BrassLookAndFeel lookAndFeel;

    AudioEngine audioEngine;
    MidiRouter midiRouter;
    PluginWindowManager pluginWindows;

    PerformanceView performanceView;
    EditView editView;

    // Top Header Controls
    juce::ComboBox setSelector;
    juce::TextButton saveSetBtn { "Save" };
    juce::TextButton saveAsSetBtn { "Save As" };
    juce::TextButton newSetBtn { "New Set" };
    juce::TextButton deleteSetBtn { "Del" };

    juce::TextButton perfModeBtn { "PERFORMANCE" };
    juce::TextButton editModeBtn { "EDIT RIG" };

    juce::TextButton auditionDryBtn { "AUDITION DRY" };
    juce::TextButton audioSettingsBtn { "Audio / MIDI" };

    std::vector<SavedSetEntry> savedSets;
    bool isPerformanceMode = true;
    int midiPollDivider = 0;
    bool lastMidiLitState = false;
    bool lastMidiStaleState = false;

    void setViewMode(bool performance);
    void bootstrapInitialRig();
    void refreshSavedSetDropdown(const juce::String& selectName = {});
    void loadSelectedSetByIndex(int index);
    void promptSaveAs();
    void promptNewSet();
    void deleteCurrentSet();

    void timerCallback() override;
};

} // namespace brassboard
