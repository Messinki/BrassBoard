#include "Midi/MidiRouter.h"

namespace brassboard {

MidiRouter::MidiRouter(AudioEngine& engine)
    : audioEngine(engine),
      startupTimeMs(juce::Time::getMillisecondCounterHiRes())
{
    ignoreFcbBanks.store(MidiTemplateManager::loadIgnoreFcbBanks(), std::memory_order_relaxed);
    resetNoteStates();
    reloadTemplates();
    refreshDevices();
}

void MidiRouter::setIgnoreFcbBanks(bool ignore, bool persist)
{
    ignoreFcbBanks.store(ignore, std::memory_order_relaxed);
    if (persist)
        MidiTemplateManager::saveIgnoreFcbBanks(ignore);
}

MidiRouter::~MidiRouter()
{
    const juce::ScopedLock sl(deviceLock);
    for (auto& [id, input] : openInputs)
    {
        if (input)
            input->stop();
    }
    openInputs.clear();
}

void MidiRouter::resetNoteStates()
{
    const juce::SpinLock::ScopedLockType sl(noteStateLock);
    for (auto& chArr : heldNotes)
        chArr.fill(false);
}

void MidiRouter::reloadTemplates()
{
    auto loaded = MidiTemplateManager::loadAllTemplates();
    const auto preferredName = MidiTemplateManager::loadActiveTemplateName();

    MidiBoardTemplate chosen = loaded.empty() ? MidiBoardTemplate::createFcb1Default() : loaded.front();
    for (const auto& tpl : loaded)
    {
        if (tpl.name.equalsIgnoreCase(preferredName))
        {
            chosen = tpl;
            break;
        }
    }

    {
        const juce::SpinLock::ScopedLockType sl(templateLock);
        templates = std::move(loaded);
        activeTemplate = chosen;
    }

    if (onTemplateChanged)
    {
        auto cb = onTemplateChanged;
        juce::MessageManager::callAsync([cb = std::move(cb)]() { cb(); });
    }
}

std::vector<MidiBoardTemplate> MidiRouter::getAvailableTemplates() const
{
    const juce::SpinLock::ScopedLockType sl(templateLock);
    return templates;
}

MidiBoardTemplate MidiRouter::getActiveTemplate() const
{
    const juce::SpinLock::ScopedLockType sl(templateLock);
    return activeTemplate;
}

bool MidiRouter::setActiveTemplateByName(const juce::String& name)
{
    bool found = false;
    {
        const juce::SpinLock::ScopedLockType sl(templateLock);
        for (const auto& tpl : templates)
        {
            if (tpl.name.equalsIgnoreCase(name.trim()))
            {
                activeTemplate = tpl;
                found = true;
                break;
            }
        }
    }

    if (found)
    {
        MidiTemplateManager::saveActiveTemplateName(name.trim());
        resetNoteStates();
        if (onTemplateChanged)
        {
            auto cb = onTemplateChanged;
            juce::MessageManager::callAsync([cb = std::move(cb)]() { cb(); });
        }
    }
    return found;
}

void MidiRouter::setActiveTemplateForTesting(const MidiBoardTemplate& tpl)
{
    const juce::SpinLock::ScopedLockType sl(templateLock);
    activeTemplate = tpl;
    templates = { tpl };
}

bool MidiRouter::resolveTrigger(const MidiTrigger& trig,
                                MidiTriggerType& outType,
                                int& outChannel,
                                int& outNumber) const
{
    if (trig.type == MidiTriggerType::BoardTemplate)
    {
        const juce::SpinLock::ScopedLockType sl(templateLock);
        if (const auto* ctrl = activeTemplate.findControlByName(trig.templateControl))
        {
            outType = ctrl->type;
            outChannel = ctrl->midiChannel;
            outNumber = ctrl->number;
            return true;
        }
        return false;
    }

    outType = trig.type;
    outChannel = trig.midiChannel;
    outNumber = trig.number;
    return true;
}

void MidiRouter::refreshDevices()
{
    const juce::ScopedLock sl(deviceLock);
    const auto available = juce::MidiInput::getAvailableDevices();
    bool anyUnplugged = false;

    // Remove unplugged devices
    for (auto it = openInputs.begin(); it != openInputs.end(); )
    {
        bool stillExists = false;
        for (const auto& info : available)
        {
            if (info.identifier == it->first)
            {
                stillExists = true;
                break;
            }
        }
        if (!stillExists)
        {
            if (it->second)
                it->second->stop();
            it = openInputs.erase(it);
            anyUnplugged = true;
        }
        else
        {
            ++it;
        }
    }

    if (anyUnplugged)
        resetNoteStates();

    // Open all available devices that haven't been explicitly disabled
    for (const auto& info : available)
    {
        if (disabledDevices[info.identifier])
            continue;

        if (openInputs.find(info.identifier) == openInputs.end())
        {
            if (auto dev = juce::MidiInput::openDevice(info.identifier, this))
            {
                dev->start();
                openInputs[info.identifier] = std::move(dev);
            }
        }
    }
}

std::vector<MidiDeviceStatus> MidiRouter::getAvailableDevices() const
{
    const juce::ScopedLock sl(deviceLock);
    std::vector<MidiDeviceStatus> result;
    for (const auto& info : juce::MidiInput::getAvailableDevices())
    {
        MidiDeviceStatus st;
        st.identifier = info.identifier;
        st.name = info.name;
        st.enabled = (openInputs.find(info.identifier) != openInputs.end());
        result.push_back(st);
    }
    return result;
}

void MidiRouter::setDeviceEnabled(const juce::String& identifier, bool shouldEnable)
{
    const juce::ScopedLock sl(deviceLock);
    disabledDevices[identifier] = !shouldEnable;

    if (!shouldEnable)
    {
        auto it = openInputs.find(identifier);
        if (it != openInputs.end())
        {
            if (it->second)
                it->second->stop();
            openInputs.erase(it);
            resetNoteStates();
        }
    }
    else
    {
        if (openInputs.find(identifier) == openInputs.end())
        {
            if (auto dev = juce::MidiInput::openDevice(identifier, this))
            {
                dev->start();
                openInputs[identifier] = std::move(dev);
            }
        }
    }
}

bool MidiRouter::isDeviceEnabled(const juce::String& identifier) const
{
    const juce::ScopedLock sl(deviceLock);
    return openInputs.find(identifier) != openInputs.end();
}

void MidiRouter::startMidiLearn(bool expectContinuousCC, std::function<void(const MidiTrigger&)> onLearned)
{
    const juce::ScopedLock sl(learnLock);
    learnExpectsCC = expectContinuousCC;
    learnCallback = std::move(onLearned);
    learningActive.store(true, std::memory_order_release);
}

void MidiRouter::cancelMidiLearn()
{
    const juce::ScopedLock sl(learnLock);
    learningActive.store(false, std::memory_order_release);
    learnCallback = nullptr;
}

juce::String MidiRouter::getLastMidiMessageSummary() const
{
    const juce::SpinLock::ScopedLockType sl(monitorLock);
    return lastMidiSummary;
}

double MidiRouter::getMsSinceLastMidiActivity() const
{
    const double last = lastMidiTimeMs.load(std::memory_order_relaxed);
    if (last < 0.0)
        return 1.0e9;
    return std::max(0.0, juce::Time::getMillisecondCounterHiRes() - last);
}

double MidiRouter::getMsSinceLastMidiOrStartup() const
{
    const double last = lastMidiTimeMs.load(std::memory_order_relaxed);
    const double ref = (last >= 0.0) ? last : startupTimeMs;
    return std::max(0.0, juce::Time::getMillisecondCounterHiRes() - ref);
}

bool MidiRouter::isMidiSignalStale(double timeoutMs) const
{
    return getMsSinceLastMidiOrStartup() >= timeoutMs;
}

bool MidiRouter::matchesChannelAndDevice(int requiredChannel,
                                         const juce::String& requiredDevice,
                                         const juce::String& deviceName,
                                         int midiChannel)
{
    if (requiredChannel > 0 && requiredChannel != midiChannel)
        return false;
    if (requiredDevice.isNotEmpty() && requiredDevice != deviceName)
        return false;
    return true;
}

void MidiRouter::handleIncomingMidiMessage(juce::MidiInput* source, const juce::MidiMessage& message)
{
    const juce::String devName = (source != nullptr) ? source->getName() : "MIDI";
    processMidiMessage(devName, message);
}

void MidiRouter::processMidiMessage(const juce::String& deviceName, const juce::MidiMessage& msg)
{
    if (msg.isActiveSense() || msg.isMidiClock())
        return;

    const int ch = msg.getChannel();
    const int chIdx = juce::jlimit(0, 15, ch - 1);

    // Note-On bounce check: ignore any Note On for a (channel, note) that is already held
    // until a Note Off (or Note On with velocity 0) for that note has been received.
    if (msg.isNoteOn(false))
    {
        const int note = juce::jlimit(0, 127, msg.getNoteNumber());
        const juce::SpinLock::ScopedLockType sl(noteStateLock);
        if (heldNotes[static_cast<size_t>(chIdx)][static_cast<size_t>(note)])
            return;
        heldNotes[static_cast<size_t>(chIdx)][static_cast<size_t>(note)] = true;
    }
    else if (msg.isNoteOff(true))
    {
        const int note = juce::jlimit(0, 127, msg.getNoteNumber());
        const juce::SpinLock::ScopedLockType sl(noteStateLock);
        heldNotes[static_cast<size_t>(chIdx)][static_cast<size_t>(note)] = false;
    }

    lastMidiTimeMs.store(juce::Time::getMillisecondCounterHiRes(), std::memory_order_relaxed);

    // Snapshot active template & bank-folding mode once for monitor, MIDI learn, and trigger resolution
    const auto tpl = getActiveTemplate();
    const bool ignoreBanks = ignoreFcbBanks.load(std::memory_order_relaxed);

    // Update live MIDI monitor text (including active board template match if any!)
    {
        juce::String desc;
        juce::String bankNoteTag;
        const MidiTemplateControl* matchedCtrl = nullptr;

        if (msg.isNoteOn(false))
        {
            const int rawNote = msg.getNoteNumber();
            const int effNote = foldFcbBankNumber(rawNote, ignoreBanks);
            desc = "Note " + juce::String(rawNote) + " ON vel " + juce::String(msg.getVelocity());
            matchedCtrl = tpl.findControlMatchingMidi(MidiTriggerType::Note, ch, effNote);
            if (ignoreBanks && rawNote >= 10 && rawNote <= 99)
                bankNoteTag = " [Bank 0" + juce::String(rawNote / 10) + "]";
        }
        else if (msg.isNoteOff(true))
        {
            const int rawNote = msg.getNoteNumber();
            const int effNote = foldFcbBankNumber(rawNote, ignoreBanks);
            desc = "Note " + juce::String(rawNote) + " OFF";
            matchedCtrl = tpl.findControlMatchingMidi(MidiTriggerType::Note, ch, effNote);
            if (ignoreBanks && rawNote >= 10 && rawNote <= 99)
                bankNoteTag = " [Bank 0" + juce::String(rawNote / 10) + "]";
        }
        else if (msg.isController())
        {
            desc = "CC " + juce::String(msg.getControllerNumber()) + " = " + juce::String(msg.getControllerValue());
            matchedCtrl = tpl.findControlMatchingMidi(MidiTriggerType::CC, ch, msg.getControllerNumber());
        }
        else if (msg.isProgramChange())
        {
            const int rawPc = msg.getProgramChangeNumber();
            const int effPc = foldFcbBankNumber(rawPc, ignoreBanks);
            desc = "PC " + juce::String(rawPc);
            matchedCtrl = tpl.findControlMatchingMidi(MidiTriggerType::ProgramChange, ch, effPc);
            if (ignoreBanks && rawPc >= 10 && rawPc <= 99)
                bankNoteTag = " [Bank 0" + juce::String(rawPc / 10) + "]";
        }
        else
        {
            desc = msg.getDescription();
        }

        const juce::String tplTag = (matchedCtrl != nullptr)
            ? ("  -> " + tpl.name + ": " + matchedCtrl->name + bankNoteTag)
            : bankNoteTag;
        const juce::SpinLock::ScopedLockType sl(monitorLock);
        lastMidiSummary = "[" + deviceName + " Ch" + juce::String(ch) + "] " + desc + tplTag;
    }

    // Handle MIDI Learn capture first
    if (learningActive.load(std::memory_order_acquire))
    {
        MidiTrigger learned;
        bool captured = false;

        if (learnExpectsCC)
        {
            if (msg.isController())
            {
                if (const auto* match = tpl.findControlMatchingMidi(MidiTriggerType::CC, ch, msg.getControllerNumber()))
                {
                    learned.type = MidiTriggerType::BoardTemplate;
                    learned.templateControl = match->name;
                    learned.midiChannel = match->midiChannel;
                    learned.number = match->number;
                }
                else
                {
                    learned.type = MidiTriggerType::CC;
                    learned.number = msg.getControllerNumber();
                    learned.midiChannel = ch;
                }
                captured = true;
            }
        }
        else
        {
            if (msg.isNoteOn(false))
            {
                const int effNote = foldFcbBankNumber(msg.getNoteNumber(), ignoreBanks);
                if (const auto* match = tpl.findControlMatchingMidi(MidiTriggerType::Note, ch, effNote))
                {
                    learned.type = MidiTriggerType::BoardTemplate;
                    learned.templateControl = match->name;
                    learned.midiChannel = match->midiChannel;
                    learned.number = match->number;
                }
                else
                {
                    learned.type = MidiTriggerType::Note;
                    learned.number = effNote;
                    learned.midiChannel = ch;
                }
                captured = true;
            }
            else if (msg.isController() && msg.getControllerValue() >= 64)
            {
                if (const auto* match = tpl.findControlMatchingMidi(MidiTriggerType::CC, ch, msg.getControllerNumber()))
                {
                    learned.type = MidiTriggerType::BoardTemplate;
                    learned.templateControl = match->name;
                    learned.midiChannel = match->midiChannel;
                    learned.number = match->number;
                }
                else
                {
                    learned.type = MidiTriggerType::CC;
                    learned.number = msg.getControllerNumber();
                    learned.midiChannel = ch;
                }
                captured = true;
            }
            else if (msg.isProgramChange())
            {
                const int effPc = foldFcbBankNumber(msg.getProgramChangeNumber(), ignoreBanks);
                if (const auto* match = tpl.findControlMatchingMidi(MidiTriggerType::ProgramChange, ch, effPc))
                {
                    learned.type = MidiTriggerType::BoardTemplate;
                    learned.templateControl = match->name;
                    learned.midiChannel = match->midiChannel;
                    learned.number = match->number;
                }
                else
                {
                    learned.type = MidiTriggerType::ProgramChange;
                    learned.number = effPc;
                    learned.midiChannel = ch;
                }
                captured = true;
            }
        }

        if (captured)
        {
            // Keep deviceName empty by default so re-plugging Clarett USB port still matches seamlessly
            learned.deviceName = "";
            std::function<void(const MidiTrigger&)> cb;
            {
                const juce::ScopedLock sl(learnLock);
                learningActive.store(false, std::memory_order_release);
                cb = std::move(learnCallback);
                learnCallback = nullptr;
            }

            if (cb)
            {
                juce::MessageManager::callAsync([cb = std::move(cb), learned]() { cb(learned); });
            }
            return;
        }
    }

    // Route against thread-safe snapshot of active RigSet's 10 FCB1010 footswitches and 2 Expression Pedals
    const auto fcbPedals = audioEngine.getFcbPedalsSnapshot();
    const auto expPedals = audioEngine.getExpressionPedalsSnapshot();

    auto resolveWithSnapshot = [&](const MidiTrigger& trig, MidiTriggerType& effType, int& effCh, int& effNum) -> bool
    {
        if (trig.type == MidiTriggerType::BoardTemplate)
        {
            if (const auto* ctrl = tpl.findControlByName(trig.templateControl))
            {
                effType = ctrl->type;
                effCh = ctrl->midiChannel;
                effNum = ctrl->number;
                return true;
            }
            return false;
        }
        effType = trig.type;
        effCh = trig.midiChannel;
        effNum = trig.number;
        return true;
    };

    // 1. Check 10 FCB1010 buttons
    for (int i = 0; i < 10; ++i)
    {
        const auto& pedal = fcbPedals[static_cast<size_t>(i)];
        MidiTriggerType effType = MidiTriggerType::Note;
        int effCh = 0;
        int effNum = 0;
        if (!resolveWithSnapshot(pedal.trigger, effType, effCh, effNum))
            continue;

        if (!matchesChannelAndDevice(effCh, pedal.trigger.deviceName, deviceName, ch))
            continue;

        if (effType == MidiTriggerType::Note)
        {
            const int targetNote = foldFcbBankNumber(effNum, ignoreBanks);
            // Stock FCB1010 sends Note On (vel > 0) on press, and Note Off OR Note On (vel == 0) on release!
            if (msg.isNoteOn(false) && foldFcbBankNumber(msg.getNoteNumber(), ignoreBanks) == targetNote)
                audioEngine.triggerPedalPress(i);
            else if (msg.isNoteOff(true) && foldFcbBankNumber(msg.getNoteNumber(), ignoreBanks) == targetNote)
                audioEngine.triggerPedalRelease(i);
        }
        else if (effType == MidiTriggerType::CC && msg.isController() &&
                 msg.getControllerNumber() == effNum)
        {
            if (msg.getControllerValue() >= 64)
                audioEngine.triggerPedalPress(i);
            else
                audioEngine.triggerPedalRelease(i);
        }
        else if (effType == MidiTriggerType::ProgramChange && msg.isProgramChange() &&
                 foldFcbBankNumber(msg.getProgramChangeNumber(), ignoreBanks) == foldFcbBankNumber(effNum, ignoreBanks))
        {
            audioEngine.triggerPedalPress(i);
        }
    }

    // 2. Check Expression Pedals A & B (CC 0..127 or BoardTemplate pointing to a CC control)
    if (msg.isController())
    {
        for (int e = 0; e < 2; ++e)
        {
            const auto& exp = expPedals[static_cast<size_t>(e)];
            MidiTriggerType effType = MidiTriggerType::CC;
            int effCh = 0;
            int effNum = 0;
            if (!resolveWithSnapshot(exp.trigger, effType, effCh, effNum))
                continue;

            if (effType == MidiTriggerType::CC &&
                effNum == msg.getControllerNumber() &&
                matchesChannelAndDevice(effCh, exp.trigger.deviceName, deviceName, ch))
            {
                const float norm = static_cast<float>(msg.getControllerValue()) / 127.0f;
                audioEngine.setExpressionPedalValue(e, norm);
            }
        }
    }
}

} // namespace brassboard
