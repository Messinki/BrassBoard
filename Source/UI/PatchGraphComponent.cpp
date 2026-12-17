#include "UI/PatchGraphComponent.h"
#include "Audio/PolyPitchShifterProcessor.h"
#include <algorithm>
#include <cmath>

namespace brassboard {

PatchGraphComponent::PatchGraphComponent(AudioEngine& engine, PluginWindowManager& winMgr)
    : audioEngine(engine), windowManager(winMgr)
{
    setSize(960, 360);
}

void PatchGraphComponent::setChannelId(const juce::String& chId)
{
    channelId = chId;
    updateCanvasSizeToFitNodes();
    repaint();
}

void PatchGraphComponent::setSelectedNodeId(const juce::String& nodeId)
{
    selectedNodeId = nodeId;
    repaint();
}

const InputChannelConfig* PatchGraphComponent::getChannelConfig() const
{
    const auto& chs = audioEngine.getActiveRigSetConfig().channels;
    for (const auto& c : chs)
        if (c.id == channelId)
            return &c;
    return chs.empty() ? nullptr : &chs.front();
}

void PatchGraphComponent::updateCanvasSizeToFitNodes()
{
    const auto* ch = getChannelConfig();
    if (ch == nullptr)
        return;

    float maxX = 920.0f;
    float maxY = 320.0f;
    auto grow = [&](float x, float y)
    {
        maxX = std::max(maxX, x + kNodeW + 60.0f);
        maxY = std::max(maxY, y + kNodeH + 60.0f);
    };

    grow(ch->dryInX, ch->dryInY);
    grow(ch->hpfX, ch->hpfY);
    grow(ch->wetOutX, ch->wetOutY);
    for (const auto& s : ch->fxChain)
        grow(s.nodeX, s.nodeY);

    setSize(static_cast<int>(std::ceil(maxX)), static_cast<int>(std::ceil(maxY)));
}

std::vector<PatchGraphComponent::VisualNode> PatchGraphComponent::buildVisualNodes() const
{
    std::vector<VisualNode> list;
    const auto* ch = getChannelConfig();
    if (ch == nullptr)
        return list;

    auto liveCh = audioEngine.findLiveChannel(ch->id);
    const auto pedals = audioEngine.getFcbPedalsSnapshot();
    const auto exps = audioEngine.getExpressionPedalsSnapshot();

    // 1. DRY IN node
    {
        VisualNode n;
        n.id = kNodeDryIn;
        n.title = "DRY INPUT";
        n.subtitle = "Ch " + juce::String(ch->inputChannelLeft + 1) +
                     (ch->inputChannelRight >= 0 ? ("-" + juce::String(ch->inputChannelRight + 1)) : " (Mono)");
        n.badgeText = "LIVE IN";
        n.accent = theme::accentGreen;
        n.bounds = { ch->dryInX, ch->dryInY, kNodeW, kNodeH };
        n.hasInputPort = false;
        n.hasOutputPort = true;
        n.isActive = true;
        n.isUtility = true;
        n.meterLevel = liveCh ? liveCh->getInputPeak() : 0.0f;
        list.push_back(std::move(n));
    }

    // 2. Built-in Always-On High-Pass Filter node
    {
        VisualNode n;
        n.id = kNodeInputHpf;
        n.title = "HIGH-PASS";
        n.subtitle = ch->hpfEnabled
            ? (juce::String(std::round(ch->hpfCutoffHz), 0) + " Hz | " + juce::String(ch->hpfSlopeDb) + " dB/oct")
            : "BYPASSED";
        n.badgeText = ch->hpfEnabled ? "ALWAYS ON" : "OFF";
        n.accent = theme::accentAmber;
        n.bounds = { ch->hpfX, ch->hpfY, kNodeW, kNodeH };
        n.hasInputPort = true;
        n.hasOutputPort = true;
        n.isActive = ch->hpfEnabled;
        n.isUtility = true;
        n.meterLevel = liveCh ? liveCh->getHpfOutputPeak() : 0.0f;
        list.push_back(std::move(n));
    }

    // 3. AU / VST3 FX & Always-On Utility nodes
    for (const auto& s : ch->fxChain)
    {
        VisualNode n;
        n.id = s.id;
        n.title = s.displayName.isNotEmpty() ? s.displayName : s.pluginDesc.name;
        n.bounds = { s.nodeX, s.nodeY, kNodeW, kNodeH };
        n.hasInputPort = true;
        n.hasOutputPort = true;
        n.isUtility = s.alwaysOnUtility;

        auto liveSlot = liveCh ? liveCh->findSlotById(s.id) : nullptr;
        n.isActive = liveSlot ? liveSlot->isEnabled() : s.alwaysOnUtility;
        n.isTailRinging = liveSlot ? liveSlot->isTailAudiblyRinging() : false;
        n.meterLevel = liveSlot ? liveSlot->getWetOutputPeak() : 0.0f;

        if (s.alwaysOnUtility)
        {
            n.accent = juce::Colour(0xFF14B8A6); // Teal for always-on utility/EQ
            n.badgeText = "ALWAYS ON";
            n.subtitle = "Utility | " + s.pluginDesc.pluginFormatName;
        }
        else
        {
            // Collect assigned FCB1010 pedal & expression tags for instant stage clarity
            juce::StringArray assignedPedals;
            juce::Colour pedalCol = theme::accentViolet;
            bool pickedColor = false;
            for (const auto& p : pedals)
            {
                if (p.action == PedalActionType::ToggleFxSlot && p.targetSlotId == s.id)
                {
                    assignedPedals.add("P" + juce::String(p.pedalNumber));
                    if (!pickedColor)
                    {
                        pedalCol = juce::Colour(p.accentColorArgb);
                        pickedColor = true;
                    }
                }
            }
            for (const auto& e : exps)
            {
                if ((e.targetType == ExpressionTargetType::SlotSendGain
                     || e.targetType == ExpressionTargetType::SlotWetGain
                     || e.targetType == ExpressionTargetType::PluginParameter)
                    && e.targetSlotId == s.id)
                {
                    assignedPedals.add(e.index == 0 ? "EXP A" : "EXP B");
                    if (!pickedColor)
                    {
                        pedalCol = juce::Colour(e.accentColorArgb);
                        pickedColor = true;
                    }
                }
            }

            if (!pickedColor)
            {
                const auto ln = n.title.toLowerCase();
                if (ln.contains("timeless") || ln.contains("delay") || ln.contains("echo"))
                    pedalCol = theme::accentCyan;
                else if (ln.contains("pitch") || ln.contains("oct"))
                    pedalCol = juce::Colour(0xFFFB7185);
            }

            n.accent = pedalCol;
            n.badgeText = assignedPedals.isEmpty() ? s.pluginDesc.pluginFormatName.toUpperCase()
                                                   : assignedPedals.joinIntoString(" / ");

            const float liveSend = liveSlot ? liveSlot->getSendGain() : 0.0f;
            auto* pitchProc = liveSlot ? dynamic_cast<PolyPitchShifterProcessor*>(liveSlot->getProcessor()) : nullptr;
            if (pitchProc != nullptr)
            {
                const auto pitchText = PolyPitchShifterProcessor::formatPitchSummary(pitchProc->getCurrentSemitones(), false);
                if (n.isActive && std::abs(liveSend - 1.0f) > 0.02f)
                    n.subtitle = PolyPitchShifterProcessor::formatPitchSummary(pitchProc->getCurrentSemitones(), true)
                                 + " | SEND " + formatGainDb(liveSend, 1);
                else
                    n.subtitle = pitchText;
            }
            else if (n.isActive && std::abs(liveSend - 1.0f) > 0.02f)
            {
                n.subtitle = "SEND " + formatGainDb(liveSend, 1);
            }
            else if (s.delaySync.mode == DelaySyncMode::HostBpmSync || s.delaySync.mode == DelaySyncMode::BeatFractionParam)
            {
                const double ms = computeDelayMs(audioEngine.getTempoClock().getBpm(), s.delaySync.fraction);
                n.subtitle = beatFractionToString(s.delaySync.fraction) + " (" + juce::String(std::round(ms), 0) + "ms)";
            }
            else
            {
                n.subtitle = n.isActive ? "ACTIVE" : (n.isTailRinging ? "TAILS..." : (s.pluginDesc.pluginFormatName + " | WET"));
            }
        }

        list.push_back(std::move(n));
    }

    // 4. WET OUT node
    {
        VisualNode n;
        n.id = kNodeWetOut;
        n.title = "WET OUTPUT";
        const bool auditionDry = audioEngine.isGlobalAuditionDry() || !ch->removeDryPolarityFlip;
        n.subtitle = "Out " + juce::String(ch->outputChannelLeft + 1) + "-" + juce::String(ch->outputChannelRight + 1) +
                     (auditionDry ? " (+Dry)" : " (Wet Only)");
        n.badgeText = auditionDry ? "AUDITION" : "TO CLARETT";
        n.accent = theme::accentCyan;
        n.bounds = { ch->wetOutX, ch->wetOutY, kNodeW, kNodeH };
        n.hasInputPort = true;
        n.hasOutputPort = false;
        n.isActive = true;
        n.isUtility = true;
        n.meterLevel = liveCh ? liveCh->getOutputPeak() : 0.0f;
        list.push_back(std::move(n));
    }

    return list;
}

juce::Path PatchGraphComponent::makeCablePath(juce::Point<float> p1, juce::Point<float> p2)
{
    juce::Path path;
    path.startNewSubPath(p1);
    const float dx = std::max(46.0f, std::abs(p2.x - p1.x) * 0.48f);
    path.cubicTo(p1.x + dx, p1.y, p2.x - dx, p2.y, p2.x, p2.y);
    return path;
}

float PatchGraphComponent::distanceToCable(juce::Point<float> pt, juce::Point<float> p1, juce::Point<float> p2)
{
    const float dx = std::max(46.0f, std::abs(p2.x - p1.x) * 0.48f);
    const juce::Point<float> c1(p1.x + dx, p1.y);
    const juce::Point<float> c2(p2.x - dx, p2.y);

    float minDist = 1e9f;
    constexpr int steps = 20;
    for (int i = 0; i <= steps; ++i)
    {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const float u = 1.0f - t;
        const float x = u * u * u * p1.x + 3.0f * u * u * t * c1.x + 3.0f * u * t * t * c2.x + t * t * t * p2.x;
        const float y = u * u * u * p1.y + 3.0f * u * u * t * c1.y + 3.0f * u * t * t * c2.y + t * t * t * p2.y;
        minDist = std::min(minDist, pt.getDistanceFrom({ x, y }));
    }
    return minDist;
}

int PatchGraphComponent::hitTestConnection(juce::Point<float> pt,
                                           const std::vector<VisualNode>& nodes,
                                           const InputChannelConfig& ch) const
{
    auto findNode = [&](const juce::String& id) -> const VisualNode*
    {
        for (const auto& n : nodes)
            if (n.id == id) return &n;
        return nullptr;
    };

    int bestIdx = -1;
    float bestDist = 10.0f;
    for (int i = 0; i < static_cast<int>(ch.patchConnections.size()); ++i)
    {
        const auto& c = ch.patchConnections[static_cast<size_t>(i)];
        const auto* fromN = findNode(c.fromNodeId);
        const auto* toN = findNode(c.toNodeId);
        if (!fromN || !toN) continue;

        const float d = distanceToCable(pt, getOutputPortCenter(fromN->bounds), getInputPortCenter(toN->bounds));
        if (d < bestDist)
        {
            bestDist = d;
            bestIdx = i;
        }
    }
    return bestIdx;
}

void PatchGraphComponent::mouseMove(const juce::MouseEvent& e)
{
    const auto* ch = getChannelConfig();
    if (!ch) return;

    const auto nodes = buildVisualNodes();
    const int prev = hoveredConnectionIdx;
    hoveredConnectionIdx = hitTestConnection(e.position, nodes, *ch);
    if (hoveredConnectionIdx != prev)
        repaint();
}

void PatchGraphComponent::mouseDown(const juce::MouseEvent& e)
{
    const auto* ch = getChannelConfig();
    if (!ch) return;

    const auto nodes = buildVisualNodes();
    const auto pt = e.position;

    // 1. Check port jacks first (start dragging a new cable!)
    if (!e.mods.isPopupMenu())
    {
        for (const auto& n : nodes)
        {
            if (n.hasOutputPort && pt.getDistanceFrom(getOutputPortCenter(n.bounds)) <= 13.0f)
            {
                draggingCable = true;
                cableFromOutput = true;
                cableOriginNodeId = n.id;
                cableMousePos = pt;
                cableHoverTargetNodeId.clear();
                repaint();
                return;
            }
            if (n.hasInputPort && pt.getDistanceFrom(getInputPortCenter(n.bounds)) <= 13.0f)
            {
                draggingCable = true;
                cableFromOutput = false;
                cableOriginNodeId = n.id;
                cableMousePos = pt;
                cableHoverTargetNodeId.clear();
                repaint();
                return;
            }
        }
    }

    // 2. Check node bodies (select / drag / right-click menu)
    for (auto it = nodes.rbegin(); it != nodes.rend(); ++it)
    {
        if (it->bounds.contains(pt))
        {
            selectedNodeId = it->id;
            if (onNodeSelected)
                onNodeSelected(selectedNodeId);

            if (e.mods.isPopupMenu())
            {
                showNodeContextMenu(*it);
            }
            else
            {
                draggingNodeId = it->id;
                dragGrabOffset = pt - it->bounds.getPosition();
            }
            repaint();
            return;
        }
    }

    // 3. Click on a patch cable -> disconnect it!
    const int connIdx = hitTestConnection(pt, nodes, *ch);
    if (connIdx >= 0 && connIdx < static_cast<int>(ch->patchConnections.size()))
    {
        const auto c = ch->patchConnections[static_cast<size_t>(connIdx)];
        audioEngine.removePatchConnection(ch->id, c.fromNodeId, c.toNodeId);
        hoveredConnectionIdx = -1;
        if (onGraphMutated) onGraphMutated();
        repaint();
    }
}

void PatchGraphComponent::mouseDrag(const juce::MouseEvent& e)
{
    const auto* ch = getChannelConfig();
    if (!ch) return;

    const auto pt = e.position;

    if (draggingCable)
    {
        cableMousePos = pt;
        cableHoverTargetNodeId.clear();
        cableHoverValid = false;

        const auto nodes = buildVisualNodes();
        for (const auto& n : nodes)
        {
            if (n.id == cableOriginNodeId)
                continue;

            const bool hitTarget = cableFromOutput
                ? (n.hasInputPort && (pt.getDistanceFrom(getInputPortCenter(n.bounds)) <= 18.0f || n.bounds.contains(pt)))
                : (n.hasOutputPort && (pt.getDistanceFrom(getOutputPortCenter(n.bounds)) <= 18.0f || n.bounds.contains(pt)));

            if (hitTarget)
            {
                cableHoverTargetNodeId = n.id;
                const auto fromId = cableFromOutput ? cableOriginNodeId : n.id;
                const auto toId = cableFromOutput ? n.id : cableOriginNodeId;
                cableHoverValid = !ch->hasConnection(fromId, toId) && !ch->wouldCreateCycle(fromId, toId);
                break;
            }
        }
        repaint();
        return;
    }

    if (draggingNodeId.isNotEmpty())
    {
        const float newX = std::max(10.0f, pt.x - dragGrabOffset.x);
        const float newY = std::max(10.0f, pt.y - dragGrabOffset.y);
        audioEngine.setNodePosition(ch->id, draggingNodeId, newX, newY);
        updateCanvasSizeToFitNodes();
        repaint();
    }
}

void PatchGraphComponent::mouseUp(const juce::MouseEvent&)
{
    const auto* ch = getChannelConfig();
    if (draggingCable && ch != nullptr && cableHoverTargetNodeId.isNotEmpty() && cableHoverValid)
    {
        const auto fromId = cableFromOutput ? cableOriginNodeId : cableHoverTargetNodeId;
        const auto toId = cableFromOutput ? cableHoverTargetNodeId : cableOriginNodeId;
        if (audioEngine.addPatchConnection(ch->id, fromId, toId))
        {
            if (onGraphMutated) onGraphMutated();
        }
    }

    draggingCable = false;
    cableOriginNodeId.clear();
    cableHoverTargetNodeId.clear();
    draggingNodeId.clear();
    repaint();
}

void PatchGraphComponent::mouseDoubleClick(const juce::MouseEvent& e)
{
    const auto* ch = getChannelConfig();
    if (!ch) return;

    const auto nodes = buildVisualNodes();
    for (const auto& n : nodes)
    {
        if (n.bounds.contains(e.position))
        {
            if (n.id != kNodeDryIn && n.id != kNodeInputHpf && n.id != kNodeWetOut)
            {
                if (auto live = audioEngine.findLiveSlot(ch->id, n.id))
                    windowManager.openOrFocusEditor(live);
            }
            return;
        }
    }
}

void PatchGraphComponent::showNodeContextMenu(const VisualNode& node)
{
    const auto* ch = getChannelConfig();
    if (!ch) return;

    const bool isBuiltin = (node.id == kNodeDryIn || node.id == kNodeInputHpf || node.id == kNodeWetOut);
    juce::PopupMenu menu;

    if (node.id == kNodeInputHpf)
    {
        menu.addItem(10, ch->hpfEnabled ? "Bypass High-Pass Filter" : "Enable High-Pass Filter");
    }
    else if (!isBuiltin)
    {
        menu.addItem(1, "Open Plugin UI");
        if (!node.isUtility)
            menu.addItem(2, node.isActive ? "Turn OFF (Test)" : "Turn ON (Test)");
        menu.addItem(3, node.isUtility ? "Convert to Pedal-Controlled Wet FX" : "Convert to Always-On Utility (EQ / Comp)");
        menu.addSeparator();
        menu.addItem(4, "Disconnect All Cables");
        menu.addItem(5, "Remove Plugin From Patch");
    }
    else
    {
        menu.addItem(4, "Disconnect All Cables");
    }

    const juce::String chId = ch->id;
    const juce::String nodeId = node.id;

    menu.showMenuAsync(juce::PopupMenu::Options(), [this, chId, nodeId](int choice)
    {
        if (choice == 1)
        {
            if (auto live = audioEngine.findLiveSlot(chId, nodeId))
                windowManager.openOrFocusEditor(live);
        }
        else if (choice == 2)
        {
            if (auto live = audioEngine.findLiveSlot(chId, nodeId))
                live->setEnabled(!live->isEnabled());
        }
        else if (choice == 3)
        {
            for (auto& c : audioEngine.getMutableRigSetConfig().channels)
            {
                if (c.id != chId) continue;
                for (auto& s : c.fxChain)
                {
                    if (s.id == nodeId)
                    {
                        s.alwaysOnUtility = !s.alwaysOnUtility;
                        break;
                    }
                }
            }
            audioEngine.syncConfigParametersToRuntime();
            if (onGraphMutated) onGraphMutated();
        }
        else if (choice == 4)
        {
            std::vector<PatchConnection> toRemove;
            for (const auto& c : audioEngine.getActiveRigSetConfig().channels)
            {
                if (c.id != chId) continue;
                for (const auto& conn : c.patchConnections)
                    if (conn.fromNodeId == nodeId || conn.toNodeId == nodeId)
                        toRemove.push_back(conn);
            }
            for (const auto& conn : toRemove)
                audioEngine.removePatchConnection(chId, conn.fromNodeId, conn.toNodeId);
            if (onGraphMutated) onGraphMutated();
        }
        else if (choice == 5)
        {
            windowManager.closeEditorForSlot(nodeId);
            audioEngine.removePluginSlot(chId, nodeId);
            selectedNodeId = kNodeInputHpf;
            if (onGraphMutated) onGraphMutated();
        }
        else if (choice == 10)
        {
            for (auto& c : audioEngine.getMutableRigSetConfig().channels)
                if (c.id == chId) c.hpfEnabled = !c.hpfEnabled;
            audioEngine.syncConfigParametersToRuntime();
            if (onGraphMutated) onGraphMutated();
        }
        repaint();
    });
}

void PatchGraphComponent::paint(juce::Graphics& g)
{
    // Blueprint dark patchbay canvas with subtle dot grid
    g.fillAll(juce::Colour(0xFF0A0D14));

    g.setColour(theme::borderSubtle.withAlpha(0.32f));
    const int step = 24;
    for (int x = step; x < getWidth(); x += step)
        for (int y = step; y < getHeight(); y += step)
            g.fillRect(x, y, 2, 2);

    const auto* ch = getChannelConfig();
    if (ch == nullptr)
        return;

    const auto nodes = buildVisualNodes();
    auto findNode = [&](const juce::String& id) -> const VisualNode*
    {
        for (const auto& n : nodes)
            if (n.id == id) return &n;
        return nullptr;
    };

    // 1. Draw all existing patch cables (glowing Bezier curves)
    for (int i = 0; i < static_cast<int>(ch->patchConnections.size()); ++i)
    {
        const auto& c = ch->patchConnections[static_cast<size_t>(i)];
        const auto* fromN = findNode(c.fromNodeId);
        const auto* toN = findNode(c.toNodeId);
        if (!fromN || !toN)
            continue;

        const auto p1 = getOutputPortCenter(fromN->bounds);
        const auto p2 = getInputPortCenter(toN->bounds);
        const auto path = makeCablePath(p1, p2);

        const bool hovered = (i == hoveredConnectionIdx);
        const bool carryingSignal = fromN->isActive || fromN->isTailRinging;
        const juce::Colour cableCol = hovered
            ? theme::accentRed
            : (carryingSignal ? fromN->accent : theme::borderBright);

        // Soft outer glow
        g.setColour(cableCol.withAlpha(hovered ? 0.36f : (carryingSignal ? 0.22f : 0.08f)));
        g.strokePath(path, juce::PathStrokeType(hovered ? 7.0f : 5.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // Crisp core cable
        g.setColour(cableCol.withAlpha(hovered ? 0.98f : (carryingSignal ? 0.88f : 0.55f)));
        g.strokePath(path, juce::PathStrokeType(hovered ? 3.0f : 2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        // Hover disconnect hint badge at cable midpoint
        if (hovered)
        {
            const auto mid = (p1 + p2) * 0.5f;
            g.setColour(theme::accentRed);
            g.fillEllipse(mid.x - 9.0f, mid.y - 9.0f, 18.0f, 18.0f);
            g.setColour(juce::Colours::white);
            g.setFont(theme::makeFont(11.0f, true));
            g.drawText("x", juce::Rectangle<float>(mid.x - 9.0f, mid.y - 9.0f, 18.0f, 18.0f), juce::Justification::centred, false);
        }
    }

    // 2. Draw live dragging cable preview
    if (draggingCable)
    {
        if (const auto* orig = findNode(cableOriginNodeId))
        {
            const auto startPt = cableFromOutput ? getOutputPortCenter(orig->bounds) : getInputPortCenter(orig->bounds);
            juce::Point<float> endPt = cableMousePos;
            if (cableHoverTargetNodeId.isNotEmpty())
            {
                if (const auto* tgt = findNode(cableHoverTargetNodeId))
                    endPt = cableFromOutput ? getInputPortCenter(tgt->bounds) : getOutputPortCenter(tgt->bounds);
            }

            const auto p1 = cableFromOutput ? startPt : endPt;
            const auto p2 = cableFromOutput ? endPt : startPt;
            const auto previewCol = cableHoverTargetNodeId.isEmpty()
                ? theme::accentCyan
                : (cableHoverValid ? theme::accentGreen : theme::accentRed);

            const auto previewPath = makeCablePath(p1, p2);
            g.setColour(previewCol.withAlpha(0.30f));
            g.strokePath(previewPath, juce::PathStrokeType(6.0f));
            g.setColour(previewCol);
            g.strokePath(previewPath, juce::PathStrokeType(2.5f));
        }
    }

    // 3. Draw every Node card + Input/Output Port Jacks
    for (const auto& n : nodes)
    {
        const bool selected = (n.id == selectedNodeId);
        const bool isHoverDrop = (draggingCable && cableHoverTargetNodeId == n.id);
        const auto r = n.bounds;

        if (n.isActive && !n.isUtility)
        {
            g.setColour(n.accent.withAlpha(0.18f));
            g.fillRoundedRectangle(r.expanded(3.5f), 12.0f);
        }
        else if (n.isTailRinging)
        {
            g.setColour(n.accent.withAlpha(0.10f));
            g.fillRoundedRectangle(r.expanded(2.5f), 11.0f);
        }

        // Card body
        g.setColour(selected ? theme::bgCardHover : theme::bgCard);
        g.fillRoundedRectangle(r, 10.0f);

        // Top color accent strip
        g.setColour(n.isActive ? n.accent : n.accent.withAlpha(0.35f));
        g.fillRoundedRectangle(r.withHeight(4.0f).reduced(8.0f, 0.0f), 2.0f);

        // Border
        juce::Colour borderCol = selected ? theme::accentCyan : (n.isActive ? n.accent.withAlpha(0.75f) : theme::borderSubtle);
        if (isHoverDrop)
            borderCol = cableHoverValid ? theme::accentGreen : theme::accentRed;
        g.setColour(borderCol);
        g.drawRoundedRectangle(r.reduced(0.5f), 10.0f, (selected || isHoverDrop) ? 2.2f : 1.1f);

        auto inner = r.reduced(11.0f, 8.0f);

        // Top badge + LED
        auto topRow = inner.removeFromTop(16.0f);
        g.setColour(n.isActive ? n.accent : (n.isTailRinging ? n.accent.withAlpha(0.65f) : theme::borderBright));
        g.fillEllipse(topRow.getX(), topRow.getCentreY() - 3.5f, 7.0f, 7.0f);

        g.setColour(n.accent.brighter(0.3f));
        g.setFont(theme::makeFont(9.5f, true, true));
        g.drawText(n.badgeText, topRow.withTrimmedLeft(12.0f), juce::Justification::centredRight, true);

        // Node title
        g.setColour(theme::textPrimary);
        g.setFont(theme::makeFont(13.5f, true));
        g.drawText(n.title, inner.removeFromTop(22.0f), juce::Justification::centredLeft, true);

        // Subtitle
        g.setColour(n.isTailRinging ? n.accent : theme::textSecondary);
        g.setFont(theme::makeFont(10.5f, false, true));
        g.drawText(n.subtitle, inner.removeFromTop(16.0f), juce::Justification::centredLeft, true);

        // Micro level bar along bottom
        if (n.meterLevel > 0.002f)
        {
            const float barW = (r.getWidth() - 20.0f) * juce::jlimit(0.0f, 1.0f, std::sqrt(n.meterLevel));
            g.setColour(n.accent.withAlpha(0.75f));
            g.fillRoundedRectangle(r.getX() + 10.0f, r.getBottom() - 5.0f, barW, 2.5f, 1.2f);
        }

        // Input port jack (left edge)
        if (n.hasInputPort)
        {
            const auto pc = getInputPortCenter(r);
            g.setColour(theme::bgDeep);
            g.fillEllipse(pc.x - kPortRadius, pc.y - kPortRadius, kPortRadius * 2.0f, kPortRadius * 2.0f);
            g.setColour(isHoverDrop && cableFromOutput ? borderCol : theme::textSecondary);
            g.drawEllipse(pc.x - kPortRadius, pc.y - kPortRadius, kPortRadius * 2.0f, kPortRadius * 2.0f, 2.0f);
        }

        // Output port jack (right edge)
        if (n.hasOutputPort)
        {
            const auto pc = getOutputPortCenter(r);
            g.setColour(n.accent);
            g.fillEllipse(pc.x - kPortRadius, pc.y - kPortRadius, kPortRadius * 2.0f, kPortRadius * 2.0f);
            g.setColour(theme::bgDeep);
            g.drawEllipse(pc.x - kPortRadius, pc.y - kPortRadius, kPortRadius * 2.0f, kPortRadius * 2.0f, 1.8f);
        }
    }

    // Subtle helper legend at bottom-left of canvas
    g.setColour(theme::textMuted.withAlpha(0.7f));
    g.setFont(theme::makeFont(10.5f, false));
    g.drawText("Drag nodes to arrange  |  Drag port-to-port to connect  |  Click cable to disconnect  |  Double-click FX to open plugin UI",
               12, getHeight() - 22, getWidth() - 24, 18, juce::Justification::centredLeft, true);
}

} // namespace brassboard
