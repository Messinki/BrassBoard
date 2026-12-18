#include "UI/EditView.h"
#include "UI/UiHelpers.h"
#include <algorithm>
#include <cmath>

namespace brassboard {

// ============================================================================
// Draggable Horizontal Splitter Bar between Patch Graph and Plugin UI Dock
// ============================================================================
class EditView::HorizontalSplitterBar : public juce::Component,
                                        public juce::SettableTooltipClient
{
public:
    std::function<void(int deltaY)> onDragged;
    std::function<void()> onDoubleClicked;

    HorizontalSplitterBar()
    {
        setMouseCursor(juce::MouseCursor::UpDownResizeCursor);
        setTooltip("Drag up or down to resize Patch Graph vs. Plugin UI (double-click to reset)");
    }

    void paint(juce::Graphics& g) override
    {
        const auto b = getLocalBounds().toFloat();
        const float midY = b.getCentreY();

        g.setColour((hovered || dragging) ? theme::accentCyan.withAlpha(0.55f) : theme::borderSubtle.withAlpha(0.75f));
        g.drawHorizontalLine(static_cast<int>(std::round(midY)), b.getX() + 8.0f, b.getRight() - 8.0f);

        auto pill = juce::Rectangle<float>(44.0f, 4.0f).withCentre(b.getCentre());
        g.setColour((hovered || dragging) ? theme::accentCyan : theme::borderBright);
        g.fillRoundedRectangle(pill, 2.0f);
    }

    void mouseEnter(const juce::MouseEvent&) override { hovered = true; repaint(); }
    void mouseExit(const juce::MouseEvent&) override  { hovered = false; repaint(); }

    void mouseDown(const juce::MouseEvent& e) override
    {
        dragging = true;
        lastScreenY = e.getScreenY();
        repaint();
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        const int dy = e.getScreenY() - lastScreenY;
        if (dy != 0)
        {
            lastScreenY = e.getScreenY();
            if (onDragged)
                onDragged(dy);
        }
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        dragging = false;
        repaint();
    }

    void mouseDoubleClick(const juce::MouseEvent&) override
    {
        if (onDoubleClicked)
            onDoubleClicked();
    }

private:
    bool hovered = false;
    bool dragging = false;
    int lastScreenY = 0;
};

// ============================================================================
// EditView
// ============================================================================
EditView::EditView(AudioEngine& engine, MidiRouter& midi, PluginWindowManager& winMgr)
    : audioEngine(engine),
      windowManager(winMgr),
      leftSidebar(engine),
      patchGraph(engine, winMgr),
      pluginDock(winMgr),
      rightMapper(engine, midi)
{
    // --- Left Column: ChannelNodeSidebar ---
    leftSidebar.onChannelAdded = [this](const juce::String& newId)
    {
        selectedChannelId = newId;
        selectedNodeId = kNodeDryIn;
        rebuildAll();
    };
    leftSidebar.onChannelSelected = [this](const juce::String& chId)
    {
        selectedChannelId = chId;
        if (auto* ch = audioEngine.getMutableRigSetConfig().findChannel(chId))
        {
            selectedNodeId = ch->fxChain.empty()
                ? juce::String(kNodeDryIn)
                : ch->fxChain.front().id;
        }
        else
        {
            selectedNodeId = kNodeDryIn;
        }
        rebuildAll();
    };
    leftSidebar.onRequestRemoveChannel = [this](const juce::String& chId)
    {
        pluginDock.clearEmbeddedEditor();
        if (audioEngine.removeInputChannel(chId))
        {
            selectedChannelId.clear();
            selectedNodeId = kNodeDryIn;
            rebuildAll();
        }
    };
    leftSidebar.onChannelConfigChanged = [this]()
    {
        if (auto* ch = getSelectedChannelConfig())
        {
            if (selectedNodeId == kNodeWetOut)
                pluginDock.syncWetOutputState(*ch, audioEngine.isGlobalAuditionDry());
        }
        patchGraph.repaint();
    };
    leftSidebar.onChannelRenamed = [this]()
    {
        rightMapper.rebuildMapper();
    };
    leftSidebar.onDefaultHpfChanged = [this](bool enabled, float cutoffHz, int slopeDb)
    {
        commitDefaultHpfEdits(enabled, cutoffHz, slopeDb, false);
    };
    leftSidebar.onSlotConfigChanged = [this]()
    {
        patchGraph.repaint();
        rebuildPluginDock();
    };
    leftSidebar.onSlotRenamed = [this]()
    {
        rightMapper.rebuildMapper();
    };
    leftSidebar.onRequestRemoveSlot = [this](const juce::String& removingId)
    {
        pluginDock.clearIfShowingSlot(removingId);
        windowManager.closeEditorForSlot(removingId);
        audioEngine.removePluginSlot(selectedChannelId, removingId);
        selectedNodeId = kNodeDryIn;
        rebuildAll();
        rightMapper.syncSelectionToNode(selectedChannelId, selectedNodeId);
    };
    addAndMakeVisible(leftSidebar);

    // --- Center Column: Patchbay Header + PatchGraph + Splitter + PluginDock ---
    patchTitle.setText("MODULAR FX PATCH GRAPH", juce::dontSendNotification);
    patchTitle.setFont(theme::makeFont(12.0f, true));
    patchTitle.setColour(juce::Label::textColourId, theme::textSecondary);
    addAndMakeVisible(patchTitle);

    addPluginButton.setColour(juce::TextButton::buttonColourId, theme::accentGreen.withAlpha(0.24f));
    addPluginButton.setColour(juce::TextButton::textColourOffId, juce::Colour(0xFF86EFAC));
    addPluginButton.onClick = [this]() { showAddPluginBrowser(); };
    addAndMakeVisible(addPluginButton);

    autoLayoutButton.onClick = [this]()
    {
        audioEngine.autoLayoutChannelGraph(selectedChannelId);
        patchGraph.updateCanvasSizeToFitNodes();
        patchGraph.repaint();
    };
    addAndMakeVisible(autoLayoutButton);

    scanPluginsButton.onClick = [this]()
    {
        if (audioEngine.isScanningPlugins())
            return;
        scanPluginsButton.setEnabled(false);
        scanStatusLabel.setText("Scanning AU & VST3...", juce::dontSendNotification);
        juce::Component::SafePointer<EditView> safeThis(this);
        audioEngine.startBackgroundFullScan(
            [safeThis](const juce::String& current)
            {
                if (safeThis != nullptr)
                    safeThis->scanStatusLabel.setText("Scanning: " + current, juce::dontSendNotification);
            },
            [safeThis](int added)
            {
                if (safeThis != nullptr)
                {
                    safeThis->scanPluginsButton.setEnabled(true);
                    safeThis->scanStatusLabel.setText(
                        juce::String(safeThis->audioEngine.getSortedPlugins(false).size()) + " FX (+" + juce::String(added) + ")",
                        juce::dontSendNotification);
                }
            });
    };
    addAndMakeVisible(scanPluginsButton);

    scanStatusLabel.setFont(theme::makeFont(11.0f, false, true));
    scanStatusLabel.setColour(juce::Label::textColourId, theme::textMuted);
    addAndMakeVisible(scanStatusLabel);

    patchGraph.onNodeSelected = [this](const juce::String& nodeId)
    {
        hasInitializedInitialNode = true;
        selectedNodeId = nodeId;
        leftSidebar.setSelection(selectedChannelId, selectedNodeId);
        leftSidebar.rebuildNodeInspector();
        rebuildPluginDock();
        rightMapper.syncSelectionToNode(selectedChannelId, selectedNodeId);
    };
    patchGraph.onGraphMutated = [this]()
    {
        leftSidebar.setSelection(selectedChannelId, selectedNodeId);
        leftSidebar.rebuildChannelControls();
        leftSidebar.rebuildNodeInspector();
        rebuildPluginDock();
        rightMapper.rebuildMapper();
    };
    patchGraph.onBeforeRemoveSlot = [this](const juce::String& slotId)
    {
        pluginDock.clearIfShowingSlot(slotId);
    };

    graphViewport.setViewedComponent(&patchGraph, false);
    graphViewport.setScrollBarsShown(true, true);
    addAndMakeVisible(graphViewport);

    centerSplitter = std::make_unique<HorizontalSplitterBar>();
    centerSplitter->onDragged = [this](int deltaY)
    {
        const int availH = std::max(240, centerColBounds.getHeight() - 62);
        const float nextRatio = graphSplitRatio + static_cast<float>(deltaY) / static_cast<float>(availH);
        graphSplitRatio = juce::jlimit(0.22f, 0.72f, nextRatio);
        resized();
    };
    centerSplitter->onDoubleClicked = [this]()
    {
        graphSplitRatio = 0.40f;
        resized();
    };
    addAndMakeVisible(*centerSplitter);

    pluginDock.onDefaultHpfChanged = [this](float hz, int slopeDb)
    {
        if (auto* ch = getSelectedChannelConfig())
            commitDefaultHpfEdits(ch->hpfEnabled, hz, slopeDb, true);
    };
    pluginDock.onWetMasterChanged = [this](float wetMasterLinear)
    {
        if (auto* ch = getSelectedChannelConfig())
        {
            ch->wetMasterGain = wetMasterLinear;
            leftSidebar.syncWetMasterSlider(ch->wetMasterGain);
            audioEngine.syncConfigParametersToRuntime();
            patchGraph.repaint();
        }
    };
    addAndMakeVisible(pluginDock);

    // Coordinate floating plugin windows with the embedded bottom dock
    {
        juce::Component::SafePointer<EditView> safeThis(this);
        windowManager.onBeforeOpenEditor = [safeThis](const juce::String& slotId)
        {
            if (safeThis != nullptr)
                safeThis->pluginDock.clearIfShowingSlot(slotId);
        };
        windowManager.onAfterOpenEditor = [safeThis](const juce::String& slotId)
        {
            if (safeThis != nullptr && safeThis->selectedNodeId == slotId && safeThis->isShowing())
                safeThis->rebuildPluginDock();
        };
        windowManager.onEditorClosed = [safeThis](const juce::String& slotId)
        {
            if (safeThis != nullptr && safeThis->selectedNodeId == slotId && safeThis->isShowing())
                safeThis->rebuildPluginDock();
        };
    }

    // --- Right Column: PedalMapperPanel ---
    rightMapper.onRequestPerformanceMode = [this]()
    {
        if (onRequestPerformanceMode)
            onRequestPerformanceMode();
    };
    rightMapper.onSyncNodeSelectionToPedal = [this](int itemIndex)
    {
        syncNodeSelectionToPedal(itemIndex);
    };
    rightMapper.onPedalMappingChanged = [this]()
    {
        leftSidebar.rebuildNodeInspector();
        patchGraph.repaint();
        rebuildPluginDock();
    };
    addAndMakeVisible(rightMapper);

    rebuildAll();
}

EditView::~EditView()
{
    windowManager.onBeforeOpenEditor = nullptr;
    windowManager.onAfterOpenEditor = nullptr;
    windowManager.onEditorClosed = nullptr;
    pluginDock.clearEmbeddedEditor();
    rightMapper.cancelMidiLearn();
}

void EditView::clearEmbeddedPluginEditor()
{
    pluginDock.clearEmbeddedEditor();
}

InputChannelConfig* EditView::getSelectedChannelConfig()
{
    auto& rig = audioEngine.getMutableRigSetConfig();
    if (auto* ch = rig.findChannel(selectedChannelId))
        return ch;
    if (!rig.channels.empty())
    {
        selectedChannelId = rig.channels.front().id;
        return &rig.channels.front();
    }
    return nullptr;
}

void EditView::rebuildAll()
{
    const auto& rig = audioEngine.getActiveRigSetConfig();
    if (rig.findChannel(selectedChannelId) == nullptr && !rig.channels.empty())
    {
        selectedChannelId = rig.channels.front().id;
        hasInitializedInitialNode = false;
    }

    if (selectedNodeId == kNodeInputHpf)
        selectedNodeId = kNodeDryIn;

    // On first entry into Edit Mode (or switching to a new Set), default to the first FX slot
    // so its Plugin UI opens immediately in the bottom dock
    if (!hasInitializedInitialNode)
    {
        if (auto* ch = getSelectedChannelConfig())
        {
            selectedNodeId = ch->fxChain.empty() ? juce::String(kNodeDryIn) : ch->fxChain.front().id;
            hasInitializedInitialNode = true;
        }
    }

    if (!audioEngine.isScanningPlugins())
    {
        scanStatusLabel.setText(juce::String(audioEngine.getSortedPlugins(false).size()) + " FX cached",
                                juce::dontSendNotification);
    }

    patchGraph.setChannelId(selectedChannelId);
    patchGraph.setSelectedNodeId(selectedNodeId);

    leftSidebar.setSelection(selectedChannelId, selectedNodeId);
    leftSidebar.rebuildChannelControls();
    leftSidebar.rebuildNodeInspector();

    rebuildPluginDock();

    rightMapper.setSelectedChannelId(selectedChannelId);
    rightMapper.rebuildMapper();
    resized();
}

void EditView::selectFcbItem(int itemIndex, bool clearNotice, bool syncNode)
{
    rightMapper.selectItem(itemIndex, clearNotice, syncNode);
}

void EditView::syncNodeSelectionToPedal(int itemIndex)
{
    if (itemIndex < 0 || itemIndex > 11)
        return;

    juce::String targetChId;
    juce::String targetNodeId;

    if (itemIndex < 10)
    {
        const auto p = audioEngine.getFcbPedalsSnapshot()[static_cast<size_t>(itemIndex)];
        if (p.action == PedalActionType::ToggleFxSlot && p.targetSlotId.isNotEmpty())
        {
            targetChId = p.targetChannelId;
            targetNodeId = p.targetSlotId;
        }
    }
    else
    {
        const auto e = audioEngine.getExpressionPedalsSnapshot()[static_cast<size_t>(itemIndex - 10)];
        if (e.targetType == ExpressionTargetType::ChannelWetGain)
        {
            targetChId = e.targetChannelId;
            targetNodeId = kNodeWetOut;
        }
        else if ((e.targetType == ExpressionTargetType::SlotSendGain
                  || e.targetType == ExpressionTargetType::SlotWetGain
                  || e.targetType == ExpressionTargetType::PluginParameter)
                 && e.targetSlotId.isNotEmpty())
        {
            targetChId = e.targetChannelId;
            targetNodeId = e.targetSlotId;
        }
    }

    if (targetChId.isNotEmpty() && targetChId != selectedChannelId)
    {
        if (audioEngine.getActiveRigSetConfig().findChannel(targetChId) != nullptr)
        {
            selectedChannelId = targetChId;
            patchGraph.setChannelId(selectedChannelId);
            leftSidebar.setSelection(selectedChannelId, targetNodeId);
            leftSidebar.rebuildChannelControls();
            rightMapper.setSelectedChannelId(selectedChannelId);
        }
    }

    hasInitializedInitialNode = true;
    selectedNodeId = targetNodeId;
    patchGraph.setSelectedNodeId(selectedNodeId);
    leftSidebar.setSelection(selectedChannelId, selectedNodeId);
    leftSidebar.rebuildNodeInspector();
    rebuildPluginDock();
}

void EditView::commitDefaultHpfEdits(bool enabled, float cutoffHz, int slopeDb, bool fromDock)
{
    if (auto* ch = getSelectedChannelConfig())
    {
        ch->hpfEnabled = enabled;
        ch->hpfCutoffHz = juce::jlimit(20.0f, 400.0f, cutoffHz);
        ch->hpfSlopeDb = (slopeDb == 12) ? 12 : 24;

        if (fromDock)
            leftSidebar.syncDefaultHpfControls(ch->hpfEnabled, ch->hpfCutoffHz, ch->hpfSlopeDb);
        else if (selectedNodeId == kNodeDryIn)
            pluginDock.syncDefaultInputHpfState(ch->hpfEnabled, ch->hpfCutoffHz, ch->hpfSlopeDb);

        audioEngine.syncConfigParametersToRuntime();
        patchGraph.repaint();
    }
}

void EditView::rebuildPluginDock()
{
    auto* ch = getSelectedChannelConfig();
    if (ch == nullptr)
    {
        pluginDock.showEmpty("NO CHANNEL", "Add an input channel on the left to build your rig.");
        return;
    }

    if (selectedNodeId.isEmpty())
    {
        pluginDock.showEmpty("NO NODE SELECTED",
                             "Click any FX node in the Patch Graph above to display and edit its plugin UI here, "
                             "or select a Target FX Node in the pedal settings on the right.");
        return;
    }

    if (selectedNodeId == kNodeDryIn || selectedNodeId == kNodeInputHpf)
    {
        pluginDock.showDefaultInputHpf(*ch);
        return;
    }

    if (selectedNodeId == kNodeWetOut)
    {
        pluginDock.showWetOutputInfo(*ch, audioEngine.isGlobalAuditionDry());
        return;
    }

    if (const auto* s = ch->findSlot(selectedNodeId))
    {
        if (auto live = audioEngine.findLiveSlot(selectedChannelId, selectedNodeId))
        {
            const auto vis = ui::resolveSlotVisualAssignment(
                *s, live,
                audioEngine.getFcbPedalsSnapshot(),
                audioEngine.getExpressionPedalsSnapshot());
            pluginDock.showSlot(live, vis.accent);
        }
        else
        {
            pluginDock.showEmpty(s->displayName, "Plugin instance could not be loaded.");
        }
        return;
    }

    pluginDock.showDefaultInputHpf(*ch);
}

void EditView::showAddPluginBrowser()
{
    juce::Component::SafePointer<EditView> safeThis(this);
    PluginBrowserDialog::show(audioEngine, this, [safeThis](const juce::PluginDescription& desc)
    {
        if (safeThis == nullptr)
            return;

        juce::String err;
        auto newSlotId = safeThis->audioEngine.addPluginSlot(safeThis->selectedChannelId, desc, true, &err);
        if (newSlotId.isEmpty() && err.isNotEmpty())
        {
            juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::WarningIcon, "Plugin Load Failed", err);
        }
        else
        {
            safeThis->hasInitializedInitialNode = true;
            safeThis->selectedNodeId = newSlotId;
            safeThis->rebuildAll();
            safeThis->rightMapper.syncSelectionToNode(safeThis->selectedChannelId, newSlotId);
        }
    });
}

void EditView::tickUi()
{
    leftSidebar.tickUi();
    rightMapper.tickUi();
    patchGraph.repaint();
}

void EditView::paint(juce::Graphics& g)
{
    g.fillAll(theme::bgDeep);

    g.setColour(theme::bgPanel);
    g.fillRoundedRectangle(centerColBounds.toFloat(), 12.0f);
    g.setColour(theme::borderSubtle);
    g.drawRoundedRectangle(centerColBounds.toFloat().reduced(0.5f), 12.0f, 1.0f);
}

void EditView::resized()
{
    auto area = getLocalBounds().reduced(12, 10);

    const int leftW = juce::jlimit(236, 276, static_cast<int>(static_cast<float>(area.getWidth()) * 0.21f));
    const int rightW = juce::jlimit(340, 405, static_cast<int>(static_cast<float>(area.getWidth()) * 0.30f));

    leftSidebar.setBounds(area.removeFromLeft(leftW));
    area.removeFromLeft(10);
    rightMapper.setBounds(area.removeFromRight(rightW));
    area.removeFromRight(10);
    centerColBounds = area;

    // --- Center Column (Visual Node Patchbay + Draggable Splitter + Embedded Plugin UI Dock) ---
    auto c = centerColBounds.reduced(12, 10);

    auto topBar = c.removeFromTop(28);
    patchTitle.setBounds(topBar.removeFromLeft(175));
    scanPluginsButton.setBounds(topBar.removeFromRight(76));
    topBar.removeFromRight(6);
    autoLayoutButton.setBounds(topBar.removeFromRight(92));
    topBar.removeFromRight(6);
    addPluginButton.setBounds(topBar.removeFromRight(130));
    topBar.removeFromRight(8);
    scanStatusLabel.setBounds(topBar);

    c.removeFromTop(8);

    constexpr int kSplitterH = 10;
    const int availH = std::max(120, c.getHeight() - kSplitterH);
    const int minGraphH = std::min(150, availH / 2);
    const int minDockH  = std::min(180, availH / 2);
    const int graphH = juce::jlimit(minGraphH, std::max(minGraphH, availH - minDockH),
                                    static_cast<int>(std::round(static_cast<float>(availH) * graphSplitRatio)));

    graphViewport.setBounds(c.removeFromTop(graphH));
    patchGraph.updateCanvasSizeToFitNodes();

    if (centerSplitter != nullptr)
        centerSplitter->setBounds(c.removeFromTop(kSplitterH));

    pluginDock.setBounds(c);
}

} // namespace brassboard
