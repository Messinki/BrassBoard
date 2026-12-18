#include "Audio/HighPassFilterProcessor.h"
#include "UI/Theme.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace brassboard {

// ============================================================================
// Reusable Interactive Butterworth HPF Curve Visualiser
// ============================================================================
HighPassResponseGraph::HighPassResponseGraph(float minHz, float maxHz)
    : minCutoffHz(minHz), maxCutoffHz(maxHz)
{
    setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
}

void HighPassResponseGraph::setFilterState(bool active, float cutoffHz, int slopeDb)
{
    const bool changed = (filterActive != active)
        || (std::abs(currentCutoffHz - cutoffHz) > 0.25f)
        || (currentSlopeDb != slopeDb);
    filterActive = active;
    currentCutoffHz = juce::jlimit(minCutoffHz, maxCutoffHz, cutoffHz);
    currentSlopeDb = (slopeDb == 12) ? 12 : 24;
    if (changed)
        repaint();
}

float HighPassResponseGraph::freqToX(float hz, juce::Rectangle<float> plot) const noexcept
{
    constexpr float kDispMinHz = 20.0f;
    constexpr float kDispMaxHz = 12000.0f;
    const float clamped = juce::jlimit(kDispMinHz, kDispMaxHz, hz);
    const float norm = std::log(clamped / kDispMinHz) / std::log(kDispMaxHz / kDispMinHz);
    return plot.getX() + norm * plot.getWidth();
}

float HighPassResponseGraph::xToFreq(float x, juce::Rectangle<float> plot) const noexcept
{
    constexpr float kDispMinHz = 20.0f;
    constexpr float kDispMaxHz = 12000.0f;
    const float norm = juce::jlimit(0.0f, 1.0f, (x - plot.getX()) / std::max(1.0f, plot.getWidth()));
    const float hz = kDispMinHz * std::pow(kDispMaxHz / kDispMinHz, norm);
    return juce::jlimit(minCutoffHz, maxCutoffHz, std::round(hz));
}

void HighPassResponseGraph::handlePointerX(float x)
{
    const auto plot = getLocalBounds().toFloat().reduced(8.0f, 8.0f);
    const float newHz = xToFreq(x, plot);
    if (std::abs(newHz - currentCutoffHz) >= 0.5f)
    {
        currentCutoffHz = newHz;
        repaint();
        if (onCutoffDragged)
            onCutoffDragged(newHz);
    }
}

void HighPassResponseGraph::mouseDown(const juce::MouseEvent& e)
{
    handlePointerX(e.position.x);
}

void HighPassResponseGraph::mouseDrag(const juce::MouseEvent& e)
{
    handlePointerX(e.position.x);
}

void HighPassResponseGraph::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour(theme::bgDeep);
    g.fillRoundedRectangle(bounds, 8.0f);
    g.setColour(theme::borderSubtle);
    g.drawRoundedRectangle(bounds.reduced(0.5f), 8.0f, 1.0f);

    const auto plot = bounds.reduced(8.0f, 8.0f).withTrimmedBottom(14.0f);
    if (plot.getWidth() < 24.0f || plot.getHeight() < 20.0f)
        return;

    constexpr float kMinDb = -36.0f;
    constexpr float kMaxDb = 6.0f;
    auto dbToY = [&](float db) -> float
    {
        const float t = (juce::jlimit(kMinDb, kMaxDb, db) - kMinDb) / (kMaxDb - kMinDb);
        return plot.getBottom() - t * plot.getHeight();
    };

    // Subtle horizontal dB grid lines
    g.setColour(theme::borderSubtle.withAlpha(0.45f));
    for (float db : { 0.0f, -12.0f, -24.0f })
    {
        const float y = dbToY(db);
        g.drawHorizontalLine(static_cast<int>(std::round(y)), plot.getX(), plot.getRight());
    }

    // Subtle vertical log-frequency grid lines + labels
    static constexpr std::array<float, 7> gridFreqs = { 30.0f, 60.0f, 100.0f, 200.0f, 500.0f, 1000.0f, 5000.0f };
    static constexpr std::array<const char*, 7> gridLabels = { "30", "60", "100", "200", "500", "1k", "5k" };
    g.setFont(theme::makeFont(9.5f, false, true));
    for (size_t i = 0; i < gridFreqs.size(); ++i)
    {
        const float x = freqToX(gridFreqs[i], plot);
        g.setColour(theme::borderSubtle.withAlpha(0.38f));
        g.drawVerticalLine(static_cast<int>(std::round(x)), plot.getY(), plot.getBottom());

        g.setColour(theme::textMuted);
        g.drawText(gridLabels[i],
                   juce::Rectangle<float>(x - 16.0f, plot.getBottom() + 1.0f, 32.0f, 13.0f),
                   juce::Justification::centred, false);
    }

    // Build Butterworth HPF magnitude curve
    const float orderExp = (currentSlopeDb == 12) ? 4.0f : 8.0f; // 2*N for |H(jw)|^2 = 1 / (1 + (fc/f)^(2N))
    juce::Path curve;
    juce::Path fill;
    const int steps = std::max(48, static_cast<int>(plot.getWidth() * 0.5f));
    const float zeroDbY = dbToY(0.0f);

    for (int i = 0; i <= steps; ++i)
    {
        const float u = static_cast<float>(i) / static_cast<float>(steps);
        const float x = plot.getX() + u * plot.getWidth();
        const float hz = 20.0f * std::pow(12000.0f / 20.0f, u);

        float db = 0.0f;
        if (filterActive)
        {
            const float ratio = currentCutoffHz / std::max(1.0f, hz);
            const float magSq = 1.0f / (1.0f + std::pow(ratio, orderExp));
            db = 10.0f * std::log10(std::max(1e-7f, magSq));
        }

        const float y = dbToY(db);
        if (i == 0)
        {
            curve.startNewSubPath(x, y);
            fill.startNewSubPath(x, plot.getBottom());
            fill.lineTo(x, y);
        }
        else
        {
            curve.lineTo(x, y);
            fill.lineTo(x, y);
        }
    }
    fill.lineTo(plot.getRight(), plot.getBottom());
    fill.closeSubPath();

    const juce::Colour accent = filterActive ? theme::accentAmber : theme::textMuted;
    g.setColour(accent.withAlpha(filterActive ? 0.14f : 0.06f));
    g.fillPath(fill);

    g.setColour(accent.withAlpha(filterActive ? 0.95f : 0.45f));
    g.strokePath(curve, juce::PathStrokeType(2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Cutoff vertical guide + draggable handle dot at -3 dB point
    const float cutX = freqToX(currentCutoffHz, plot);
    const float cutY = filterActive ? dbToY(-3.01f) : zeroDbY;

    g.setColour(accent.withAlpha(filterActive ? 0.42f : 0.22f));
    g.drawVerticalLine(static_cast<int>(std::round(cutX)), plot.getY(), plot.getBottom());

    g.setColour(accent.withAlpha(0.28f));
    g.fillEllipse(cutX - 8.5f, cutY - 8.5f, 17.0f, 17.0f);
    g.setColour(accent);
    g.fillEllipse(cutX - 4.5f, cutY - 4.5f, 9.0f, 9.0f);

    // Top-right concise drag hint
    g.setColour(theme::textMuted.withAlpha(0.8f));
    g.setFont(theme::makeFont(9.5f, false));
    g.drawText(filterActive ? "Drag curve to sweep cutoff" : "BYPASSED",
               plot.reduced(4.0f, 2.0f), juce::Justification::topRight, false);
}

// ============================================================================
// HighPassFilterEditor (responsive for both Embedded Dock & Floating Window)
// ============================================================================
namespace {

class HighPassFilterEditor : public juce::AudioProcessorEditor,
                             private juce::Timer
{
public:
    explicit HighPassFilterEditor(HighPassFilterProcessor& p)
        : AudioProcessorEditor(&p), processor(p), responseGraph(20.0f, 2000.0f)
    {
        setLookAndFeel(&lookAndFeel);
        setResizable(true, true);

        titleLabel.setText("HIGH-PASS FILTER", juce::dontSendNotification);
        titleLabel.setFont(theme::makeFont(14.0f, true));
        titleLabel.setColour(juce::Label::textColourId, theme::accentAmber);
        addAndMakeVisible(titleLabel);

        readoutLabel.setFont(theme::makeFont(15.0f, true, true));
        readoutLabel.setColour(juce::Label::textColourId, theme::textPrimary);
        readoutLabel.setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(readoutLabel);

        latencyLabel.setFont(theme::makeFont(10.5f, true, true));
        latencyLabel.setColour(juce::Label::textColourId, theme::accentCyan);
        latencyLabel.setJustificationType(juce::Justification::centredRight);
        latencyLabel.setText("Butterworth TPT  |  Zero Latency", juce::dontSendNotification);
        addAndMakeVisible(latencyLabel);

        activeToggle.setButtonText("High-Pass Active");
        activeToggle.setColour(juce::ToggleButton::tickColourId, theme::accentAmber);
        addAndMakeVisible(activeToggle);

        cutoffLbl.setText("Cutoff", juce::dontSendNotification);
        cutoffLbl.setFont(theme::makeFont(11.5f, true));
        cutoffLbl.setColour(juce::Label::textColourId, theme::textSecondary);
        addAndMakeVisible(cutoffLbl);

        cutoffSlider.setSliderStyle(juce::Slider::LinearHorizontal);
        cutoffSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 64, 22);
        cutoffSlider.setTextValueSuffix(" Hz");
        addAndMakeVisible(cutoffSlider);

        slopeLbl.setText("Slope", juce::dontSendNotification);
        slopeLbl.setFont(theme::makeFont(11.5f, true));
        slopeLbl.setColour(juce::Label::textColourId, theme::textSecondary);
        addAndMakeVisible(slopeLbl);

        slopeBox.addItem("12 dB/oct (Butterworth)", 1);
        slopeBox.addItem("24 dB/oct (Butterworth)", 2);
        addAndMakeVisible(slopeBox);

        static constexpr std::array<float, 5> kPresets = { 80.0f, 100.0f, 130.0f, 180.0f, 300.0f };
        for (float hz : kPresets)
        {
            auto* btn = presetButtons.add(new juce::TextButton(juce::String(static_cast<int>(hz)) + " Hz"));
            btn->onClick = [this, hz]() { processor.setCutoffHz(hz); };
            addAndMakeVisible(btn);
        }

        responseGraph.onCutoffDragged = [this](float hz)
        {
            processor.setCutoffHz(hz);
            updateVisualState();
        };
        addAndMakeVisible(responseGraph);

        auto& vts = processor.getAPVTS();
        activeAtt = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(vts, "enabled", activeToggle);
        cutoffAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(vts, "cutoff", cutoffSlider);
        slopeAtt  = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(vts, "slope", slopeBox);

        updateVisualState();
        setSize(520, 250);
        startTimerHz(15);
    }

    ~HighPassFilterEditor() override
    {
        stopTimer();
        processor.editorBeingDeleted(this);
        setLookAndFeel(nullptr);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(theme::bgCard);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(14, 10);

        auto header = area.removeFromTop(24);
        titleLabel.setBounds(header.removeFromLeft(165));
        readoutLabel.setBounds(header);

        auto sub = area.removeFromTop(16);
        activeToggle.setBounds(sub.removeFromLeft(165));
        latencyLabel.setBounds(sub);
        area.removeFromTop(8);

        if (area.getWidth() >= 520 && area.getHeight() >= 130)
        {
            // Wide docked layout: interactive frequency curve on left, controls on right
            const int ctrlW = juce::jlimit(250, 320, static_cast<int>(static_cast<float>(area.getWidth()) * 0.48f));
            auto rightPane = area.removeFromRight(ctrlW);
            area.removeFromRight(12);
            responseGraph.setBounds(area);

            auto cRow = rightPane.removeFromTop(26);
            cutoffLbl.setBounds(cRow.removeFromLeft(48));
            cutoffSlider.setBounds(cRow);
            rightPane.removeFromTop(8);

            auto sRow = rightPane.removeFromTop(26);
            slopeLbl.setBounds(sRow.removeFromLeft(48));
            slopeBox.setBounds(sRow);
            rightPane.removeFromTop(10);

            auto pRow = rightPane.removeFromTop(26);
            const int gap = 4;
            const int btnW = (pRow.getWidth() - gap * (presetButtons.size() - 1)) / std::max(1, presetButtons.size());
            for (int i = 0; i < presetButtons.size(); ++i)
            {
                presetButtons[i]->setBounds(pRow.removeFromLeft(btnW));
                if (i + 1 < presetButtons.size())
                    pRow.removeFromLeft(gap);
            }
        }
        else
        {
            // Stacked layout for narrow panes / floating window
            const int graphH = juce::jlimit(64, 120, area.getHeight() - 96);
            responseGraph.setBounds(area.removeFromTop(graphH));
            area.removeFromTop(8);

            auto cRow = area.removeFromTop(26);
            cutoffLbl.setBounds(cRow.removeFromLeft(48));
            cutoffSlider.setBounds(cRow);
            area.removeFromTop(6);

            auto sRow = area.removeFromTop(26);
            slopeLbl.setBounds(sRow.removeFromLeft(48));
            slopeBox.setBounds(sRow);
            area.removeFromTop(6);

            auto pRow = area.removeFromTop(24);
            const int gap = 4;
            const int btnW = (pRow.getWidth() - gap * (presetButtons.size() - 1)) / std::max(1, presetButtons.size());
            for (int i = 0; i < presetButtons.size(); ++i)
            {
                presetButtons[i]->setBounds(pRow.removeFromLeft(btnW));
                if (i + 1 < presetButtons.size())
                    pRow.removeFromLeft(gap);
            }
        }
    }

private:
    theme::BrassLookAndFeel lookAndFeel;
    HighPassFilterProcessor& processor;

    juce::Label titleLabel;
    juce::Label readoutLabel;
    juce::Label latencyLabel;
    juce::ToggleButton activeToggle;
    juce::Label cutoffLbl;
    juce::Slider cutoffSlider;
    juce::Label slopeLbl;
    juce::ComboBox slopeBox;
    juce::OwnedArray<juce::TextButton> presetButtons;
    HighPassResponseGraph responseGraph;

    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> activeAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> cutoffAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> slopeAtt;

    void updateVisualState()
    {
        const bool active = processor.isFilterActive();
        const float hz = processor.getCutoffHz();
        const int slope = processor.getSlopeDb();

        readoutLabel.setText(HighPassFilterProcessor::formatSummary(active, hz, slope),
                             juce::dontSendNotification);
        readoutLabel.setColour(juce::Label::textColourId, active ? theme::textPrimary : theme::textMuted);
        responseGraph.setFilterState(active, hz, slope);

        static constexpr std::array<float, 5> kPresets = { 80.0f, 100.0f, 130.0f, 180.0f, 300.0f };
        for (int i = 0; i < presetButtons.size(); ++i)
        {
            const bool match = active && std::abs(hz - kPresets[static_cast<size_t>(i)]) < 1.5f;
            presetButtons[i]->setColour(juce::TextButton::buttonColourId,
                                        match ? theme::accentAmber.withAlpha(0.28f) : theme::bgPanel);
            presetButtons[i]->setColour(juce::TextButton::textColourOffId,
                                        match ? theme::accentAmber : theme::textPrimary);
        }
    }

    void timerCallback() override
    {
        updateVisualState();
    }
};

} // namespace

// ============================================================================
// HighPassFilterProcessor DSP & State
// ============================================================================
juce::PluginDescription HighPassFilterProcessor::createPluginDescription()
{
    juce::PluginDescription d;
    d.name = kBuiltinName;
    d.descriptiveName = "BrassBoard Zero-Latency Butterworth High-Pass Filter (12 / 24 dB/oct)";
    d.pluginFormatName = kBuiltinFormatName;
    d.category = "Fx|Filter";
    d.manufacturerName = "BrassBoard";
    d.version = "1.0.0";
    d.fileOrIdentifier = kBuiltinIdentifier;
    d.uniqueId = 0x42424850; // 'BBHP'
    d.deprecatedUid = 0x42424850;
    d.isInstrument = false;
    d.numInputChannels = 2;
    d.numOutputChannels = 2;
    return d;
}

juce::AudioProcessorValueTreeState::ParameterLayout HighPassFilterProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;

    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("enabled", 1), "Filter Active", true));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("cutoff", 1), "Cutoff Hz",
        juce::NormalisableRange<float>(20.0f, 2000.0f, 1.0f, 0.30f), 100.0f));

    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("slope", 1), "Slope",
        juce::StringArray { "12 dB/oct (Butterworth)", "24 dB/oct (Butterworth)" },
        1));

    return { params.begin(), params.end() };
}

HighPassFilterProcessor::HighPassFilterProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "HighPassFilterState", createParameterLayout())
{
    activeParam = apvts.getRawParameterValue("enabled");
    cutoffParam = apvts.getRawParameterValue("cutoff");
    slopeParam  = apvts.getRawParameterValue("slope");
    setLatencySamples(0);
}

bool HighPassFilterProcessor::isFilterActive() const noexcept
{
    return activeParam == nullptr || activeParam->load(std::memory_order_relaxed) >= 0.5f;
}

float HighPassFilterProcessor::getCutoffHz() const noexcept
{
    return cutoffParam ? juce::jlimit(20.0f, 2000.0f, cutoffParam->load(std::memory_order_relaxed)) : 100.0f;
}

int HighPassFilterProcessor::getSlopeDb() const noexcept
{
    if (!slopeParam)
        return 24;
    return (slopeParam->load(std::memory_order_relaxed) < 0.5f) ? 12 : 24;
}

void HighPassFilterProcessor::setFilterActive(bool active)
{
    if (auto* p = apvts.getParameter("enabled"))
        p->setValueNotifyingHost(active ? 1.0f : 0.0f);
}

void HighPassFilterProcessor::setCutoffHz(float hz)
{
    if (auto* p = apvts.getParameter("cutoff"))
        p->setValueNotifyingHost(p->convertTo0to1(juce::jlimit(20.0f, 2000.0f, hz)));
}

void HighPassFilterProcessor::setSlopeDb(int slopeDb)
{
    if (auto* p = apvts.getParameter("slope"))
        p->setValueNotifyingHost(p->convertTo0to1(slopeDb == 12 ? 0.0f : 1.0f));
}

juce::String HighPassFilterProcessor::formatSummary(bool active, float cutoffHz, int slopeDb)
{
    if (!active)
        return "BYPASSED";
    return juce::String(std::round(cutoffHz), 0) + " Hz | " + juce::String(slopeDb == 12 ? 12 : 24) + " dB/oct";
}

bool HighPassFilterProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto outSet = layouts.getMainOutputChannelSet();
    if (outSet != juce::AudioChannelSet::mono() && outSet != juce::AudioChannelSet::stereo())
        return false;
    return layouts.getMainInputChannelSet() == outSet;
}

void HighPassFilterProcessor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate > 8000.0 ? sampleRate : 48000.0;
    maxBlockSamples = std::max(64, samplesPerBlock);
    setLatencySamples(0);

    dryScratch.setSize(2, maxBlockSamples, false, true, true);
    filter.prepare(currentSampleRate, maxBlockSamples);

    activeMixSmooth.reset(currentSampleRate, 0.005);
    activeMixSmooth.setCurrentAndTargetValue(isFilterActive() ? 1.0f : 0.0f);

    reset();
}

void HighPassFilterProcessor::reset()
{
    filter.reset();
    filter.updateIfNeeded(getCutoffHz(), getSlopeDb());
}

void HighPassFilterProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const int numCh = std::min(2, buffer.getNumChannels());
    const int n = std::min(buffer.getNumSamples(), maxBlockSamples);
    if (numCh <= 0 || n <= 0)
        return;

    const bool active = isFilterActive();
    activeMixSmooth.setTargetValue(active ? 1.0f : 0.0f);

    // If fully bypassed and settled, pass audio untouched
    if (!active && !activeMixSmooth.isSmoothing() && activeMixSmooth.getCurrentValue() <= 1e-6f)
        return;

    const bool needCrossfade = activeMixSmooth.isSmoothing();
    if (needCrossfade)
    {
        for (int ch = 0; ch < numCh; ++ch)
            dryScratch.copyFrom(ch, 0, buffer, ch, 0, n);
    }

    filter.processInPlace(buffer, numCh, n, getCutoffHz(), getSlopeDb());

    if (needCrossfade)
    {
        auto* outL = buffer.getWritePointer(0);
        auto* outR = (numCh > 1) ? buffer.getWritePointer(1) : nullptr;
        const auto* dryL = dryScratch.getReadPointer(0);
        const auto* dryR = (numCh > 1) ? dryScratch.getReadPointer(1) : nullptr;

        for (int i = 0; i < n; ++i)
        {
            const float m = activeMixSmooth.getNextValue();
            outL[i] = dryL[i] * (1.0f - m) + outL[i] * m;
            if (outR != nullptr && dryR != nullptr)
                outR[i] = dryR[i] * (1.0f - m) + outR[i] * m;
        }
    }
}

juce::AudioProcessorEditor* HighPassFilterProcessor::createEditor()
{
    return new HighPassFilterEditor(*this);
}

void HighPassFilterProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    if (auto xml = state.createXml())
        copyXmlToBinary(*xml, destData);
}

void HighPassFilterProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary(data, sizeInBytes))
    {
        if (xml->hasTagName(apvts.state.getType()))
            apvts.replaceState(juce::ValueTree::fromXml(*xml));
    }
}

} // namespace brassboard
