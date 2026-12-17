#include "UI/PluginWindowManager.h"

namespace brassboard {

PluginWindowManager::PluginEditorWindow::PluginEditorWindow(const juce::String& title,
                                                            juce::AudioProcessorEditor* editor,
                                                            std::function<void()> onClose)
    : juce::DocumentWindow(title, theme::bgPanel, juce::DocumentWindow::closeButton | juce::DocumentWindow::minimiseButton),
      closeCallback(std::move(onClose))
{
    setUsingNativeTitleBar(true);
    setContentOwned(editor, true);
    setResizable(editor->isResizable(), false);
    centreWithSize(getWidth(), getHeight());
    setAlwaysOnTop(false);
    setVisible(true);
}

void PluginWindowManager::PluginEditorWindow::closeButtonPressed()
{
    if (closeCallback)
        closeCallback();
}

PluginWindowManager::~PluginWindowManager()
{
    closeAllEditors();
}

void PluginWindowManager::openOrFocusEditor(const std::shared_ptr<FxSlotNode>& slot)
{
    if (!slot || !slot->getProcessor())
        return;

    const auto slotId = slot->getId();
    auto it = windows.find(slotId);
    if (it != windows.end() && it->second != nullptr)
    {
        it->second->toFront(true);
        return;
    }

    auto* proc = slot->getProcessor();
    juce::AudioProcessorEditor* editor = proc->hasEditor()
        ? proc->createEditorAndMakeActive()
        : new juce::GenericAudioProcessorEditor(*proc);

    if (editor == nullptr)
        return;

    const juce::String title = slot->getConfig().displayName + " (" + slot->getConfig().pluginDesc.pluginFormatName + ")";
    auto win = std::make_unique<PluginEditorWindow>(title, editor, [this, slotId]()
    {
        closeEditorForSlot(slotId);
    });

    windows[slotId] = std::move(win);
}

void PluginWindowManager::closeEditorForSlot(const juce::String& slotId)
{
    windows.erase(slotId);
}

void PluginWindowManager::closeAllEditors()
{
    windows.clear();
}

} // namespace brassboard
