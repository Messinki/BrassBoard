#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <thread>
#include <vector>

namespace brassboard {

/**
 * Manages AU/VST3 plugin format discovery, crash-guarded scanning, disk caching,
 * starred/favorite plugin ordering, and built-in + third-party processor instantiation.
 */
class PluginCatalog
{
public:
    explicit PluginCatalog(juce::File appDataDirectory);
    ~PluginCatalog();

    juce::AudioPluginFormatManager& getFormatManager() noexcept { return formatManager; }
    juce::KnownPluginList& getKnownPlugins() noexcept { return knownPlugins; }

    void loadCachedPluginList();
    void saveCachedPluginList() const;

    /**
     * Scans installed AU and VST3 audio-effect plugins on macOS (skipping instruments & ARA hooks).
     * If `priorityFilter` is non-empty, only plugins whose name or path matches at least one keyword are scanned.
     */
    int scanPlugins(const juce::StringArray& priorityFilter = {},
                    std::function<void(const juce::String&)> progressCallback = nullptr);

    void startBackgroundFullScan(std::function<void(const juce::String&)> onProgress = nullptr,
                                 std::function<void(int)> onFinished = nullptr);
    bool isScanningPlugins() const noexcept { return scanningInProgress.load(std::memory_order_relaxed); }

    // Persistent Starred / Favorite plugins (always sorted first in plugin pickers)
    static juce::String makePluginStarKey(const juce::PluginDescription& desc);
    bool isPluginStarred(const juce::PluginDescription& desc) const;
    void setPluginStarred(const juce::PluginDescription& desc, bool starred);
    bool togglePluginStarred(const juce::PluginDescription& desc);
    std::vector<juce::PluginDescription> getSortedPlugins(bool starredFirst = true) const;
    void loadStarredPlugins();
    void saveStarredPlugins() const;

    std::optional<juce::PluginDescription> findPluginByName(const juce::String& nameContains,
                                                            const juce::String& preferredFormat = {}) const;

    // Built-in BrassBoard DSP plugins (Poly Pitch Shifter, High-Pass Filter)
    static std::vector<juce::PluginDescription> getBuiltInPluginDescriptions();
    std::unique_ptr<juce::AudioProcessor> createProcessorForDescription(const juce::PluginDescription& desc,
                                                                        double sampleRate,
                                                                        int blockSize,
                                                                        juce::String& outError) const;

private:
    juce::File appDataDir;
    juce::AudioPluginFormatManager formatManager;
    juce::KnownPluginList knownPlugins;
    mutable juce::CriticalSection pluginListLock;

    std::set<juce::String> starredPluginKeys;
    bool hasSavedStarsFile = false;
    std::atomic<bool> scanningInProgress { false };
    std::atomic<bool> cancelScanRequested { false };
    std::thread backgroundScanThread;
};

} // namespace brassboard
