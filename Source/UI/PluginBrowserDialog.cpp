#include "UI/PluginBrowserDialog.h"

namespace brassboard {

PluginBrowserDialog::PluginBrowserDialog(AudioEngine& engine,
                                         std::function<void(const juce::PluginDescription&)> onAddPlugin)
    : audioEngine(engine), addCallback(std::move(onAddPlugin))
{
    searchBox.setTextToShowWhenEmpty("Search Built-in, AU & VST3 plugins (e.g. pitch, octave, reverb, delay)...", theme::textMuted);
    searchBox.setFont(theme::makeFont(13.5f, false));
    searchBox.onTextChange = [this]() { refreshFilteredList(); };
    addAndMakeVisible(searchBox);

    filterAllBtn.setClickingTogglesState(true);
    filterAllBtn.setRadioGroupId(701);
    filterAllBtn.onClick = [this]() { setFilter(FormatFilter::All); };
    addAndMakeVisible(filterAllBtn);

    filterStarredBtn.setButtonText(juce::String::fromUTF8("\xE2\x98\x85 STARRED"));
    filterStarredBtn.setClickingTogglesState(true);
    filterStarredBtn.setRadioGroupId(701);
    filterStarredBtn.setColour(juce::TextButton::textColourOffId, juce::Colour(0xFFFDE047));
    filterStarredBtn.setColour(juce::TextButton::textColourOnId, juce::Colour(0xFFFDE047));
    filterStarredBtn.onClick = [this]() { setFilter(FormatFilter::StarredOnly); };
    addAndMakeVisible(filterStarredBtn);

    filterBuiltInBtn.setClickingTogglesState(true);
    filterBuiltInBtn.setRadioGroupId(701);
    filterBuiltInBtn.setColour(juce::TextButton::textColourOffId, theme::accentBrass);
    filterBuiltInBtn.setColour(juce::TextButton::textColourOnId, theme::accentBrass);
    filterBuiltInBtn.onClick = [this]() { setFilter(FormatFilter::BuiltIn); };
    addAndMakeVisible(filterBuiltInBtn);

    filterAuBtn.setClickingTogglesState(true);
    filterAuBtn.setRadioGroupId(701);
    filterAuBtn.onClick = [this]() { setFilter(FormatFilter::AudioUnit); };
    addAndMakeVisible(filterAuBtn);

    filterVst3Btn.setClickingTogglesState(true);
    filterVst3Btn.setRadioGroupId(701);
    filterVst3Btn.onClick = [this]() { setFilter(FormatFilter::VST3); };
    addAndMakeVisible(filterVst3Btn);

    scanBtn.setColour(juce::TextButton::buttonColourId, theme::accentCyan.withAlpha(0.20f));
    scanBtn.setColour(juce::TextButton::textColourOffId, theme::accentCyan);
    scanBtn.onClick = [this]()
    {
        if (audioEngine.isScanningPlugins())
            return;
        scanBtn.setEnabled(false);
        statusLabel.setText("Scanning all AU & VST3 plugins on this Mac...", juce::dontSendNotification);
        juce::Component::SafePointer<PluginBrowserDialog> safeThis(this);
        audioEngine.startBackgroundFullScan(
            [safeThis](const juce::String& current)
            {
                if (safeThis != nullptr)
                {
                    safeThis->statusLabel.setText("Scanning: " + current, juce::dontSendNotification);
                    safeThis->refreshFilteredList();
                }
            },
            [safeThis](int added)
            {
                if (safeThis != nullptr)
                {
                    safeThis->scanBtn.setEnabled(true);
                    safeThis->refreshFilteredList();
                    safeThis->statusLabel.setText(
                        juce::String(safeThis->filteredPlugins.size()) + " plugins shown  (+" + juce::String(added) + " newly found)",
                        juce::dontSendNotification);
                }
            });
    };
    addAndMakeVisible(scanBtn);

    statusLabel.setFont(theme::makeFont(11.5f, false, true));
    statusLabel.setColour(juce::Label::textColourId, theme::textSecondary);
    addAndMakeVisible(statusLabel);

    listBox.setModel(this);
    listBox.setRowHeight(38);
    listBox.setColour(juce::ListBox::backgroundColourId, theme::bgDeep);
    listBox.setColour(juce::ListBox::outlineColourId, theme::borderSubtle);
    listBox.setOutlineThickness(1);
    addAndMakeVisible(listBox);

    setFilter(FormatFilter::All);
    setSize(620, 540);
}

void PluginBrowserDialog::setFilter(FormatFilter f)
{
    currentFilter = f;
    filterAllBtn.setToggleState(f == FormatFilter::All, juce::dontSendNotification);
    filterStarredBtn.setToggleState(f == FormatFilter::StarredOnly, juce::dontSendNotification);
    filterBuiltInBtn.setToggleState(f == FormatFilter::BuiltIn, juce::dontSendNotification);
    filterAuBtn.setToggleState(f == FormatFilter::AudioUnit, juce::dontSendNotification);
    filterVst3Btn.setToggleState(f == FormatFilter::VST3, juce::dontSendNotification);
    refreshFilteredList();
}

void PluginBrowserDialog::refreshFilteredList()
{
    const auto allSorted = audioEngine.getSortedPlugins(true); // Starred always first!
    const auto query = searchBox.getText().trim().toLowerCase();

    filteredPlugins.clear();
    int starredCount = 0;

    for (const auto& d : allSorted)
    {
        const bool isStar = audioEngine.isPluginStarred(d);
        if (isStar) ++starredCount;

        if (currentFilter == FormatFilter::StarredOnly && !isStar)
            continue;
        if (currentFilter == FormatFilter::BuiltIn && d.pluginFormatName != "Built-in")
            continue;
        if (currentFilter == FormatFilter::AudioUnit && d.pluginFormatName != "AudioUnit")
            continue;
        if (currentFilter == FormatFilter::VST3 && d.pluginFormatName != "VST3")
            continue;

        if (query.isNotEmpty())
        {
            const bool match = d.name.toLowerCase().contains(query) ||
                               d.descriptiveName.toLowerCase().contains(query) ||
                               d.category.toLowerCase().contains(query) ||
                               d.manufacturerName.toLowerCase().contains(query) ||
                               d.pluginFormatName.toLowerCase().contains(query);
            if (!match)
                continue;
        }

        filteredPlugins.push_back(d);
    }

    listBox.updateContent();
    listBox.repaint();

    if (!audioEngine.isScanningPlugins())
    {
        statusLabel.setText(
            juce::String(filteredPlugins.size()) + " FX shown (" +
            juce::String(starredCount) + " starred)  |  Click star to favorite  |  Click '+ Add' or double-click",
            juce::dontSendNotification);
    }
}

int PluginBrowserDialog::getNumRows()
{
    return static_cast<int>(filteredPlugins.size());
}

void PluginBrowserDialog::paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected)
{
    if (rowNumber < 0 || rowNumber >= static_cast<int>(filteredPlugins.size()))
        return;

    const auto& desc = filteredPlugins[static_cast<size_t>(rowNumber)];
    const bool isStarred = audioEngine.isPluginStarred(desc);
    const bool isBuiltIn = (desc.pluginFormatName == "Built-in");
    const bool isAu = (desc.pluginFormatName == "AudioUnit");

    // Subtle row zebra & starred highlight
    if (rowIsSelected)
        g.setColour(theme::accentCyan.withAlpha(0.18f));
    else if (isStarred)
        g.setColour(theme::accentBrass.withAlpha(0.08f));
    else
        g.setColour((rowNumber % 2 == 0) ? theme::bgDeep : juce::Colour(0xFF0D111A));
    g.fillRect(0, 0, width, height);

    g.setColour(theme::borderSubtle.withAlpha(0.45f));
    g.drawHorizontalLine(height - 1, 0.0f, static_cast<float>(width));

    // Left Star column (0..40 px)
    auto starArea = juce::Rectangle<int>(4, 0, 36, height);
    g.setColour(isStarred ? juce::Colour(0xFFFACC15) : theme::textMuted.withAlpha(0.5f));
    g.setFont(theme::makeFont(19.0f, true));
    g.drawText(isStarred ? juce::String::fromUTF8("\xE2\x98\x85") : juce::String::fromUTF8("\xE2\x98\x86"),
               starArea, juce::Justification::centred, false);

    // Right "+ Add" pill button (width - 74 .. width - 10)
    auto addRect = juce::Rectangle<float>(static_cast<float>(width - 72), 7.0f, 62.0f, static_cast<float>(height - 14));
    g.setColour(theme::accentGreen.withAlpha(0.20f));
    g.fillRoundedRectangle(addRect, 5.0f);
    g.setColour(theme::accentGreen.withAlpha(0.65f));
    g.drawRoundedRectangle(addRect, 5.0f, 1.0f);
    g.setColour(juce::Colour(0xFF86EFAC));
    g.setFont(theme::makeFont(11.5f, true));
    g.drawText("+ Add", addRect, juce::Justification::centred, false);

    // Format badge (BUILT-IN / AU / VST3) to the left of "+ Add"
    auto fmtRect = juce::Rectangle<float>(static_cast<float>(width - 144), 9.0f, 64.0f, static_cast<float>(height - 18));
    const auto fmtCol = isBuiltIn ? theme::accentBrass : (isAu ? theme::accentViolet : theme::accentCyan);
    g.setColour(fmtCol.withAlpha(0.22f));
    g.fillRoundedRectangle(fmtRect, 5.0f);
    g.setColour(fmtCol.brighter(0.35f));
    g.setFont(theme::makeFont(10.0f, true, true));
    g.drawText(isBuiltIn ? "BUILT-IN" : (isAu ? "AU" : "VST3"), fmtRect, juce::Justification::centred, false);

    // Plugin Name & Manufacturer
    auto textArea = juce::Rectangle<int>(44, 0, std::max(60, width - 196), height);
    g.setColour(isStarred ? juce::Colours::white : theme::textPrimary);
    g.setFont(theme::makeFont(14.0f, isStarred));
    g.drawText(desc.name, textArea.removeFromLeft(static_cast<int>(static_cast<float>(textArea.getWidth()) * 0.64f)),
               juce::Justification::centredLeft, true);

    g.setColour(theme::textSecondary);
    g.setFont(theme::makeFont(12.0f, false));
    g.drawText(desc.manufacturerName, textArea, juce::Justification::centredLeft, true);
}

void PluginBrowserDialog::listBoxItemClicked(int row, const juce::MouseEvent& e)
{
    if (row < 0 || row >= static_cast<int>(filteredPlugins.size()))
        return;

    const auto desc = filteredPlugins[static_cast<size_t>(row)];

    // Click in left star column (0..42px) -> toggle star!
    if (e.x <= 42)
    {
        audioEngine.togglePluginStarred(desc);
        refreshFilteredList();
        return;
    }

    // Click in right "+ Add" button -> add plugin and close dialog!
    if (e.x >= listBox.getWidth() - 88)
    {
        if (addCallback)
            addCallback(desc);
        if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
            dw->exitModalState(1);
    }
}

void PluginBrowserDialog::listBoxItemDoubleClicked(int row, const juce::MouseEvent& e)
{
    if (e.x <= 42)
        return;
    if (row < 0 || row >= static_cast<int>(filteredPlugins.size()))
        return;

    const auto desc = filteredPlugins[static_cast<size_t>(row)];
    if (addCallback)
        addCallback(desc);
    if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
        dw->exitModalState(1);
}

void PluginBrowserDialog::paint(juce::Graphics& g)
{
    g.fillAll(theme::bgPanel);
}

void PluginBrowserDialog::resized()
{
    auto area = getLocalBounds().reduced(14);

    auto topRow = area.removeFromTop(30);
    scanBtn.setBounds(topRow.removeFromRight(92));
    topRow.removeFromRight(8);
    searchBox.setBounds(topRow);

    area.removeFromTop(8);

    auto filterRow = area.removeFromTop(28);
    filterAllBtn.setBounds(filterRow.removeFromLeft(56));
    filterRow.removeFromLeft(6);
    filterStarredBtn.setBounds(filterRow.removeFromLeft(98));
    filterRow.removeFromLeft(6);
    filterBuiltInBtn.setBounds(filterRow.removeFromLeft(84));
    filterRow.removeFromLeft(6);
    filterAuBtn.setBounds(filterRow.removeFromLeft(54));
    filterRow.removeFromLeft(6);
    filterVst3Btn.setBounds(filterRow.removeFromLeft(62));

    area.removeFromTop(6);
    statusLabel.setBounds(area.removeFromTop(20));
    area.removeFromTop(6);

    listBox.setBounds(area);
}

void PluginBrowserDialog::show(AudioEngine& engine,
                               juce::Component* parent,
                               std::function<void(const juce::PluginDescription&)> onAddPlugin)
{
    juce::DialogWindow::LaunchOptions opts;
    opts.content.setOwned(new PluginBrowserDialog(engine, std::move(onAddPlugin)));
    opts.dialogTitle = "Add Plugin — Built-in, AU & VST3  (Star Favorites to Pin at Top)";
    opts.dialogBackgroundColour = theme::bgPanel;
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar = true;
    opts.resizable = true;
    opts.componentToCentreAround = parent;
    opts.launchAsync();
}

} // namespace brassboard
