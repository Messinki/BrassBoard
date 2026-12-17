#include "Model/RigSerializer.h"
#include <algorithm>

namespace brassboard {

namespace {

juce::var pluginDescToVar(const juce::PluginDescription& d)
{
    auto* obj = new juce::DynamicObject();
    obj->setProperty("name", d.name);
    obj->setProperty("descriptiveName", d.descriptiveName);
    obj->setProperty("pluginFormatName", d.pluginFormatName);
    obj->setProperty("category", d.category);
    obj->setProperty("manufacturerName", d.manufacturerName);
    obj->setProperty("version", d.version);
    obj->setProperty("fileOrIdentifier", d.fileOrIdentifier);
    obj->setProperty("uniqueId", d.uniqueId);
    obj->setProperty("deprecatedUid", d.deprecatedUid);
    obj->setProperty("isInstrument", d.isInstrument);
    obj->setProperty("numInputChannels", d.numInputChannels);
    obj->setProperty("numOutputChannels", d.numOutputChannels);
    return juce::var(obj);
}

juce::PluginDescription pluginDescFromVar(const juce::var& v)
{
    juce::PluginDescription d;
    if (auto* obj = v.getDynamicObject())
    {
        d.name = obj->getProperty("name").toString();
        d.descriptiveName = obj->getProperty("descriptiveName").toString();
        d.pluginFormatName = obj->getProperty("pluginFormatName").toString();
        d.category = obj->getProperty("category").toString();
        d.manufacturerName = obj->getProperty("manufacturerName").toString();
        d.version = obj->getProperty("version").toString();
        d.fileOrIdentifier = obj->getProperty("fileOrIdentifier").toString();
        d.uniqueId = static_cast<int>(obj->getProperty("uniqueId"));
        d.deprecatedUid = static_cast<int>(obj->getProperty("deprecatedUid"));
        d.isInstrument = static_cast<bool>(obj->getProperty("isInstrument"));
        d.numInputChannels = static_cast<int>(obj->getProperty("numInputChannels"));
        d.numOutputChannels = static_cast<int>(obj->getProperty("numOutputChannels"));
    }
    return d;
}

juce::var midiTriggerToVar(const MidiTrigger& t)
{
    auto* obj = new juce::DynamicObject();
    obj->setProperty("type", static_cast<int>(t.type));
    obj->setProperty("deviceName", t.deviceName);
    obj->setProperty("midiChannel", t.midiChannel);
    obj->setProperty("number", t.number);
    obj->setProperty("templateControl", t.templateControl);
    return juce::var(obj);
}

MidiTrigger midiTriggerFromVar(const juce::var& v)
{
    MidiTrigger t;
    if (auto* obj = v.getDynamicObject())
    {
        t.type = static_cast<MidiTriggerType>(static_cast<int>(obj->getProperty("type")));
        t.deviceName = obj->getProperty("deviceName").toString();
        t.midiChannel = static_cast<int>(obj->getProperty("midiChannel"));
        t.number = static_cast<int>(obj->getProperty("number"));
        if (obj->hasProperty("templateControl"))
            t.templateControl = obj->getProperty("templateControl").toString();
    }
    return t;
}

juce::String sanitizeFileName(const juce::String& name)
{
    auto safe = juce::File::createLegalFileName(name.trim());
    if (safe.isEmpty())
        safe = "Untitled Set";
    return safe;
}

} // namespace

juce::File RigSerializer::getSetsDirectory()
{
    auto dir = AudioEngine::getAppDataDirectory().getChildFile("Sets");
    if (!dir.exists())
        dir.createDirectory();
    return dir;
}

juce::var RigSerializer::toVar(const RigSet& set)
{
    auto* root = new juce::DynamicObject();
    root->setProperty("schemaVersion", 1);
    root->setProperty("id", set.id);
    root->setProperty("name", set.name);
    root->setProperty("defaultBpm", set.defaultBpm);

    juce::Array<juce::var> channelsArr;
    for (const auto& ch : set.channels)
    {
        auto* chObj = new juce::DynamicObject();
        chObj->setProperty("id", ch.id);
        chObj->setProperty("name", ch.name);
        chObj->setProperty("inputChannelLeft", ch.inputChannelLeft);
        chObj->setProperty("inputChannelRight", ch.inputChannelRight);
        chObj->setProperty("outputChannelLeft", ch.outputChannelLeft);
        chObj->setProperty("outputChannelRight", ch.outputChannelRight);
        chObj->setProperty("removeDryPolarityFlip", ch.removeDryPolarityFlip);
        chObj->setProperty("wetMasterGain", static_cast<double>(ch.wetMasterGain));
        chObj->setProperty("feedTuner", ch.feedTuner);
        chObj->setProperty("hpfEnabled", ch.hpfEnabled);
        chObj->setProperty("hpfCutoffHz", static_cast<double>(ch.hpfCutoffHz));
        chObj->setProperty("hpfSlopeDb", ch.hpfSlopeDb);
        chObj->setProperty("dryInX", static_cast<double>(ch.dryInX));
        chObj->setProperty("dryInY", static_cast<double>(ch.dryInY));
        chObj->setProperty("hpfX", static_cast<double>(ch.hpfX));
        chObj->setProperty("hpfY", static_cast<double>(ch.hpfY));
        chObj->setProperty("wetOutX", static_cast<double>(ch.wetOutX));
        chObj->setProperty("wetOutY", static_cast<double>(ch.wetOutY));

        juce::Array<juce::var> slotsArr;
        for (const auto& slot : ch.fxChain)
        {
            auto* sObj = new juce::DynamicObject();
            sObj->setProperty("id", slot.id);
            sObj->setProperty("displayName", slot.displayName);
            sObj->setProperty("pluginDesc", pluginDescToVar(slot.pluginDesc));
            sObj->setProperty("pluginStateBase64", slot.pluginStateBase64);
            sObj->setProperty("startEnabled", slot.startEnabled);
            sObj->setProperty("alwaysOnUtility", slot.alwaysOnUtility);
            sObj->setProperty("cutoffMode", static_cast<int>(slot.cutoffMode));
            sObj->setProperty("resetTailsOnGateClose", slot.resetTailsOnGateClose);
            sObj->setProperty("wetMode", static_cast<int>(slot.wetMode));
            sObj->setProperty("wetGain", static_cast<double>(slot.wetGain));
            sObj->setProperty("nodeX", static_cast<double>(slot.nodeX));
            sObj->setProperty("nodeY", static_cast<double>(slot.nodeY));

            auto* dObj = new juce::DynamicObject();
            dObj->setProperty("mode", static_cast<int>(slot.delaySync.mode));
            dObj->setProperty("fraction", static_cast<int>(slot.delaySync.fraction));
            dObj->setProperty("fixedMs", slot.delaySync.fixedMs);
            dObj->setProperty("targetParamIndex", slot.delaySync.targetParamIndex);
            dObj->setProperty("targetParamName", slot.delaySync.targetParamName);
            dObj->setProperty("paramMinMs", slot.delaySync.paramMinMs);
            dObj->setProperty("paramMaxMs", slot.delaySync.paramMaxMs);
            sObj->setProperty("delaySync", juce::var(dObj));

            slotsArr.add(juce::var(sObj));
        }

        chObj->setProperty("fxChain", slotsArr);

        juce::Array<juce::var> connArr;
        for (const auto& conn : ch.patchConnections)
        {
            auto* cObj = new juce::DynamicObject();
            cObj->setProperty("from", conn.fromNodeId);
            cObj->setProperty("to", conn.toNodeId);
            connArr.add(juce::var(cObj));
        }
        chObj->setProperty("patchConnections", connArr);

        channelsArr.add(juce::var(chObj));
    }
    root->setProperty("channels", channelsArr);

    juce::Array<juce::var> pedalsArr;
    for (const auto& p : set.fcbPedals)
    {
        auto* pObj = new juce::DynamicObject();
        pObj->setProperty("pedalNumber", p.pedalNumber);
        pObj->setProperty("label", p.label);
        pObj->setProperty("accentColorArgb", static_cast<juce::int64>(p.accentColorArgb));
        pObj->setProperty("trigger", midiTriggerToVar(p.trigger));
        pObj->setProperty("switchMode", static_cast<int>(p.switchMode));
        pObj->setProperty("action", static_cast<int>(p.action));
        pObj->setProperty("targetChannelId", p.targetChannelId);
        pObj->setProperty("targetSlotId", p.targetSlotId);
        pObj->setProperty("releaseCutoffMode", static_cast<int>(p.releaseCutoffMode));
        pObj->setProperty("resetTailsOnGateClose", p.resetTailsOnGateClose);
        pObj->setProperty("fadeInEnabled", p.fadeInEnabled);
        pObj->setProperty("fadeInMs", static_cast<double>(p.fadeInMs));
        pObj->setProperty("fadeOutEnabled", p.fadeOutEnabled);
        pObj->setProperty("fadeOutMs", static_cast<double>(p.fadeOutMs));
        pObj->setProperty("allOffMode", static_cast<int>(p.allOffMode));
        pedalsArr.add(juce::var(pObj));
    }
    root->setProperty("fcbPedals", pedalsArr);

    juce::Array<juce::var> expArr;
    for (const auto& e : set.expressionPedals)
    {
        auto* eObj = new juce::DynamicObject();
        eObj->setProperty("index", e.index);
        eObj->setProperty("label", e.label);
        eObj->setProperty("accentColorArgb", static_cast<juce::int64>(e.accentColorArgb));
        eObj->setProperty("trigger", midiTriggerToVar(e.trigger));
        eObj->setProperty("targetType", static_cast<int>(e.targetType));
        eObj->setProperty("targetChannelId", e.targetChannelId);
        eObj->setProperty("targetSlotId", e.targetSlotId);
        eObj->setProperty("targetParamIndex", e.targetParamIndex);
        eObj->setProperty("targetParamName", e.targetParamName);
        eObj->setProperty("minValue", static_cast<double>(e.minValue));
        eObj->setProperty("maxValue", static_cast<double>(e.maxValue));
        eObj->setProperty("resetTailsOnGateClose", e.resetTailsOnGateClose);
        eObj->setProperty("zeroThresholdCc", e.zeroThresholdCc);
        expArr.add(juce::var(eObj));
    }
    root->setProperty("expressionPedals", expArr);

    return juce::var(root);
}

bool RigSerializer::fromVar(const juce::var& v, RigSet& outSet)
{
    auto* root = v.getDynamicObject();
    if (root == nullptr)
        return false;

    outSet = RigSet::createEmptyDefault(root->getProperty("name").toString());
    if (root->hasProperty("id"))
        outSet.id = root->getProperty("id").toString();
    if (root->hasProperty("defaultBpm"))
        outSet.defaultBpm = juce::jlimit(30.0, 300.0, static_cast<double>(root->getProperty("defaultBpm")));

    if (auto* chArr = root->getProperty("channels").getArray())
    {
        outSet.channels.clear();
        for (const auto& chVar : *chArr)
        {
            auto* chObj = chVar.getDynamicObject();
            if (!chObj) continue;

            InputChannelConfig ch;
            ch.id = chObj->getProperty("id").toString();
            if (ch.id.isEmpty()) ch.id = juce::Uuid().toString();
            ch.name = chObj->getProperty("name").toString();
            ch.inputChannelLeft = static_cast<int>(chObj->getProperty("inputChannelLeft"));
            ch.inputChannelRight = chObj->hasProperty("inputChannelRight") ? static_cast<int>(chObj->getProperty("inputChannelRight")) : -1;
            ch.outputChannelLeft = static_cast<int>(chObj->getProperty("outputChannelLeft"));
            ch.outputChannelRight = chObj->hasProperty("outputChannelRight") ? static_cast<int>(chObj->getProperty("outputChannelRight")) : 1;
            ch.removeDryPolarityFlip = chObj->hasProperty("removeDryPolarityFlip") ? static_cast<bool>(chObj->getProperty("removeDryPolarityFlip")) : true;
            ch.wetMasterGain = chObj->hasProperty("wetMasterGain") ? static_cast<float>(static_cast<double>(chObj->getProperty("wetMasterGain"))) : 1.0f;
            ch.feedTuner = chObj->hasProperty("feedTuner") ? static_cast<bool>(chObj->getProperty("feedTuner")) : true;
            ch.hpfEnabled = chObj->hasProperty("hpfEnabled") ? static_cast<bool>(chObj->getProperty("hpfEnabled")) : true;
            ch.hpfCutoffHz = chObj->hasProperty("hpfCutoffHz") ? static_cast<float>(static_cast<double>(chObj->getProperty("hpfCutoffHz"))) : 100.0f;
            ch.hpfSlopeDb = chObj->hasProperty("hpfSlopeDb") ? static_cast<int>(chObj->getProperty("hpfSlopeDb")) : 24;
            if (chObj->hasProperty("dryInX"))  ch.dryInX  = static_cast<float>(static_cast<double>(chObj->getProperty("dryInX")));
            if (chObj->hasProperty("dryInY"))  ch.dryInY  = static_cast<float>(static_cast<double>(chObj->getProperty("dryInY")));
            if (chObj->hasProperty("hpfX"))    ch.hpfX    = static_cast<float>(static_cast<double>(chObj->getProperty("hpfX")));
            if (chObj->hasProperty("hpfY"))    ch.hpfY    = static_cast<float>(static_cast<double>(chObj->getProperty("hpfY")));
            if (chObj->hasProperty("wetOutX")) ch.wetOutX = static_cast<float>(static_cast<double>(chObj->getProperty("wetOutX")));
            if (chObj->hasProperty("wetOutY")) ch.wetOutY = static_cast<float>(static_cast<double>(chObj->getProperty("wetOutY")));

            if (auto* slotsArr = chObj->getProperty("fxChain").getArray())
            {
                for (const auto& sVar : *slotsArr)
                {
                    auto* sObj = sVar.getDynamicObject();
                    if (!sObj) continue;

                    FxSlotConfig s;
                    s.id = sObj->getProperty("id").toString();
                    if (s.id.isEmpty()) s.id = juce::Uuid().toString();
                    s.displayName = sObj->getProperty("displayName").toString();
                    s.pluginDesc = pluginDescFromVar(sObj->getProperty("pluginDesc"));
                    s.pluginStateBase64 = sObj->getProperty("pluginStateBase64").toString();
                    s.startEnabled = static_cast<bool>(sObj->getProperty("startEnabled"));
                    s.alwaysOnUtility = sObj->hasProperty("alwaysOnUtility") ? static_cast<bool>(sObj->getProperty("alwaysOnUtility")) : false;
                    s.cutoffMode = static_cast<CutoffMode>(static_cast<int>(sObj->getProperty("cutoffMode")));
                    s.resetTailsOnGateClose = sObj->hasProperty("resetTailsOnGateClose") ? static_cast<bool>(sObj->getProperty("resetTailsOnGateClose")) : true;
                    s.wetMode = static_cast<WetExtractionMode>(static_cast<int>(sObj->getProperty("wetMode")));
                    s.wetGain = sObj->hasProperty("wetGain") ? static_cast<float>(static_cast<double>(sObj->getProperty("wetGain"))) : 1.0f;
                    if (sObj->hasProperty("nodeX")) s.nodeX = static_cast<float>(static_cast<double>(sObj->getProperty("nodeX")));
                    if (sObj->hasProperty("nodeY")) s.nodeY = static_cast<float>(static_cast<double>(sObj->getProperty("nodeY")));

                    if (auto* dObj = sObj->getProperty("delaySync").getDynamicObject())
                    {
                        s.delaySync.mode = static_cast<DelaySyncMode>(static_cast<int>(dObj->getProperty("mode")));
                        s.delaySync.fraction = static_cast<BeatFraction>(static_cast<int>(dObj->getProperty("fraction")));
                        s.delaySync.fixedMs = static_cast<double>(dObj->getProperty("fixedMs"));
                        s.delaySync.targetParamIndex = static_cast<int>(dObj->getProperty("targetParamIndex"));
                        s.delaySync.targetParamName = dObj->getProperty("targetParamName").toString();
                        s.delaySync.paramMinMs = static_cast<double>(dObj->getProperty("paramMinMs"));
                        s.delaySync.paramMaxMs = static_cast<double>(dObj->getProperty("paramMaxMs"));
                    }

                    ch.fxChain.push_back(std::move(s));
                }
            }

            if (auto* connArr = chObj->getProperty("patchConnections").getArray())
            {
                for (const auto& cVar : *connArr)
                {
                    if (auto* cObj = cVar.getDynamicObject())
                    {
                        PatchConnection pc;
                        pc.fromNodeId = cObj->getProperty("from").toString();
                        pc.toNodeId = cObj->getProperty("to").toString();
                        if (pc.fromNodeId.isNotEmpty() && pc.toNodeId.isNotEmpty())
                            ch.patchConnections.push_back(std::move(pc));
                    }
                }
            }

            if (ch.patchConnections.empty())
            {
                ch.ensureDefaultPatchConnections();
                ch.autoLayoutNodes();
            }

            outSet.channels.push_back(std::move(ch));
        }
    }

    if (auto* pArr = root->getProperty("fcbPedals").getArray())
    {
        const int count = std::min(10, pArr->size());
        for (int i = 0; i < count; ++i)
        {
            auto* pObj = (*pArr)[i].getDynamicObject();
            if (!pObj) continue;

            auto& p = outSet.fcbPedals[static_cast<size_t>(i)];
            p.pedalNumber = i + 1;
            p.label = pObj->getProperty("label").toString();
            if (pObj->hasProperty("accentColorArgb"))
                p.accentColorArgb = static_cast<juce::uint32>(static_cast<juce::int64>(pObj->getProperty("accentColorArgb")));
            p.trigger = midiTriggerFromVar(pObj->getProperty("trigger"));
            p.switchMode = static_cast<PedalSwitchMode>(static_cast<int>(pObj->getProperty("switchMode")));
            p.action = static_cast<PedalActionType>(static_cast<int>(pObj->getProperty("action")));
            p.targetChannelId = pObj->getProperty("targetChannelId").toString();
            p.targetSlotId = pObj->getProperty("targetSlotId").toString();
            if (pObj->hasProperty("releaseCutoffMode"))
            {
                p.releaseCutoffMode = static_cast<CutoffMode>(static_cast<int>(pObj->getProperty("releaseCutoffMode")));
            }
            else if (pObj->hasProperty("overrideCutoffMode") && static_cast<bool>(pObj->getProperty("overrideCutoffMode")))
            {
                p.releaseCutoffMode = static_cast<CutoffMode>(static_cast<int>(pObj->getProperty("cutoffModeOverride")));
            }
            if (pObj->hasProperty("resetTailsOnGateClose"))
                p.resetTailsOnGateClose = static_cast<bool>(pObj->getProperty("resetTailsOnGateClose"));
            if (pObj->hasProperty("fadeInEnabled"))
                p.fadeInEnabled = static_cast<bool>(pObj->getProperty("fadeInEnabled"));
            if (pObj->hasProperty("fadeInMs"))
                p.fadeInMs = juce::jlimit(10.0f, 5000.0f, static_cast<float>(static_cast<double>(pObj->getProperty("fadeInMs"))));
            if (pObj->hasProperty("fadeOutEnabled"))
                p.fadeOutEnabled = static_cast<bool>(pObj->getProperty("fadeOutEnabled"));
            if (pObj->hasProperty("fadeOutMs"))
                p.fadeOutMs = juce::jlimit(10.0f, 5000.0f, static_cast<float>(static_cast<double>(pObj->getProperty("fadeOutMs"))));
            if (pObj->hasProperty("allOffMode"))
                p.allOffMode = static_cast<AllFxOffMode>(static_cast<int>(pObj->getProperty("allOffMode")));
        }
    }

    if (auto* eArr = root->getProperty("expressionPedals").getArray())
    {
        const int count = std::min(2, eArr->size());
        for (int i = 0; i < count; ++i)
        {
            auto* eObj = (*eArr)[i].getDynamicObject();
            if (!eObj) continue;

            auto& e = outSet.expressionPedals[static_cast<size_t>(i)];
            e.index = i;
            e.label = eObj->getProperty("label").toString();
            if (eObj->hasProperty("accentColorArgb"))
                e.accentColorArgb = static_cast<juce::uint32>(static_cast<juce::int64>(eObj->getProperty("accentColorArgb")));
            e.trigger = midiTriggerFromVar(eObj->getProperty("trigger"));
            const int rawTarget = static_cast<int>(eObj->getProperty("targetType"));
            e.targetType = (rawTarget >= 0 && rawTarget <= static_cast<int>(ExpressionTargetType::SlotSendGain))
                ? static_cast<ExpressionTargetType>(rawTarget)
                : ExpressionTargetType::Unassigned;
            e.targetChannelId = eObj->getProperty("targetChannelId").toString();
            e.targetSlotId = eObj->getProperty("targetSlotId").toString();
            e.targetParamIndex = static_cast<int>(eObj->getProperty("targetParamIndex"));
            e.targetParamName = eObj->getProperty("targetParamName").toString();
            e.minValue = static_cast<float>(static_cast<double>(eObj->getProperty("minValue")));
            e.maxValue = static_cast<float>(static_cast<double>(eObj->getProperty("maxValue")));
            if (eObj->hasProperty("resetTailsOnGateClose"))
                e.resetTailsOnGateClose = static_cast<bool>(eObj->getProperty("resetTailsOnGateClose"));
            if (eObj->hasProperty("zeroThresholdCc"))
                e.zeroThresholdCc = juce::jlimit(0, 30, static_cast<int>(eObj->getProperty("zeroThresholdCc")));
        }
    }

    return true;
}

bool RigSerializer::saveSetToFile(const RigSet& set, const juce::File& file)
{
    const auto jsonText = juce::JSON::toString(toVar(set), true);
    return file.replaceWithText(jsonText);
}

bool RigSerializer::loadSetFromFile(const juce::File& file, RigSet& outSet)
{
    if (!file.existsAsFile())
        return false;

    const auto parsed = juce::JSON::parse(file);
    if (parsed.isVoid())
        return false;

    return fromVar(parsed, outSet);
}

std::vector<SavedSetEntry> RigSerializer::listSavedSets()
{
    std::vector<SavedSetEntry> entries;
    const auto dir = getSetsDirectory();
    for (const auto& f : dir.findChildFiles(juce::File::findFiles, false, "*.brassset.json"))
    {
        SavedSetEntry e;
        e.file = f;
        e.lastModified = f.getLastModificationTime();
        // Strip ".brassset.json"
        auto fn = f.getFileName();
        if (fn.endsWithIgnoreCase(".brassset.json"))
            fn = fn.dropLastCharacters(14);
        e.name = fn;
        entries.push_back(std::move(e));
    }

    std::sort(entries.begin(), entries.end(), [](const SavedSetEntry& a, const SavedSetEntry& b) {
        return a.name.compareIgnoreCase(b.name) < 0;
    });
    return entries;
}

juce::File RigSerializer::saveSetByName(const RigSet& set)
{
    const auto file = getSetsDirectory().getChildFile(sanitizeFileName(set.name) + ".brassset.json");
    saveSetToFile(set, file);
    saveLastActiveSetName(set.name);
    return file;
}

bool RigSerializer::deleteSetFile(const juce::File& file)
{
    return file.deleteFile();
}

void RigSerializer::saveLastActiveSetName(const juce::String& name)
{
    AudioEngine::getAppDataDirectory().getChildFile("last_set.txt").replaceWithText(name);
}

juce::String RigSerializer::loadLastActiveSetName()
{
    const auto f = AudioEngine::getAppDataDirectory().getChildFile("last_set.txt");
    return f.existsAsFile() ? f.loadFileAsString().trim() : juce::String();
}

RigSet RigSerializer::createTrumpetStarterSet(const AudioEngine& engine)
{
    RigSet set = RigSet::createEmptyDefault("Trumpet Starter");
    auto& trumpet = set.channels.front();

    // Find FabFilter Timeless 3 (Delay) and FabFilter Pro-R (Reverb) — supports both AU & VST3
    auto delayDesc = engine.findPluginByName("Timeless 3", "AudioUnit");
    if (!delayDesc.has_value())
        delayDesc = engine.findPluginByName("Timeless", "VST3");

    auto reverbDesc = engine.findPluginByName("Pro-R", "AudioUnit");
    if (!reverbDesc.has_value())
        reverbDesc = engine.findPluginByName("Pro-R", "VST3");

    juce::String delaySlotId;
    juce::String reverbSlotId;

    // Series chain: Delay -> Reverb (so Reverb also catches Delay echoes + Dry, then Dry is polarity-flipped out at end!)
    if (delayDesc.has_value())
    {
        FxSlotConfig delaySlot;
        delaySlot.id = juce::Uuid().toString();
        delaySlot.displayName = "Timeless 3 Delay";
        delaySlot.pluginDesc = *delayDesc;
        delaySlot.startEnabled = false;
        delaySlot.cutoffMode = CutoffMode::InputGateTails;
        delaySlot.wetMode = WetExtractionMode::Plugin100PercentWet;
        delaySlot.wetGain = 1.0f;
        delaySlot.delaySync.mode = DelaySyncMode::HostBpmSync;
        delaySlot.delaySync.fraction = BeatFraction::DottedEighth;
        delaySlotId = delaySlot.id;
        trumpet.fxChain.push_back(std::move(delaySlot));
    }

    if (reverbDesc.has_value())
    {
        FxSlotConfig revSlot;
        revSlot.id = juce::Uuid().toString();
        revSlot.displayName = "Pro-R Reverb";
        revSlot.pluginDesc = *reverbDesc;
        revSlot.startEnabled = false;
        revSlot.cutoffMode = CutoffMode::InputGateTails;
        revSlot.wetMode = WetExtractionMode::Plugin100PercentWet;
        revSlot.wetGain = 1.0f;
        reverbSlotId = revSlot.id;
        trumpet.fxChain.push_back(std::move(revSlot));
    }

    // Build clean starter patch graph:
    // DRY IN -> HPF (100Hz, Always On) -> Timeless 3 Delay -> Pro-R Reverb -> WET OUT
    // (with HPF also feeding Pro-R directly, and Timeless 3 also feeding WET OUT)
    trumpet.hpfEnabled = true;
    trumpet.hpfCutoffHz = 100.0f;
    trumpet.hpfSlopeDb = 24;
    trumpet.ensureDefaultPatchConnections();
    trumpet.autoLayoutNodes();

    // Bottom Row (1-5): Momentary switches + Tap Tempo
    // Each FX pedal chooses on its own pedal whether releasing cuts input (tails) or hard cuts + resets
    if (delaySlotId.isNotEmpty())
    {
        auto& p1 = set.fcbPedals[0];
        p1.label = "TIMELESS";
        p1.switchMode = PedalSwitchMode::Momentary;
        p1.action = PedalActionType::ToggleFxSlot;
        p1.targetChannelId = trumpet.id;
        p1.targetSlotId = delaySlotId;
        p1.releaseCutoffMode = CutoffMode::InputGateTails;
        p1.accentColorArgb = 0xFF38BDF8;

        // Top Row Toggle (Pedal 6)
        auto& p6 = set.fcbPedals[5];
        p6.label = "DELAY HOLD";
        p6.switchMode = PedalSwitchMode::Toggle;
        p6.action = PedalActionType::ToggleFxSlot;
        p6.targetChannelId = trumpet.id;
        p6.targetSlotId = delaySlotId;
        p6.releaseCutoffMode = CutoffMode::InputGateTails;
        p6.accentColorArgb = 0xFF22D3EE;
    }

    if (reverbSlotId.isNotEmpty())
    {
        auto& p2 = set.fcbPedals[1];
        p2.label = "PRO-R";
        p2.switchMode = PedalSwitchMode::Momentary;
        p2.action = PedalActionType::ToggleFxSlot;
        p2.targetChannelId = trumpet.id;
        p2.targetSlotId = reverbSlotId;
        p2.releaseCutoffMode = CutoffMode::InputGateTails;
        p2.accentColorArgb = 0xFFA855F7;

        // Top Row Toggle (Pedal 7)
        auto& p7 = set.fcbPedals[6];
        p7.label = "PRO-R HOLD";
        p7.switchMode = PedalSwitchMode::Toggle;
        p7.action = PedalActionType::ToggleFxSlot;
        p7.targetChannelId = trumpet.id;
        p7.targetSlotId = reverbSlotId;
        p7.releaseCutoffMode = CutoffMode::InputGateTails;
        p7.accentColorArgb = 0xFFC084FC;

        // Expression Pedal B -> Pro-R Wet Gain by default
        set.expressionPedals[1].label = "PRO-R WET";
        set.expressionPedals[1].targetType = ExpressionTargetType::SlotWetGain;
        set.expressionPedals[1].targetChannelId = trumpet.id;
        set.expressionPedals[1].targetSlotId = reverbSlotId;
        set.expressionPedals[1].minValue = 0.0f;
        set.expressionPedals[1].maxValue = 1.25f;
    }

    set.expressionPedals[0].label = "MASTER WET";
    set.expressionPedals[0].targetType = ExpressionTargetType::ChannelWetGain;
    set.expressionPedals[0].targetChannelId = trumpet.id;
    set.expressionPedals[0].minValue = 0.0f;
    set.expressionPedals[0].maxValue = 1.25f;

    return set;
}

} // namespace brassboard
