#include "UI/MainComponent.h"
#include <cmath>

namespace brassboard {

MainComponent::MainComponent()
    : midiRouter(audioEngine),
      performanceView(audioEngine),
      editView(audioEngine, midiRouter, pluginWindows)
{
    setLookAndFeel(&lookAndFeel);
    setWantsKeyboardFocus(true);

    // Top Bar: Saved Gig Sets
    setSelector.onChange = [this]()
    {
        const int idx = setSelector.getSelectedItemIndex();
        if (idx >= 0 && idx < static_cast<int>(savedSets.size()))
            loadSelectedSetByIndex(idx);
    };
    addAndMakeVisible(setSelector);

    saveSetBtn.setColour(juce::TextButton::buttonColourId, theme::accentGreen.withAlpha(0.22f));
    saveSetBtn.setColour(juce::TextButton::textColourOffId, juce::Colour(0xFF86EFAC));
    saveSetBtn.onClick = [this]()
    {
        const auto snapshot = audioEngine.captureCurrentRigSet();
        RigSerializer::saveSetByName(snapshot);
        refreshSavedSetDropdown(snapshot.name);
    };
    addAndMakeVisible(saveSetBtn);

    saveAsSetBtn.onClick = [this]() { promptSaveAs(); };
    addAndMakeVisible(saveAsSetBtn);

    newSetBtn.onClick = [this]() { promptNewSet(); };
    addAndMakeVisible(newSetBtn);

    deleteSetBtn.setColour(juce::TextButton::textColourOffId, juce::Colour(0xFFFCA5A5));
    deleteSetBtn.onClick = [this]() { deleteCurrentSet(); };
    addAndMakeVisible(deleteSetBtn);

    // Mode Toggle: Performance vs Edit
    perfModeBtn.setClickingTogglesState(true);
    perfModeBtn.setRadioGroupId(42);
    perfModeBtn.onClick = [this]() { setViewMode(true); };
    addAndMakeVisible(perfModeBtn);

    editModeBtn.setClickingTogglesState(true);
    editModeBtn.setRadioGroupId(42);
    editModeBtn.onClick = [this]() { setViewMode(false); };
    addAndMakeVisible(editModeBtn);

    // Audition Dry toggle (OFF by default because Clarett Direct Monitor sends live dry)
    auditionDryBtn.setClickingTogglesState(true);
    auditionDryBtn.setToggleState(false, juce::dontSendNotification);
    auditionDryBtn.setTooltip("Enable when testing on Mac speakers/headphones without Focusrite Direct Monitoring.");
    auditionDryBtn.onClick = [this]()
    {
        const bool on = auditionDryBtn.getToggleState();
        audioEngine.setGlobalAuditionDry(on);
        auditionDryBtn.setColour(juce::TextButton::buttonOnColourId, theme::accentAmber.withAlpha(0.32f));
        if (!isPerformanceMode)
            editView.rebuildAll();
    };
    addAndMakeVisible(auditionDryBtn);

    audioSettingsBtn.setTooltip("Preferences: Audio, MIDI Inputs & Pedalboard Templates (Cmd+,)");
    audioSettingsBtn.onClick = [this]()
    {
        juce::Component::SafePointer<MainComponent> safeThis(this);
        AudioSettingsDialog::showModal(audioEngine, midiRouter, this, [safeThis]()
        {
            if (safeThis != nullptr)
            {
                safeThis->editView.rebuildAll();
                safeThis->performanceView.repaint();
            }
        });
    };
    addAndMakeVisible(audioSettingsBtn);

    {
        juce::Component::SafePointer<MainComponent> safeThis(this);
        midiRouter.onTemplateChanged = [safeThis]()
        {
            if (safeThis != nullptr)
            {
                safeThis->editView.rebuildAll();
                safeThis->performanceView.repaint();
            }
        };
    }

    // Views
    performanceView.onRequestEditPedal = [this](int itemIdx)
    {
        editView.selectFcbItem(itemIdx);
        setViewMode(false);
    };
    editView.onRequestPerformanceMode = [this]()
    {
        setViewMode(true);
    };
    addAndMakeVisible(performanceView);
    addChildComponent(editView);

    {
        juce::Component::SafePointer<MainComponent> safeThis(this);
        audioEngine.onRigStructureChanged = [safeThis]()
        {
            juce::MessageManager::callAsync([safeThis]()
            {
                if (safeThis != nullptr)
                    safeThis->editView.rebuildAll();
            });
        };
    }

    // Start low-latency CoreAudio + initial plugin/set bootstrap
    audioEngine.initialiseAudio(true);
    bootstrapInitialRig();

    setViewMode(true);
    setSize(1280, 780);
    startTimerHz(60);
}

MainComponent::~MainComponent()
{
    audioEngine.onRigStructureChanged = nullptr;
    midiRouter.onTemplateChanged = nullptr;
    stopTimer();
    editView.clearEmbeddedPluginEditor();
    pluginWindows.closeAllEditors();
    audioEngine.shutdownAudio();
    setLookAndFeel(nullptr);
}

void MainComponent::bootstrapInitialRig()
{
    // Fast initial targeted scan for FabFilter + Soundtoys if cache is empty so Pro-R & Timeless 3 load immediately!
    if (audioEngine.getKnownPlugins().getNumTypes() == 0)
    {
        audioEngine.scanPlugins({ "Pro-R", "Timeless", "SpaceBlender", "Volcano", "Saturn", "Pro-Q", "Pro-C" });
    }

    savedSets = RigSerializer::listSavedSets();
    const auto lastName = RigSerializer::loadLastActiveSetName();

    RigSet initialSet;
    bool loadedExisting = false;

    if (!savedSets.empty())
    {
        int targetIdx = 0;
        for (int i = 0; i < static_cast<int>(savedSets.size()); ++i)
        {
            if (savedSets[static_cast<size_t>(i)].name == lastName)
            {
                targetIdx = i;
                break;
            }
        }
        if (RigSerializer::loadSetFromFile(savedSets[static_cast<size_t>(targetIdx)].file, initialSet))
            loadedExisting = true;
    }

    if (!loadedExisting)
    {
        initialSet = RigSerializer::createTrumpetStarterSet(audioEngine);
        audioEngine.loadRigSet(initialSet);
        auto captured = audioEngine.captureCurrentRigSet();
        RigSerializer::saveSetByName(captured);
    }
    else
    {
        audioEngine.loadRigSet(initialSet);
    }

    refreshSavedSetDropdown(initialSet.name);
    editView.rebuildAll();

    // Only run an automatic background full scan if the plugin cache hasn't been populated yet;
    // afterwards use "Scan All" in the Plugin Browser whenever you install new plugins!
    if (audioEngine.getSortedPlugins(false).size() < 15)
    {
        juce::Component::SafePointer<MainComponent> safeThis(this);
        audioEngine.startBackgroundFullScan(nullptr, [safeThis](int)
        {
            if (safeThis != nullptr)
                safeThis->editView.rebuildAll();
        });
    }
}

void MainComponent::refreshSavedSetDropdown(const juce::String& selectName)
{
    savedSets = RigSerializer::listSavedSets();
    setSelector.clear(juce::dontSendNotification);

    int selectedIdx = 0;
    const juce::String wantName = selectName.isNotEmpty() ? selectName : audioEngine.getActiveRigSetConfig().name;

    for (int i = 0; i < static_cast<int>(savedSets.size()); ++i)
    {
        setSelector.addItem(savedSets[static_cast<size_t>(i)].name, i + 1);
        if (savedSets[static_cast<size_t>(i)].name == wantName)
            selectedIdx = i;
    }

    if (!savedSets.empty())
        setSelector.setSelectedItemIndex(selectedIdx, juce::dontSendNotification);
}

void MainComponent::loadSelectedSetByIndex(int index)
{
    if (index < 0 || index >= static_cast<int>(savedSets.size()))
        return;

    editView.clearEmbeddedPluginEditor();
    pluginWindows.closeAllEditors();
    RigSet nextSet;
    if (RigSerializer::loadSetFromFile(savedSets[static_cast<size_t>(index)].file, nextSet))
    {
        juce::String warnings;
        audioEngine.loadRigSet(nextSet, &warnings);
        RigSerializer::saveLastActiveSetName(nextSet.name);
        editView.rebuildAll();
        if (warnings.isNotEmpty())
            juce::AlertWindow::showMessageBoxAsync(juce::AlertWindow::InfoIcon, "Set Loaded With Warnings", warnings);
    }
}

void MainComponent::promptSaveAs()
{
    auto* aw = new juce::AlertWindow("Save Gig Set As", "Enter a name for this saved set:", juce::AlertWindow::NoIcon);
    aw->addTextEditor("name", audioEngine.getActiveRigSetConfig().name + " Copy", "Set Name:");
    aw->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey));
    aw->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    juce::Component::SafePointer<MainComponent> safeThis(this);
    aw->enterModalState(true, juce::ModalCallbackFunction::create([safeThis, aw](int res)
    {
        if (res == 1 && safeThis != nullptr)
        {
            const auto newName = aw->getTextEditorContents("name").trim();
            if (newName.isNotEmpty())
            {
                auto snap = safeThis->audioEngine.captureCurrentRigSet();
                snap.id = juce::Uuid().toString();
                snap.name = newName;
                safeThis->audioEngine.getMutableRigSetConfig().name = newName;
                RigSerializer::saveSetByName(snap);
                safeThis->refreshSavedSetDropdown(newName);
            }
        }
        delete aw;
    }), false);
}

void MainComponent::promptNewSet()
{
    auto* aw = new juce::AlertWindow("New Gig Set", "Create a clean new set (or Trumpet Starter):", juce::AlertWindow::NoIcon);
    aw->addTextEditor("name", "Gig Set " + juce::String(savedSets.size() + 1), "Set Name:");
    aw->addButton("Starter (Pro-R + Timeless)", 2);
    aw->addButton("Empty Set", 1, juce::KeyPress(juce::KeyPress::returnKey));
    aw->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    juce::Component::SafePointer<MainComponent> safeThis(this);
    aw->enterModalState(true, juce::ModalCallbackFunction::create([safeThis, aw](int res)
    {
        if ((res == 1 || res == 2) && safeThis != nullptr)
        {
            const auto newName = aw->getTextEditorContents("name").trim();
            if (newName.isNotEmpty())
            {
                safeThis->editView.clearEmbeddedPluginEditor();
                safeThis->pluginWindows.closeAllEditors();
                RigSet set = (res == 2)
                    ? RigSerializer::createTrumpetStarterSet(safeThis->audioEngine)
                    : RigSet::createEmptyDefault(newName);
                set.name = newName;
                safeThis->audioEngine.loadRigSet(set);
                RigSerializer::saveSetByName(safeThis->audioEngine.captureCurrentRigSet());
                safeThis->refreshSavedSetDropdown(newName);
                safeThis->editView.rebuildAll();
            }
        }
        delete aw;
    }), false);
}

void MainComponent::deleteCurrentSet()
{
    const int idx = setSelector.getSelectedItemIndex();
    if (idx < 0 || idx >= static_cast<int>(savedSets.size()) || savedSets.size() <= 1)
        return;

    const auto target = savedSets[static_cast<size_t>(idx)];
    RigSerializer::deleteSetFile(target.file);
    refreshSavedSetDropdown();
    if (!savedSets.empty())
        loadSelectedSetByIndex(0);
}

void MainComponent::setViewMode(bool performance)
{
    isPerformanceMode = performance;
    perfModeBtn.setToggleState(performance, juce::dontSendNotification);
    editModeBtn.setToggleState(!performance, juce::dontSendNotification);

    performanceView.setVisible(performance);
    editView.setVisible(!performance);
    if (performance)
        editView.clearEmbeddedPluginEditor();
    else
        editView.rebuildAll();

    resized();
}

bool MainComponent::keyPressed(const juce::KeyPress& key)
{
    // Cmd+, opens Preferences (Audio, MIDI & Pedalboard Templates)
    if (key == juce::KeyPress(',', juce::ModifierKeys::commandModifier, 0))
    {
        audioSettingsBtn.triggerClick();
        return true;
    }

    // Cmd+S saves current Set immediately
    if (key == juce::KeyPress('s', juce::ModifierKeys::commandModifier, 0))
    {
        const auto snapshot = audioEngine.captureCurrentRigSet();
        RigSerializer::saveSetByName(snapshot);
        refreshSavedSetDropdown(snapshot.name);
        return true;
    }

    // In Performance mode, allow Spacebar / 't' for instant Tap Tempo testing!
    if (isPerformanceMode && (key.getTextCharacter() == 't' || key.getTextCharacter() == 'T'))
    {
        audioEngine.registerTapTempo();
        return true;
    }

    return false;
}

void MainComponent::timerCallback()
{
    audioEngine.getTunerEngine().processPendingAudio();

    if (isPerformanceMode)
        performanceView.tickUi();
    else
        editView.tickUi();

    // Keep MIDI signal LED responsive (green flash on activity; red flash when stale >= 10 min)
    const bool midiLitNow = (midiRouter.getMsSinceLastMidiActivity() < 260.0);
    const bool midiStaleNow = !midiLitNow && midiRouter.isMidiSignalStale();
    if (midiLitNow != lastMidiLitState || midiStaleNow || midiStaleNow != lastMidiStaleState)
    {
        lastMidiLitState = midiLitNow;
        lastMidiStaleState = midiStaleNow;
        repaint(audioSettingsBtn.getX() - 62, 8, 58, 38);
    }

    // Update header latency/MIDI telemetry at ~4 Hz (and hot-plug MIDI devices every ~2s)
    ++midiPollDivider;
    if ((midiPollDivider % 15) == 0)
    {
        const auto info = audioEngine.getLatencyInfo();
        if (audioSettingsBtn.getWidth() < 190)
        {
            audioSettingsBtn.setButtonText("Prefs | " + juce::String(info.roundTripMs, 1) + " ms");
        }
        else
        {
            juce::String devShort = info.deviceName.isNotEmpty() ? info.deviceName : "No Audio";
            if (devShort.length() > 22)
                devShort = devShort.substring(0, 22) + "...";

            audioSettingsBtn.setButtonText(devShort + " | " +
                                           juce::String(info.bufferSize) + " smp | " +
                                           juce::String(info.roundTripMs, 1) + " ms");
        }
        repaint(0, 0, getWidth(), 56);
    }

    if ((midiPollDivider % 120) == 0)
        midiRouter.refreshDevices();
}

void MainComponent::paint(juce::Graphics& g)
{
    g.fillAll(theme::bgDeep);

    // Header Bar background
    auto header = getLocalBounds().removeFromTop(54);
    g.setColour(theme::bgHeader);
    g.fillRect(header);
    g.setColour(theme::borderSubtle);
    g.drawHorizontalLine(header.getBottom() - 1, 0.0f, static_cast<float>(getWidth()));

    // Brand logo text
    g.setColour(theme::accentBrass);
    g.setFont(theme::makeFont(18.0f, true));
    g.drawText("BRASSBOARD", 14, 0, 134, 54, juce::Justification::centredLeft, false);

    // Live MIDI Activity LED right next to Audio button
    // Green flash on live MIDI; flashing red if no MIDI has been received for >= 10 minutes.
    const bool midiLit = (midiRouter.getMsSinceLastMidiActivity() < 260.0);
    const bool midiStale = !midiLit && midiRouter.isMidiSignalStale();
    const int ledX = audioSettingsBtn.getX() - 56;
    auto midiBadge = juce::Rectangle<float>(static_cast<float>(ledX), 15.0f, 48.0f, 24.0f);

    if (midiStale)
    {
        const double tSec = juce::Time::getMillisecondCounterHiRes() * 0.001;
        const float wave = 0.5f + 0.5f * std::sin(static_cast<float>(tSec * 2.0 * juce::MathConstants<double>::pi * 1.15));
        const float flash = wave * wave;

        if (flash > 0.08f)
        {
            g.setColour(theme::accentRed.withAlpha(0.24f * flash));
            g.fillRoundedRectangle(midiBadge.expanded(2.5f), 7.5f);
        }

        g.setColour(theme::bgCard.interpolatedWith(theme::accentRed, 0.14f + 0.34f * flash));
        g.fillRoundedRectangle(midiBadge, 6.0f);
        g.setColour(theme::accentRed.withAlpha(0.42f + 0.58f * flash));
        g.drawRoundedRectangle(midiBadge, 6.0f, 1.0f + 0.5f * flash);

        if (flash > 0.15f)
        {
            g.setColour(theme::accentRed.withAlpha(0.38f * flash));
            g.fillEllipse(midiBadge.getX() + 4.5f, midiBadge.getCentreY() - 6.0f, 12.0f, 12.0f);
        }
        g.setColour(theme::accentRed.interpolatedWith(juce::Colours::white, 0.35f * flash));
        g.fillEllipse(midiBadge.getX() + 7.0f, midiBadge.getCentreY() - 3.5f, 7.0f, 7.0f);

        g.setColour(juce::Colour(0xFFFCA5A5).interpolatedWith(juce::Colours::white, 0.4f * flash));
        g.setFont(theme::makeFont(10.0f, true, true));
        g.drawText("MIDI", midiBadge.withTrimmedLeft(15.0f), juce::Justification::centred, false);
    }
    else
    {
        g.setColour(midiLit ? theme::accentGreen.withAlpha(0.28f) : theme::bgCard);
        g.fillRoundedRectangle(midiBadge, 6.0f);
        g.setColour(midiLit ? theme::accentGreen : theme::borderSubtle);
        g.drawRoundedRectangle(midiBadge, 6.0f, 1.0f);

        g.setColour(midiLit ? theme::accentGreen : theme::textMuted);
        g.fillEllipse(midiBadge.getX() + 7.0f, midiBadge.getCentreY() - 3.5f, 7.0f, 7.0f);
        g.setFont(theme::makeFont(10.0f, true, true));
        g.drawText("MIDI", midiBadge.withTrimmedLeft(15.0f), juce::Justification::centred, false);
    }
}

void MainComponent::resized()
{
    auto area = getLocalBounds();
    auto header = area.removeFromTop(54).reduced(12, 10);

    // Priority-based responsive top bar:
    //   Always visible : Brand | PERFORMANCE / EDIT RIG toggle | MIDI LED | Preferences
    //   Hide first     : AUDITION DRY
    //   Hide next      : Set secondary buttons (Save As / New / Del), then Set selector + Save
    constexpr int brandW = 136;
    constexpr int modeTotalW = 224;
    constexpr int midiLedSpace = 58;
    constexpr int auditionW = 104;

    const int totalW = header.getWidth();
    const int audioBtnW = (totalW >= 960) ? 248 : ((totalW >= 720) ? 168 : 124);
    const int fixedCoreW = brandW + modeTotalW + midiLedSpace + audioBtnW + 24;
    const int optionalSpace = totalW - fixedCoreW;

    const bool showFullSets    = (optionalSpace >= 352);
    const bool showCompactSets = (!showFullSets && optionalSpace >= 196);
    const bool showAudition    = (optionalSpace >= (showFullSets ? (352 + auditionW + 12)
                                                  : (showCompactSets ? (196 + auditionW + 12)
                                                                     : (auditionW + 12))));

    // Left: Brand + optional Set Chooser
    header.removeFromLeft(brandW);

    setSelector.setVisible(showFullSets || showCompactSets);
    saveSetBtn.setVisible(showFullSets || showCompactSets);
    saveAsSetBtn.setVisible(showFullSets);
    newSetBtn.setVisible(showFullSets);
    deleteSetBtn.setVisible(showFullSets);

    if (showFullSets)
    {
        const int extraW = std::max(0, optionalSpace - (showAudition ? (352 + auditionW + 12) : 352));
        const int selW = juce::jlimit(124, 190, 124 + extraW);
        setSelector.setBounds(header.removeFromLeft(selW));
        header.removeFromLeft(6);
        saveSetBtn.setBounds(header.removeFromLeft(50));
        header.removeFromLeft(4);
        saveAsSetBtn.setBounds(header.removeFromLeft(62));
        header.removeFromLeft(4);
        newSetBtn.setBounds(header.removeFromLeft(62));
        header.removeFromLeft(4);
        deleteSetBtn.setBounds(header.removeFromLeft(36));
        header.removeFromLeft(8);
    }
    else if (showCompactSets)
    {
        const int selW = juce::jlimit(115, 165, optionalSpace - 64);
        setSelector.setBounds(header.removeFromLeft(selW));
        header.removeFromLeft(6);
        saveSetBtn.setBounds(header.removeFromLeft(50));
        header.removeFromLeft(8);
    }

    // Right: Preferences + MIDI LED space + optional Audition Dry
    audioSettingsBtn.setBounds(header.removeFromRight(audioBtnW));
    header.removeFromRight(midiLedSpace);

    auditionDryBtn.setVisible(showAudition);
    if (showAudition)
    {
        auditionDryBtn.setBounds(header.removeFromRight(auditionW));
        header.removeFromRight(10);
    }

    // Center: PERFORMANCE | EDIT RIG segmented toggle ALWAYS retains full usable width!
    const int actualModeW = std::min(modeTotalW, std::max(140, header.getWidth()));
    auto modeArea = header.withSizeKeepingCentre(actualModeW, header.getHeight());
    perfModeBtn.setBounds(modeArea.removeFromLeft(modeArea.getWidth() / 2 - 2));
    modeArea.removeFromLeft(4);
    editModeBtn.setBounds(modeArea);

    performanceView.setBounds(area);
    editView.setBounds(area);
}

} // namespace brassboard
