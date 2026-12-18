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

PluginWindowManager::PluginEditorWindow::~PluginEditorWindow()
{
    if (auto* ed = dynamic_cast<juce::AudioProcessorEditor*>(getContentComponent()))
    {
        if (auto* proc = ed->getAudioProcessor())
            proc->editorBeingDeleted(ed);
    }
    clearContentComponent();
}

void PluginWindowManager::PluginEditorWindow::closeButtonPressed()
{
    if (closePending)
        return;
    closePending = true;

    // Hide immediately and defer actual NSWindow + AudioProcessorEditor teardown to the
    // next message-loop tick so macOS AppKit finishes windowShouldClose: cleanly first!
    setVisible(false);
    juce::MessageManager::callAsync([cb = closeCallback]()
    {
        if (cb)
            cb();
    });
}

PluginWindowManager::~PluginWindowManager()
{
    if (aliveToken)
        *aliveToken = false;
    closeAllEditors();
}

bool PluginWindowManager::isEditorOpen(const juce::String& slotId) const
{
    auto it = windows.find(slotId);
    return it != windows.end() && it->second != nullptr;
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

    // Release any docked/embedded editor for this slot BEFORE creating a floating editor
    // so the AudioProcessor never has two active editors simultaneously.
    if (onBeforeOpenEditor)
        onBeforeOpenEditor(slotId);

    auto* proc = slot->getProcessor();
    juce::AudioProcessorEditor* editor = proc->hasEditor()
        ? proc->createEditorAndMakeActive()
        : new juce::GenericAudioProcessorEditor(*proc);

    if (editor == nullptr)
        return;

    const juce::String title = slot->getConfig().displayName + " (" + slot->getConfig().pluginDesc.pluginFormatName + ")";
    std::weak_ptr<bool> weakAlive = aliveToken;
    auto win = std::make_unique<PluginEditorWindow>(title, editor, [this, weakAlive, slotId]()
    {
        if (auto alive = weakAlive.lock(); alive && *alive)
            closeEditorForSlot(slotId);
    });

    windows[slotId] = std::move(win);

    if (onAfterOpenEditor)
        onAfterOpenEditor(slotId);
}

void PluginWindowManager::closeEditorForSlot(const juce::String& slotId)
{
    // Copy key by value BEFORE erasing from `windows`, since `slotId` may reference a capture
    // inside the closing window's own callback!
    const juce::String idCopy = slotId;
    const bool existed = (windows.erase(idCopy) > 0);
    if (existed && onEditorClosed)
        onEditorClosed(idCopy);
}

void PluginWindowManager::closeAllEditors()
{
    windows.clear();
}

} // namespace brassboard
