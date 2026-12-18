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
    bool isEditorOpen(const juce::String& slotId) const;

    // Coordination hooks so an embedded plugin dock never holds a duplicate editor
    // for the same AudioProcessor while a floating window is open.
    std::function<void(const juce::String& slotId)> onBeforeOpenEditor;
    std::function<void(const juce::String& slotId)> onAfterOpenEditor;
    std::function<void(const juce::String& slotId)> onEditorClosed;

private:
    class PluginEditorWindow : public juce::DocumentWindow
    {
    public:
        PluginEditorWindow(const juce::String& title,
                           juce::AudioProcessorEditor* editor,
                           std::function<void()> onClose);
        ~PluginEditorWindow() override;
        void closeButtonPressed() override;

    private:
        std::function<void()> closeCallback;
        bool closePending = false;
    };

    std::shared_ptr<bool> aliveToken = std::make_shared<bool>(true);
    std::map<juce::String, std::unique_ptr<PluginEditorWindow>> windows;
};

} // namespace brassboard
