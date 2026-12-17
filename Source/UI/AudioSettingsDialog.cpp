#include "UI/AudioSettingsDialog.h"

namespace brassboard {

AudioSettingsDialog::AudioSettingsDialog(AudioEngine& engine,
                                         MidiRouter& midi,
                                         std::function<void()> onRigTriggersUpdated)
    : audioEngine(engine),
      midiRouter(midi),
      rigUpdatedCallback(std::move(onRigTriggersUpdated))
{
    audioSelector = std::make_unique<juce::AudioDeviceSelectorComponent>(
        audioEngine.getDeviceManager(),
        1, 16,  // min/max inputs (Clarett 8Pre USB has 8+ inputs)
        2, 16,  // min/max outputs
        false,  // MIDI inputs handled in our dedicated multi-controller CoreMIDI section below
        false,
        false,
        false);
    audioViewport.setViewedComponent(audioSelector.get(), false);
    audioViewport.setScrollBarsShown(true, false);
    addAndMakeVisible(audioViewport);

    midiViewport.setViewedComponent(&midiListContainer, false);
    midiViewport.setScrollBarsShown(true, false);
    addAndMakeVisible(midiViewport);

    latencyHeader.setFont(theme::makeFont(13.0f, true, true));
    latencyHeader.setColour(juce::Label::textColourId, theme::accentCyan);
    addAndMakeVisible(latencyHeader);

    midiHeader.setText("MIDI INPUTS  (CLARETT 8PRE MIDI PORT / FCB1010 & FUTURE CONTROLLERS)", juce::dontSendNotification);
    midiHeader.setFont(theme::makeFont(11.5f, true));
    midiHeader.setColour(juce::Label::textColourId, theme::textSecondary);
    addAndMakeVisible(midiHeader);

    ignoreFcbBanksToggle.setColour(juce::ToggleButton::tickColourId, theme::accentCyan);
    ignoreFcbBanksToggle.setToggleState(midiRouter.isIgnoringFcbBanks(), juce::dontSendNotification);
    ignoreFcbBanksToggle.setTooltip(
        "Folds FCB1010 notes 0-99 modulo 10 (e.g. Notes 1, 11, 21...91 -> Button 1; 0, 10, 20...90 -> Button 10) "
        "so accidentally bumping Bank UP/DOWN keeps all 10 buttons working identically.");
    ignoreFcbBanksToggle.onClick = [this]()
    {
        midiRouter.setIgnoreFcbBanks(ignoreFcbBanksToggle.getToggleState());
    };
    addAndMakeVisible(ignoreFcbBanksToggle);

    midiMonitorLabel.setFont(theme::makeFont(11.5f, false, true));
    midiMonitorLabel.setColour(juce::Label::textColourId, theme::accentGreen);
    addAndMakeVisible(midiMonitorLabel);

    refreshMidiButton.onClick = [this]()
    {
        midiRouter.refreshDevices();
        rebuildMidiList();
    };
    addAndMakeVisible(refreshMidiButton);

    // --- MIDI Pedalboard Templates Section ---
    templateHeader.setText("MIDI PEDALBOARD TEMPLATES  (.txt files mapping Button 1-10 / Expr A-B -> MIDI)", juce::dontSendNotification);
    templateHeader.setFont(theme::makeFont(11.5f, true));
    templateHeader.setColour(juce::Label::textColourId, theme::accentAmber);
    addAndMakeVisible(templateHeader);

    templateSelector.onChange = [this]()
    {
        if (suppressTemplateCallback)
            return;
        const int idx = templateSelector.getSelectedItemIndex();
        if (idx >= 0 && idx < static_cast<int>(cachedTemplates.size()))
        {
            const auto chosenName = cachedTemplates[static_cast<size_t>(idx)].name;
            midiRouter.setActiveTemplateByName(chosenName);
            loadSelectedTemplateIntoEditor();
            templateStatusLabel.setColour(juce::Label::textColourId, theme::accentCyan);
            templateStatusLabel.setText("Active template: " + chosenName, juce::dontSendNotification);
        }
    };
    addAndMakeVisible(templateSelector);

    applyTemplateToSetBtn.setColour(juce::TextButton::buttonColourId, theme::accentCyan.withAlpha(0.20f));
    applyTemplateToSetBtn.setColour(juce::TextButton::textColourOffId, theme::accentCyan);
    applyTemplateToSetBtn.setTooltip("Maps Pedals 1-10 -> Button 1-10 and Exp A/B -> Expr A/B using FCB template mode.");
    applyTemplateToSetBtn.onClick = [this]() { applyActiveTemplateToCurrentSet(); };
    addAndMakeVisible(applyTemplateToSetBtn);

    newTemplateBtn.onClick = [this]() { promptNewTemplate(); };
    addAndMakeVisible(newTemplateBtn);

    reloadTemplatesBtn.onClick = [this]()
    {
        midiRouter.reloadTemplates();
        rebuildTemplateSection();
        templateStatusLabel.setColour(juce::Label::textColourId, theme::accentGreen);
        templateStatusLabel.setText("Reloaded templates from MidiTemplates/ folder.", juce::dontSendNotification);
    };
    addAndMakeVisible(reloadTemplatesBtn);

    openTemplatesFolderBtn.onClick = []()
    {
        MidiTemplateManager::ensureDefaultTemplatesExist();
        MidiTemplateManager::getTemplatesDirectory().revealToUser();
    };
    addAndMakeVisible(openTemplatesFolderBtn);

    templateTextEditor.setMultiLine(true, false);
    templateTextEditor.setReturnKeyStartsNewLine(true);
    templateTextEditor.setTabKeyUsedAsCharacter(false);
    templateTextEditor.setFont(theme::makeFont(12.0f, false, true));
    templateTextEditor.setColour(juce::TextEditor::backgroundColourId, theme::bgDeep);
    templateTextEditor.setColour(juce::TextEditor::textColourId, theme::textPrimary);
    templateTextEditor.setColour(juce::TextEditor::outlineColourId, theme::borderSubtle);
    addAndMakeVisible(templateTextEditor);

    saveTemplateBtn.setColour(juce::TextButton::buttonColourId, theme::accentGreen.withAlpha(0.24f));
    saveTemplateBtn.setColour(juce::TextButton::textColourOffId, juce::Colour(0xFF86EFAC));
    saveTemplateBtn.onClick = [this]() { saveEditorToActiveTemplate(); };
    addAndMakeVisible(saveTemplateBtn);

    deleteOrResetTemplateBtn.onClick = [this]()
    {
        const auto active = midiRouter.getActiveTemplate();
        if (active.name.equalsIgnoreCase("FCB 1"))
        {
            const auto def = MidiBoardTemplate::createFcb1Default();
            MidiTemplateManager::saveTemplate(def);
            midiRouter.reloadTemplates();
            rebuildTemplateSection();
            templateStatusLabel.setColour(juce::Label::textColourId, theme::accentGreen);
            templateStatusLabel.setText("Restored FCB 1.txt to recorded FCB1010 defaults.", juce::dontSendNotification);
        }
        else if (MidiTemplateManager::deleteTemplateByName(active.name))
        {
            MidiTemplateManager::saveActiveTemplateName("FCB 1");
            midiRouter.reloadTemplates();
            rebuildTemplateSection();
            templateStatusLabel.setColour(juce::Label::textColourId, theme::accentAmber);
            templateStatusLabel.setText("Deleted template '" + active.name + "' and switched to FCB 1.", juce::dontSendNotification);
        }
    };
    addAndMakeVisible(deleteOrResetTemplateBtn);

    templateStatusLabel.setFont(theme::makeFont(11.0f, false, true));
    templateStatusLabel.setColour(juce::Label::textColourId, theme::textSecondary);
    addAndMakeVisible(templateStatusLabel);

    rebuildMidiList();
    rebuildTemplateSection();
    setSize(720, 760);
    startTimerHz(10);
}

AudioSettingsDialog::~AudioSettingsDialog()
{
    stopTimer();
    audioViewport.setViewedComponent(nullptr, false);
    midiViewport.setViewedComponent(nullptr, false);
}

void AudioSettingsDialog::rebuildMidiList()
{
    midiToggles.clear(true);
    for (const auto& dev : midiRouter.getAvailableDevices())
    {
        auto* toggle = midiToggles.add(new juce::ToggleButton(dev.name));
        toggle->setToggleState(dev.enabled, juce::dontSendNotification);
        const auto id = dev.identifier;
        toggle->onClick = [this, toggle, id]()
        {
            midiRouter.setDeviceEnabled(id, toggle->getToggleState());
        };
        midiListContainer.addAndMakeVisible(toggle);
    }
    resized();
}

void AudioSettingsDialog::rebuildTemplateSection()
{
    suppressTemplateCallback = true;

    cachedTemplates = midiRouter.getAvailableTemplates();
    const auto active = midiRouter.getActiveTemplate();

    templateSelector.clear(juce::dontSendNotification);
    int selIdx = 0;
    for (int i = 0; i < static_cast<int>(cachedTemplates.size()); ++i)
    {
        templateSelector.addItem(cachedTemplates[static_cast<size_t>(i)].name, i + 1);
        if (cachedTemplates[static_cast<size_t>(i)].name.equalsIgnoreCase(active.name))
            selIdx = i;
    }
    if (!cachedTemplates.empty())
        templateSelector.setSelectedItemIndex(selIdx, juce::dontSendNotification);

    loadSelectedTemplateIntoEditor();
    suppressTemplateCallback = false;
}

void AudioSettingsDialog::loadSelectedTemplateIntoEditor()
{
    const auto active = midiRouter.getActiveTemplate();
    juce::String text;
    if (active.sourceFile.existsAsFile())
        text = active.sourceFile.loadFileAsString();
    else
        text = active.toText();

    templateTextEditor.setText(text, false);

    const bool isFcb1 = active.name.equalsIgnoreCase("FCB 1");
    deleteOrResetTemplateBtn.setButtonText(isFcb1 ? "Reset FCB 1" : "Delete");
    deleteOrResetTemplateBtn.setColour(juce::TextButton::textColourOffId,
                                       isFcb1 ? theme::textSecondary : juce::Colour(0xFFFCA5A5));

    templateStatusLabel.setColour(juce::Label::textColourId, theme::textSecondary);
    templateStatusLabel.setText(active.name + ".txt  (" + juce::String(active.controls.size()) + " controls)",
                                juce::dontSendNotification);
}

void AudioSettingsDialog::saveEditorToActiveTemplate()
{
    const auto active = midiRouter.getActiveTemplate();
    juce::String err;
    if (!MidiTemplateManager::saveTemplateText(active.name, templateTextEditor.getText(), &err))
    {
        templateStatusLabel.setColour(juce::Label::textColourId, theme::accentRed);
        templateStatusLabel.setText("Error: " + err, juce::dontSendNotification);
        return;
    }

    midiRouter.reloadTemplates();
    rebuildTemplateSection();
    templateStatusLabel.setColour(juce::Label::textColourId, theme::accentGreen);
    templateStatusLabel.setText("Saved " + active.name + ".txt  (" +
                                juce::String(midiRouter.getActiveTemplate().controls.size()) + " controls active)",
                                juce::dontSendNotification);
}

void AudioSettingsDialog::promptNewTemplate()
{
    auto* aw = new juce::AlertWindow("New MIDI Board Template",
                                     "Enter a name for the new template .txt file (copied from the current template):",
                                     juce::AlertWindow::NoIcon);
    aw->addTextEditor("name", "FCB " + juce::String(cachedTemplates.size() + 1), "Template Name:");
    aw->addButton("Create", 1, juce::KeyPress(juce::KeyPress::returnKey));
    aw->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    juce::Component::SafePointer<AudioSettingsDialog> safeThis(this);
    aw->enterModalState(true, juce::ModalCallbackFunction::create([safeThis, aw](int res)
    {
        if (res == 1 && safeThis != nullptr)
        {
            const auto newName = aw->getTextEditorContents("name").trim();
            if (newName.isNotEmpty())
            {
                auto copy = safeThis->midiRouter.getActiveTemplate();
                copy.name = newName;
                if (MidiTemplateManager::saveTemplate(copy))
                {
                    MidiTemplateManager::saveActiveTemplateName(newName);
                    safeThis->midiRouter.reloadTemplates();
                    safeThis->rebuildTemplateSection();
                    safeThis->templateStatusLabel.setColour(juce::Label::textColourId, theme::accentGreen);
                    safeThis->templateStatusLabel.setText("Created " + newName + ".txt — edit mappings above and click Save Template.",
                                                          juce::dontSendNotification);
                }
            }
        }
        delete aw;
    }), false);
}

void AudioSettingsDialog::applyActiveTemplateToCurrentSet()
{
    const auto active = midiRouter.getActiveTemplate();
    auto pedals = audioEngine.getFcbPedalsSnapshot();
    for (int i = 0; i < 10; ++i)
    {
        auto& p = pedals[static_cast<size_t>(i)];
        p.trigger.type = MidiTriggerType::BoardTemplate;
        p.trigger.templateControl = "Button " + juce::String(i + 1);
        if (const auto* ctrl = active.findControlByName(p.trigger.templateControl))
        {
            p.trigger.midiChannel = ctrl->midiChannel;
            p.trigger.number = ctrl->number;
        }
        audioEngine.setFcbPedalConfig(i, p);
    }

    auto exps = audioEngine.getExpressionPedalsSnapshot();
    for (int e = 0; e < 2; ++e)
    {
        auto& exp = exps[static_cast<size_t>(e)];
        exp.trigger.type = MidiTriggerType::BoardTemplate;
        exp.trigger.templateControl = (e == 0) ? "Expr A" : "Expr B";
        if (const auto* ctrl = active.findControlByName(exp.trigger.templateControl))
        {
            exp.trigger.midiChannel = ctrl->midiChannel;
            exp.trigger.number = ctrl->number;
        }
        audioEngine.setExpressionPedalConfig(e, exp);
    }

    if (rigUpdatedCallback)
        rigUpdatedCallback();

    templateStatusLabel.setColour(juce::Label::textColourId, theme::accentGreen);
    templateStatusLabel.setText("Applied '" + active.name + "' (Button 1-10 + Expr A/B) to current Rig Set.",
                                juce::dontSendNotification);
}

void AudioSettingsDialog::timerCallback()
{
    const auto info = audioEngine.getLatencyInfo();
    latencyHeader.setText(
        "ACTIVE: " + (info.deviceName.isNotEmpty() ? info.deviceName : "None") +
        "  |  " + juce::String(info.sampleRate / 1000.0, 1) + " kHz" +
        "  |  " + juce::String(info.bufferSize) + " samples" +
        "  |  Est. Round-Trip: " + juce::String(info.roundTripMs, 2) + " ms",
        juce::dontSendNotification);

    midiMonitorLabel.setText("Live MIDI Monitor: " + midiRouter.getLastMidiMessageSummary(),
                             juce::dontSendNotification);
}

void AudioSettingsDialog::paint(juce::Graphics& g)
{
    g.fillAll(theme::bgPanel);

    for (const auto& card : { audioCardBounds, midiCardBounds, templateCardBounds })
    {
        if (card.isEmpty())
            continue;
        g.setColour(theme::bgCard);
        g.fillRoundedRectangle(card.toFloat(), 10.0f);
        g.setColour(theme::borderSubtle);
        g.drawRoundedRectangle(card.toFloat().reduced(0.5f), 10.0f, 1.0f);
    }
}

void AudioSettingsDialog::resized()
{
    auto area = getLocalBounds().reduced(14);

    latencyHeader.setBounds(area.removeFromTop(22));
    area.removeFromTop(8);

    // 1. Audio Device card (clipped scrollable Viewport so multi-channel CoreAudio interfaces NEVER overflow!)
    const int audioCardH = juce::jlimit(170, 280, static_cast<int>(static_cast<float>(area.getHeight()) * 0.39f));
    audioCardBounds = area.removeFromTop(audioCardH);
    area.removeFromTop(10);

    {
        auto audioInner = audioCardBounds.reduced(10, 8);
        audioViewport.setBounds(audioInner);
        const int contentW = std::max(260, audioInner.getWidth() - audioViewport.getScrollBarThickness() - 4);
        const int prevH = std::max(audioInner.getHeight(), audioSelector->getHeight());
        audioSelector->setSize(contentW, prevH);
        audioSelector->resized(); // Lets AudioDeviceSelectorComponent compute its exact natural height safely inside Viewport
    }

    // 2. MIDI Inputs card (scrollable toggle list + FCB bank-agnostic toggle + live MIDI monitor)
    const int midiListH = juce::jlimit(40, 68, std::max(1, midiToggles.size()) * 24);
    const int midiCardH = 16 + 24 + 6 + midiListH + 6 + 24 + 4 + 20;
    midiCardBounds = area.removeFromTop(midiCardH);
    area.removeFromTop(10);

    {
        auto m = midiCardBounds.reduced(10, 8);
        auto midiRow = m.removeFromTop(24);
        refreshMidiButton.setBounds(midiRow.removeFromRight(104));
        midiHeader.setBounds(midiRow);
        m.removeFromTop(6);

        midiMonitorLabel.setBounds(m.removeFromBottom(20));
        m.removeFromBottom(4);
        ignoreFcbBanksToggle.setBounds(m.removeFromBottom(24));
        m.removeFromBottom(6);

        midiViewport.setBounds(m);
        const int listW = std::max(200, m.getWidth() - midiViewport.getScrollBarThickness() - 4);
        const int listH = std::max(m.getHeight(), midiToggles.size() * 24);
        midiListContainer.setSize(listW, listH);
        for (int i = 0; i < midiToggles.size(); ++i)
            midiToggles[i]->setBounds(0, i * 24, listW, 22);
    }

    // 3. MIDI Pedalboard Templates (.txt) card
    templateCardBounds = area;
    {
        auto t = templateCardBounds.reduced(10, 8);
        templateHeader.setBounds(t.removeFromTop(20));
        t.removeFromTop(6);

        auto tplToolbar = t.removeFromTop(26);
        openTemplatesFolderBtn.setBounds(tplToolbar.removeFromRight(92));
        tplToolbar.removeFromRight(5);
        reloadTemplatesBtn.setBounds(tplToolbar.removeFromRight(62));
        tplToolbar.removeFromRight(5);
        newTemplateBtn.setBounds(tplToolbar.removeFromRight(62));
        tplToolbar.removeFromRight(5);
        applyTemplateToSetBtn.setBounds(tplToolbar.removeFromRight(96));
        tplToolbar.removeFromRight(8);
        templateSelector.setBounds(tplToolbar);

        t.removeFromTop(6);

        auto bottomBar = t.removeFromBottom(26);
        saveTemplateBtn.setBounds(bottomBar.removeFromRight(112));
        bottomBar.removeFromRight(6);
        deleteOrResetTemplateBtn.setBounds(bottomBar.removeFromRight(94));
        bottomBar.removeFromRight(8);
        templateStatusLabel.setBounds(bottomBar);

        t.removeFromBottom(6);
        templateTextEditor.setBounds(t);
    }
}

void AudioSettingsDialog::showModal(AudioEngine& engine,
                                    MidiRouter& midi,
                                    juce::Component* parent,
                                    std::function<void()> onRigTriggersUpdated)
{
    juce::DialogWindow::LaunchOptions opts;
    opts.content.setOwned(new AudioSettingsDialog(engine, midi, std::move(onRigTriggersUpdated)));
    opts.dialogTitle = "Preferences — Audio, MIDI & Board Templates";
    opts.dialogBackgroundColour = theme::bgPanel;
    opts.escapeKeyTriggersCloseButton = true;
    opts.useNativeTitleBar = true;
    opts.resizable = true;
    opts.componentToCentreAround = parent;
    opts.launchAsync();
}

} // namespace brassboard
