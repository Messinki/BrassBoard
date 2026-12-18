#include "UI/PluginDockComponent.h"
#include "UI/UiHelpers.h"
#include <algorithm>
#include <cmath>

#if JUCE_MAC
 #import <Cocoa/Cocoa.h>

@interface BrassBoardFlippedDocView : NSView
@end

@implementation BrassBoardFlippedDocView
- (BOOL)isFlipped
{
    return YES;
}
@end
#endif

namespace brassboard {

// ============================================================================
// JUCE-native editor container (used for Built-in editors like Poly Pitch & HPF)
// ============================================================================
class PluginDockComponent::BuiltinEditorViewportContent : public juce::Component
{
public:
    std::function<void()> onChildResized;

    void childBoundsChanged(juce::Component*) override
    {
        if (onChildResized)
            onChildResized();
    }
};

// ============================================================================
// Native macOS NSScrollView host for AU / VST3 plugin editors
// ============================================================================
struct PluginDockComponent::NativeHostImpl
{
#if JUCE_MAC
    class NativeContentHolder : public juce::Component
    {
    public:
        std::function<void()> onChildBoundsChanged;

        NativeContentHolder()
        {
            setOpaque(true);
        }

        void paint(juce::Graphics& g) override
        {
            g.fillAll(theme::bgDeep);
        }

        void childBoundsChanged(juce::Component*) override
        {
            if (onChildBoundsChanged)
                onChildBoundsChanged();
        }
    };

    juce::NSViewComponent scrollHostComp;
    NSScrollView* scrollView = nil;
    BrassBoardFlippedDocView* docView = nil;
    std::unique_ptr<NativeContentHolder> contentHolder;
    std::unique_ptr<juce::AudioProcessorEditor> editor;

    NativeHostImpl()
    {
        scrollView = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 100, 100)];
        [scrollView setHasVerticalScroller:YES];
        [scrollView setHasHorizontalScroller:YES];
        [scrollView setAutohidesScrollers:YES];
        [scrollView setScrollerStyle:NSScrollerStyleOverlay];
        [scrollView setBorderType:NSNoBorder];
        [scrollView setDrawsBackground:YES];
        [scrollView setBackgroundColor:[NSColor colorWithSRGBRed:0.055 green:0.071 blue:0.106 alpha:1.0]];
        if (@available(macOS 10.14, *))
            [scrollView setAppearance:[NSAppearance appearanceNamed:NSAppearanceNameDarkAqua]];
        [scrollView setClipsToBounds:YES];

        docView = [[BrassBoardFlippedDocView alloc] initWithFrame:NSMakeRect(0, 0, 100, 100)];
        [scrollView setDocumentView:docView];

        scrollHostComp.setView(scrollView);
    }

    ~NativeHostImpl()
    {
        detachEditor();
        scrollHostComp.setView(nullptr);
       #if !__has_feature(objc_arc)
        [docView release];
        [scrollView release];
       #endif
        docView = nil;
        scrollView = nil;
    }

    bool isWindowReady() const noexcept
    {
        return scrollView != nil && docView != nil && [docView window] != nil && scrollHostComp.isShowing();
    }

    bool attachEditor(juce::AudioProcessor& proc, std::function<void()> onRelayout)
    {
        detachEditor();

        if (!isWindowReady())
            return false;

        juce::AudioProcessorEditor* rawEd = proc.hasEditor()
            ? proc.createEditorAndMakeActive()
            : new juce::GenericAudioProcessorEditor(proc);
        if (rawEd == nullptr)
            return false;

        contentHolder = std::make_unique<NativeContentHolder>();
        contentHolder->onChildBoundsChanged = [this, cb = std::move(onRelayout)]()
        {
            layout(false);
            if (cb)
                cb();
        };
        contentHolder->setSize(std::max(100, rawEd->getWidth()), std::max(60, rawEd->getHeight()));
        contentHolder->setVisible(true);
        contentHolder->addToDesktop(0, (__bridge void*) docView);

        editor.reset(rawEd);
        contentHolder->addAndMakeVisible(editor.get());
        editor->setTopLeftPosition(0, 0);

        layout(true);
        return true;
    }

    void detachEditor()
    {
        // Destroy the AU/VST3 AudioProcessorEditor FIRST while its parent NSView peer is still alive!
        if (editor != nullptr)
        {
            auto* ed = editor.get();
            if (auto* proc = ed->getAudioProcessor())
                proc->editorBeingDeleted(ed);
            if (contentHolder != nullptr)
                contentHolder->removeChildComponent(ed);
            editor.reset();
        }
        if (contentHolder != nullptr)
        {
            contentHolder->removeFromDesktop();
            contentHolder.reset();
        }
    }

    void layout(bool scrollToTopLeft)
    {
        if (scrollView == nil || docView == nil)
            return;

        const int viewW = std::max(1, scrollHostComp.getWidth());
        const int viewH = std::max(1, scrollHostComp.getHeight());

        if (editor == nullptr || contentHolder == nullptr)
        {
            [docView setFrame:NSMakeRect(0, 0, viewW, viewH)];
            return;
        }

        const int edW = std::max(100, editor->getWidth());
        const int edH = std::max(60, editor->getHeight());
        const int docW = std::max(viewW, edW);
        const int docH = std::max(viewH, edH);

        [docView setFrame:NSMakeRect(0, 0, docW, docH)];

        const int offX = std::max(0, (docW - edW) / 2);
        const int offY = std::max(0, (docH - edH) / 2);
        contentHolder->setBounds(offX, offY, edW, edH);
        editor->setTopLeftPosition(0, 0);

        if (scrollToTopLeft)
        {
            [[scrollView contentView] scrollToPoint:NSMakePoint(0, 0)];
            [scrollView reflectScrolledClipView:[scrollView contentView]];
        }
    }

    bool hasEditor() const noexcept { return editor != nullptr; }
#else
    juce::Component scrollHostComp;
    bool isWindowReady() const noexcept { return false; }
    bool attachEditor(juce::AudioProcessor&, std::function<void()>) { return false; }
    void detachEditor() {}
    void layout(bool) {}
    bool hasEditor() const noexcept { return false; }
#endif
};

// ============================================================================
// PluginDockComponent
// ============================================================================
PluginDockComponent::PluginDockComponent(PluginWindowManager& winMgr)
    : windowManager(winMgr),
      nativeHost(std::make_unique<NativeHostImpl>())
{
    popOutButton.setColour(juce::TextButton::buttonColourId, theme::accentCyan.withAlpha(0.20f));
    popOutButton.setColour(juce::TextButton::textColourOffId, theme::accentCyan);
    popOutButton.setTooltip("Open this plugin UI in a separate floating window");
    popOutButton.onClick = [this]()
    {
        if (auto slot = targetSlotWeak.lock())
        {
            const auto accent = currentAccent;
            destroyEditorsOnly();
            windowManager.openOrFocusEditor(slot);
            showSlot(slot, accent);
        }
    };
    addChildComponent(popOutButton);

    focusFloatingButton.setColour(juce::TextButton::buttonColourId, theme::accentCyan.withAlpha(0.20f));
    focusFloatingButton.setColour(juce::TextButton::textColourOffId, theme::accentCyan);
    focusFloatingButton.onClick = [this]()
    {
        if (auto slot = targetSlotWeak.lock())
            windowManager.openOrFocusEditor(slot);
    };
    addChildComponent(focusFloatingButton);

    dockBackButton.setColour(juce::TextButton::buttonColourId, theme::accentGreen.withAlpha(0.20f));
    dockBackButton.setColour(juce::TextButton::textColourOffId, juce::Colour(0xFF86EFAC));
    dockBackButton.onClick = [this]()
    {
        if (auto slot = targetSlotWeak.lock())
        {
            const auto id = slot->getId();
            const auto accent = currentAccent;
            windowManager.closeEditorForSlot(id);
            showSlot(slot, accent);
        }
    };
    addChildComponent(dockBackButton);

    statusHeading.setFont(theme::makeFont(13.5f, true));
    statusHeading.setColour(juce::Label::textColourId, theme::textPrimary);
    statusHeading.setJustificationType(juce::Justification::centred);
    addChildComponent(statusHeading);

    statusBody.setFont(theme::makeFont(12.0f, false));
    statusBody.setColour(juce::Label::textColourId, theme::textSecondary);
    statusBody.setJustificationType(juce::Justification::centredTop);
    addChildComponent(statusBody);

    // Built-in JUCE editor viewport
    juceEditorHolder = std::make_unique<BuiltinEditorViewportContent>();
    juceEditorHolder->onChildResized = [this]() { updateJuceEditorBounds(); };
    juceEditorViewport.setViewedComponent(juceEditorHolder.get(), false);
    juceEditorViewport.setScrollBarsShown(true, true);
    addChildComponent(juceEditorViewport);

    // Native macOS AU/VST3 host
    addChildComponent(nativeHost->scrollHostComp);

    // Default Input High-Pass Filter controls (DRY INPUT dock view; enable toggle lives in Input Channels)
    defaultHpfFreqLbl.setFont(theme::makeFont(11.5f, true));
    defaultHpfFreqLbl.setColour(juce::Label::textColourId, theme::textSecondary);
    addChildComponent(defaultHpfFreqLbl);

    defaultHpfFreqSlider.setRange(20.0, 400.0, 1.0);
    defaultHpfFreqSlider.setSkewFactorFromMidPoint(100.0);
    defaultHpfFreqSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    defaultHpfFreqSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 60, 22);
    defaultHpfFreqSlider.setTextValueSuffix(" Hz");
    defaultHpfFreqSlider.onValueChange = [this]() { if (!suppressCallbacks) emitDefaultHpfChange(); };
    addChildComponent(defaultHpfFreqSlider);

    defaultHpfSlopeLbl.setFont(theme::makeFont(11.5f, true));
    defaultHpfSlopeLbl.setColour(juce::Label::textColourId, theme::textSecondary);
    addChildComponent(defaultHpfSlopeLbl);

    defaultHpfSlopeBox.addItem("24 dB/oct (Butterworth)", 1);
    defaultHpfSlopeBox.addItem("12 dB/oct (Butterworth)", 2);
    defaultHpfSlopeBox.onChange = [this]() { if (!suppressCallbacks) emitDefaultHpfChange(); };
    addChildComponent(defaultHpfSlopeBox);

    auto wirePreset = [this](juce::TextButton& btn, float hz)
    {
        btn.onClick = [this, hz]()
        {
            defaultHpfFreqSlider.setValue(hz, juce::sendNotificationSync);
        };
        addChildComponent(btn);
    };
    wirePreset(defaultHpfPreset80, 80.0f);
    wirePreset(defaultHpfPreset100, 100.0f);
    wirePreset(defaultHpfPreset130, 130.0f);
    wirePreset(defaultHpfPreset180, 180.0f);

    defaultHpfHintLbl.setFont(theme::makeFont(11.0f, false));
    defaultHpfHintLbl.setColour(juce::Label::textColourId, theme::textMuted);
    defaultHpfHintLbl.setText(
        "Runs inline right after DRY INPUT (post-tuner, pre-FX) with zero latency — toggle it in Input Channels on the left. "
        "To place an extra HPF anywhere in the graph, add High-Pass Filter via + Add FX Plugin.",
        juce::dontSendNotification);
    addChildComponent(defaultHpfHintLbl);

    defaultHpfGraph.onCutoffDragged = [this](float hz)
    {
        defaultHpfFreqSlider.setValue(juce::jlimit(20.0f, 400.0f, hz), juce::sendNotificationSync);
    };
    addChildComponent(defaultHpfGraph);

    // Wet Output stage controls (WET OUTPUT dock view)
    wetOutInfoLbl.setFont(theme::makeFont(12.0f, false));
    wetOutInfoLbl.setColour(juce::Label::textColourId, theme::textSecondary);
    addChildComponent(wetOutInfoLbl);

    wetOutGainLbl.setFont(theme::makeFont(11.5f, true));
    wetOutGainLbl.setColour(juce::Label::textColourId, theme::textSecondary);
    addChildComponent(wetOutGainLbl);

    wetOutGainSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    wetOutGainSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 64, 22);
    ui::configureGainDbSlider(wetOutGainSlider, 0.0);
    wetOutGainSlider.onValueChange = [this]()
    {
        if (suppressCallbacks)
            return;
        if (onWetMasterChanged)
            onWetMasterChanged(uiDbToGain(static_cast<float>(wetOutGainSlider.getValue())));
    };
    addChildComponent(wetOutGainSlider);

    setModeVisibility();
}

PluginDockComponent::~PluginDockComponent()
{
    cancelPendingUpdate();
    clearEmbeddedEditor();
}

void PluginDockComponent::destroyEditorsOnly()
{
    if (embeddedJuceEditor != nullptr)
    {
        auto* ed = embeddedJuceEditor.get();
        if (auto* proc = ed->getAudioProcessor())
            proc->editorBeingDeleted(ed);
        juceEditorHolder->removeChildComponent(ed);
        embeddedJuceEditor.reset();
    }
    if (nativeHost != nullptr)
        nativeHost->detachEditor();

    hostedProcessorPtr = nullptr;
    usingNativeHost = false;
}

void PluginDockComponent::clearEmbeddedEditor()
{
    cancelPendingUpdate();
    destroyEditorsOnly();
    hostedSlotId.clear();
    targetSlotWeak.reset();
}

void PluginDockComponent::clearIfShowingSlot(const juce::String& slotId)
{
    if (slotId.isNotEmpty() && hostedSlotId == slotId)
        clearEmbeddedEditor();
}

void PluginDockComponent::showSlot(const std::shared_ptr<FxSlotNode>& slot, juce::Colour accentColour)
{
    if (!slot || !slot->getProcessor())
    {
        showEmpty("NO PLUGIN LOADED", "This FX slot could not be loaded.");
        return;
    }

    const auto& cfg = slot->getConfig();
    const juce::String slotId = slot->getId();
    auto* proc = slot->getProcessor();

    currentAccent = accentColour;
    headerTitleText = (cfg.displayName.isNotEmpty() ? cfg.displayName : cfg.pluginDesc.name).toUpperCase();
    headerBadgeText = cfg.pluginDesc.pluginFormatName.toUpperCase();
    hostedSlotId = slotId;
    targetSlotWeak = slot;

    // If the plugin UI is popped out in a floating window, show the clean docked placeholder
    if (windowManager.isEditorOpen(slotId))
    {
        destroyEditorsOnly();
        currentMode = Mode::SlotFloating;
        statusHeading.setText(cfg.displayName + " is open in a floating window", juce::dontSendNotification);
        statusBody.setText("Close the floating window or click 'Dock Here' to embed the plugin UI back in this panel.",
                           juce::dontSendNotification);
        setModeVisibility();
        resized();
        repaint();
        return;
    }

    currentMode = Mode::SlotEmbedded;

    // Fast path: if we are ALREADY hosting this exact AudioProcessor instance, keep the editor intact!
    const bool alreadyHosted = (hostedProcessorPtr == proc)
        && ((usingNativeHost && nativeHost->hasEditor()) || (!usingNativeHost && embeddedJuceEditor != nullptr));

    if (!alreadyHosted)
    {
        destroyEditorsOnly();
        setModeVisibility();
        resized();
        ensureSlotEditorAttached();
    }
    else
    {
        setModeVisibility();
        resized();
    }

    repaint();
}

void PluginDockComponent::ensureSlotEditorAttached()
{
    if (currentMode != Mode::SlotEmbedded)
        return;

    auto slot = targetSlotWeak.lock();
    if (!slot || !slot->getProcessor())
        return;

    if (windowManager.isEditorOpen(slot->getId()))
    {
        currentMode = Mode::SlotFloating;
        setModeVisibility();
        resized();
        return;
    }

    auto* proc = slot->getProcessor();
    const bool alreadyHosted = (hostedProcessorPtr == proc)
        && ((usingNativeHost && nativeHost->hasEditor()) || (!usingNativeHost && embeddedJuceEditor != nullptr));
    if (alreadyHosted)
        return;

    const bool isBuiltinOrGeneric = (slot->getConfig().pluginDesc.pluginFormatName == "Built-in") || !proc->hasEditor();

    if (isBuiltinOrGeneric)
    {
        destroyEditorsOnly();
        juce::AudioProcessorEditor* rawEd = proc->hasEditor()
            ? proc->createEditorAndMakeActive()
            : new juce::GenericAudioProcessorEditor(*proc);
        if (rawEd == nullptr)
            return;

        embeddedJuceEditor.reset(rawEd);
        juceEditorHolder->addAndMakeVisible(embeddedJuceEditor.get());
        hostedProcessorPtr = proc;
        usingNativeHost = false;
        setModeVisibility();
        updateJuceEditorBounds();
        return;
    }

#if JUCE_MAC
    // Third-party AU / VST3 editor: attach only once this dock is actually visible inside a window peer!
    if (!isShowing())
        return;

    nativeHost->scrollHostComp.setBounds(bodyBounds);
    nativeHost->scrollHostComp.setVisible(true);
    if (!nativeHost->isWindowReady())
    {
        // Window peer attachment completes asynchronously when switching views — retry on next message tick.
        triggerAsyncUpdate();
        return;
    }

    destroyEditorsOnly();
    nativeHost->scrollHostComp.setBounds(bodyBounds);
    nativeHost->scrollHostComp.setVisible(true);
    if (nativeHost->attachEditor(*proc, [this]() { repaint(); }))
    {
        hostedProcessorPtr = proc;
        usingNativeHost = true;
        setModeVisibility();
        nativeHost->scrollHostComp.setBounds(bodyBounds);
        nativeHost->layout(true);
    }
#else
    destroyEditorsOnly();
    juce::AudioProcessorEditor* rawEd = proc->hasEditor()
        ? proc->createEditorAndMakeActive()
        : new juce::GenericAudioProcessorEditor(*proc);
    if (rawEd != nullptr)
    {
        embeddedJuceEditor.reset(rawEd);
        juceEditorHolder->addAndMakeVisible(embeddedJuceEditor.get());
        hostedProcessorPtr = proc;
        usingNativeHost = false;
        setModeVisibility();
        updateJuceEditorBounds();
    }
#endif
}

void PluginDockComponent::showDefaultInputHpf(const InputChannelConfig& ch)
{
    clearEmbeddedEditor();
    currentMode = Mode::DryInputHpf;
    currentAccent = theme::accentAmber;
    headerTitleText = "DRY INPUT  —  DEFAULT INPUT HIGH-PASS";
    headerBadgeText = ch.hpfEnabled ? "ALWAYS ON" : "BYPASSED";

    syncDefaultInputHpfState(ch.hpfEnabled, ch.hpfCutoffHz, ch.hpfSlopeDb);
    setModeVisibility();
    resized();
    repaint();
}

void PluginDockComponent::syncDefaultInputHpfState(bool enabled, float cutoffHz, int slopeDb)
{
    suppressCallbacks = true;
    defaultHpfEnabledState = enabled;
    defaultHpfFreqSlider.setValue(juce::jlimit(20.0f, 400.0f, cutoffHz), juce::dontSendNotification);
    defaultHpfSlopeBox.setSelectedId(slopeDb == 12 ? 2 : 1, juce::dontSendNotification);
    defaultHpfGraph.setFilterState(enabled, cutoffHz, slopeDb);
    updateDefaultHpfPresetHighlights(enabled, cutoffHz);
    const float ctrlAlpha = enabled ? 1.0f : 0.45f;
    defaultHpfFreqSlider.setAlpha(ctrlAlpha);
    defaultHpfSlopeBox.setAlpha(ctrlAlpha);
    if (currentMode == Mode::DryInputHpf)
        headerBadgeText = enabled ? "ALWAYS ON" : "BYPASSED";
    suppressCallbacks = false;
    repaint(headerBounds);
}

void PluginDockComponent::showWetOutputInfo(const InputChannelConfig& ch, bool globalAuditionDry)
{
    clearEmbeddedEditor();
    currentMode = Mode::WetOutputInfo;
    currentAccent = theme::accentCyan;
    headerTitleText = "WET OUTPUT  —  STAGE MIX & ROUTING";
    headerBadgeText = (globalAuditionDry || !ch.removeDryPolarityFlip) ? "AUDITION DRY" : "WET ONLY";

    syncWetOutputState(ch, globalAuditionDry);
    setModeVisibility();
    resized();
    repaint();
}

void PluginDockComponent::syncWetOutputState(const InputChannelConfig& ch, bool globalAuditionDry)
{
    suppressCallbacks = true;
    wetOutGainSlider.setValue(gainToUiDb(ch.wetMasterGain), juce::dontSendNotification);
    wetOutGainSlider.updateText();

    const bool audition = globalAuditionDry || !ch.removeDryPolarityFlip;
    const juce::String outPair = "Outputs " + juce::String(ch.outputChannelLeft + 1) + "-" + juce::String(ch.outputChannelRight + 1);
    wetOutInfoLbl.setText(
        "Sums every wet FX cable wired into WET OUTPUT and sends "
        + juce::String(audition ? "Wet + Audition Dry" : "100% Pure Wet audio")
        + " to " + outPair
        + ". Your live dry trumpet routes at zero latency through Focusrite Control (toggle AUDITION DRY in the top bar when testing on laptop speakers).",
        juce::dontSendNotification);
    if (currentMode == Mode::WetOutputInfo)
        headerBadgeText = audition ? "AUDITION DRY" : "WET ONLY";
    suppressCallbacks = false;
    repaint(headerBounds);
}

void PluginDockComponent::showEmpty(const juce::String& titleText, const juce::String& detailText)
{
    clearEmbeddedEditor();
    currentMode = Mode::Empty;
    currentAccent = theme::textMuted;
    headerTitleText = titleText.toUpperCase();
    headerBadgeText.clear();
    statusHeading.setText(titleText, juce::dontSendNotification);
    statusBody.setText(detailText, juce::dontSendNotification);
    setModeVisibility();
    resized();
    repaint();
}

void PluginDockComponent::emitDefaultHpfChange()
{
    const float hz = static_cast<float>(defaultHpfFreqSlider.getValue());
    const int slope = (defaultHpfSlopeBox.getSelectedId() == 2) ? 12 : 24;

    defaultHpfGraph.setFilterState(defaultHpfEnabledState, hz, slope);
    updateDefaultHpfPresetHighlights(defaultHpfEnabledState, hz);

    if (onDefaultHpfChanged)
        onDefaultHpfChanged(hz, slope);
}

void PluginDockComponent::updateDefaultHpfPresetHighlights(bool enabled, float cutoffHz)
{
    auto styleBtn = [enabled, cutoffHz](juce::TextButton& b, float hz)
    {
        const bool match = enabled && std::abs(cutoffHz - hz) < 1.5f;
        b.setColour(juce::TextButton::buttonColourId,
                    match ? theme::accentAmber.withAlpha(0.28f) : theme::bgPanel);
        b.setColour(juce::TextButton::textColourOffId,
                    match ? theme::accentAmber : theme::textPrimary);
    };
    styleBtn(defaultHpfPreset80, 80.0f);
    styleBtn(defaultHpfPreset100, 100.0f);
    styleBtn(defaultHpfPreset130, 130.0f);
    styleBtn(defaultHpfPreset180, 180.0f);
}

void PluginDockComponent::setModeVisibility()
{
    const bool isEmpty    = (currentMode == Mode::Empty);
    const bool isDryHpf   = (currentMode == Mode::DryInputHpf);
    const bool isWetOut   = (currentMode == Mode::WetOutputInfo);
    const bool isFloating = (currentMode == Mode::SlotFloating);
    const bool isEmbedded = (currentMode == Mode::SlotEmbedded);

    popOutButton.setVisible(isEmbedded);
    focusFloatingButton.setVisible(isFloating);
    dockBackButton.setVisible(isFloating);

    statusHeading.setVisible(isEmpty || isFloating);
    statusBody.setVisible(isEmpty || isFloating);

    juceEditorViewport.setVisible(isEmbedded && !usingNativeHost && embeddedJuceEditor != nullptr);
    nativeHost->scrollHostComp.setVisible(isEmbedded && usingNativeHost);

    for (auto* c : std::initializer_list<juce::Component*>{
             &defaultHpfFreqLbl, &defaultHpfFreqSlider,
             &defaultHpfSlopeLbl, &defaultHpfSlopeBox,
             &defaultHpfPreset80, &defaultHpfPreset100, &defaultHpfPreset130, &defaultHpfPreset180,
             &defaultHpfHintLbl, &defaultHpfGraph })
        c->setVisible(isDryHpf);

    wetOutInfoLbl.setVisible(isWetOut);
    wetOutGainLbl.setVisible(isWetOut);
    wetOutGainSlider.setVisible(isWetOut);
}

void PluginDockComponent::updateJuceEditorBounds()
{
    if (embeddedJuceEditor == nullptr || juceEditorHolder == nullptr)
        return;

    const int viewW = std::max(1, juceEditorViewport.getMaximumVisibleWidth());
    const int viewH = std::max(1, juceEditorViewport.getMaximumVisibleHeight());

    if (embeddedJuceEditor->isResizable())
    {
        // Fill the entire dock cleanly when above a comfortable minimum; scroll cleanly if window is tiny
        const int targetW = std::max(viewW, 420);
        const int targetH = std::max(viewH, 195);
        juceEditorHolder->setSize(targetW, targetH);
        embeddedJuceEditor->setBounds(0, 0, targetW, targetH);
    }
    else
    {
        const int edW = std::max(100, embeddedJuceEditor->getWidth());
        const int edH = std::max(60, embeddedJuceEditor->getHeight());
        const int holderW = std::max(viewW, edW);
        const int holderH = std::max(viewH, edH);
        juceEditorHolder->setSize(holderW, holderH);
        embeddedJuceEditor->setBounds(std::max(0, (holderW - edW) / 2),
                                      std::max(0, (holderH - edH) / 2),
                                      edW, edH);
    }
}

void PluginDockComponent::handleAsyncUpdate()
{
    if (isShowing() && currentMode == Mode::SlotEmbedded)
        ensureSlotEditorAttached();
}

void PluginDockComponent::visibilityChanged()
{
    if (!isShowing())
    {
        // Detach native AU/VST3 editors when hidden (e.g. switching to Performance Mode)
        // so stage audio runs with zero plugin GUI overhead and no stray Cocoa views!
        if (usingNativeHost)
            destroyEditorsOnly();
    }
    else if (currentMode == Mode::SlotEmbedded)
    {
        triggerAsyncUpdate();
    }
}

void PluginDockComponent::parentHierarchyChanged()
{
    if (isShowing() && currentMode == Mode::SlotEmbedded)
        triggerAsyncUpdate();
}

void PluginDockComponent::paint(juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    g.setColour(theme::bgCard);
    g.fillRoundedRectangle(r, 10.0f);
    g.setColour(theme::borderBright.withAlpha(0.65f));
    g.drawRoundedRectangle(r.reduced(0.5f), 10.0f, 1.0f);

    if (!headerBounds.isEmpty())
    {
        // Subtle header divider line
        g.setColour(theme::borderSubtle);
        g.drawHorizontalLine(headerBounds.getBottom(), r.getX() + 1.0f, r.getRight() - 1.0f);

        auto h = headerBounds.reduced(10, 0);

        // Glowing status dot
        g.setColour(currentAccent);
        g.fillEllipse(static_cast<float>(h.getX()), static_cast<float>(h.getCentreY()) - 4.0f, 8.0f, 8.0f);
        h.removeFromLeft(14);

        // Reserve space for right-side buttons
        int rightReserve = 0;
        if (popOutButton.isVisible())
            rightReserve = popOutButton.getWidth() + 8;
        else if (focusFloatingButton.isVisible() || dockBackButton.isVisible())
            rightReserve = focusFloatingButton.getWidth() + dockBackButton.getWidth() + 14;

        if (rightReserve > 0)
            h.removeFromRight(rightReserve);

        // Optional format badge pill
        if (headerBadgeText.isNotEmpty())
        {
            const int badgeW = std::min(96, std::max(52, static_cast<int>(headerBadgeText.length()) * 7 + 16));
            auto badgeArea = h.removeFromRight(badgeW).withSizeKeepingCentre(badgeW, 18).toFloat();
            h.removeFromRight(8);

            g.setColour(currentAccent.withAlpha(0.18f));
            g.fillRoundedRectangle(badgeArea, 4.0f);
            g.setColour(currentAccent.withAlpha(0.65f));
            g.drawRoundedRectangle(badgeArea, 4.0f, 0.9f);
            g.setColour(currentAccent.brighter(0.35f));
            g.setFont(theme::makeFont(9.5f, true, true));
            g.drawText(headerBadgeText, badgeArea, juce::Justification::centred, false);
        }

        // Header title
        g.setColour(theme::textPrimary);
        g.setFont(theme::makeFont(12.5f, true));
        g.drawText(headerTitleText, h, juce::Justification::centredLeft, true);
    }
}

void PluginDockComponent::resized()
{
    auto area = getLocalBounds();
    headerBounds = area.removeFromTop(32);

    auto hRight = headerBounds.reduced(8, 5);
    if (popOutButton.isVisible())
    {
        popOutButton.setBounds(hRight.removeFromRight(76));
    }
    if (dockBackButton.isVisible())
    {
        dockBackButton.setBounds(hRight.removeFromRight(82));
        hRight.removeFromRight(6);
    }
    if (focusFloatingButton.isVisible())
    {
        focusFloatingButton.setBounds(hRight.removeFromRight(104));
    }

    bodyBounds = area.reduced(4, 4);

    if (currentMode == Mode::Empty || currentMode == Mode::SlotFloating)
    {
        auto box = bodyBounds.reduced(24, 16);
        const int blockH = 72;
        auto centered = box.withSizeKeepingCentre(std::min(480, box.getWidth()), std::min(blockH, box.getHeight()));
        statusHeading.setBounds(centered.removeFromTop(24));
        centered.removeFromTop(6);
        statusBody.setBounds(centered);
    }
    else if (currentMode == Mode::DryInputHpf)
    {
        auto b = bodyBounds.reduced(10, 10);

        auto hintArea = b.removeFromBottom(30);
        defaultHpfHintLbl.setBounds(hintArea);
        b.removeFromBottom(8);

        if (b.getWidth() >= 520 && b.getHeight() >= 112)
        {
            const int ctrlW = juce::jlimit(250, 320, static_cast<int>(static_cast<float>(b.getWidth()) * 0.48f));
            auto rightPane = b.removeFromRight(ctrlW);
            b.removeFromRight(12);
            defaultHpfGraph.setBounds(b);

            auto cRow = rightPane.removeFromTop(26);
            defaultHpfFreqLbl.setBounds(cRow.removeFromLeft(48));
            defaultHpfFreqSlider.setBounds(cRow);
            rightPane.removeFromTop(8);

            auto sRow = rightPane.removeFromTop(26);
            defaultHpfSlopeLbl.setBounds(sRow.removeFromLeft(48));
            defaultHpfSlopeBox.setBounds(sRow);
            rightPane.removeFromTop(10);

            auto pRow = rightPane.removeFromTop(26);
            const int gap = 5;
            const int btnW = (pRow.getWidth() - gap * 3) / 4;
            defaultHpfPreset80.setBounds(pRow.removeFromLeft(btnW));
            pRow.removeFromLeft(gap);
            defaultHpfPreset100.setBounds(pRow.removeFromLeft(btnW));
            pRow.removeFromLeft(gap);
            defaultHpfPreset130.setBounds(pRow.removeFromLeft(btnW));
            pRow.removeFromLeft(gap);
            defaultHpfPreset180.setBounds(pRow);
        }
        else
        {
            const int graphH = juce::jlimit(56, 110, b.getHeight() - 92);
            defaultHpfGraph.setBounds(b.removeFromTop(graphH));
            b.removeFromTop(6);

            auto cRow = b.removeFromTop(24);
            defaultHpfFreqLbl.setBounds(cRow.removeFromLeft(48));
            defaultHpfFreqSlider.setBounds(cRow);
            b.removeFromTop(6);

            auto sRow = b.removeFromTop(24);
            defaultHpfSlopeLbl.setBounds(sRow.removeFromLeft(48));
            defaultHpfSlopeBox.setBounds(sRow.removeFromLeft(std::min(190, sRow.getWidth() / 2)));
            sRow.removeFromLeft(8);
            const int gap = 4;
            const int btnW = std::max(38, (sRow.getWidth() - gap * 3) / 4);
            defaultHpfPreset80.setBounds(sRow.removeFromLeft(btnW));
            sRow.removeFromLeft(gap);
            defaultHpfPreset100.setBounds(sRow.removeFromLeft(btnW));
            sRow.removeFromLeft(gap);
            defaultHpfPreset130.setBounds(sRow.removeFromLeft(btnW));
            sRow.removeFromLeft(gap);
            defaultHpfPreset180.setBounds(sRow);
        }
    }
    else if (currentMode == Mode::WetOutputInfo)
    {
        auto b = bodyBounds.reduced(16, 14);
        auto gRow = b.removeFromTop(28);
        wetOutGainLbl.setBounds(gRow.removeFromLeft(130));
        wetOutGainSlider.setBounds(gRow.removeFromLeft(std::min(340, gRow.getWidth())));
        b.removeFromTop(12);
        wetOutInfoLbl.setBounds(b);
    }
    else if (currentMode == Mode::SlotEmbedded)
    {
        nativeHost->scrollHostComp.setBounds(bodyBounds);
        if (usingNativeHost)
        {
            nativeHost->layout(false);
        }
        else
        {
            juceEditorViewport.setBounds(bodyBounds);
            updateJuceEditorBounds();
        }
    }
}

} // namespace brassboard
