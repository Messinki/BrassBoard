#pragma once

#include "Audio/FxSlotNode.h"
#include "Audio/HighPassFilterProcessor.h"
#include "Model/RigModels.h"
#include "UI/PluginWindowManager.h"
#include "UI/Theme.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_gui_extra/juce_gui_extra.h>
#include <functional>
#include <memory>

namespace brassboard {

/**
 * Embedded Plugin UI & Built-in Effect Parameter Dock for the bottom of Edit Mode's center column.
 *
 * - Hosts third-party AU / VST3 plugin UIs inside a natively clipped macOS NSScrollView so large
 *   plugin windows (e.g. FabFilter Pro-R, Timeless 3) never bleed outside the dock and support
 *   smooth trackpad scrolling + 1-click "Pop Out" / "Dock Here" transitions.
 * - Hosts built-in BrassBoard editors (Poly Pitch Shifter, High-Pass Filter node) directly as
 *   responsive JUCE views filling the dock cleanly.
 * - Displays the channel's Default Input High-Pass Filter panel when DRY INPUT is selected,
 *   or the Wet Output summary card when WET OUTPUT is selected.
 * - Lazily detaches native AU/VST3 editors whenever hidden (e.g. in Performance Mode) so live
 *   stage performance incurs zero plugin UI GPU/CPU overhead.
 */
class PluginDockComponent : public juce::Component,
                            private juce::AsyncUpdater
{
public:
    explicit PluginDockComponent(PluginWindowManager& winMgr);
    ~PluginDockComponent() override;

    // Show an FX or Utility slot's Plugin UI (or Floating-Window notice if popped out).
    // Calling repeatedly with the same live slot updates header text without recreating the editor.
    void showSlot(const std::shared_ptr<FxSlotNode>& slot, juce::Colour accentColour);

    // Show the channel's built-in Default Input High-Pass Filter panel (when DRY INPUT is selected).
    void showDefaultInputHpf(const InputChannelConfig& ch);

    // Keep the Default Input HPF controls in sync when edited from the Left Column sidebar.
    void syncDefaultInputHpfState(bool enabled, float cutoffHz, int slopeDb);

    // Show the Wet Output stage summary (when WET OUTPUT is selected).
    void showWetOutputInfo(const InputChannelConfig& ch, bool globalAuditionDry);

    // Sync the Wet Output master gain slider if edited in the Left Column sidebar.
    void syncWetOutputState(const InputChannelConfig& ch, bool globalAuditionDry);

    // Show empty/unselected hint.
    void showEmpty(const juce::String& titleText, const juce::String& detailText);

    // Immediately destroy any active embedded AudioProcessorEditor (call before removing a slot,
    // loading a RigSet, popping out to floating window, switching to Performance Mode, or shutdown).
    void clearEmbeddedEditor();
    void clearIfShowingSlot(const juce::String& slotId);

    juce::String getHostedSlotId() const noexcept { return hostedSlotId; }

    std::function<void(float cutoffHz, int slopeDb)> onDefaultHpfChanged;
    std::function<void(float wetMasterLinear)> onWetMasterChanged;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void visibilityChanged() override;
    void parentHierarchyChanged() override;

private:
    enum class Mode
    {
        Empty = 0,
        DryInputHpf,
        WetOutputInfo,
        SlotFloating,
        SlotEmbedded
    };

    class BuiltinEditorViewportContent;
    struct NativeHostImpl;

    PluginWindowManager& windowManager;
    Mode currentMode = Mode::Empty;
    juce::Colour currentAccent = theme::accentCyan;
    juce::String headerTitleText = "PLUGIN UI";
    juce::String headerBadgeText;
    juce::String hostedSlotId;
    juce::AudioProcessor* hostedProcessorPtr = nullptr;
    std::weak_ptr<FxSlotNode> targetSlotWeak;
    bool usingNativeHost = false;
    bool suppressCallbacks = false;

    // Header buttons
    juce::TextButton popOutButton { "Pop Out" };
    juce::TextButton focusFloatingButton { "Bring to Front" };
    juce::TextButton dockBackButton { "Dock Here" };

    // Empty / Floating notice text
    juce::Label statusHeading;
    juce::Label statusBody;

    // Built-in / JUCE editor host
    juce::Viewport juceEditorViewport;
    std::unique_ptr<BuiltinEditorViewportContent> juceEditorHolder;
    std::unique_ptr<juce::AudioProcessorEditor> embeddedJuceEditor;

    // Native macOS NSScrollView host for AU / VST3 plugin editors
    std::unique_ptr<NativeHostImpl> nativeHost;

    // Default Input HPF controls (shown when DRY INPUT is selected; enable toggle lives in Input Channels)
    bool defaultHpfEnabledState = true;
    juce::Label defaultHpfFreqLbl { {}, "Cutoff" };
    juce::Slider defaultHpfFreqSlider;
    juce::Label defaultHpfSlopeLbl { {}, "Slope" };
    juce::ComboBox defaultHpfSlopeBox;
    juce::TextButton defaultHpfPreset80  { "80 Hz" };
    juce::TextButton defaultHpfPreset100 { "100 Hz" };
    juce::TextButton defaultHpfPreset130 { "130 Hz" };
    juce::TextButton defaultHpfPreset180 { "180 Hz" };
    juce::Label defaultHpfHintLbl;
    HighPassResponseGraph defaultHpfGraph { 20.0f, 400.0f };

    // Wet Output stage controls (shown when WET OUTPUT is selected)
    juce::Label wetOutInfoLbl;
    juce::Label wetOutGainLbl { {}, "Channel Wet Master" };
    juce::Slider wetOutGainSlider;

    juce::Rectangle<int> headerBounds;
    juce::Rectangle<int> bodyBounds;

    void setModeVisibility();
    void ensureSlotEditorAttached();
    void destroyEditorsOnly();
    void updateJuceEditorBounds();
    void emitDefaultHpfChange();
    void updateDefaultHpfPresetHighlights(bool enabled, float cutoffHz);
    void handleAsyncUpdate() override;
};

} // namespace brassboard
