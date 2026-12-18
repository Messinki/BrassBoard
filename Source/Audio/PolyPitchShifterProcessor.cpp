#include "Audio/PolyPitchShifterProcessor.h"
#include "UI/Theme.h"
#include <algorithm>
#include <cmath>

namespace brassboard {

namespace {

class PolyPitchShifterEditor : public juce::AudioProcessorEditor,
                               private juce::Timer
{
public:
    static constexpr std::array<float, 13> kStagePresets = {
        -24.0f, -12.0f, -7.0f, -5.0f, -4.0f, -3.0f, 0.0f, 3.0f, 4.0f, 5.0f, 7.0f, 12.0f, 24.0f
    };
    static constexpr std::array<const char*, 13> kStagePresetNames = {
        "-24", "-12", "-7", "-5", "-4", "-3", "0", "+3", "+4", "+5", "+7", "+12", "+24"
    };

    explicit PolyPitchShifterEditor(PolyPitchShifterProcessor& p)
        : AudioProcessorEditor(&p), processor(p)
    {
        setLookAndFeel(&lookAndFeel);
        setResizable(true, true);

        titleLabel.setText("POLY PITCH SHIFTER", juce::dontSendNotification);
        titleLabel.setFont(theme::makeFont(14.0f, true));
        titleLabel.setColour(juce::Label::textColourId, theme::accentBrass);
        addAndMakeVisible(titleLabel);

        readoutLabel.setFont(theme::makeFont(16.0f, true, true));
        readoutLabel.setColour(juce::Label::textColourId, theme::textPrimary);
        readoutLabel.setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(readoutLabel);

        latencyLabel.setFont(theme::makeFont(10.5f, true, true));
        latencyLabel.setColour(juce::Label::textColourId, theme::accentCyan);
        latencyLabel.setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(latencyLabel);

        // 1-click Stage Interval Presets (octaves, 5ths, 4ths, 3rds, unison)
        for (size_t i = 0; i < kStagePresets.size(); ++i)
        {
            auto* btn = presetButtons.add(new juce::TextButton(kStagePresetNames[i]));
            const float semi = kStagePresets[i];
            btn->onClick = [this, semi]()
            {
                if (auto* param = processor.getAPVTS().getParameter("semitones"))
                    param->setValueNotifyingHost(param->convertTo0to1(semi));
            };
            addAndMakeVisible(btn);
        }

        auto setupSlider = [this](juce::Label& lbl, const juce::String& text, juce::Slider& s, const juce::String& suffix)
        {
            lbl.setText(text, juce::dontSendNotification);
            lbl.setFont(theme::makeFont(11.5f, true));
            lbl.setColour(juce::Label::textColourId, theme::textSecondary);
            addAndMakeVisible(lbl);

            s.setSliderStyle(juce::Slider::LinearHorizontal);
            s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 60, 22);
            s.setTextValueSuffix(suffix);
            addAndMakeVisible(s);
        };

        setupSlider(semiLbl,   "Pitch Shift",   semiSlider,   " st");
        setupSlider(fineLbl,   "Fine Tune",     fineSlider,   " ct");
        setupSlider(spreadLbl, "Stereo Spread", spreadSlider, " ct");
        setupSlider(toneLbl,   "Tone (LPF)",    toneSlider,   " Hz");
        setupSlider(mixLbl,    "Mix (Wet)",     mixSlider,    " %");

        snapToggle.setButtonText("Snap Semitones");
        snapToggle.setTooltip("Snap to integer semitones (turn OFF for smooth Expression Pedal Whammy glides)");
        addAndMakeVisible(snapToggle);

        modeLbl.setText("Stage Mode", juce::dontSendNotification);
        modeLbl.setFont(theme::makeFont(11.5f, true));
        modeLbl.setColour(juce::Label::textColourId, theme::textSecondary);
        addAndMakeVisible(modeLbl);

        modeBox.addItem("Fast (Stage ~12 ms)", 1);
        modeBox.addItem("Balanced (~19 ms)", 2);
        modeBox.addItem("Smooth (Poly ~30 ms)", 3);
        addAndMakeVisible(modeBox);

        auto& vts = processor.getAPVTS();
        semiAtt   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(vts, "semitones", semiSlider);
        fineAtt   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(vts, "fine", fineSlider);
        spreadAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(vts, "spread", spreadSlider);
        toneAtt   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(vts, "tone", toneSlider);
        mixAtt    = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(vts, "mix", mixSlider);
        snapAtt   = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(vts, "snap", snapToggle);
        modeAtt   = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(vts, "mode", modeBox);

        updateReadout();
        setSize(580, 250);
        startTimerHz(15);
    }

    ~PolyPitchShifterEditor() override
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

        auto head = area.removeFromTop(24);
        titleLabel.setBounds(head.removeFromLeft(175));
        readoutLabel.setBounds(head);

        auto sub = area.removeFromTop(16);
        latencyLabel.setBounds(sub);
        area.removeFromTop(6);

        // Quick preset buttons row (all 13 stage intervals)
        auto pRow = area.removeFromTop(26);
        const int count = presetButtons.size();
        const int gap = 3;
        const int btnW = std::max(24, (pRow.getWidth() - gap * (count - 1)) / std::max(1, count));
        for (int i = 0; i < count; ++i)
        {
            const int w = (i + 1 == count) ? pRow.getWidth() : btnW;
            presetButtons[i]->setBounds(pRow.removeFromLeft(w));
            if (i + 1 < count)
                pRow.removeFromLeft(gap);
        }
        area.removeFromTop(10);

        auto layoutRow = [](juce::Rectangle<int>& col, juce::Label& lbl, juce::Component& comp, int lblW)
        {
            auto r = col.removeFromTop(26);
            lbl.setBounds(r.removeFromLeft(lblW));
            comp.setBounds(r);
            col.removeFromTop(7);
        };

        if (area.getWidth() >= 520)
        {
            // Wide docked layout: clean 2-column studio grid!
            const int colGap = 16;
            const int halfW = (area.getWidth() - colGap) / 2;
            auto leftCol = area.removeFromLeft(halfW);
            area.removeFromLeft(colGap);
            auto rightCol = area;

            layoutRow(leftCol, semiLbl, semiSlider, 78);
            layoutRow(leftCol, fineLbl, fineSlider, 78);
            auto modeRow = leftCol.removeFromTop(26);
            modeLbl.setBounds(modeRow.removeFromLeft(78));
            modeBox.setBounds(modeRow);
            leftCol.removeFromTop(6);
            auto snapRow = leftCol.removeFromTop(22);
            snapRow.removeFromLeft(78);
            snapToggle.setBounds(snapRow);

            layoutRow(rightCol, spreadLbl, spreadSlider, 88);
            layoutRow(rightCol, toneLbl, toneSlider, 88);
            layoutRow(rightCol, mixLbl, mixSlider, 88);
        }
        else
        {
            // Narrow layout (e.g. compact floating window)
            layoutRow(area, semiLbl, semiSlider, 92);
            layoutRow(area, fineLbl, fineSlider, 92);
            layoutRow(area, spreadLbl, spreadSlider, 92);
            layoutRow(area, toneLbl, toneSlider, 92);
            layoutRow(area, mixLbl, mixSlider, 92);

            auto bottom = area.removeFromTop(26);
            modeLbl.setBounds(bottom.removeFromLeft(92));
            snapToggle.setBounds(bottom.removeFromRight(124));
            bottom.removeFromRight(6);
            modeBox.setBounds(bottom);
        }
    }

private:
    theme::BrassLookAndFeel lookAndFeel;
    PolyPitchShifterProcessor& processor;

    juce::Label titleLabel;
    juce::Label readoutLabel;
    juce::Label latencyLabel;
    juce::OwnedArray<juce::TextButton> presetButtons;

    juce::Label semiLbl, fineLbl, spreadLbl, toneLbl, mixLbl, modeLbl;
    juce::Slider semiSlider, fineSlider, spreadSlider, toneSlider, mixSlider;
    juce::ToggleButton snapToggle;
    juce::ComboBox modeBox;

    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> semiAtt, fineAtt, spreadAtt, toneAtt, mixAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> snapAtt;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeAtt;

    void updateReadout()
    {
        const float semi = processor.getCurrentSemitones();
        readoutLabel.setText(PolyPitchShifterProcessor::formatPitchSummary(semi, false),
                             juce::dontSendNotification);

        latencyLabel.setText("Polyphonic WSOLA  |  Latency: ~" +
                             juce::String(processor.getEstimatedLatencyMs(), 1) + " ms",
                             juce::dontSendNotification);

        for (size_t i = 0; i < kStagePresets.size(); ++i)
        {
            const bool active = std::abs(semi - kStagePresets[i]) < 0.2f;
            presetButtons[static_cast<int>(i)]->setColour(juce::TextButton::buttonColourId,
                                                          active ? theme::accentCyan.withAlpha(0.28f) : theme::bgPanel);
            presetButtons[static_cast<int>(i)]->setColour(juce::TextButton::textColourOffId,
                                                          active ? theme::accentCyan : theme::textPrimary);
        }
    }

    void timerCallback() override
    {
        updateReadout();
    }
};

} // namespace

juce::PluginDescription PolyPitchShifterProcessor::createPluginDescription()
{
    juce::PluginDescription d;
    d.name = kBuiltinName;
    d.descriptiveName = "BrassBoard Poly Pitch Shifter (Low-Latency Stage Octave / Harmonizer / Whammy)";
    d.pluginFormatName = kBuiltinFormatName;
    d.category = "Fx|Pitch";
    d.manufacturerName = "BrassBoard";
    d.version = "1.0.0";
    d.fileOrIdentifier = kBuiltinIdentifier;
    d.uniqueId = 0x42425053; // 'BBPS'
    d.deprecatedUid = 0x42425053;
    d.isInstrument = false;
    d.numInputChannels = 2;
    d.numOutputChannels = 2;
    return d;
}

juce::AudioProcessorValueTreeState::ParameterLayout PolyPitchShifterProcessor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("semitones", 1), "Semitones",
        juce::NormalisableRange<float>(-24.0f, 24.0f, 0.01f), -12.0f));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("fine", 1), "Fine Cents",
        juce::NormalisableRange<float>(-100.0f, 100.0f, 0.5f), 0.0f));

    params.push_back(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID("snap", 1), "Snap Semitones", false));

    params.push_back(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID("mode", 1), "Stage Mode",
        juce::StringArray { "Fast (Stage ~12ms)", "Balanced (~19ms)", "Smooth (Poly ~30ms)" },
        1));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("spread", 1), "Stereo Spread",
        juce::NormalisableRange<float>(0.0f, 30.0f, 0.5f), 0.0f));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("tone", 1), "Tone",
        juce::NormalisableRange<float>(1500.0f, 20000.0f, 10.0f, 0.35f), 16000.0f));

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID("mix", 1), "Mix",
        juce::NormalisableRange<float>(0.0f, 100.0f, 0.5f), 100.0f));

    return { params.begin(), params.end() };
}

PolyPitchShifterProcessor::PolyPitchShifterProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "PolyPitchState", createParameterLayout())
{
    semitonesParam = apvts.getRawParameterValue("semitones");
    fineParam      = apvts.getRawParameterValue("fine");
    snapParam      = apvts.getRawParameterValue("snap");
    modeParam      = apvts.getRawParameterValue("mode");
    spreadParam    = apvts.getRawParameterValue("spread");
    toneParam      = apvts.getRawParameterValue("tone");
    mixParam       = apvts.getRawParameterValue("mix");

    configureLatencyMode(1);
}

void PolyPitchShifterProcessor::BiquadLPF::setButterworthLPF(double sampleRate, double cutoffHz) noexcept
{
    const double sr = std::max(8000.0, sampleRate);
    const double fc = juce::jlimit(20.0, sr * 0.46, cutoffHz);
    const double w0 = 2.0 * juce::MathConstants<double>::pi * fc / sr;
    const double cosW = std::cos(w0);
    const double sinW = std::sin(w0);
    const double alpha = sinW / std::sqrt(2.0); // Q = 1/sqrt(2) Butterworth
    const double a0 = 1.0 + alpha;

    b0 = static_cast<float>(((1.0 - cosW) * 0.5) / a0);
    b1 = static_cast<float>((1.0 - cosW) / a0);
    b2 = b0;
    a1 = static_cast<float>((-2.0 * cosW) / a0);
    a2 = static_cast<float>((1.0 - alpha) / a0);
}

void PolyPitchShifterProcessor::configureLatencyMode(int modeIdx) noexcept
{
    activeModeIndex = juce::jlimit(0, 2, modeIdx);
    const double sr = std::max(8000.0, currentSampleRate);

    double winSec = 0.026;
    double searchSec = 0.0065;
    double corrSec = 0.006;

    if (activeModeIndex == 0)
    {
        // Fast stage mode: ~12 ms average latency, tight trumpet attack
        winSec = 0.015;
        searchSec = 0.0045;
        corrSec = 0.004;
    }
    else if (activeModeIndex == 2)
    {
        // Smooth polyphonic / shimmer mode: ~30 ms average latency
        winSec = 0.044;
        searchSec = 0.0085;
        corrSec = 0.008;
    }

    windowSamples     = static_cast<float>(juce::jlimit(256.0, 8192.0, std::round(winSec * sr)));
    searchHalfSamples = juce::jlimit(64, 2048, static_cast<int>(std::round(searchSec * sr)));
    corrLengthSamples = juce::jlimit(64, 2048, static_cast<int>(std::round(corrSec * sr)));

    const int avgLatencySamples = static_cast<int>(std::round(windowSamples * 0.5f + static_cast<float>(searchHalfSamples) + 16.0f));
    setLatencySamples(avgLatencySamples);
}

double PolyPitchShifterProcessor::getEstimatedLatencyMs() const noexcept
{
    const double sr = std::max(8000.0, currentSampleRate);
    return (static_cast<double>(getLatencySamples()) / sr) * 1000.0;
}

float PolyPitchShifterProcessor::getCurrentSemitones() const noexcept
{
    float semi = semitonesParam ? semitonesParam->load(std::memory_order_relaxed) : -12.0f;
    const bool snap = snapParam && (snapParam->load(std::memory_order_relaxed) >= 0.5f);
    return snap ? std::round(semi) : semi;
}

int PolyPitchShifterProcessor::getCurrentModeIndex() const noexcept
{
    if (!modeParam)
        return 1;
    return juce::jlimit(0, 2, static_cast<int>(std::round(modeParam->load(std::memory_order_relaxed))));
}

void PolyPitchShifterProcessor::setSemitones(float semi)
{
    if (auto* param = apvts.getParameter("semitones"))
        param->setValueNotifyingHost(param->convertTo0to1(juce::jlimit(-24.0f, 24.0f, semi)));
}

void PolyPitchShifterProcessor::setModeIndex(int modeIdx)
{
    if (auto* param = apvts.getParameter("mode"))
        param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(juce::jlimit(0, 2, modeIdx))));
}

juce::String PolyPitchShifterProcessor::formatPitchSummary(float semitones, bool shortForm)
{
    const float rounded = std::round(semitones);
    const bool nearInt = (std::abs(semitones - rounded) < 0.08f);
    const float disp = nearInt ? rounded : semitones;
    const juce::String sign = (disp > 0.05f) ? "+" : "";
    const juce::String numStr = sign + juce::String(disp, nearInt ? 0 : 1) + " st";

    if (shortForm)
        return numStr;

    juce::String name;
    if (!nearInt)
    {
        name = "Glide";
    }
    else
    {
        switch (static_cast<int>(rounded))
        {
            case -24: name = "2 Oct Down"; break;
            case -12: name = "Octave Down"; break;
            case  -7: name = "5th Down"; break;
            case  -5: name = "4th Down"; break;
            case  -4: name = "Maj 3rd Down"; break;
            case  -3: name = "Min 3rd Down"; break;
            case   0: name = "Unison"; break;
            case   3: name = "Min 3rd"; break;
            case   4: name = "Maj 3rd"; break;
            case   5: name = "4th Up"; break;
            case   7: name = "5th Up"; break;
            case  12: name = "Octave Up"; break;
            case  24: name = "2 Oct Up"; break;
            default:  break;
        }
    }

    return name.isNotEmpty() ? (numStr + " (" + name + ")") : numStr;
}

bool PolyPitchShifterProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto outSet = layouts.getMainOutputChannelSet();
    if (outSet != juce::AudioChannelSet::mono() && outSet != juce::AudioChannelSet::stereo())
        return false;
    return layouts.getMainInputChannelSet() == outSet;
}

void PolyPitchShifterProcessor::prepareToPlay(double sampleRate, int)
{
    currentSampleRate = sampleRate > 8000.0 ? sampleRate : 48000.0;
    configureLatencyMode(static_cast<int>(std::round(modeParam->load(std::memory_order_relaxed))));

    semiSmoothL.reset(currentSampleRate, 0.010);
    semiSmoothR.reset(currentSampleRate, 0.010);
    mixSmooth.reset(currentSampleRate, 0.008);
    unisonBypassSmooth.reset(currentSampleRate, 0.008);

    reset();
}

void PolyPitchShifterProcessor::reset()
{
    ringL.fill(0.0f);
    ringR.fill(0.0f);
    ringMono.fill(0.0f);
    dryDelayL.fill(0.0f);
    dryDelayR.fill(0.0f);
    writePos = 0;

    const float initDelay = windowSamples * 0.5f + static_cast<float>(searchHalfSamples) + 16.0f;
    voiceL.phase = 0.0f;
    voiceL.delay[0] = initDelay;
    voiceL.delay[1] = initDelay;
    voiceR = voiceL;

    const float semi = semitonesParam->load(std::memory_order_relaxed);
    const float fine = fineParam->load(std::memory_order_relaxed);
    const float spread = spreadParam->load(std::memory_order_relaxed);
    const bool snap = snapParam->load(std::memory_order_relaxed) >= 0.5f;
    const float baseSemi = (snap ? std::round(semi) : semi) + fine * 0.01f;

    semiSmoothL.setCurrentAndTargetValue(baseSemi - spread * 0.005f);
    semiSmoothR.setCurrentAndTargetValue(baseSemi + spread * 0.005f);
    mixSmooth.setCurrentAndTargetValue(mixParam->load(std::memory_order_relaxed) * 0.01f);
    unisonBypassSmooth.setCurrentAndTargetValue((std::abs(baseSemi) < 0.01f && spread < 0.05f) ? 1.0f : 0.0f);

    aaFilterL.reset();
    aaFilterR.reset();
    toneFilterL.reset();
    toneFilterR.reset();
    lastAaCutoff = -1.0f;
    lastToneCutoff = -1.0f;
}

inline float PolyPitchShifterProcessor::readCubic(const float* buf, float readPos) noexcept
{
    const float floored = std::floor(readPos);
    const float t = readPos - floored;
    const int i1 = static_cast<int>(floored) & kRingMask;

    const float y0 = buf[(i1 - 1) & kRingMask];
    const float y1 = buf[i1];
    const float y2 = buf[(i1 + 1) & kRingMask];
    const float y3 = buf[(i1 + 2) & kRingMask];

    const float c0 = y1;
    const float c1 = 0.5f * (y2 - y0);
    const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
    const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
    return ((c3 * t + c2) * t + c1) * t + c0;
}

void PolyPitchShifterProcessor::resetTapWithWsola(VoiceState& voice,
                                                  int resetTap,
                                                  int activeTap,
                                                  float ratio,
                                                  const float* searchBuf) noexcept
{
    const float targetDelay = (ratio >= 1.0f)
        ? (windowSamples + static_cast<float>(searchHalfSamples) + 16.0f)
        : (static_cast<float>(searchHalfSamples) + 16.0f);

    const float activeDelay = voice.delay[activeTap];
    const float activeFloor = std::floor(activeDelay);
    const float activeFrac = activeDelay - activeFloor;
    const int refBase = (writePos - static_cast<int>(activeFloor)) & kRingMask;

    // Quick energy check on reference template (subsampled by 4 for ultra-low CPU)
    constexpr int coarseStride = 4;
    float refEnergy = 0.0f;
    for (int m = 0; m < corrLengthSamples; m += coarseStride)
    {
        const float s = searchBuf[(refBase - m) & kRingMask];
        refEnergy += s * s;
    }

    if (refEnergy < 1e-8f)
    {
        voice.delay[resetTap] = targetDelay;
        return;
    }

    const int baseTargetInt = static_cast<int>(std::round(targetDelay));
    int bestCoarseDelta = 0;
    float bestCoarseScore = -1e30f;

    // 1. Coarse normalized cross-correlation search across [-S, +S]
    for (int delta = -searchHalfSamples; delta <= searchHalfSamples; delta += coarseStride)
    {
        const int candDelay = baseTargetInt + delta;
        const int candBase = (writePos - candDelay) & kRingMask;
        float dot = 0.0f;
        float candEnergy = 0.0f;

        for (int m = 0; m < corrLengthSamples; m += coarseStride)
        {
            const float a = searchBuf[(refBase - m) & kRingMask];
            const float b = searchBuf[(candBase - m) & kRingMask];
            dot += a * b;
            candEnergy += b * b;
        }

        const float score = dot / std::sqrt(candEnergy + 1e-10f);
        if (score > bestCoarseScore)
        {
            bestCoarseScore = score;
            bestCoarseDelta = delta;
        }
    }

    // 2. Fine refinement around bestCoarseDelta (±3 samples at stride 2)
    int bestDelta = bestCoarseDelta;
    float bestScore = -1e30f;
    const int fineLo = std::max(-searchHalfSamples, bestCoarseDelta - 3);
    const int fineHi = std::min(searchHalfSamples, bestCoarseDelta + 3);

    for (int delta = fineLo; delta <= fineHi; ++delta)
    {
        const int candDelay = baseTargetInt + delta;
        const int candBase = (writePos - candDelay) & kRingMask;
        float dot = 0.0f;
        float candEnergy = 0.0f;

        for (int m = 0; m < corrLengthSamples; m += 2)
        {
            const float a = searchBuf[(refBase - m) & kRingMask];
            const float b = searchBuf[(candBase - m) & kRingMask];
            dot += a * b;
            candEnergy += b * b;
        }

        const float score = dot / std::sqrt(candEnergy + 1e-10f);
        if (score > bestScore)
        {
            bestScore = score;
            bestDelta = delta;
        }
    }

    const float maxSafe = static_cast<float>(kRingSize - corrLengthSamples - 64);
    const float chosen = static_cast<float>(baseTargetInt + bestDelta) + activeFrac;
    voice.delay[resetTap] = juce::jlimit(12.0f, maxSafe, chosen);
}

void PolyPitchShifterProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const int numCh = buffer.getNumChannels();
    const int numSamples = buffer.getNumSamples();
    if (numCh <= 0 || numSamples <= 0)
        return;

    // Check if user changed Latency/Stage Mode
    const int desiredMode = juce::jlimit(0, 2, static_cast<int>(std::round(modeParam->load(std::memory_order_relaxed))));
    if (desiredMode != activeModeIndex)
        configureLatencyMode(desiredMode);

    const float rawSemi = semitonesParam->load(std::memory_order_relaxed);
    const bool snap = snapParam->load(std::memory_order_relaxed) >= 0.5f;
    const float fine = fineParam->load(std::memory_order_relaxed);
    const float spread = spreadParam->load(std::memory_order_relaxed);
    const float toneHz = toneParam->load(std::memory_order_relaxed);
    const float mix = mixParam->load(std::memory_order_relaxed) * 0.01f;

    const float baseSemi = (snap ? std::round(rawSemi) : rawSemi) + fine * 0.01f;
    const bool stereoSpreadActive = (spread >= 0.05f);

    semiSmoothL.setTargetValue(baseSemi - spread * 0.005f);
    semiSmoothR.setTargetValue(baseSemi + spread * 0.005f);
    mixSmooth.setTargetValue(mix);
    unisonBypassSmooth.setTargetValue((std::abs(baseSemi) < 0.01f && !stereoSpreadActive) ? 1.0f : 0.0f);

    // Update output Tone LPF if cutoff changed noticeably
    const bool useToneFilter = (toneHz < 19500.0f);
    if (useToneFilter && std::abs(toneHz - lastToneCutoff) > 15.0f)
    {
        toneFilterL.setButterworthLPF(currentSampleRate, toneHz);
        toneFilterR.setButterworthLPF(currentSampleRate, toneHz);
        lastToneCutoff = toneHz;
    }

    // Update anti-aliasing pre-filter for upward pitch shifts (prevents harsh Nyquist foldback!)
    const float maxTargetRatio = std::pow(2.0f, std::max(semiSmoothL.getTargetValue(), semiSmoothR.getTargetValue()) / 12.0f);
    const bool useAaFilter = (maxTargetRatio > 1.05f);
    if (useAaFilter)
    {
        const float targetAaCutoff = static_cast<float>(juce::jlimit(2500.0, currentSampleRate * 0.45,
                                                                     (0.42 * currentSampleRate) / static_cast<double>(maxTargetRatio)));
        if (lastAaCutoff < 0.0f || std::abs(targetAaCutoff - lastAaCutoff) > 60.0f)
        {
            aaFilterL.setButterworthLPF(currentSampleRate, targetAaCutoff);
            aaFilterR.setButterworthLPF(currentSampleRate, targetAaCutoff);
            lastAaCutoff = targetAaCutoff;
        }
    }

    auto* chL = buffer.getWritePointer(0);
    auto* chR = (numCh > 1) ? buffer.getWritePointer(1) : nullptr;

    const float invWindow = 1.0f / windowSamples;
    const float maxSafeDelay = static_cast<float>(kRingSize - corrLengthSamples - 64);
    const int nominalLatency = juce::jlimit(4, kRingSize - 16, getLatencySamples());

    auto advanceVoice = [&](VoiceState& v, float ratio, const float* searchBuf) noexcept
    {
        const float deltaDelay = 1.0f - ratio;
        const float phaseInc = std::abs(deltaDelay) * invWindow;

        v.delay[0] += deltaDelay;
        v.delay[1] += deltaDelay;

        const float prevPhase = v.phase;
        v.phase += phaseInc;

        if (v.phase >= 1.0f)
        {
            v.phase -= std::floor(v.phase);
            resetTapWithWsola(v, 0, 1, ratio, searchBuf);
        }
        else if (prevPhase < 0.5f && v.phase >= 0.5f)
        {
            resetTapWithWsola(v, 1, 0, ratio, searchBuf);
        }

        // Guard against extreme rapid Whammy sweeps hitting write head
        if (v.delay[0] < 4.0f || v.delay[0] > maxSafeDelay)
            v.delay[0] = juce::jlimit(4.0f, maxSafeDelay, v.delay[0]);
        if (v.delay[1] < 4.0f || v.delay[1] > maxSafeDelay)
            v.delay[1] = juce::jlimit(4.0f, maxSafeDelay, v.delay[1]);
    };

    for (int i = 0; i < numSamples; ++i)
    {
        const float inL = chL[i];
        const float inR = (chR != nullptr) ? chR[i] : inL;

        // Store unfiltered dry in latency-aligned line (used when Mix < 100% or exact Unison 0.0 st)
        dryDelayL[static_cast<size_t>(writePos)] = inL;
        dryDelayR[static_cast<size_t>(writePos)] = inR;

        // Pre-filter for upward shift anti-aliasing
        const float preL = useAaFilter ? aaFilterL.process(inL) : inL;
        const float preR = useAaFilter ? aaFilterR.process(inR) : inR;

        ringL[static_cast<size_t>(writePos)] = preL;
        ringR[static_cast<size_t>(writePos)] = preR;
        ringMono[static_cast<size_t>(writePos)] = 0.5f * (preL + preR);

        const float semiL = semiSmoothL.getNextValue();
        const float semiR = semiSmoothR.getNextValue();
        const float ratioL = juce::jlimit(0.25f, 4.0f, std::pow(2.0f, semiL / 12.0f));
        const float ratioR = stereoSpreadActive
            ? juce::jlimit(0.25f, 4.0f, std::pow(2.0f, semiR / 12.0f))
            : ratioL;

        float wetL = 0.0f;
        float wetR = 0.0f;

        if (!stereoSpreadActive)
        {
            // Phase-locked stereo: single mono-sum WSOLA drives both L & R identically!
            advanceVoice(voiceL, ratioL, ringMono.data());
            voiceR = voiceL;

            const float s0 = std::sin(juce::MathConstants<float>::pi * voiceL.phase);
            const float g0 = s0 * s0;
            const float g1 = 1.0f - g0;

            const float p0 = static_cast<float>(writePos) - voiceL.delay[0];
            const float p1 = static_cast<float>(writePos) - voiceL.delay[1];

            wetL = g0 * readCubic(ringL.data(), p0) + g1 * readCubic(ringL.data(), p1);
            wetR = g0 * readCubic(ringR.data(), p0) + g1 * readCubic(ringR.data(), p1);
        }
        else
        {
            // Eventide MicroPitch stereo spread: independent slightly detuned L & R voices!
            advanceVoice(voiceL, ratioL, ringL.data());
            advanceVoice(voiceR, ratioR, ringR.data());

            const float sL = std::sin(juce::MathConstants<float>::pi * voiceL.phase);
            const float gL0 = sL * sL;
            const float gL1 = 1.0f - gL0;

            const float sR = std::sin(juce::MathConstants<float>::pi * voiceR.phase);
            const float gR0 = sR * sR;
            const float gR1 = 1.0f - gR0;

            wetL = gL0 * readCubic(ringL.data(), static_cast<float>(writePos) - voiceL.delay[0])
                 + gL1 * readCubic(ringL.data(), static_cast<float>(writePos) - voiceL.delay[1]);
            wetR = gR0 * readCubic(ringR.data(), static_cast<float>(writePos) - voiceR.delay[0])
                 + gR1 * readCubic(ringR.data(), static_cast<float>(writePos) - voiceR.delay[1]);
        }

        // Crossfade cleanly to latency-aligned single-tap unison when shift == 0.00 st & spread == 0
        const int dryIdx = (writePos - nominalLatency) & kRingMask;
        const float alignedDryL = dryDelayL[static_cast<size_t>(dryIdx)];
        const float alignedDryR = dryDelayR[static_cast<size_t>(dryIdx)];

        const float uni = unisonBypassSmooth.getNextValue();
        if (uni > 0.0f)
        {
            wetL += (alignedDryL - wetL) * uni;
            wetR += (alignedDryR - wetR) * uni;
        }

        if (useToneFilter)
        {
            wetL = toneFilterL.process(wetL);
            wetR = toneFilterR.process(wetR);
        }

        const float m = mixSmooth.getNextValue();
        chL[i] = alignedDryL * (1.0f - m) + wetL * m;
        if (chR != nullptr)
            chR[i] = alignedDryR * (1.0f - m) + wetR * m;

        writePos = (writePos + 1) & kRingMask;
    }
}

juce::AudioProcessorEditor* PolyPitchShifterProcessor::createEditor()
{
    return new PolyPitchShifterEditor(*this);
}

void PolyPitchShifterProcessor::getStateInformation(juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    if (auto xml = state.createXml())
        copyXmlToBinary(*xml, destData);
}

void PolyPitchShifterProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary(data, sizeInBytes))
    {
        if (xml->hasTagName(apvts.state.getType()))
            apvts.replaceState(juce::ValueTree::fromXml(*xml));
    }
}

} // namespace brassboard
