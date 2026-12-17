#pragma once

#include "Model/RigModels.h"
#include "Audio/AudioEngine.h"
#include <vector>

namespace brassboard {

struct SavedSetEntry
{
    juce::String name;
    juce::File file;
    juce::Time lastModified;
};

/**
 * Saves, loads, lists, duplicates, and deletes full RigSets (including AU/VST3 binary states,
 * multi-channel audio routing, FCB1010 pedal maps, expression targets, and delay sync settings).
 */
class RigSerializer
{
public:
    static juce::File getSetsDirectory();

    static juce::var toVar(const RigSet& set);
    static bool fromVar(const juce::var& v, RigSet& outSet);

    static bool saveSetToFile(const RigSet& set, const juce::File& file);
    static bool loadSetFromFile(const juce::File& file, RigSet& outSet);

    // High-level Set library helpers
    static std::vector<SavedSetEntry> listSavedSets();
    static juce::File saveSetByName(const RigSet& set);
    static bool deleteSetFile(const juce::File& file);

    static void saveLastActiveSetName(const juce::String& name);
    static juce::String loadLastActiveSetName();

    // Builds the ready-to-play Trumpet Starter Set using installed FabFilter Timeless 3 + Pro-R
    static RigSet createTrumpetStarterSet(const AudioEngine& engine);
};

} // namespace brassboard
