#pragma once

#include "Audio/AudioEngine.h"
#include "UI/PluginWindowManager.h"
#include "UI/Theme.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <vector>

namespace brassboard {

/**
 * Interactive visual node-based audio patch editor for a ChannelStrip.
 * Features:
 * - Built-in DRY IN, always-on HIGH-PASS FILTER, and WET OUT nodes
 * - Draggable AU/VST3 nodes (Always-On Utilities like EQ, and Pedal-Controlled Wet FX)
 * - Drag from any output port to any input port to connect glowing Bezier patch cables
 * - Cycle prevention with visual feedback
 * - 1-click cable removal on hover/click, double-click AU/VST3 node to open native GUI
 * - Live glowing ON/TAIL state, level bars, and FCB1010 pedal badges right on each node
 */
class PatchGraphComponent : public juce::Component
{
public:
    PatchGraphComponent(AudioEngine& engine, PluginWindowManager& winMgr);
    ~PatchGraphComponent() override = default;

    void setChannelId(const juce::String& chId);
    void setSelectedNodeId(const juce::String& nodeId);
    const juce::String& getSelectedNodeId() const noexcept { return selectedNodeId; }

    void updateCanvasSizeToFitNodes();

    std::function<void(const juce::String& nodeId)> onNodeSelected;
    std::function<void()> onGraphMutated;
    std::function<void(const juce::String& slotId)> onBeforeRemoveSlot;

    void paint(juce::Graphics& g) override;
    void mouseMove(const juce::MouseEvent& e) override;
    void mouseDown(const juce::MouseEvent& e) override;
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent& e) override;

private:
    struct VisualNode
    {
        juce::String id;
        juce::String title;
        juce::String subtitle;
        juce::String badgeText;
        juce::Colour accent;
        juce::Rectangle<float> bounds;
        bool hasInputPort = true;
        bool hasOutputPort = true;
        bool isActive = false;
        bool isTailRinging = false;
        bool isUtility = false;
        float meterLevel = 0.0f;
    };

    static constexpr float kNodeW = 152.0f;
    static constexpr float kNodeH = 74.0f;
    static constexpr float kPortRadius = 7.0f;

    AudioEngine& audioEngine;
    PluginWindowManager& windowManager;
    juce::String channelId;
    juce::String selectedNodeId = kNodeDryIn;

    // Drag states
    juce::String draggingNodeId;
    juce::Point<float> dragGrabOffset;

    bool draggingCable = false;
    bool cableFromOutput = true; // true = dragging from output port, false = dragging from input port
    juce::String cableOriginNodeId;
    juce::Point<float> cableMousePos;
    juce::String cableHoverTargetNodeId;
    bool cableHoverValid = false;

    int hoveredConnectionIdx = -1;

    const InputChannelConfig* getChannelConfig() const;
    std::vector<VisualNode> buildVisualNodes() const;

    static juce::Point<float> getInputPortCenter(const juce::Rectangle<float>& nodeBounds) noexcept
    {
        return { nodeBounds.getX(), nodeBounds.getCentreY() };
    }
    static juce::Point<float> getOutputPortCenter(const juce::Rectangle<float>& nodeBounds) noexcept
    {
        return { nodeBounds.getRight(), nodeBounds.getCentreY() };
    }
    static juce::Path makeCablePath(juce::Point<float> p1, juce::Point<float> p2);
    static float distanceToCable(juce::Point<float> pt, juce::Point<float> p1, juce::Point<float> p2);

    int hitTestConnection(juce::Point<float> pt, const std::vector<VisualNode>& nodes, const InputChannelConfig& ch) const;
    void showNodeContextMenu(const VisualNode& node);
};

} // namespace brassboard
