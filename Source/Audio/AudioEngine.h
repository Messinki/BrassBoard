#pragma once

#include "Model/RigModels.h"
#include "Audio/ChannelStrip.h"
#include "Audio/TempoClock.h"
#include "Audio/TunerEngine.h"
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <set>
#include <thread>
#include <vector>

namespace brassboard {

struct AudioLatencyInfo
{
    juce::String deviceName;
    double sampleRate = 48000.0;
    int bufferSize = 64;
    double inputLatencyMs = 0.0;
    double outputLatencyMs = 0.0;
    double roundTripMs = 0.0;
    int activeInputs = 0;
    int activeOutputs = 0;
};

struct PedalVisualState
{
    bool isActive = false;       // Switch is currently ON / held down
    bool isTailRinging = false;  // Switch is OFF (InputGateTails) but effect tail is still audible
    float level = 0.0f;          // Wet output level 0..1
    bool tapFlashing = false;    // Recently tapped (for Tap Tempo pedal)
};

/**
 * Central real-time audio engine and AU/VST3 plugin host.
 * Owns CoreAudio device setup, KnownPluginList cache, multi-channel ChannelStrips,
 * master TempoClock (AudioPlayHead), and TunerEngine.
 */
class AudioEngine : public juce::AudioIODeviceCallback
{
public:
    AudioEngine();
    ~AudioEngine() override;

    // Lifecycle & CoreAudio
    void initialiseAudio(bool autoPreferFocusrite = true);
    void shutdownAudio();
    juce::AudioDeviceManager& getDeviceManager() noexcept { return deviceManager; }
    AudioLatencyInfo getLatencyInfo() const;
    juce::StringArray getInputChannelNames() const;
    juce::StringArray getOutputChannelNames() const;

    // AU & VST3 plugin hosting + scanning
    juce::AudioPluginFormatManager& getPluginFormatManager() noexcept { return formatManager; }
    juce::KnownPluginList& getKnownPlugins() noexcept { return knownPlugins; }

    void loadCachedPluginList();
    void saveCachedPluginList() const;

    /**
     * Scans installed AU and VST3 plugins on macOS.
     * If `priorityFilter` is non-empty, only matching plugins are scanned (fast startup).
     * If `includeInstruments` is false, audio effects only are added.
     */
    int scanPlugins(const juce::StringArray& priorityFilter = {},
                    std::function<void(const juce::String&)> progressCallback = nullptr);

    void startBackgroundFullScan(std::function<void(const juce::String&)> onProgress = nullptr,
                                 std::function<void(int)> onFinished = nullptr);
    bool isScanningPlugins() const noexcept { return scanningInProgress.load(std::memory_order_relaxed); }

    // Persistent Starred / Favorite plugins (always shown first in the plugin picker!)
    static juce::String makePluginStarKey(const juce::PluginDescription& desc);
    bool isPluginStarred(const juce::PluginDescription& desc) const;
    void setPluginStarred(const juce::PluginDescription& desc, bool starred);
    bool togglePluginStarred(const juce::PluginDescription& desc);
    std::vector<juce::PluginDescription> getSortedPlugins(bool starredFirst = true) const;
    void loadStarredPlugins();
    void saveStarredPlugins() const;

    std::optional<juce::PluginDescription> findPluginByName(const juce::String& nameContains,
                                                            const juce::String& preferredFormat = {}) const;

    // Built-in BrassBoard DSP plugins (e.g. Poly Pitch Shifter)
    static std::vector<juce::PluginDescription> getBuiltInPluginDescriptions();
    std::unique_ptr<juce::AudioProcessor> createProcessorForDescription(const juce::PluginDescription& desc,
                                                                        double sampleRate,
                                                                        int blockSize,
                                                                        juce::String& outError) const;

    // RigSet management (call from message thread; swaps cleanly into audio thread)
    bool loadRigSet(const RigSet& newSet, juce::String* outWarnings = nullptr);
    RigSet captureCurrentRigSet() const;
    const RigSet& getActiveRigSetConfig() const noexcept { return activeConfig; }
    RigSet& getMutableRigSetConfig() noexcept { return activeConfig; }

    // Thread-safe snapshots for CoreMIDI callback thread
    std::array<FcbPedalConfig, 10> getFcbPedalsSnapshot() const;
    std::array<ExpressionPedalConfig, 2> getExpressionPedalsSnapshot() const;
    void setFcbPedalConfig(int index0to9, const FcbPedalConfig& cfg);
    void setExpressionPedalConfig(int index0to1, const ExpressionPedalConfig& cfg);

    // Structural & Patch Graph edits to the live rig (message thread)
    juce::String addPluginSlot(const juce::String& channelId,
                               const juce::PluginDescription& desc,
                               bool autoSetWetOnly = true,
                               juce::String* outError = nullptr);
    bool removePluginSlot(const juce::String& channelId, const juce::String& slotId);
    bool movePluginSlot(const juce::String& channelId, const juce::String& slotId, int delta);
    bool addPatchConnection(const juce::String& channelId, const juce::String& fromNodeId, const juce::String& toNodeId);
    bool removePatchConnection(const juce::String& channelId, const juce::String& fromNodeId, const juce::String& toNodeId);
    void setNodePosition(const juce::String& channelId, const juce::String& nodeId, float x, float y);
    void autoLayoutChannelGraph(const juce::String& channelId);
    juce::String addInputChannel(const juce::String& name);
    bool removeInputChannel(const juce::String& channelId);

    // Live runtime updates (thread-safe)
    void syncConfigParametersToRuntime();
    void triggerPedalPress(int pedalIndex0to9);
    void triggerPedalRelease(int pedalIndex0to9);
    void setExpressionPedalValue(int expIndex0to1, float normalized01);
    void killAllTails();
    void returnAllFxToOffDefault();
    void registerTapTempo();
    void setMasterBpm(double bpm);

    // Audition Dry toggle (lets you hear dry+wet on laptop speakers when not using Clarett Direct Monitor)
    void setGlobalAuditionDry(bool auditionDry) noexcept { globalAuditionDry.store(auditionDry, std::memory_order_relaxed); }
    bool isGlobalAuditionDry() const noexcept { return globalAuditionDry.load(std::memory_order_relaxed); }

    // Visual & diagnostic state (UI thread)
    PedalVisualState getPedalVisualState(int pedalIndex0to9) const;
    float getExpressionPedalValue(int expIndex0to1) const noexcept;
    bool isExpressionPedalOutOfSync(int expIndex0to1) const noexcept;
    float getExpressionOutOfSyncHardwareValue(int expIndex0to1) const noexcept;
    float getChannelInputPeak(const juce::String& channelId) const;
    float getChannelOutputPeak(const juce::String& channelId) const;
    std::shared_ptr<FxSlotNode> findLiveSlot(const juce::String& channelId, const juce::String& slotId) const;
    std::shared_ptr<ChannelStrip> findLiveChannel(const juce::String& channelId) const;

    TempoClock& getTempoClock() noexcept { return tempoClock; }
    const TempoClock& getTempoClock() const noexcept { return tempoClock; }
    TunerEngine& getTunerEngine() noexcept { return tunerEngine; }
    const TunerEngine& getTunerEngine() const noexcept { return tunerEngine; }

    // Callbacks when rig or state changes (UI refresh hooks)
    std::function<void()> onRigStructureChanged;
    std::function<void(double)> onBpmChanged;

    // juce::AudioIODeviceCallback
    void audioDeviceIOCallbackWithContext(const float* const* inputChannelData,
                                          int numInputChannels,
                                          float* const* outputChannelData,
                                          int numOutputChannels,
                                          int numSamples,
                                          const juce::AudioIODeviceCallbackContext& context) override;
    void audioDeviceAboutToStart(juce::AudioIODevice* device) override;
    void audioDeviceStopped() override;

    static juce::File getAppDataDirectory();

private:
    struct ActiveRuntime
    {
        std::vector<std::shared_ptr<ChannelStrip>> channels;
    };

    juce::AudioDeviceManager deviceManager;
    juce::AudioPluginFormatManager formatManager;
    juce::KnownPluginList knownPlugins;
    mutable juce::CriticalSection pluginListLock;

    std::set<juce::String> starredPluginKeys;
    bool hasSavedStarsFile = false;
    std::atomic<bool> scanningInProgress { false };
    std::atomic<bool> cancelScanRequested { false };
    std::thread backgroundScanThread;

    TempoClock tempoClock;
    TunerEngine tunerEngine;

    RigSet activeConfig;
    mutable juce::SpinLock midiConfigLock;
    std::shared_ptr<ActiveRuntime> activeRuntime;
    mutable juce::SpinLock runtimeSwapLock;

    std::atomic<double> currentSampleRate { 48000.0 };
    std::atomic<int> currentBlockSize { 64 };
    std::atomic<bool> globalAuditionDry { false };
    std::atomic<int> postSwapFadeSamples { 0 };

    std::array<std::atomic<bool>, 10> pedalPressed {};
    std::array<std::atomic<bool>, 10> pedalToggleState {};
    std::array<std::atomic<float>, 2> expressionValues { 1.0f, 0.0f };
    std::array<std::atomic<bool>, 2> expressionOutOfSync { false, false };
    std::array<std::atomic<float>, 2> expressionPreCutValues { 0.0f, 0.0f };
    std::array<std::atomic<double>, 2> expressionCatchUntilMs { 0.0, 0.0 };
    std::atomic<double> lastTapTimestampMs { 0.0 };

    std::shared_ptr<ActiveRuntime> getRuntimeSnapshot() const;
    void swapRuntime(std::shared_ptr<ActiveRuntime> newRuntime);
    void rebuildRuntimeTopologyKeepingLiveSlots();
    void applyInitialPedalStates();
};

} // namespace brassboard
