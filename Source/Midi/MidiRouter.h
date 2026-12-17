#pragma once

#include "Model/RigModels.h"
#include "Midi/MidiBoardTemplate.h"
#include "Audio/AudioEngine.h"
#include <juce_audio_devices/juce_audio_devices.h>
#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <vector>

namespace brassboard {

struct MidiDeviceStatus
{
    juce::String identifier;
    juce::String name;
    bool enabled = false;
};

/**
 * CoreMIDI multi-device router for Behringer FCB1010 (via Focusrite Clarett 8Pre USB MIDI port)
 * and any future additional MIDI controllers.
 * Supports:
 * - Named pedalboard templates (.txt files in MidiTemplates/, default "FCB 1")
 * - Note-On bounce protection (ignores duplicate Note On for a channel/note until Note Off arrives)
 * - Stock FCB1010 MIDI Note momentary/toggle mapping, CC triggers, Program Changes, Expression A/B
 * - Hot-plugging, live MIDI monitor, and template-aware 1-click MIDI Learn
 */
class MidiRouter : public juce::MidiInputCallback
{
public:
    explicit MidiRouter(AudioEngine& engine);
    ~MidiRouter() override;

    // Rescan CoreMIDI inputs and open any newly attached enabled devices
    void refreshDevices();
    std::vector<MidiDeviceStatus> getAvailableDevices() const;
    void setDeviceEnabled(const juce::String& identifier, bool shouldEnable);
    bool isDeviceEnabled(const juce::String& identifier) const;

    // MIDI Board Templates (small .txt files in MidiTemplates/, e.g. "FCB 1")
    void reloadTemplates();
    std::vector<MidiBoardTemplate> getAvailableTemplates() const;
    MidiBoardTemplate getActiveTemplate() const;
    bool setActiveTemplateByName(const juce::String& name);
    void setActiveTemplateForTesting(const MidiBoardTemplate& tpl);

    // Resolves a MidiTrigger (including BoardTemplate -> underlying Note/CC/PC + channel + number)
    bool resolveTrigger(const MidiTrigger& trig,
                        MidiTriggerType& outType,
                        int& outChannel,
                        int& outNumber) const;

    // Ignore FCB1010 bank selection (Banks 00-09 send notes 0..99 where note % 10 identifies Buttons 1-10)
    bool isIgnoringFcbBanks() const noexcept { return ignoreFcbBanks.load(std::memory_order_relaxed); }
    void setIgnoreFcbBanks(bool ignore, bool persist = true);
    static constexpr int foldFcbBankNumber(int number, bool ignoreBanks) noexcept
    {
        return (ignoreBanks && number >= 0 && number <= 99) ? (number % 10) : number;
    }

    // Clears held-note tracking state (e.g. on device unplug or reset)
    void resetNoteStates();

    // Optional UI hook fired on message thread whenever active template changes or reloads
    std::function<void()> onTemplateChanged;

    // 1-click MIDI Learn (callback runs on Message thread!)
    void startMidiLearn(bool expectContinuousCC, std::function<void(const MidiTrigger&)> onLearned);
    void cancelMidiLearn();
    bool isLearning() const noexcept { return learningActive.load(std::memory_order_relaxed); }

    // Live MIDI monitor status (for top bar LED & Edit view)
    static constexpr double kDefaultMidiStaleTimeoutMs = 10.0 * 60.0 * 1000.0; // 10 minutes
    juce::String getLastMidiMessageSummary() const;
    double getMsSinceLastMidiActivity() const;
    double getMsSinceLastMidiOrStartup() const;
    bool isMidiSignalStale(double timeoutMs = kDefaultMidiStaleTimeoutMs) const;
    void setLastMidiTimeForTesting(double timestampMs) noexcept { lastMidiTimeMs.store(timestampMs, std::memory_order_relaxed); }

    // Core routing entrypoint (also directly testable without hardware!)
    void processMidiMessage(const juce::String& deviceName, const juce::MidiMessage& message);

    // juce::MidiInputCallback
    void handleIncomingMidiMessage(juce::MidiInput* source, const juce::MidiMessage& message) override;

private:
    AudioEngine& audioEngine;

    mutable juce::CriticalSection deviceLock;
    std::map<juce::String, std::unique_ptr<juce::MidiInput>> openInputs;
    std::map<juce::String, bool> disabledDevices; // Devices are enabled by default for zero-friction Clarett plug-in

    mutable juce::SpinLock templateLock;
    std::vector<MidiBoardTemplate> templates;
    MidiBoardTemplate activeTemplate;
    std::atomic<bool> ignoreFcbBanks { true };

    // Active-note bounce filter: [channel 0..15][note 0..127] = true while note is currently held
    mutable juce::SpinLock noteStateLock;
    std::array<std::array<bool, 128>, 16> heldNotes {};

    juce::CriticalSection learnLock;
    std::atomic<bool> learningActive { false };
    bool learnExpectsCC = false;
    std::function<void(const MidiTrigger&)> learnCallback;

    mutable juce::SpinLock monitorLock;
    juce::String lastMidiSummary = "Waiting for MIDI (Clarett / FCB1010)";
    double startupTimeMs = 0.0;
    std::atomic<double> lastMidiTimeMs { -1.0 };

    static bool matchesChannelAndDevice(int requiredChannel,
                                        const juce::String& requiredDevice,
                                        const juce::String& deviceName,
                                        int midiChannel);
};

} // namespace brassboard
