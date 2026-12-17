#pragma once

#include "Audio/AudioEngine.h"
#include "UI/Theme.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <vector>

namespace brassboard {

/**
 * Searchable browser showing ALL discovered AU & VST3 plugins on the Mac,
 * with 1-click ★ Star / Unstar buttons that persist across restarts and always
 * keep starred plugins at the very top of the list.
 */
class PluginBrowserDialog : public juce::Component,
                            private juce::ListBoxModel
{
public:
    PluginBrowserDialog(AudioEngine& engine,
                        std::function<void(const juce::PluginDescription&)> onAddPlugin);
    ~PluginBrowserDialog() override = default;

    static void show(AudioEngine& engine,
                     juce::Component* parent,
                     std::function<void(const juce::PluginDescription&)> onAddPlugin);

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    enum class FormatFilter { All, StarredOnly, BuiltIn, AudioUnit, VST3 };

    AudioEngine& audioEngine;
    std::function<void(const juce::PluginDescription&)> addCallback;

    FormatFilter currentFilter = FormatFilter::All;
    std::vector<juce::PluginDescription> filteredPlugins;

    juce::TextEditor searchBox;
    juce::TextButton filterAllBtn { "ALL" };
    juce::TextButton filterStarredBtn { "STARRED" };
    juce::TextButton filterBuiltInBtn { "BUILT-IN" };
    juce::TextButton filterAuBtn { "AU" };
    juce::TextButton filterVst3Btn { "VST3" };
    juce::TextButton scanBtn { "Scan All" };
    juce::Label statusLabel;
    juce::ListBox listBox;

    void refreshFilteredList();
    void setFilter(FormatFilter f);

    // juce::ListBoxModel
    int getNumRows() override;
    void paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected) override;
    void listBoxItemClicked(int row, const juce::MouseEvent& e) override;
    void listBoxItemDoubleClicked(int row, const juce::MouseEvent& e) override;
};

} // namespace brassboard
