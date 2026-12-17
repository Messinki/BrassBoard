#pragma once

#include "Audio/FxSlotNode.h"
#include "UI/Theme.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <map>
#include <memory>

namespace brassboard {

/**
 * Manages floating native macOS windows hosting real AU / VST3 plugin UIs
 * (e.g. FabFilter Pro-R, FabFilter Timeless 3, Soundtoys SpaceBlender).
 */
class PluginWindowManager
{
public:
    PluginWindowManager() = default;
    ~PluginWindowManager();

    void openOrFocusEditor(const std::shared_ptr<FxSlotNode>& slot);
    void closeEditorForSlot(const juce::String& slotId);
    void closeAllEditors();

private:
    class PluginEditorWindow : public juce::DocumentWindow
    {
    public:
        PluginEditorWindow(const juce::String& title,
                           juce::AudioProcessorEditor* editor,
                           std::function<void()> onClose);
        void closeButtonPressed() override;

    private:
        std::function<void()> closeCallback;
    };

    std::map<juce::String, std::unique_ptr<PluginEditorWindow>> windows;
};

} // namespace brassboard
