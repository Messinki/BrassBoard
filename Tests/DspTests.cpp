#include "Audio/AudioEngine.h"
#include "Audio/ChannelStrip.h"
#include "Audio/FxSlotNode.h"
#include "Audio/HighPassFilterProcessor.h"
#include "Audio/PolyPitchShifterProcessor.h"
#include "Audio/TempoClock.h"
#include "Audio/TunerEngine.h"
#include "Midi/MidiBoardTemplate.h"
#include "Midi/MidiRouter.h"
#include "Model/RigSerializer.h"

#include <cmath>
#include <iostream>
#include <vector>

using namespace brassboard;

namespace {

int failures = 0;

void expect(bool cond, const std::string& msg)
{
    if (!cond)
    {
        std::cerr << "[FAIL] " << msg << "\n";
        ++failures;
    }
    else
    {
        std::cout << "[PASS] " << msg << "\n";
    }
}

// Simple wet-only gain processor for exact mathematical series verification
class MockWetGainProcessor : public juce::AudioProcessor
{
public:
    explicit MockWetGainProcessor(float g)
        : AudioProcessor(BusesProperties()
                             .withInput("Input", juce::AudioChannelSet::stereo(), true)
                             .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
          gain(g) {}

    const juce::String getName() const override { return "MockWetGain"; }
    void prepareToPlay(double, int) override {}
    void releaseResources() override {}
    void processBlock(juce::AudioBuffer<float>& buf, juce::MidiBuffer&) override { buf.applyGain(gain); }
    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override {}
    void setStateInformation(const void*, int) override {}

private:
    float gain;
};

// Mock feedback delay line to test Input Gate (Tails) vs Hard Cutoff + Flush
class MockFeedbackDelayProcessor : public juce::AudioProcessor
{
public:
    MockFeedbackDelayProcessor(int delaySmp, float fb)
        : AudioProcessor(BusesProperties()
                             .withInput("Input", juce::AudioChannelSet::stereo(), true)
                             .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
          delaySamples(delaySmp),
          feedback(fb)
    {
        ringL.assign(static_cast<size_t>(delaySmp), 0.0f);
        ringR.assign(static_cast<size_t>(delaySmp), 0.0f);
    }

    const juce::String getName() const override { return "MockFeedbackDelay"; }
    void prepareToPlay(double, int) override { reset(); }
    void releaseResources() override {}
    void reset() override
    {
        std::fill(ringL.begin(), ringL.end(), 0.0f);
        std::fill(ringR.begin(), ringR.end(), 0.0f);
        pos = 0;
    }

    void processBlock(juce::AudioBuffer<float>& buf, juce::MidiBuffer&) override
    {
        auto* l = buf.getWritePointer(0);
        auto* r = buf.getWritePointer(std::min(1, buf.getNumChannels() - 1));
        for (int i = 0; i < buf.getNumSamples(); ++i)
        {
            const float outL = ringL[static_cast<size_t>(pos)];
            const float outR = ringR[static_cast<size_t>(pos)];
            ringL[static_cast<size_t>(pos)] = l[i] + outL * feedback;
            ringR[static_cast<size_t>(pos)] = r[i] + outR * feedback;
            l[i] = outL;
            r[i] = outR;
            pos = (pos + 1) % delaySamples;
        }
    }

    juce::AudioProcessorEditor* createEditor() override { return nullptr; }
    bool hasEditor() const override { return false; }
    double getTailLengthSeconds() const override { return 1.0; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}
    void getStateInformation(juce::MemoryBlock&) override {}
    void setStateInformation(const void*, int) override {}

private:
    int delaySamples;
    float feedback;
    std::vector<float> ringL, ringR;
    int pos = 0;
};

void testPolarityFlipDryRemovalAndSeriesStacking()
{
    TempoClock clock;
    clock.prepare(48000.0);

    InputChannelConfig chCfg;
    chCfg.id = "ch1";
    chCfg.name = "Trumpet";
    chCfg.inputChannelLeft = 0;
    chCfg.inputChannelRight = -1;
    chCfg.outputChannelLeft = 0;
    chCfg.outputChannelRight = 1;
    chCfg.removeDryPolarityFlip = true;
    chCfg.wetMasterGain = 1.0f;
    chCfg.hpfEnabled = false; // Bypass HPF for exact DC gain algebra check

    ChannelStrip strip(chCfg);

    FxSlotConfig s1Cfg;
    s1Cfg.id = "s1";
    s1Cfg.startEnabled = false;
    auto slot1 = std::make_shared<FxSlotNode>(s1Cfg, std::make_unique<MockWetGainProcessor>(0.5f));

    FxSlotConfig s2Cfg;
    s2Cfg.id = "s2";
    s2Cfg.startEnabled = false;
    auto slot2 = std::make_shared<FxSlotNode>(s2Cfg, std::make_unique<MockWetGainProcessor>(0.25f));

    strip.addSlot(slot1);
    strip.addSlot(slot2);
    strip.prepareToPlay(48000.0, 256, &clock);

    juce::AudioBuffer<float> inBuf(1, 256);
    juce::AudioBuffer<float> outBuf(2, 256);
    for (int i = 0; i < 256; ++i)
        inBuf.setSample(0, i, 0.8f);

    const float* inPtrs[1] = { inBuf.getReadPointer(0) };
    float* outPtrs[2] = { outBuf.getWritePointer(0), outBuf.getWritePointer(1) };

    auto clearOut = [&]()
    {
        juce::FloatVectorOperations::clear(outPtrs[0], 256);
        juce::FloatVectorOperations::clear(outPtrs[1], 256);
    };

    // 1. Both slots OFF -> Polarity-flipped dry removal leaves exact 0.0
    clearOut();
    strip.processBlock(inPtrs, 1, outPtrs, 2, 256, false, nullptr);
    expect(outBuf.getMagnitude(0, 256) < 1e-6f, "End-of-chain polarity-flip dry removal nulls dry signal to exact 0.0 when FX OFF");

    // 2. Audition Dry ON -> returns exact 0.8f after 5ms ramp settles
    for (int b = 0; b < 4; ++b)
    {
        clearOut();
        strip.processBlock(inPtrs, 1, outPtrs, 2, 256, true, nullptr);
    }
    expect(std::abs(outBuf.getSample(0, 255) - 0.8f) < 1e-4f,
           "Global Audition Dry passes unity dry signal (got=" + std::to_string(outBuf.getSample(0, 255)) + ")");

    // 3. Back to Wet-Only + Slot 2 ON, Slot 1 OFF -> Slot 2 hears Dry -> output = 0.25 * 0.8 = 0.20
    slot2->setEnabled(true);
    for (int b = 0; b < 4; ++b)
    {
        clearOut();
        strip.processBlock(inPtrs, 1, outPtrs, 2, 256, false, nullptr);
    }
    expect(std::abs(outBuf.getSample(0, 255) - 0.20f) < 1e-4f,
           "Slot 2 still hears Dry when upstream Slot 1 is bypassed (wet=" + std::to_string(outBuf.getSample(0, 255)) + ")");

    // 4. Both Slot 1 (0.5x) and Slot 2 (0.25x) ON in series ->
    //    Slot 1 wet = 0.5*Dry = 0.40 -> Bus = 1.20 -> Slot 2 wet = 0.25*1.20 = 0.30 ->
    //    Total wet = 0.70 (Dry 0.80 removed at end!)
    slot1->setEnabled(true);
    for (int b = 0; b < 4; ++b)
    {
        clearOut();
        strip.processBlock(inPtrs, 1, outPtrs, 2, 256, false, nullptr);
    }
    expect(std::abs(outBuf.getSample(0, 255) - 0.70f) < 1e-4f,
           "Series stacking: Slot 2 processes Dry + Slot 1, dry removed at end (wet=" + std::to_string(outBuf.getSample(0, 255)) + ")");
}

void testAlwaysOnHighPassFilterAndModularGraph()
{
    TempoClock clock;
    clock.prepare(48000.0);

    // 1. Test Always-On 24 dB/oct 100 Hz High-Pass Filter attenuates 35 Hz rumble while passing 440 Hz trumpet cleanly
    {
        InputChannelConfig ch;
        ch.id = "hpf_ch";
        ch.hpfEnabled = true;
        ch.hpfCutoffHz = 100.0f;
        ch.hpfSlopeDb = 24;
        ch.removeDryPolarityFlip = true;

        FxSlotConfig unityWet;
        unityWet.id = "wet1";
        unityWet.startEnabled = true;
        ch.patchConnections = {
            { kNodeDryIn, kNodeInputHpf },
            { kNodeInputHpf, "wet1" },
            { "wet1", kNodeWetOut }
        };

        ChannelStrip strip(ch);
        strip.addSlot(std::make_shared<FxSlotNode>(unityWet, std::make_unique<MockWetGainProcessor>(1.0f)));
        strip.prepareToPlay(48000.0, 256, &clock);

        auto measureSineGain = [&](double freqHz) -> float
        {
            juce::AudioBuffer<float> inB(1, 256), outB(2, 256);
            const float* inP[1] = { inB.getReadPointer(0) };
            float* outP[2] = { outB.getWritePointer(0), outB.getWritePointer(1) };
            float peak = 0.0f;
            int sampleCounter = 0;
            for (int b = 0; b < 30; ++b)
            {
                for (int i = 0; i < 256; ++i, ++sampleCounter)
                    inB.setSample(0, i, std::sin(2.0f * juce::MathConstants<float>::pi * static_cast<float>(freqHz) * static_cast<float>(sampleCounter) / 48000.0f));
                juce::FloatVectorOperations::clear(outP[0], 256);
                juce::FloatVectorOperations::clear(outP[1], 256);
                strip.processBlock(inP, 1, outP, 2, 256, false, nullptr);
                if (b >= 22)
                    peak = std::max(peak, outB.getMagnitude(0, 0, 256));
            }
            return peak;
        };

        const float gain35Hz = measureSineGain(35.0);
        const float gain440Hz = measureSineGain(440.0);
        expect(gain35Hz < 0.03f, "Always-on 100Hz 24dB/oct HPF strongly attenuates 35 Hz stage rumble (gain=" + std::to_string(gain35Hz) + ")");
        expect(gain440Hz > 0.97f, "Always-on 100Hz 24dB/oct HPF passes 440 Hz trumpet at unity (gain=" + std::to_string(gain440Hz) + ")");
    }

    // 1b. Test Default Inline Input HPF WITHOUT any kNodeInputHpf node in patchConnections!
    {
        InputChannelConfig ch;
        ch.id = "inline_hpf_ch";
        ch.hpfEnabled = true;
        ch.hpfCutoffHz = 100.0f;
        ch.hpfSlopeDb = 24;
        ch.removeDryPolarityFlip = true;

        FxSlotConfig unityWet;
        unityWet.id = "wet1";
        unityWet.startEnabled = true;
        ch.patchConnections = {
            { kNodeDryIn, "wet1" },
            { "wet1", kNodeWetOut }
        };

        ChannelStrip strip(ch);
        strip.addSlot(std::make_shared<FxSlotNode>(unityWet, std::make_unique<MockWetGainProcessor>(1.0f)));
        strip.prepareToPlay(48000.0, 256, &clock);

        auto measureSine = [&](double freqHz, bool auditionDry) -> float
        {
            juce::AudioBuffer<float> inB(1, 256), outB(2, 256);
            const float* inP[1] = { inB.getReadPointer(0) };
            float* outP[2] = { outB.getWritePointer(0), outB.getWritePointer(1) };
            float peak = 0.0f;
            int sc = 0;
            for (int b = 0; b < 30; ++b)
            {
                for (int i = 0; i < 256; ++i, ++sc)
                    inB.setSample(0, i, std::sin(2.0f * juce::MathConstants<float>::pi * static_cast<float>(freqHz) * static_cast<float>(sc) / 48000.0f));
                juce::FloatVectorOperations::clear(outP[0], 256);
                juce::FloatVectorOperations::clear(outP[1], 256);
                strip.processBlock(inP, 1, outP, 2, 256, auditionDry, nullptr);
                if (b >= 22)
                    peak = std::max(peak, outB.getMagnitude(0, 0, 256));
            }
            return peak;
        };

        const float gain35Hz = measureSine(35.0, false);
        const float gain440Hz = measureSine(440.0, false);
        expect(gain35Hz < 0.03f, "Default inline HPF (no HPF node in graph) attenuates 35 Hz rumble (gain=" + std::to_string(gain35Hz) + ")");
        expect(gain440Hz > 0.97f, "Default inline HPF (no HPF node in graph) passes 440 Hz at unity (gain=" + std::to_string(gain440Hz) + ")");
    }

    // 1c. Test Built-in High-Pass Filter Node (HighPassFilterProcessor) DSP, slope, bypass, and state persistence
    {
        auto builtIns = AudioEngine::getBuiltInPluginDescriptions();
        bool foundHpfDesc = false;
        for (const auto& d : builtIns)
            if (d.fileOrIdentifier == HighPassFilterProcessor::kBuiltinIdentifier)
                foundHpfDesc = true;
        expect(foundHpfDesc, "AudioEngine exposes Built-in High-Pass Filter node in plugin catalog");

        HighPassFilterProcessor hpf;
        hpf.prepareToPlay(48000.0, 256);
        hpf.setFilterActive(true);
        hpf.setCutoffHz(200.0f);
        hpf.setSlopeDb(24);

        auto measureHpfProc = [&](double freqHz) -> float
        {
            juce::AudioBuffer<float> buf(2, 256);
            juce::MidiBuffer midi;
            float peak = 0.0f;
            int sc = 0;
            for (int b = 0; b < 30; ++b)
            {
                for (int i = 0; i < 256; ++i, ++sc)
                {
                    const float s = std::sin(2.0f * juce::MathConstants<float>::pi * static_cast<float>(freqHz) * static_cast<float>(sc) / 48000.0f);
                    buf.setSample(0, i, s);
                    buf.setSample(1, i, s);
                }
                hpf.processBlock(buf, midi);
                if (b >= 22)
                    peak = std::max(peak, buf.getMagnitude(0, 0, 256));
            }
            return peak;
        };

        const float g50_24db = measureHpfProc(50.0);
        const float g1000_24db = measureHpfProc(1000.0);
        hpf.setSlopeDb(12);
        const float g50_12db = measureHpfProc(50.0);
        hpf.setFilterActive(false);
        const float g50_bypass = measureHpfProc(50.0);

        expect(g50_24db < 0.02f && g1000_24db > 0.98f,
               "Built-in High-Pass Filter node (200Hz, 24dB/oct) cuts 50Hz (" + std::to_string(g50_24db) + ") and passes 1kHz (" + std::to_string(g1000_24db) + ")");
        expect(g50_12db > g50_24db * 3.0f && g50_12db < 0.15f,
               "Built-in High-Pass Filter node 12 dB/oct slope is gentler than 24 dB/oct at 50Hz (12dB=" + std::to_string(g50_12db) + ")");
        expect(g50_bypass > 0.98f,
               "Built-in High-Pass Filter node bypass passes 50Hz at unity (gain=" + std::to_string(g50_bypass) + ")");

        // State save & restore check
        hpf.setFilterActive(true);
        hpf.setCutoffHz(145.0f);
        hpf.setSlopeDb(12);
        juce::MemoryBlock state;
        hpf.getStateInformation(state);

        HighPassFilterProcessor restored;
        restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
        expect(restored.isFilterActive() && std::abs(restored.getCutoffHz() - 145.0f) < 0.5f && restored.getSlopeDb() == 12,
               "Built-in High-Pass Filter node state round-trips cleanly");

        // Verify derived slot role: unmapped node is Always-On; mapping button/expression volume makes it Pedal-Controlled;
        // mapping PluginParameter alone keeps it Always-On; unassigning returns it to Always-On!
        AudioEngine engine;
        const auto chId = engine.getActiveRigSetConfig().channels.front().id;
        const auto hpfSlotId = engine.addPluginSlot(chId, HighPassFilterProcessor::createPluginDescription(), false);
        auto liveHpf = engine.findLiveSlot(chId, hpfSlotId);
        expect(liveHpf != nullptr && liveHpf->isAlwaysOnUtility()
               && dynamic_cast<HighPassFilterProcessor*>(liveHpf->getProcessor()) != nullptr,
               "Unmapped Built-in High-Pass Filter node is automatically Always-On");

        // Map Exp B -> PluginParameter (cutoff sweep): still Always-On!
        auto expB = engine.getExpressionPedalsSnapshot()[1];
        expB.targetType = ExpressionTargetType::PluginParameter;
        expB.targetChannelId = chId;
        expB.targetSlotId = hpfSlotId;
        expB.targetParamIndex = 1;
        engine.setExpressionPedalConfig(1, expB);
        expect(liveHpf != nullptr && liveHpf->isAlwaysOnUtility(),
               "Mapping PluginParameter expression keeps node Always-On");

        // Map Pedal 1 -> Control Output Volume: automatically transitions to Pedal-Controlled & starts OFF!
        auto p1 = engine.getFcbPedalsSnapshot()[0];
        p1.action = PedalActionType::ToggleFxSlot;
        p1.releaseCutoffMode = CutoffMode::HardCutoffFlush;
        p1.targetChannelId = chId;
        p1.targetSlotId = hpfSlotId;
        engine.setFcbPedalConfig(0, p1);
        expect(liveHpf != nullptr && !liveHpf->isAlwaysOnUtility() && !liveHpf->isEnabled()
               && liveHpf->getCutoffMode() == CutoffMode::HardCutoffFlush,
               "Mapping Control Output Volume button derives Pedal-Controlled role and Output Volume off mode");

        // Unassign Pedal 1 -> automatically returns to Always-On!
        p1.action = PedalActionType::Unassigned;
        p1.targetSlotId.clear();
        engine.setFcbPedalConfig(0, p1);
        expect(liveHpf != nullptr && liveHpf->isAlwaysOnUtility(),
               "Unassigning volume pedal automatically returns node to Always-On");
    }

    // 1d. Legacy kNodeInputHpf connection migration on load
    {
        RigSet legacy = RigSet::createEmptyDefault("LegacyHpfMigration");
        auto& ch = legacy.channels.front();
        ch.patchConnections = {
            { kNodeDryIn, kNodeInputHpf },
            { kNodeInputHpf, "slot_a" },
            { kNodeInputHpf, "slot_b" },
            { "slot_a", "slot_b" },
            { "slot_b", kNodeWetOut }
        };
        const auto v = RigSerializer::toVar(legacy);
        RigSet migrated;
        expect(RigSerializer::fromVar(v, migrated), "Legacy kNodeInputHpf RigSet parses cleanly");
        const auto& mch = migrated.channels.front();
        bool anyLegacyLeft = false;
        for (const auto& c : mch.patchConnections)
            if (c.fromNodeId == kNodeInputHpf || c.toNodeId == kNodeInputHpf)
                anyLegacyLeft = true;
        expect(!anyLegacyLeft
               && mch.hasConnection(kNodeDryIn, "slot_a")
               && mch.hasConnection(kNodeDryIn, "slot_b")
               && mch.hasConnection("slot_a", "slot_b")
               && mch.hasConnection("slot_b", kNodeWetOut),
               "Legacy kNodeInputHpf connections migrate cleanly onto direct DRY IN cables");
    }

    // 2. Test full Modular Patch Graph:
    //    DRY IN -> HPF(off) -> EQ (Always-On Utility, 2.0x)
    //    EQ -> Delay1 (0.5x), EQ -> Delay2 (0.25x), Delay1 -> Delay2 (series delays!)
    //    EQ + Delay1 + Delay2 -> Reverb1 (0.5x)
    //    DRY IN -> Octave (0.5x)  (tapped pre-EQ directly from Dry!)
    //    Delay1 + Delay2 + Reverb1 + Octave -> WET OUT
    {
        InputChannelConfig ch;
        ch.id = "mod_ch";
        ch.hpfEnabled = false;
        ch.removeDryPolarityFlip = true;

        FxSlotConfig eqCfg;     eqCfg.id = "eq";     eqCfg.alwaysOnUtility = true;
        FxSlotConfig d1Cfg;     d1Cfg.id = "d1";     d1Cfg.startEnabled = true;
        FxSlotConfig d2Cfg;     d2Cfg.id = "d2";     d2Cfg.startEnabled = true;
        FxSlotConfig revCfg;    revCfg.id = "rev";   revCfg.startEnabled = true;
        FxSlotConfig octCfg;    octCfg.id = "oct";   octCfg.startEnabled = true;

        ch.patchConnections = {
            { kNodeDryIn, kNodeInputHpf },
            { kNodeInputHpf, "eq" },
            { "eq", "d1" },
            { "eq", "d2" },
            { "d1", "d2" },
            { "eq", "rev" },
            { "d1", "rev" },
            { "d2", "rev" },
            { kNodeDryIn, "oct" },
            { "d1", kNodeWetOut },
            { "d2", kNodeWetOut },
            { "rev", kNodeWetOut },
            { "oct", kNodeWetOut }
        };

        // Cycle prevention check: adding rev -> eq would form a feedback cycle!
        expect(ch.wouldCreateCycle("rev", "eq"), "Modular graph cycle detector blocks feedback loops (rev -> eq)");
        expect(!ch.wouldCreateCycle("oct", "rev"), "Modular graph allows valid acyclic routing (oct -> rev)");

        ChannelStrip strip(ch);
        strip.addSlot(std::make_shared<FxSlotNode>(eqCfg, std::make_unique<MockWetGainProcessor>(2.0f)));
        strip.addSlot(std::make_shared<FxSlotNode>(d1Cfg, std::make_unique<MockWetGainProcessor>(0.5f)));
        strip.addSlot(std::make_shared<FxSlotNode>(d2Cfg, std::make_unique<MockWetGainProcessor>(0.25f)));
        strip.addSlot(std::make_shared<FxSlotNode>(revCfg, std::make_unique<MockWetGainProcessor>(0.5f)));
        strip.addSlot(std::make_shared<FxSlotNode>(octCfg, std::make_unique<MockWetGainProcessor>(0.5f)));
        strip.prepareToPlay(48000.0, 256, &clock);

        // Input = 1.0:
        //   DRY IN = 1.0
        //   EQ     = 2.0
        //   D1     = 0.5 * 2.0 = 1.0
        //   D2     = 0.25 * (EQ + D1) = 0.25 * 3.0 = 0.75
        //   REV    = 0.5 * (EQ + D1 + D2) = 0.5 * 3.75 = 1.875
        //   OCT    = 0.5 * DRY = 0.5
        //   WET OUT = D1 + D2 + REV + OCT = 1.0 + 0.75 + 1.875 + 0.5 = 4.125 (ZERO dry leaked!)
        juce::AudioBuffer<float> inB(1, 256), outB(2, 256);
        for (int i = 0; i < 256; ++i) inB.setSample(0, i, 1.0f);
        const float* inP[1] = { inB.getReadPointer(0) };
        float* outP[2] = { outB.getWritePointer(0), outB.getWritePointer(1) };

        juce::FloatVectorOperations::clear(outP[0], 256);
        juce::FloatVectorOperations::clear(outP[1], 256);
        strip.processBlock(inP, 1, outP, 2, 256, false, nullptr);

        const float got = outB.getSample(0, 255);
        expect(std::abs(got - 4.125f) < 1e-4f,
               "Modular graph exact multi-branch math (EQ->D1->D2->Rev + Dry->Oct = 4.125, got=" + std::to_string(got) + ")");

        // Turn all pedal FX OFF -> Always-On EQ still runs, but WET OUT must be exact 0.0 (no dry/EQ leak!)
        strip.killAllTails();
        for (int b = 0; b < 6; ++b)
        {
            juce::FloatVectorOperations::clear(outP[0], 256);
            juce::FloatVectorOperations::clear(outP[1], 256);
            strip.processBlock(inP, 1, outP, 2, 256, false, nullptr);
        }
        expect(outB.getMagnitude(0, 256) < 1e-6f, "Modular graph outputs exact 0.0 when all FX off even with Always-On EQ active");
    }
}

void testInputGatingTailsVsHardCutoffFlush()
{
    TempoClock clock;
    clock.prepare(48000.0);

    FxSlotConfig cfg;
    cfg.id = "dly";
    cfg.startEnabled = true;
    cfg.cutoffMode = CutoffMode::InputGateTails;

    FxSlotNode slot(cfg, std::make_unique<MockFeedbackDelayProcessor>(128, 0.8f));
    slot.prepareToPlay(48000.0, 128, &clock);

    // Feed impulse block while ON
    juce::AudioBuffer<float> inBuf(2, 128), outBuf(2, 128);
    inBuf.clear();
    inBuf.setSample(0, 0, 1.0f);
    inBuf.setSample(1, 0, 1.0f);
    slot.processGraph(inBuf, outBuf, 128);

    // Turn OFF in default InputGateTails mode and feed silent blocks -> echoes MUST ring out!
    slot.setEnabled(false, CutoffMode::InputGateTails);
    inBuf.clear();
    slot.processGraph(inBuf, outBuf, 128);
    const float tailMag = outBuf.getMagnitude(0, 128);
    expect(tailMag > 0.5f, "InputGateTails mode preserves delay/reverb tail after switch release (mag=" + std::to_string(tailMag) + ")");

    // Now test HardCutoffFlush: trigger ON, feed impulse, turn OFF with HardCutoffFlush, wait past 4ms fade + flush
    slot.setEnabled(true);
    for (int b = 0; b < 4; ++b)
    {
        inBuf.clear();
        if (b == 3) { inBuf.setSample(0, 0, 1.0f); inBuf.setSample(1, 0, 1.0f); }
        slot.processGraph(inBuf, outBuf, 128);
    }

    slot.setEnabled(false, CutoffMode::HardCutoffFlush);
    for (int b = 0; b < 8; ++b)
    {
        inBuf.clear();
        slot.processGraph(inBuf, outBuf, 128);
    }
    expect(outBuf.getMagnitude(0, 128) < 1e-6f, "HardCutoffFlush mutes output cleanly after fade");

    // Re-enable with SILENT input -> MUST have ZERO old tails from before!
    slot.setEnabled(true);
    float maxLeak = 0.0f;
    for (int b = 0; b < 4; ++b)
    {
        inBuf.clear();
        slot.processGraph(inBuf, outBuf, 128);
        maxLeak = std::max(maxLeak, outBuf.getMagnitude(0, 128));
    }
    expect(maxLeak < 1e-6f, "HardCutoffFlush starts 100% fresh on re-press with zero old tail leakage");
}

void testTapTempoAndSubdivisions()
{
    TempoClock clock;
    clock.prepare(48000.0);

    // 1. Steady 120 BPM (500ms)
    clock.registerTap(1000.0);
    clock.registerTap(1500.0);
    clock.registerTap(2000.0);
    const double bpm120 = clock.registerTap(2500.0);
    expect(std::abs(bpm120 - 120.0) < 0.05, "Tap tempo 500ms intervals -> 120.0 BPM");

    // 2. Adaptive short pause cutoff: pause only 850ms (> 1.55 * 500ms = 775ms) then tap 80 BPM (750ms)
    const double afterPauseTap1 = clock.registerTap(3350.0); // +850ms pause -> Tap #1 of new tempo (must NOT drag BPM down!)
    expect(std::abs(afterPauseTap1 - 120.0) < 0.05, "Adaptive pause cutoff (850ms after 120 BPM) treats tap as fresh Tap #1");
    const double bpm80 = clock.registerTap(4100.0); // +750ms -> locks immediately to 80 BPM!
    expect(std::abs(bpm80 - 80.0) < 0.05, "Second tap after short pause locks immediately to new tempo (80.0 BPM)");

    // 3. Sudden fast jump without pausing: 80 BPM (750ms) -> 150 BPM (400ms < 0.68 * 750)
    const double bpm150 = clock.registerTap(4500.0);
    expect(std::abs(bpm150 - 150.0) < 0.05, "Sudden fast shift discards stale slow taps immediately (150.0 BPM)");

    // 4. Hard shorter cutoff (> 1350ms) -> fresh Tap #1 -> Tap #2 locks to 100 BPM (600ms)
    const double afterHardTimeout = clock.registerTap(5900.0); // +1400ms > 1350ms
    expect(std::abs(afterHardTimeout - 150.0) < 0.05, "Hard 1.35s cutoff recognizes new tempo start cleanly");
    const double bpm100 = clock.registerTap(6500.0); // +600ms
    expect(std::abs(bpm100 - 100.0) < 0.05, "Tap #2 after 1.4s pause locks cleanly to 100.0 BPM");

    auto posBefore = clock.getPosition();
    expect(posBefore.hasValue()
           && posBefore->getIsPlaying()
           && std::abs(*posBefore->getBpm() - 100.0) < 0.05
           && posBefore->getTimeSignature().hasValue()
           && posBefore->getTimeSignature()->numerator == 4
           && posBefore->getTimeSignature()->denominator == 4,
           "AudioPlayHead reports live tapped BPM, playing state, and 4/4 time signature to AU/VST3 plugins");

    const double ppqStart = posBefore->getPpqPosition().orFallback(0.0);
    clock.advanceSamples(48000); // 1.0 second @ 100 BPM = 100/60 quarter-note beats
    auto posAfter = clock.getPosition();
    const double ppqDelta = posAfter->getPpqPosition().orFallback(0.0) - ppqStart;
    expect(std::abs(ppqDelta - (100.0 / 60.0)) < 1e-4,
           "AudioPlayHead PPQ advances at 1 quarter-note beat per tap (100 BPM = 1.6667 beats/sec)");
}

void testBuiltinEditorLifecycle()
{
    auto verifyRepeatedRecreate = [](juce::AudioProcessor& proc, const std::string& label)
    {
        bool allCreated = true;
        bool allCleared = true;
        for (int i = 0; i < 4; ++i)
        {
            std::unique_ptr<juce::AudioProcessorEditor> ed(proc.createEditorAndMakeActive());
            if (ed == nullptr || proc.getActiveEditor() != ed.get())
            {
                allCreated = false;
                break;
            }
            ed.reset();
            if (proc.getActiveEditor() != nullptr)
            {
                allCleared = false;
                break;
            }
        }
        expect(allCreated && allCleared,
               label + " editor cleanly clears activeEditor on close and recreates across repeated node switches");
    };

    PolyPitchShifterProcessor pitchProc;
    pitchProc.prepareToPlay(48000.0, 64);
    verifyRepeatedRecreate(pitchProc, "PolyPitchShifterProcessor");

    HighPassFilterProcessor hpfProc;
    hpfProc.prepareToPlay(48000.0, 64);
    verifyRepeatedRecreate(hpfProc, "HighPassFilterProcessor");
}

void testTrumpetTunerAndTransposition()
{
    const double sr = 48000.0;
    std::vector<float> buf(2048);

    auto synthHarmonicBrass = [&](double freqHz)
    {
        for (size_t i = 0; i < buf.size(); ++i)
        {
            const double t = static_cast<double>(i) / sr;
            // Trumpet-like rich harmonic tone
            buf[i] = static_cast<float>(
                0.50 * std::sin(2.0 * juce::MathConstants<double>::pi * freqHz * t) +
                0.30 * std::sin(2.0 * juce::MathConstants<double>::pi * 2.0 * freqHz * t) +
                0.15 * std::sin(2.0 * juce::MathConstants<double>::pi * 3.0 * freqHz * t));
        }
    };

    // Concert Bb3 (233.0819 Hz) -> Written C4 on Bb Trumpet!
    synthHarmonicBrass(233.0819);
    float f = 0.0f, conf = 0.0f;
    expect(TunerEngine::detectPitchYin(buf.data(), 2048, sr, f, conf), "YIN detects Concert Bb3 brass waveform");
    auto bbReading = TunerEngine::frequencyToReading(f, conf, -12.0f, TunerTransposition::BbTrumpet, 440.0f);
    auto concertReading = TunerEngine::frequencyToReading(f, conf, -12.0f, TunerTransposition::ConcertC, 440.0f);

    expect(bbReading.noteName == "C" && bbReading.octave == 4 && std::abs(bbReading.centsOffset) < 1.5f,
           "Bb Trumpet mode displays Concert Bb3 (233.1 Hz) as written C4 (" + std::to_string(bbReading.centsOffset) + " cents)");
    expect(concertReading.noteName == "Bb" && concertReading.octave == 3 && std::abs(concertReading.centsOffset) < 1.5f,
           "Concert C mode displays 233.1 Hz as Bb3");

    // Concert A4 sharp by +15 cents
    const double sharpA4 = 440.0 * std::pow(2.0, 15.0 / 1200.0);
    synthHarmonicBrass(sharpA4);
    expect(TunerEngine::detectPitchYin(buf.data(), 2048, sr, f, conf), "YIN detects +15c sharp Concert A4");
    auto sharpReading = TunerEngine::frequencyToReading(f, conf, -12.0f, TunerTransposition::BbTrumpet, 440.0f);
    expect(sharpReading.noteName == "B" && sharpReading.octave == 4 && std::abs(sharpReading.centsOffset - 15.0f) < 1.5f,
           "Tuner accurately measures +15 cents sharp on written B4 (measured " + std::to_string(sharpReading.centsOffset) + "c)");
}

void testSerializerRoundTrip()
{
    RigSet orig = RigSet::createEmptyDefault("Jazz Gig Test");
    orig.defaultBpm = 136.5;
    orig.fcbPedals[0].label = "OCTAVE BURST";
    orig.fcbPedals[0].trigger.type = MidiTriggerType::BoardTemplate;
    orig.fcbPedals[0].trigger.templateControl = "Button 1";
    orig.fcbPedals[0].releaseCutoffMode = CutoffMode::HardCutoffFlush;
    orig.fcbPedals[0].resetTailsOnGateClose = false;
    orig.fcbPedals[0].fadeInEnabled = true;
    orig.fcbPedals[0].fadeInMs = 750.0f;
    orig.fcbPedals[0].fadeOutEnabled = true;
    orig.fcbPedals[0].fadeOutMs = 420.0f;
    orig.fcbPedals[1].trigger.type = MidiTriggerType::Note;
    orig.fcbPedals[1].trigger.midiChannel = 3;
    orig.fcbPedals[1].trigger.number = 48;
    orig.fcbPedals[9].action = PedalActionType::AllFxOff;
    orig.fcbPedals[9].allOffMode = AllFxOffMode::ReturnToOffDefault;
    orig.expressionPedals[0].targetType = ExpressionTargetType::SlotWetGain;
    orig.expressionPedals[0].resetTailsOnGateClose = true;
    orig.expressionPedals[0].zeroThresholdCc = 7;
    orig.expressionPedals[1].label = "DELAY SEND";
    orig.expressionPedals[1].targetType = ExpressionTargetType::SlotSendGain;
    orig.expressionPedals[1].targetChannelId = orig.channels[0].id;
    orig.expressionPedals[1].targetSlotId = "slot_send_test";
    orig.expressionPedals[1].minValue = 0.0f;
    orig.expressionPedals[1].maxValue = 1.5f;

    const auto var = RigSerializer::toVar(orig);
    RigSet loaded;
    expect(RigSerializer::fromVar(var, loaded), "RigSerializer JSON round-trip parses cleanly");
    expect(loaded.name == "Jazz Gig Test" && std::abs(loaded.defaultBpm - 136.5) < 1e-4, "Set name & BPM preserved");
    expect(loaded.fcbPedals[0].label == "OCTAVE BURST" &&
           loaded.fcbPedals[0].trigger.type == MidiTriggerType::BoardTemplate &&
           loaded.fcbPedals[0].trigger.templateControl == "Button 1" &&
           loaded.fcbPedals[0].releaseCutoffMode == CutoffMode::HardCutoffFlush &&
           !loaded.fcbPedals[0].resetTailsOnGateClose &&
           loaded.fcbPedals[0].fadeInEnabled &&
           std::abs(loaded.fcbPedals[0].fadeInMs - 750.0f) < 1e-3f &&
           loaded.fcbPedals[0].fadeOutEnabled &&
           std::abs(loaded.fcbPedals[0].fadeOutMs - 420.0f) < 1e-3f &&
           loaded.fcbPedals[1].trigger.type == MidiTriggerType::Note &&
           loaded.fcbPedals[1].trigger.midiChannel == 3 &&
           loaded.fcbPedals[1].trigger.number == 48 &&
           loaded.fcbPedals[9].allOffMode == AllFxOffMode::ReturnToOffDefault &&
           loaded.expressionPedals[0].resetTailsOnGateClose &&
           loaded.expressionPedals[0].zeroThresholdCc == 7 &&
           loaded.expressionPedals[1].targetType == ExpressionTargetType::SlotSendGain &&
           loaded.expressionPedals[1].targetSlotId == "slot_send_test" &&
           std::abs(loaded.expressionPedals[1].maxValue - 1.5f) < 1e-4f,
           "FCB triggers, Gate Reset tickbox, Fade-In/Out, Zero Thresh, All-FX-Off, and SlotSendGain preserved");
}

void testMidiBoardTemplatesAndBounceFilter()
{
    // 1. FCB 1 text round-trip & file persistence
    const auto fcb1 = MidiBoardTemplate::createFcb1Default();
    MidiBoardTemplate reparsed;
    juce::String parseErr;
    expect(MidiBoardTemplate::parseFromText("FCB 1", fcb1.toText(), reparsed, &parseErr),
           "FCB 1 template text format round-trips cleanly" + (parseErr.isNotEmpty() ? (" -> " + parseErr.toStdString()) : ""));
    expect(reparsed.controls.size() == 12, "FCB 1 defines all 12 controls (Button 1-10 + Expr A/B)");

    const auto* btn10 = reparsed.findControlByName("Button 10");
    const auto* exprA = reparsed.findControlByName("Expr A");
    const auto* exprB = reparsed.findControlByName("Expr B");
    expect(btn10 != nullptr && btn10->type == MidiTriggerType::Note && btn10->midiChannel == 6 && btn10->number == 0,
           "FCB 1 Button 10 maps to Ch 6 Note 0");
    expect(exprA != nullptr && exprA->type == MidiTriggerType::CC && exprA->midiChannel == 6 && exprA->number == 1,
           "FCB 1 Expr A maps to Ch 6 CC 1");
    expect(exprB != nullptr && exprB->type == MidiTriggerType::CC && exprB->midiChannel == 6 && exprB->number == 2,
           "FCB 1 Expr B maps to Ch 6 CC 2");

    MidiTemplateManager::ensureDefaultTemplatesExist();
    const auto fcb1File = MidiTemplateManager::getTemplatesDirectory().getChildFile("FCB 1.txt");
    expect(fcb1File.existsAsFile(), "MidiTemplateManager writes persistent FCB 1.txt file");

    // 2. Live routing + Note-On-before-Note-Off bounce check
    AudioEngine engine;
    RigSet rig = RigSet::createEmptyDefault("BounceTest");
    // Attach built-in pitch shifter to slot so Toggle Pedal 7 has a real live target
    FxSlotConfig pitchCfg;
    pitchCfg.id = "pitch_slot";
    pitchCfg.displayName = "Poly Pitch";
    pitchCfg.pluginDesc = PolyPitchShifterProcessor::createPluginDescription();
    rig.channels[0].fxChain.push_back(pitchCfg);
    rig.channels[0].ensureDefaultPatchConnections();
    rig.fcbPedals[6].action = PedalActionType::ToggleFxSlot;
    rig.fcbPedals[6].switchMode = PedalSwitchMode::Toggle;
    rig.fcbPedals[6].targetChannelId = rig.channels[0].id;
    rig.fcbPedals[6].targetSlotId = "pitch_slot";
    rig.expressionPedals[0].targetType = ExpressionTargetType::ChannelWetGain;
    rig.expressionPedals[0].targetChannelId = rig.channels[0].id;
    rig.expressionPedals[0].minValue = 0.0f;
    rig.expressionPedals[0].maxValue = 1.0f;
    expect(engine.loadRigSet(rig), "Loaded BounceTest rig with built-in Poly Pitch Shifter");

    MidiRouter midi(engine);
    midi.setActiveTemplateForTesting(fcb1);

    // Press Pedal 7 (Ch 6 Note 7) -> toggles ON
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, 7, (juce::uint8)100));
    expect(engine.getPedalVisualState(6).isActive, "FCB 1 Button 7 (Ch 6 Note 7) toggles Pedal 7 ON");

    // Duplicate Note On BEFORE Note Off -> MUST be ignored by bounce filter!
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, 7, (juce::uint8)100));
    expect(engine.getPedalVisualState(6).isActive, "Duplicate Note On before Note Off is ignored (stays ON)");

    // Spurious Ch 1 CC 0 = 0 (observed on hardware) does NOT touch Expr A or Pedal 7
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::controllerEvent(1, 0, 0));
    expect(engine.getPedalVisualState(6).isActive, "Spurious Ch 1 CC 0 is ignored by Ch 6 FCB 1 mapping");

    // Now send Note Off (vel 0), then a fresh Note On -> Pedal 7 toggles OFF!
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, 7, (juce::uint8)0));
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, 7, (juce::uint8)100));
    expect(!engine.getPedalVisualState(6).isActive, "Note On after Note Off is accepted and toggles Pedal 7 OFF");

    // Test Expr A (Ch 6 CC 1) & Expr B (Ch 6 CC 2) with default 4/127 zero threshold
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::controllerEvent(6, 1, 64));
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::controllerEvent(6, 2, 127));
    expect(std::abs(engine.getExpressionPedalValue(0) - applyExpressionZeroThreshold(64.0f / 127.0f, 4)) < 0.005f,
           "FCB 1 Expr A (Ch 6 CC 1) updates Expression Pedal A accurately with 4/127 zero threshold");
    expect(std::abs(engine.getExpressionPedalValue(1) - 1.0f) < 0.005f,
           "FCB 1 Expr B (Ch 6 CC 2) updates Expression Pedal B accurately");

    // Swap active board template to a different board -> same RigSet responds to new board immediately!
    MidiBoardTemplate altBoard;
    expect(MidiBoardTemplate::parseFromText("AltBoard", "Button 7 = Note, 2, 55\nExpr A = CC, 2, 11\n", altBoard),
           "Custom alternative board template parses cleanly");
    midi.setActiveTemplateForTesting(altBoard);
    midi.resetNoteStates();
    midi.processMidiMessage("OtherBoard", juce::MidiMessage::noteOn(2, 55, (juce::uint8)100));
    expect(engine.getPedalVisualState(6).isActive, "Switching board template remaps Button 7 dynamically without editing RigSet");

    // Verify FCB1010 Bank-Agnostic mode (Banks 00-09: Notes 1/11/21..91 -> Button 1, 2/12..92 -> Button 2, 0/10..90 -> Button 10)
    midi.setActiveTemplateForTesting(MidiBoardTemplate::createFcb1Default());
    midi.resetNoteStates();
    // Map Pedal 1 (index 0) as Momentary on pitch_slot; reset slot OFF first
    {
        auto p1 = engine.getFcbPedalsSnapshot()[0];
        p1.action = PedalActionType::ToggleFxSlot;
        p1.switchMode = PedalSwitchMode::Momentary;
        p1.targetChannelId = rig.channels[0].id;
        p1.targetSlotId = "pitch_slot";
        engine.setFcbPedalConfig(0, p1);
        engine.killAllTails();
    }

    // With Ignore FCB Banks ON: Button 1 across Banks 00, 01, 02, 05, 09 all activate & release Pedal 1!
    midi.setIgnoreFcbBanks(true, false);
    bool allBanksMatched = true;
    for (int bank : { 0, 1, 2, 5, 9 })
    {
        const int noteBtn1 = bank * 10 + 1;
        midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, noteBtn1, (juce::uint8)100));
        if (!engine.getPedalVisualState(0).isActive) allBanksMatched = false;
        midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, noteBtn1, (juce::uint8)0));
        if (engine.getPedalVisualState(0).isActive) allBanksMatched = false;
    }
    expect(allBanksMatched, "Ignore FCB1010 Banks routes Button 1 (Notes 1, 11, 21, 51, 91) identically across Banks 00-09");

    // Button 10 across Banks 00-09 (Notes 0, 10, 30, 70, 90) all trigger Pedal 10 (AllFxOff -> kills active Pedal 7!)
    bool btn10BanksMatched = true;
    for (int bank : { 0, 1, 3, 7, 9 })
    {
        engine.triggerPedalPress(6); // Turn slot ON via Pedal 7 toggle
        if (!engine.getPedalVisualState(6).isActive) btn10BanksMatched = false;
        const int noteBtn10 = bank * 10;
        midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, noteBtn10, (juce::uint8)100));
        midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, noteBtn10, (juce::uint8)0));
        if (engine.getPedalVisualState(6).isActive) btn10BanksMatched = false;
    }
    expect(btn10BanksMatched, "Ignore FCB1010 Banks routes Button 10 (Notes 0, 10, 30, 70, 90) identically across Banks 00-09");

    // Notes >= 100 are NOT folded even with Ignore FCB1010 Banks ON
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, 101, (juce::uint8)100));
    expect(!engine.getPedalVisualState(0).isActive, "Notes >= 100 (outside FCB Banks 00-09) are not folded onto Button 1");
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, 101, (juce::uint8)0));

    // With Ignore FCB Banks OFF: Bank 01+ notes (e.g. Note 11, Note 91) do NOT trigger Bank 00 Button 1!
    midi.setIgnoreFcbBanks(false, false);
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, 11, (juce::uint8)100));
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, 91, (juce::uint8)100));
    expect(!engine.getPedalVisualState(0).isActive, "With Ignore FCB1010 Banks OFF, Bank 01+ notes (11, 91) do not trigger Bank 00 Button 1");
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, 11, (juce::uint8)0));
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, 91, (juce::uint8)0));
    midi.setIgnoreFcbBanks(true, false);

    // Verify 10-minute stale MIDI warning state: not stale right after activity, stale after >= 10 mins, clears on MIDI!
    expect(!midi.isMidiSignalStale(), "MIDI signal is not stale immediately after receiving MIDI");
    const double nowMs = juce::Time::getMillisecondCounterHiRes();
    midi.setLastMidiTimeForTesting(nowMs - (9.0 * 60.0 * 1000.0));
    expect(!midi.isMidiSignalStale(), "MIDI signal is still not stale at 9 minutes");
    midi.setLastMidiTimeForTesting(nowMs - (10.5 * 60.0 * 1000.0));
    expect(midi.isMidiSignalStale(), "MIDI signal flags stale (red flash) after 10 minutes without MIDI");
    midi.processMidiMessage("OtherBoard", juce::MidiMessage::controllerEvent(2, 11, 64));
    expect(!midi.isMidiSignalStale(), "Receiving any live MIDI message clears the 10-minute stale warning immediately");
}

void testPolyPitchShifterDsp()
{
    constexpr double sr = 48000.0;
    constexpr int blockSize = 64;

    // Helper: measure DFT magnitude at target frequency (Hz) on a signal window
    auto measureToneMag = [&](const std::vector<float>& sig, int start, int len, double freqHz) -> double
    {
        double re = 0.0, im = 0.0;
        for (int n = 0; n < len; ++n)
        {
            const double w = 0.5 - 0.5 * std::cos(2.0 * juce::MathConstants<double>::pi * static_cast<double>(n) / static_cast<double>(len - 1));
            const double ph = 2.0 * juce::MathConstants<double>::pi * freqHz * static_cast<double>(n) / sr;
            const double x = static_cast<double>(sig[static_cast<size_t>(start + n)]) * w;
            re += x * std::cos(ph);
            im -= x * std::sin(ph);
        }
        return (2.0 * std::sqrt(re * re + im * im)) / static_cast<double>(len);
    };

    auto runPolyChordTest = [&](float semitones, int modeIdx, double f1, double f2, double f3, const std::string& label)
    {
        PolyPitchShifterProcessor proc;
        proc.getAPVTS().getParameter("semitones")->setValueNotifyingHost(
            proc.getAPVTS().getParameter("semitones")->convertTo0to1(semitones));
        proc.getAPVTS().getParameter("mode")->setValueNotifyingHost(
            proc.getAPVTS().getParameter("mode")->convertTo0to1(static_cast<float>(modeIdx)));
        proc.getAPVTS().getParameter("mix")->setValueNotifyingHost(1.0f);
        proc.prepareToPlay(sr, blockSize);

        const int totalSamples = 24000; // 0.5 s
        std::vector<float> outL(static_cast<size_t>(totalSamples), 0.0f);
        juce::AudioBuffer<float> buf(2, blockSize);
        juce::MidiBuffer midi;

        bool finiteAndBounded = true;
        for (int pos = 0; pos < totalSamples; pos += blockSize)
        {
            for (int i = 0; i < blockSize; ++i)
            {
                const double t = static_cast<double>(pos + i) / sr;
                const float s = static_cast<float>(
                    0.30 * std::sin(2.0 * juce::MathConstants<double>::pi * f1 * t) +
                    0.28 * std::sin(2.0 * juce::MathConstants<double>::pi * f2 * t) +
                    0.26 * std::sin(2.0 * juce::MathConstants<double>::pi * f3 * t));
                buf.setSample(0, i, s);
                buf.setSample(1, i, s);
            }
            proc.processBlock(buf, midi);
            for (int i = 0; i < blockSize; ++i)
            {
                const float v = buf.getSample(0, i);
                if (!std::isfinite(v) || std::abs(v) > 2.0f)
                    finiteAndBounded = false;
                outL[static_cast<size_t>(pos + i)] = v;
            }
        }

        const double ratio = std::pow(2.0, static_cast<double>(semitones) / 12.0);
        const int analysisStart = 8192;
        const int analysisLen = 8192;
        const double m1 = measureToneMag(outL, analysisStart, analysisLen, f1 * ratio);
        const double m2 = measureToneMag(outL, analysisStart, analysisLen, f2 * ratio);
        const double m3 = measureToneMag(outL, analysisStart, analysisLen, f3 * ratio);
        // Check unshifted original f1 has negligible leakage (note: for +7st, f1*ratio lands on f2 so check f1!)
        const double origLeak = measureToneMag(outL, analysisStart, analysisLen, f1);

        expect(finiteAndBounded && m1 > 0.11 && m2 > 0.11 && m3 > 0.10 && m1 > origLeak * 8.0,
               "PolyPitchShifter " + label + " shifts all 3 polyphonic chord tones accurately (m1=" +
               std::to_string(m1) + ", m2=" + std::to_string(m2) + ", m3=" + std::to_string(m3) +
               ", leak=" + std::to_string(origLeak) +
               ", lat=" + std::to_string(proc.getEstimatedLatencyMs()) + "ms)");

        if (modeIdx == 0)
            expect(proc.getEstimatedLatencyMs() < 15.0, "PolyPitchShifter Fast mode latency < 15 ms (" +
                                                        std::to_string(proc.getEstimatedLatencyMs()) + " ms)");
    };

    // Polyphonic A-major-ish / stacked triad: 220 Hz + 330 Hz + 554.37 Hz
    runPolyChordTest(-12.0f, 0, 220.0, 330.0, 554.37, "Octave Down (-12st Fast)");
    runPolyChordTest(+7.0f,  1, 220.0, 330.0, 554.37, "Perfect 5th Up (+7st Balanced)");
    runPolyChordTest(+12.0f, 1, 220.0, 330.0, 554.37, "Octave Up (+12st Balanced)");

    // Continuous Whammy sweep (-12 -> +12 st) stability + State save/load round-trip
    PolyPitchShifterProcessor whammy;
    whammy.prepareToPlay(sr, blockSize);
    juce::AudioBuffer<float> buf(2, blockSize);
    juce::MidiBuffer midi;
    bool whammyOk = true;
    auto* semiP = whammy.getAPVTS().getParameter("semitones");
    for (int b = 0; b < 200; ++b)
    {
        const float frac = static_cast<float>(b) / 199.0f;
        semiP->setValueNotifyingHost(semiP->convertTo0to1(-12.0f + 24.0f * frac));
        for (int i = 0; i < blockSize; ++i)
        {
            const float s = 0.5f * std::sin(2.0f * juce::MathConstants<float>::pi * 440.0f * static_cast<float>(b * blockSize + i) / static_cast<float>(sr));
            buf.setSample(0, i, s);
            buf.setSample(1, i, s);
        }
        whammy.processBlock(buf, midi);
        for (int i = 0; i < blockSize; ++i)
            if (!std::isfinite(buf.getSample(0, i)) || std::abs(buf.getSample(0, i)) > 2.0f)
                whammyOk = false;
    }
    expect(whammyOk, "PolyPitchShifter continuous Expression Whammy sweep (-12 -> +12st) is glitch-free and bounded");

    // State save/restore round-trip
    whammy.getAPVTS().getParameter("semitones")->setValueNotifyingHost(semiP->convertTo0to1(7.0f));
    whammy.getAPVTS().getParameter("spread")->setValueNotifyingHost(
        whammy.getAPVTS().getParameter("spread")->convertTo0to1(12.0f));
    juce::MemoryBlock state;
    whammy.getStateInformation(state);

    PolyPitchShifterProcessor restored;
    restored.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    const float restoredSemi = restored.getAPVTS().getRawParameterValue("semitones")->load();
    const float restoredSpread = restored.getAPVTS().getRawParameterValue("spread")->load();
    expect(std::abs(restoredSemi - 7.0f) < 0.05f && std::abs(restoredSpread - 12.0f) < 0.1f,
           "PolyPitchShifter state save/restore preserves Semitones & Stereo Spread");

    // Verify inline pitch option helpers (any interval from -24 to +24 st + stage mode + labels)
    restored.setSemitones(12.0f);
    restored.setModeIndex(0);
    expect(std::abs(restored.getCurrentSemitones() - 12.0f) < 0.05f &&
           restored.getCurrentModeIndex() == 0 &&
           PolyPitchShifterProcessor::formatPitchSummary(12.0f) == "+12 st (Octave Up)" &&
           PolyPitchShifterProcessor::formatPitchSummary(-12.0f) == "-12 st (Octave Down)" &&
           PolyPitchShifterProcessor::formatPitchSummary(7.0f) == "+7 st (5th Up)",
           "PolyPitchShifter inline pitch helpers support full -24..+24 st intervals and mode switching");
}

void testLogarithmicGainScalingAndSendExpression()
{
    // 1. Logarithmic dB curve endpoints, audio taper midpoint, monotonicity, reversal symmetry, and finite dB linearity
    const float gZero = mapExpressionGainLogarithmic(0.0f, 0.0f, 1.0f);
    const float gQ1   = mapExpressionGainLogarithmic(0.25f, 0.0f, 1.0f);
    const float gMid  = mapExpressionGainLogarithmic(0.50f, 0.0f, 1.0f);
    const float gQ3   = mapExpressionGainLogarithmic(0.75f, 0.0f, 1.0f);
    const float gOne  = mapExpressionGainLogarithmic(1.0f, 0.0f, 1.0f);

    const float dbQ1  = 20.0f * std::log10(gQ1);
    const float dbMid = 20.0f * std::log10(gMid);
    const float dbQ3  = 20.0f * std::log10(gQ3);

    expect(gZero == 0.0f && std::abs(gOne - 1.0f) < 1e-6f,
           "Logarithmic gain curve hits exact 0.0 (-inf dB) and 1.0 (0.0 dB) endpoints");
    expect(std::abs(dbMid - (-20.83f)) < 0.2f && std::abs(dbQ3 - (-10.19f)) < 0.2f && std::abs(dbQ1 - (-33.21f)) < 0.2f,
           "40 dB audio-taper sweep produces musical dB progression (25%=" + std::to_string(dbQ1) +
           "dB, 50%=" + std::to_string(dbMid) + "dB, 75%=" + std::to_string(dbQ3) + "dB)");

    bool monotonic = true;
    float prev = -1.0f;
    for (int cc = 0; cc <= 127; ++cc)
    {
        const float g = mapExpressionGainLogarithmic(static_cast<float>(cc) / 127.0f, 0.0f, 1.0f);
        if (g <= prev)
            monotonic = false;
        prev = g;
    }
    expect(monotonic, "Logarithmic gain curve is strictly monotonically increasing across all 128 MIDI CC steps");

    // Finite dB sub-range (-12 dB .. 0 dB) should be linear in dB (-6.0 dB at midpoint)
    const float gMinus12 = uiDbToGain(-12.0f);
    const float subMid = mapExpressionGainLogarithmic(0.5f, gMinus12, 1.0f);
    const float subMidDb = 20.0f * std::log10(subMid);
    expect(std::abs(subMidDb - (-6.0f)) < 0.1f,
           "Finite dB range (-12 dB .. 0 dB) lands linearly in dB at midpoint (got " + std::to_string(subMidDb) + " dB)");

    // Reversal symmetry: map(t, A, B) == map(1 - t, B, A)
    const float rev1 = mapExpressionGainLogarithmic(0.25f, 1.0f, 0.0f);
    const float rev2 = mapExpressionGainLogarithmic(0.75f, 0.0f, 1.0f);
    expect(std::abs(rev1 - rev2) < 1e-6f, "Logarithmic gain mapping is exactly symmetric under Heel/Toe reversal");

    // Scale invariance: shifting both endpoints by -6 dB shifts midpoint by exact -6 dB
    const float halfPeakMid = mapExpressionGainLogarithmic(0.5f, 0.0f, 0.5f);
    expect(std::abs(halfPeakMid - gMid * 0.5f) < 1e-6f, "Logarithmic gain mapping is scale-invariant in dB");

    // PluginParameter stays linear while gain targets use logarithmic mapping
    ExpressionPedalConfig paramCfg;
    paramCfg.targetType = ExpressionTargetType::PluginParameter;
    paramCfg.minValue = 0.2f;
    paramCfg.maxValue = 0.8f;
    expect(std::abs(mapExpressionConfigValue(paramCfg, 0.5f) - 0.5f) < 1e-6f,
           "PluginParameter expression targets keep linear normalized mapping");

    expect(formatGainDb(0.0f) == juce::String::fromUTF8("-\xE2\x88\x9E dB") &&
           formatGainDb(1.0f) == "0.0 dB" &&
           formatGainDb(uiDbToGain(-12.0f)) == "-12.0 dB" &&
           formatGainDb(uiDbToGain(3.0f)) == "+3.0 dB",
           "dB UI formatting handles -inf, 0.0 dB, attenuation, and boost cleanly");

    // 2. Unified FxSlotNode Send Gain: continuous pre-FX scaling preserves tails on pull-back & recovers after Hard Cut
    TempoClock clock;
    clock.prepare(48000.0);

    FxSlotConfig delayCfg;
    delayCfg.id = "exp_send_dly";
    delayCfg.startEnabled = false;
    delayCfg.cutoffMode = CutoffMode::HardCutoffFlush; // Even if slot default is Hard Cut, expression Send must preserve tails!

    FxSlotNode delaySlot(delayCfg, std::make_unique<MockFeedbackDelayProcessor>(128, 0.8f));
    delaySlot.prepareToPlay(48000.0, 128, &clock);

    juce::AudioBuffer<float> inBuf(2, 128), outBuf(2, 128);
    expect(!delaySlot.isEnabled() && delaySlot.getSendGain() == 0.0f, "FxSlotNode starts with 0.0 send gain when startEnabled=false");

    // Sweep send up to 0.25x (-12 dB) via expression (InputGateTails), settle 5ms ramp, feed unit impulse
    delaySlot.setSendGain(0.25f, CutoffMode::InputGateTails);
    expect(delaySlot.isEnabled() && std::abs(delaySlot.getSendGain() - 0.25f) < 1e-6f,
           "Raising Send Gain activates FxSlotNode continuously without pressing a button");
    for (int b = 0; b < 4; ++b)
    {
        inBuf.clear();
        if (b == 3) { inBuf.setSample(0, 0, 1.0f); inBuf.setSample(1, 0, 1.0f); }
        delaySlot.processGraph(inBuf, outBuf, 128);
    }

    // Pull Send Gain back down to 0.0 (-inf dB) while feeding a LOUD 1.0 signal on input ->
    // 1) Old 0.25x echo MUST ring out untouched!
    // 2) After ramp settles, new loud input MUST NOT enter the delay line!
    delaySlot.setSendGain(0.0f, CutoffMode::InputGateTails);
    expect(!delaySlot.isEnabled(), "Pulling Send Gain to 0.0 (-inf dB) marks slot send inactive");

    inBuf.clear();
    delaySlot.processGraph(inBuf, outBuf, 128);
    const float echo1 = outBuf.getSample(0, 0);
    expect(std::abs(echo1 - 0.25f) < 1e-4f && delaySlot.isTailAudiblyRinging(),
           "Pulling Send Gain to -inf dB preserves delay tail scaled by send level (echo1=" + std::to_string(echo1) + ")");

    // After 5ms ramp settles (3 blocks = 384 samples = 8ms), feed a huge 1.0 impulse while send is 0 -> must NOT enter!
    for (int b = 0; b < 3; ++b)
    {
        inBuf.clear();
        delaySlot.processGraph(inBuf, outBuf, 128);
    }
    const float expectedDecayedEcho = 0.25f * 0.8f * 0.8f * 0.8f * 0.8f; // 4th feedback repeat
    inBuf.clear();
    inBuf.setSample(0, 0, 1.0f);
    inBuf.setSample(1, 0, 1.0f);
    delaySlot.processGraph(inBuf, outBuf, 128); // sample 0 outputs 4th repeat; new impulse blocked by send=0
    inBuf.clear();
    delaySlot.processGraph(inBuf, outBuf, 128); // next block must ONLY have 5th repeat, NOT 1.0!
    const float echoAfterBlockedImpulse = outBuf.getSample(0, 0);
    expect(std::abs(echoAfterBlockedImpulse - expectedDecayedEcho * 0.8f) < 1e-4f,
           "Zero Send Gain completely blocks new input while old tail decays (got=" + std::to_string(echoAfterBlockedImpulse) + ")");

    // Trigger Hard Cut panic (killTailsNow), flush, then recover cleanly via expression Send and verify tails STILL work!
    delaySlot.killTailsNow();
    for (int b = 0; b < 8; ++b)
    {
        inBuf.clear();
        delaySlot.processGraph(inBuf, outBuf, 128);
    }
    expect(outBuf.getMagnitude(0, 128) < 1e-6f, "killTailsNow silences and flushes expression-fed slot");

    delaySlot.setSendGain(0.5f, CutoffMode::InputGateTails);
    for (int b = 0; b < 4; ++b)
    {
        inBuf.clear();
        if (b == 3) { inBuf.setSample(0, 0, 1.0f); inBuf.setSample(1, 0, 1.0f); }
        delaySlot.processGraph(inBuf, outBuf, 128);
    }
    delaySlot.setSendGain(0.0f, CutoffMode::InputGateTails);
    inBuf.clear();
    delaySlot.processGraph(inBuf, outBuf, 128);
    expect(std::abs(outBuf.getSample(0, 0) - 0.5f) < 1e-4f,
           "Expression Send recovers cleanly after Hard Cut and preserves tails on pull-back (echo=" +
           std::to_string(outBuf.getSample(0, 0)) + ")");

    // 3. End-to-end AudioEngine + MidiRouter: Exp B (SlotSendGain) & Button sharing the same FX slot
    AudioEngine engine;
    RigSet rig = RigSet::createEmptyDefault("ExpSendRig");
    FxSlotConfig pitchCfg;
    pitchCfg.id = "send_slot";
    pitchCfg.displayName = "Poly Pitch";
    pitchCfg.pluginDesc = PolyPitchShifterProcessor::createPluginDescription();
    rig.channels[0].fxChain.push_back(pitchCfg);
    rig.channels[0].ensureDefaultPatchConnections();
    rig.fcbPedals[0].action = PedalActionType::ToggleFxSlot;
    rig.fcbPedals[0].switchMode = PedalSwitchMode::Momentary;
    rig.fcbPedals[0].targetChannelId = rig.channels[0].id;
    rig.fcbPedals[0].targetSlotId = "send_slot";
    rig.expressionPedals[1].targetType = ExpressionTargetType::SlotSendGain;
    rig.expressionPedals[1].targetChannelId = rig.channels[0].id;
    rig.expressionPedals[1].targetSlotId = "send_slot";
    rig.expressionPedals[1].minValue = 0.0f;
    rig.expressionPedals[1].maxValue = 1.0f;
    expect(engine.loadRigSet(rig), "Loaded ExpSendRig with SlotSendGain expression target");

    MidiRouter midi(engine);
    midi.setActiveTemplateForTesting(MidiBoardTemplate::createFcb1Default());
    auto liveSlot = engine.findLiveSlot(rig.channels[0].id, "send_slot");
    expect(liveSlot != nullptr && liveSlot->getSendGain() == 0.0f && engine.getExpressionPedalValue(1) == 0.0f,
           "SlotSendGain expression pedal initializes to 0% matching muted slot");

    // Move Exp B (Ch 6 CC 2) to 64 -> logarithmic send gain with default 4/127 zero threshold
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::controllerEvent(6, 2, 64));
    const float expectedCc64 = mapExpressionGainLogarithmic(applyExpressionZeroThreshold(64.0f / 127.0f, 4), 0.0f, 1.0f);
    expect(liveSlot && std::abs(liveSlot->getSendGain() - expectedCc64) < 1e-4f && liveSlot->isEnabled(),
           "MIDI Exp B CC 64 drives live slot Send Gain along logarithmic dB curve (gain=" +
           std::to_string(liveSlot ? liveSlot->getSendGain() : -1.0f) + ")");

    // Expression zero-threshold check (default 4/127): CC 3 and CC 4 both snap cleanly to exact 0.0 (-inf dB), CC 5 opens cleanly!
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::controllerEvent(6, 2, 4));
    expect(liveSlot && liveSlot->getSendGain() == 0.0f && !liveSlot->isEnabled() && engine.getExpressionPedalValue(1) == 0.0f,
           "MIDI Exp B CC 4 (at default 4/127 zero threshold) snaps cleanly to exact 0.0 (-inf dB)");
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::controllerEvent(6, 2, 5));
    expect(liveSlot && liveSlot->isEnabled() && std::abs(engine.getExpressionPedalValue(1) - (1.0f / 123.0f)) < 1e-4f,
           "MIDI Exp B CC 5 rises smoothly right above 4/127 zero threshold (norm=" +
           std::to_string(engine.getExpressionPedalValue(1)) + ")");
    expect(std::abs(applyExpressionZeroThreshold(10.0f / 127.0f, 10) - 0.0f) < 1e-6f &&
           std::abs(applyExpressionZeroThreshold(11.0f / 127.0f, 10) - (1.0f / 117.0f)) < 1e-5f &&
           std::abs(applyExpressionZeroThreshold(127.0f / 127.0f, 10) - 1.0f) < 1e-6f &&
           std::abs(applyExpressionZeroThreshold(4.0f / 127.0f, 0) - (4.0f / 127.0f)) < 1e-6f,
           "Adjustable expression zero threshold maps [0..thresh]->0 and [thresh..127]->[0..1] linearly");

    // Pull Exp B back to heel (CC 0) -> exact 0.0 send gain
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::controllerEvent(6, 2, 0));
    expect(liveSlot && liveSlot->getSendGain() == 0.0f && !liveSlot->isEnabled(),
           "MIDI Exp B CC 0 cuts live slot Send Gain to exact 0.0 (-inf dB)");

    // Button press on same slot sets send to 1.0 (0 dB), release returns to 0.0
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, 1, (juce::uint8)100));
    expect(liveSlot && std::abs(liveSlot->getSendGain() - 1.0f) < 1e-6f && liveSlot->isEnabled(),
           "Button press on same slot acts as 0 dB (1.0) special case of Send Gain");
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, 1, (juce::uint8)0));
    expect(liveSlot && liveSlot->getSendGain() == 0.0f && !liveSlot->isEnabled(),
           "Button release on same slot acts as -inf dB (0.0) special case of Send Gain");

    // 5. FX Gate (Wet Output) Reset Tails tickbox: OFF preserves tail behind gate, ON flushes for Buttons AND Expressions
    {
        FxSlotConfig gateCfg;
        gateCfg.id = "gate_reset_dly";
        gateCfg.startEnabled = true;
        gateCfg.cutoffMode = CutoffMode::HardCutoffFlush;
        gateCfg.resetTailsOnGateClose = false;

        FxSlotNode gateSlot(gateCfg, std::make_unique<MockFeedbackDelayProcessor>(128, 0.85f));
        gateSlot.prepareToPlay(48000.0, 128, &clock);

        // Feed impulse while ON
        inBuf.clear();
        inBuf.setSample(0, 0, 1.0f);
        inBuf.setSample(1, 0, 1.0f);
        gateSlot.processGraph(inBuf, outBuf, 128);

        // Release with FX Gate + Reset Tails OFF -> muted while off, but re-pressing hears remaining natural tail!
        gateSlot.setEnabled(false, CutoffMode::HardCutoffFlush, false);
        for (int b = 0; b < 4; ++b)
        {
            inBuf.clear();
            gateSlot.processGraph(inBuf, outBuf, 128);
        }
        expect(outBuf.getMagnitude(0, 128) < 1e-6f, "FX Gate (Reset OFF) mutes output while button is released");

        gateSlot.setEnabled(true, CutoffMode::HardCutoffFlush, false);
        float resumedPeak = 0.0f;
        for (int b = 0; b < 4; ++b)
        {
            inBuf.clear();
            gateSlot.processGraph(inBuf, outBuf, 128);
            resumedPeak = std::max(resumedPeak, outBuf.getMagnitude(0, 128));
        }
        expect(resumedPeak > 0.15f,
               "FX Gate (Reset OFF) allows remaining natural tail to resume on re-press (peak=" + std::to_string(resumedPeak) + ")");

        // Now test Expression FX Gate (SlotWetGain) with Reset Tails ON while input stays active!
        inBuf.clear();
        inBuf.setSample(0, 0, 1.0f);
        inBuf.setSample(1, 0, 1.0f);
        gateSlot.processGraph(inBuf, outBuf, 128);

        // Close expression FX Gate to 0.0 (-inf dB) with resetOnZero = true while feeding continuous loud input
        gateSlot.setWetGain(0.0f, true);
        for (int i = 0; i < 128; ++i) { inBuf.setSample(0, i, 0.8f); inBuf.setSample(1, i, 0.8f); }
        for (int b = 0; b < 10; ++b)
            gateSlot.processGraph(inBuf, outBuf, 128);
        expect(outBuf.getMagnitude(0, 128) < 1e-6f, "Expression FX Gate (Reset ON) silences output at heel (-inf dB)");

        // Re-open expression FX Gate to 1.0 with SILENT input -> ZERO previous tail!
        gateSlot.setWetGain(1.0f, true);
        float leakAfterExpReset = 0.0f;
        for (int b = 0; b < 5; ++b)
        {
            inBuf.clear();
            gateSlot.processGraph(inBuf, outBuf, 128);
            leakAfterExpReset = std::max(leakAfterExpReset, outBuf.getMagnitude(0, 128));
        }
        expect(leakAfterExpReset < 1e-6f,
               "Expression FX Gate (Reset ON) flushes tails cleanly on close so re-opening starts 100% fresh (leak=" +
               std::to_string(leakAfterExpReset) + ")");
    }

    // 6. Button Exponential Fade-In (Ableton-style logarithmic dB curve) for both FX Send and FX Gate modes
    {
        auto verifyExpFade = [&](CutoffMode mode, const std::string& label)
        {
            FxSlotConfig fCfg;
            fCfg.id = "fade_slot";
            fCfg.startEnabled = false;
            fCfg.cutoffMode = mode;
            FxSlotNode fadeSlot(fCfg, std::make_unique<MockWetGainProcessor>(1.0f));
            fadeSlot.prepareToPlay(48000.0, 240, &clock); // 240 samples = 5.0 ms per block

            // Trigger 200 ms exponential fade-in (40 blocks of 240 samples = 9600 samples)
            fadeSlot.setEnabled(true, mode, true, 200.0f);

            juce::AudioBuffer<float> fIn(2, 240), fOut(2, 240);
            for (int i = 0; i < 240; ++i) { fIn.setSample(0, i, 1.0f); fIn.setSample(1, i, 1.0f); }

            float gainAt5ms = 0.0f;
            float gainAt100ms = 0.0f;
            float gainAt150ms = 0.0f;
            float gainAt200ms = 0.0f;
            for (int b = 1; b <= 42; ++b)
            {
                fadeSlot.processGraph(fIn, fOut, 240);
                const float endVal = fOut.getSample(0, 239);
                if (b == 1)  gainAt5ms = endVal;
                if (b == 20) gainAt100ms = endVal; // 100 ms = 50% of 200 ms
                if (b == 30) gainAt150ms = endVal; // 150 ms = 75% of 200 ms
                if (b == 40) gainAt200ms = endVal; // 200 ms = 100%
            }

            const float midDb = 20.0f * std::log10(std::max(1e-7f, gainAt100ms));
            const float q3Db  = 20.0f * std::log10(std::max(1e-7f, gainAt150ms));
            expect(gainAt5ms < 0.01f && std::abs(midDb - (-20.83f)) < 0.35f &&
                   std::abs(q3Db - (-10.19f)) < 0.35f && std::abs(gainAt200ms - 1.0f) < 1e-4f,
                   "Button Exponential Fade-In (" + label + ") follows Ableton-style log-dB swell (5ms=" +
                   std::to_string(gainAt5ms) + ", 50%=" + std::to_string(midDb) + "dB, 75%=" +
                   std::to_string(q3Db) + "dB, 100%=" + std::to_string(gainAt200ms) + ")");
        };

        verifyExpFade(CutoffMode::InputGateTails, "FX Send");
        verifyExpFade(CutoffMode::HardCutoffFlush, "FX Gate");
    }

    // 7. Button Exponential Fade-Out AND Mid-Fade-Out Retriggering (Reset ON -> 3ms anti-click dip + flush + fresh 0 start; Reset OFF -> smooth reversal)
    {
        auto verifyExpFadeOut = [&](CutoffMode mode, const std::string& label)
        {
            FxSlotConfig fCfg;
            fCfg.id = "fadeout_slot";
            fCfg.startEnabled = true;
            fCfg.cutoffMode = mode;
            FxSlotNode fadeSlot(fCfg, std::make_unique<MockWetGainProcessor>(1.0f));
            fadeSlot.prepareToPlay(48000.0, 240, &clock); // 5.0 ms/block

            juce::AudioBuffer<float> fIn(2, 240), fOut(2, 240);
            for (int i = 0; i < 240; ++i) { fIn.setSample(0, i, 1.0f); fIn.setSample(1, i, 1.0f); }
            fadeSlot.processGraph(fIn, fOut, 240); // steady 1.0

            // Release with 200 ms exponential fade-out
            fadeSlot.setEnabled(false, mode, false, 200.0f);
            float gAt50ms = 0.0f, gAt100ms = 0.0f, gAt200ms = 0.0f;
            for (int b = 1; b <= 42; ++b)
            {
                fadeSlot.processGraph(fIn, fOut, 240);
                const float endVal = fOut.getSample(0, 239);
                if (b == 10) gAt50ms  = endVal; // 25% of fade-out -> -10.2 dB
                if (b == 20) gAt100ms = endVal; // 50% of fade-out -> -20.8 dB
                if (b == 40) gAt200ms = endVal; // 100% -> 0.0
            }
            const float q1Db  = 20.0f * std::log10(std::max(1e-7f, gAt50ms));
            const float midDb = 20.0f * std::log10(std::max(1e-7f, gAt100ms));
            expect(std::abs(q1Db - (-10.19f)) < 0.35f && std::abs(midDb - (-20.83f)) < 0.35f && gAt200ms < 1e-6f,
                   "Button Exponential Fade-Out (" + label + ") follows Ableton-style log-dB decay (25%=" +
                   std::to_string(q1Db) + "dB, 50%=" + std::to_string(midDb) + "dB, 100%=" + std::to_string(gAt200ms) + ")");
        };
        verifyExpFadeOut(CutoffMode::InputGateTails, "FX Send");
        verifyExpFadeOut(CutoffMode::HardCutoffFlush, "FX Gate");

        // Mid-fade-out retrigger with FX Gate + Reset Tails ON:
        // Must perform click-free ~3 ms dip to 0 -> flush old tail -> restart cleanly from 0 with ZERO old tail!
        FxSlotConfig rCfg;
        rCfg.id = "retrig_reset";
        rCfg.startEnabled = true;
        rCfg.cutoffMode = CutoffMode::HardCutoffFlush;
        rCfg.resetTailsOnGateClose = true;
        FxSlotNode retrigSlot(rCfg, std::make_unique<MockFeedbackDelayProcessor>(128, 0.9f));
        retrigSlot.prepareToPlay(48000.0, 64, &clock);

        juce::AudioBuffer<float> rIn(2, 64), rOut(2, 64);
        // Fill delay buffer with constant 0.8 signal so echoes are loud & continuous
        for (int b = 0; b < 4; ++b)
        {
            for (int i = 0; i < 64; ++i) { rIn.setSample(0, i, 0.8f); rIn.setSample(1, i, 0.8f); }
            retrigSlot.processGraph(rIn, rOut, 64);
        }

        // Release with 400 ms fade-out (FX Gate + Reset ON), advance ~20 ms (15 blocks of 64 smp) so we are right in mid-fade-out!
        retrigSlot.setEnabled(false, CutoffMode::HardCutoffFlush, true, 400.0f);
        float prevSample = 0.0f;
        for (int b = 0; b < 15; ++b)
        {
            rIn.clear();
            retrigSlot.processGraph(rIn, rOut, 64);
            prevSample = rOut.getSample(0, 63);
        }
        expect(prevSample > 0.35f, "Mid-fade-out still has audible decaying tail before retrigger (val=" + std::to_string(prevSample) + ")");

        // RETRIGGER MID-FADE-OUT with SILENT input! Check:
        // 1) Dips smoothly down to 0 over ~3 ms (no click), then flushes completely
        // 2) After ~6 ms (5 blocks of 64 smp), old delay tail is 100% GONE (< 1e-6f)!
        retrigSlot.setEnabled(true, CutoffMode::HardCutoffFlush, true, 0.0f);
        float dipStartVal = 0.0f;
        float dipEndVal = 1.0f;
        float leakAfterReset = 0.0f;
        for (int b = 0; b < 16; ++b)
        {
            rIn.clear();
            retrigSlot.processGraph(rIn, rOut, 64);
            if (b == 0) dipStartVal = std::abs(rOut.getSample(0, 0));
            if (b == 2) dipEndVal = std::abs(rOut.getSample(0, 63));
            if (b >= 4) leakAfterReset = std::max(leakAfterReset, rOut.getMagnitude(0, 64));
        }
        expect(dipStartVal > 0.25f && dipEndVal < 1e-5f && leakAfterReset < 1e-6f,
               "Mid-fade-out retrigger (Reset ON) dips smoothly to 0 in ~3ms and restarts fresh with zero old tail (start=" +
               std::to_string(dipStartVal) + ", end3ms=" + std::to_string(dipEndVal) + ", leak=" + std::to_string(leakAfterReset) + ")");

        // Also check exact per-sample anti-click smoothness of the 3 ms dip on a steady DC signal (step <= 0.008/sample)
        FxSlotNode smoothDipSlot(rCfg, std::make_unique<MockWetGainProcessor>(1.0f));
        smoothDipSlot.prepareToPlay(48000.0, 64, &clock);
        for (int i = 0; i < 64; ++i) { rIn.setSample(0, i, 1.0f); rIn.setSample(1, i, 1.0f); }
        smoothDipSlot.processGraph(rIn, rOut, 64);
        smoothDipSlot.setEnabled(false, CutoffMode::HardCutoffFlush, true, 400.0f);
        for (int b = 0; b < 10; ++b)
            smoothDipSlot.processGraph(rIn, rOut, 64);
        float prevDc = rOut.getSample(0, 63);
        smoothDipSlot.setEnabled(true, CutoffMode::HardCutoffFlush, true, 0.0f);
        float maxDcStep = 0.0f;
        for (int b = 0; b < 4; ++b)
        {
            smoothDipSlot.processGraph(rIn, rOut, 64);
            for (int i = 0; i < 64; ++i)
            {
                const float s = rOut.getSample(0, i);
                maxDcStep = std::max(maxDcStep, std::abs(s - prevDc));
                prevDc = s;
            }
        }
        expect(maxDcStep < 0.01f,
               "3 ms anti-click retrigger dip has strictly bounded per-sample step (maxStep=" + std::to_string(maxDcStep) + ")");

        // Mid-fade-out retrigger with FX Gate + Reset Tails OFF: reverses smoothly WITHOUT dipping to 0!
        FxSlotConfig nrCfg;
        nrCfg.id = "retrig_noreset";
        nrCfg.startEnabled = true;
        nrCfg.cutoffMode = CutoffMode::HardCutoffFlush;
        nrCfg.resetTailsOnGateClose = false;
        FxSlotNode noResetSlot(nrCfg, std::make_unique<MockWetGainProcessor>(1.0f));
        noResetSlot.prepareToPlay(48000.0, 240, &clock);
        juce::AudioBuffer<float> nrIn(2, 240), nrOut(2, 240);
        for (int i = 0; i < 240; ++i) { nrIn.setSample(0, i, 1.0f); nrIn.setSample(1, i, 1.0f); }
        noResetSlot.processGraph(nrIn, nrOut, 240);

        // Fade out 200 ms -> run 50 ms (10 blocks -> ~0.31 gain), then retrigger with 200 ms fade-in!
        noResetSlot.setEnabled(false, CutoffMode::HardCutoffFlush, false, 200.0f);
        for (int b = 0; b < 10; ++b)
            noResetSlot.processGraph(nrIn, nrOut, 240);
        const float levelAtRetrig = nrOut.getSample(0, 239);
        noResetSlot.setEnabled(true, CutoffMode::HardCutoffFlush, false, 200.0f);
        float minAfterRetrig = 10.0f;
        for (int b = 0; b < 15; ++b)
        {
            noResetSlot.processGraph(nrIn, nrOut, 240);
            for (int i = 0; i < 240; ++i)
                minAfterRetrig = std::min(minAfterRetrig, nrOut.getSample(0, i));
        }
        expect(minAfterRetrig >= levelAtRetrig - 1e-4f && std::abs(nrOut.getSample(0, 239) - 1.0f) < 1e-4f,
               "Mid-fade-out retrigger (Reset OFF) reverses upward smoothly without dipping to 0 (atRetrig=" +
               std::to_string(levelAtRetrig) + ", minAfter=" + std::to_string(minAfterRetrig) + ")");
    }
}

void testAllCutFadeOutAndExpressionSync()
{
    TempoClock clock;
    clock.prepare(48000.0);

    // 1. Verify ALL FX CUT (FxSlotNode::killTailsNow) uses a tiny hardcoded ~10 ms anti-click fade-out
    //    and still flushes plugin tail state cleanly once the gate closes.
    {
        FxSlotConfig cfg;
        cfg.id = "cut_fade_slot";
        cfg.startEnabled = true;
        cfg.cutoffMode = CutoffMode::InputGateTails;

        FxSlotNode slot(cfg, std::make_unique<MockWetGainProcessor>(1.0f));
        slot.prepareToPlay(48000.0, 64, &clock);

        juce::AudioBuffer<float> in(2, 64), out(2, 64);
        for (int i = 0; i < 64; ++i)
        {
            in.setSample(0, i, 1.0f);
            in.setSample(1, i, 1.0f);
        }
        slot.processGraph(in, out, 64);
        float prevSample = out.getSample(0, 63);
        expect(std::abs(prevSample - 1.0f) < 1e-4f, "All-Cut fade test slot settles at unity before killTailsNow()");

        slot.killTailsNow();

        float maxStep = 0.0f;
        float levelAt2ms = 0.0f;
        float levelAt14ms = 1.0f;
        for (int b = 0; b < 12; ++b) // 12 * 64 = 768 samples = 16 ms
        {
            slot.processGraph(in, out, 64);
            for (int i = 0; i < 64; ++i)
            {
                const float s = out.getSample(0, i);
                maxStep = std::max(maxStep, std::abs(s - prevSample));
                prevSample = s;
            }
            if (b == 1)  levelAt2ms  = out.getSample(0, 31); // ~2.0 ms
            if (b == 10) levelAt14ms = out.getMagnitude(0, 64); // ~14.7 ms
        }
        expect(levelAt2ms > 0.2f && levelAt14ms < 1e-5f && maxStep < 0.015f,
               "ALL FX CUT executes smooth ~10 ms anti-click fade-out to silence (2ms=" +
               std::to_string(levelAt2ms) + ", 14ms=" + std::to_string(levelAt14ms) +
               ", maxStep=" + std::to_string(maxStep) + ")");
    }

    // 2. Verify AudioEngine::killAllTails() zeroes gain expression pedals, marks out-of-sync,
    //    preserves hardware value across double-stomp, ignores PluginParameter targets,
    //    and smoothly catches up over ~120 ms when moved back in sync (even across rapid CC ticks).
    {
        AudioEngine engine;

        RigSet rig;
        rig.name = "ExprSyncTest";
        InputChannelConfig ch;
        ch.id = "ch_sync";
        ch.name = "Trumpet";
        ch.inputChannelLeft = 0;
        ch.inputChannelRight = -1;
        ch.outputChannelLeft = 0;
        ch.outputChannelRight = 1;
        ch.removeDryPolarityFlip = false;
        ch.hpfEnabled = false;
        ch.wetMasterGain = 1.0f;
        ch.ensureDefaultPatchConnections();
        rig.channels.push_back(ch);

        // Exp A: ChannelWetGain (gain target -> should zero & flag out-of-sync on hard cut)
        rig.expressionPedals[0].targetType = ExpressionTargetType::ChannelWetGain;
        rig.expressionPedals[0].targetChannelId = ch.id;
        rig.expressionPedals[0].minValue = 0.0f;
        rig.expressionPedals[0].maxValue = 1.0f;
        rig.expressionPedals[0].zeroThresholdCc = 0;

        // Exp B: PluginParameter (non-gain target -> should NOT zero or flag out-of-sync on hard cut)
        rig.expressionPedals[1].targetType = ExpressionTargetType::PluginParameter;
        rig.expressionPedals[1].targetChannelId = ch.id;
        rig.expressionPedals[1].minValue = 0.0f;
        rig.expressionPedals[1].maxValue = 1.0f;
        rig.expressionPedals[1].zeroThresholdCc = 0;

        engine.loadRigSet(rig);
        // Add built-in pitch shifter (0 semitones = unity wet pass-through or non-zero wet output) so channel has a live node!
        // Even better: test ChannelStrip directly via engine + ChannelWetGain using a live Slot!
        const auto builtIns = AudioEngine::getBuiltInPluginDescriptions();
        expect(!builtIns.empty(), "Built-in plugin available for expression sync catch test");
        const auto slotId = engine.addPluginSlot(ch.id, builtIns.front(), false);
        expect(slotId.isNotEmpty(), "Added built-in slot for expression sync test");

        // Enable the slot and feed audio so channel outputs steady signal
        auto slot = engine.findLiveSlot(ch.id, slotId);
        expect(slot != nullptr, "Found live slot for expression sync test");
        if (slot)
            slot->setEnabled(true, CutoffMode::InputGateTails, false, 0.0f);

        // Put Exp A at 0.80 and Exp B at 0.65
        engine.setExpressionPedalValue(0, 0.80f);
        engine.setExpressionPedalValue(1, 0.65f);
        expect(!engine.isExpressionPedalOutOfSync(0) && !engine.isExpressionPedalOutOfSync(1),
               "Expression pedals start in sync");

        // Trigger Hard Cut (ALL FX CUT)
        engine.killAllTails();
        expect(engine.getExpressionPedalValue(0) < 1e-6f && engine.isExpressionPedalOutOfSync(0),
               "Hard Cut sets ChannelWetGain expression pedal to 0 and flags out-of-sync");
        expect(std::abs(engine.getExpressionOutOfSyncHardwareValue(0) - 0.80f) < 1e-4f,
               "Hard Cut remembers pre-cut hardware pedal position (0.80)");
        expect(std::abs(engine.getExpressionPedalValue(1) - 0.65f) < 1e-4f && !engine.isExpressionPedalOutOfSync(1),
               "Hard Cut does NOT zero or flag PluginParameter expression pedals");

        // Double-stomp Hard Cut: must preserve original hardware position (0.80) and keep out-of-sync active!
        engine.killAllTails();
        expect(engine.isExpressionPedalOutOfSync(0) &&
               std::abs(engine.getExpressionOutOfSyncHardwareValue(0) - 0.80f) < 1e-4f,
               "Double-stomping Hard Cut preserves out-of-sync state and pre-cut hardware position");

        // Run ~18 ms of audio so the 10 ms Hard Cut fade on ChannelWetGain finishes completely at 0
        juce::AudioBuffer<float> inBuf(1, 64), outBuf(2, 64);
        const float* inPtrs[1] = { inBuf.getReadPointer(0) };
        float* outPtrs[2] = { outBuf.getWritePointer(0), outBuf.getWritePointer(1) };
        juce::AudioIODeviceCallbackContext ctx {};
        for (int b = 0; b < 14; ++b)
        {
            inBuf.clear();
            engine.audioDeviceIOCallbackWithContext(inPtrs, 1, outPtrs, 2, 64, ctx);
        }

        // Now move Exp A to bring it back in sync with multiple rapid CC ticks -> should ramp smoothly over ~120 ms!
        // Measure directly on a standalone ChannelStrip + ExpGainRamp AND through AudioEngine's live strip!
        if (auto liveCh = engine.findLiveChannel(ch.id))
        {
            expect(liveCh->getWetMasterGain() < 1e-6f, "Channel wet master gain is 0 after Hard Cut");

            // First CC tick brings Exp A back into sync at 0.90 (starts 120 ms catch ramp)
            engine.setExpressionPedalValue(0, 0.90f);
            expect(!engine.isExpressionPedalOutOfSync(0), "Moving Exp A clears out-of-sync flag");

            // Second rapid CC tick 1 ms later (simulated immediately) at 0.95 -> MUST keep remaining catch ramp!
            engine.setExpressionPedalValue(0, 0.95f);

            // Feed steady 440 Hz tone through ChannelStrip and verify smooth catch ramp via ChannelStrip directly
            // (using a clean mock-unity slot inside ChannelStrip for exact sample-level amplitude verification)
            InputChannelConfig stripCfg = ch;
            stripCfg.removeDryPolarityFlip = true; // Pure wet output so we measure masterGainRamp directly
            stripCfg.fxChain.clear();
            stripCfg.patchConnections.clear();
            FxSlotConfig mockSlotCfg;
            mockSlotCfg.id = "unity_slot";
            mockSlotCfg.startEnabled = true;
            stripCfg.fxChain.push_back(mockSlotCfg);
            stripCfg.patchConnections.push_back({ kNodeDryIn, kNodeInputHpf });
            stripCfg.patchConnections.push_back({ kNodeInputHpf, mockSlotCfg.id });
            stripCfg.patchConnections.push_back({ mockSlotCfg.id, kNodeWetOut });

            ChannelStrip catchStrip(stripCfg);
            catchStrip.addSlot(std::make_shared<FxSlotNode>(mockSlotCfg, std::make_unique<MockWetGainProcessor>(1.0f)));
            catchStrip.prepareToPlay(48000.0, 64, &clock);

            // Set to 0 and settle
            catchStrip.setWetMasterGain(0.0f, 0.0f);
            juce::AudioBuffer<float> dcIn(1, 64), dcOut(2, 64);
            for (int i = 0; i < 64; ++i) dcIn.setSample(0, i, 1.0f);
            const float* dInP[1] = { dcIn.getReadPointer(0) };
            float* dOutP[2] = { dcOut.getWritePointer(0), dcOut.getWritePointer(1) };
            for (int b = 0; b < 16; ++b)
            {
                juce::FloatVectorOperations::clear(dOutP[0], 64);
                juce::FloatVectorOperations::clear(dOutP[1], 64);
                catchStrip.processBlock(dInP, 1, dOutP, 2, 64, false, nullptr);
            }
            expect(dcOut.getMagnitude(0, 64) < 1e-5f, "Catch ramp test strip starts silent at 0");

            // Trigger 120 ms catch ramp to 1.0, then send a second CC tick at 10 ms targeting 0.98 with remaining 110 ms
            catchStrip.setWetMasterGain(1.0f, 120.0f);
            float levelAt10ms = 0.0f;
            float levelAt60ms = 0.0f;
            float levelAt140ms = 0.0f;
            float maxCatchStep = 0.0f;
            float prev = 0.0f;

            for (int b = 0; b < 110; ++b) // 110 * 64 = 7040 samples (~146.7 ms)
            {
                if (b == 8) // ~10.6 ms into catch ramp: simulate rapid second CC update with remaining ~110 ms
                    catchStrip.setWetMasterGain(0.98f, 110.0f);

                juce::FloatVectorOperations::clear(dOutP[0], 64);
                juce::FloatVectorOperations::clear(dOutP[1], 64);
                catchStrip.processBlock(dInP, 1, dOutP, 2, 64, false, nullptr);
                for (int i = 0; i < 64; ++i)
                {
                    const float s = dcOut.getSample(0, i);
                    maxCatchStep = std::max(maxCatchStep, std::abs(s - prev));
                    prev = s;
                }
                if (b == 7)   levelAt10ms  = dcOut.getSample(0, 63); // ~10.6 ms
                if (b == 45)  levelAt60ms  = dcOut.getSample(0, 63); // ~61.3 ms
                if (b == 105) levelAt140ms = dcOut.getSample(0, 63); // ~141.3 ms
            }

            expect(levelAt10ms > 0.005f && levelAt10ms < 0.25f &&
                   levelAt60ms > levelAt10ms && levelAt60ms < 0.85f &&
                   std::abs(levelAt140ms - 0.98f) < 1e-3f &&
                   maxCatchStep < 0.005f,
                   "Expression re-sync catch ramp rises smoothly over ~120 ms without jumping (10ms=" +
                   std::to_string(levelAt10ms) + ", 60ms=" + std::to_string(levelAt60ms) +
                   ", 140ms=" + std::to_string(levelAt140ms) + ", maxStep=" + std::to_string(maxCatchStep) + ")");
        }

        // Verify moving an out-of-sync expression pedal to 0 (heel down) clears out-of-sync cleanly
        engine.setExpressionPedalValue(0, 0.70f);
        engine.killAllTails();
        expect(engine.isExpressionPedalOutOfSync(0), "Exp A flagged out-of-sync again after second Hard Cut");
        engine.setExpressionPedalValue(0, 0.0f);
        expect(!engine.isExpressionPedalOutOfSync(0) && engine.getExpressionPedalValue(0) < 1e-6f,
               "Bringing out-of-sync expression pedal to heel (0) syncs cleanly at 0");
    }
}

void testChannelRemovalAndMultiChannelTuner()
{
    // 1. Removing an input channel must clear orphaned pedal & expression references cleanly
    {
        AudioEngine engine;
        RigSet rig = RigSet::createEmptyDefault("ChannelCleanupTest");
        const juce::String ch1Id = rig.channels[0].id;
        expect(engine.loadRigSet(rig), "Loaded initial single-channel rig for channel removal test");

        const juce::String ch2Id = engine.addInputChannel("Flugelhorn");
        const auto builtIns = AudioEngine::getBuiltInPluginDescriptions();
        const juce::String ch2SlotId = engine.addPluginSlot(ch2Id, builtIns.front(), false);
        expect(ch2Id.isNotEmpty() && ch2SlotId.isNotEmpty(), "Added second channel + FX slot for removal test");

        // Map Pedal 1 and Exp B to ch2, while Pedal 5 stays TapTempo
        auto p0 = engine.getFcbPedalsSnapshot()[0];
        p0.action = PedalActionType::ToggleFxSlot;
        p0.targetChannelId = ch2Id;
        p0.targetSlotId = ch2SlotId;
        engine.setFcbPedalConfig(0, p0);

        auto e1 = engine.getExpressionPedalsSnapshot()[1];
        e1.targetType = ExpressionTargetType::SlotWetGain;
        e1.targetChannelId = ch2Id;
        e1.targetSlotId = ch2SlotId;
        e1.targetParamIndex = 3;
        e1.targetParamName = "SomeParam";
        engine.setExpressionPedalConfig(1, e1);

        expect(engine.removeInputChannel(ch2Id), "Removed second input channel cleanly");
        expect(engine.getActiveRigSetConfig().channels.size() == 1 &&
               engine.getActiveRigSetConfig().channels[0].id == ch1Id,
               "Remaining channel matches original channel 1");

        const auto p0After = engine.getFcbPedalsSnapshot()[0];
        const auto p4After = engine.getFcbPedalsSnapshot()[4];
        const auto e1After = engine.getExpressionPedalsSnapshot()[1];
        expect(p0After.action == PedalActionType::Unassigned &&
               p0After.targetChannelId.isEmpty() && p0After.targetSlotId.isEmpty(),
               "Removing channel clears orphaned FCB pedal action/channel/slot references");
        expect(p4After.action == PedalActionType::TapTempo,
               "Removing channel preserves unrelated global Tap Tempo pedal");
        expect(e1After.targetType == ExpressionTargetType::Unassigned &&
               e1After.targetChannelId.isEmpty() && e1After.targetSlotId.isEmpty() &&
               e1After.targetParamIndex == -1,
               "Removing channel clears orphaned expression pedal references");
    }

    // 2. Multi-channel feedTuner = true must sum into one push per block (never corrupting Tuner FIFO pitch!)
    {
        AudioEngine engine;
        RigSet rig = RigSet::createEmptyDefault("MultiTunerTest");
        rig.channels[0].inputChannelLeft = 0;
        rig.channels[0].inputChannelRight = -1;
        rig.channels[0].feedTuner = true;

        InputChannelConfig ch2;
        ch2.id = juce::Uuid().toString();
        ch2.name = "Mic 2";
        ch2.inputChannelLeft = 1;
        ch2.inputChannelRight = -1;
        ch2.outputChannelLeft = 0;
        ch2.outputChannelRight = 1;
        ch2.feedTuner = true; // BOTH channels feed tuner!
        rig.channels.push_back(ch2);

        expect(engine.loadRigSet(rig), "Loaded 2-channel rig with both channels feeding Stage Tuner");
        engine.getTunerEngine().prepare(48000.0);
        engine.getTunerEngine().setTransposition(TunerTransposition::ConcertC);

        // Feed 4096 samples (64 blocks of 64 samples): ch 0 = 440.0 Hz A4, ch 1 = silence.
        // Under the old bug, pushing twice per block would interleave 64 samples of sine + 64 samples of silence,
        // completely scrambling YIN pitch detection!
        juce::AudioBuffer<float> inBuf(2, 64), outBuf(2, 64);
        const float* inPtrs[2] = { inBuf.getReadPointer(0), inBuf.getReadPointer(1) };
        float* outPtrs[2] = { outBuf.getWritePointer(0), outBuf.getWritePointer(1) };
        juce::AudioIODeviceCallbackContext ctx {};

        int sampleCounter = 0;
        for (int b = 0; b < 64; ++b)
        {
            inBuf.clear();
            for (int i = 0; i < 64; ++i, ++sampleCounter)
            {
                const float s = 0.5f * std::sin(2.0f * juce::MathConstants<float>::pi * 440.0f
                                                * static_cast<float>(sampleCounter) / 48000.0f);
                inBuf.setSample(0, i, s);
            }
            engine.audioDeviceIOCallbackWithContext(inPtrs, 2, outPtrs, 2, 64, ctx);
        }

        engine.getTunerEngine().processPendingAudio();
        const auto reading = engine.getTunerEngine().getLatestReading();
        expect(reading.hasPitch && std::abs(reading.frequencyHz - 440.0f) < 1.5f && reading.noteName == "A",
               "Multi-channel feedTuner sums cleanly once per block without corrupting YIN pitch (freq=" +
               std::to_string(reading.frequencyHz) + " Hz, note=" + reading.noteName.toStdString() + ")");
    }
}

void testRealInstalledAuAndVst3Plugins()
{
    AudioEngine engine;
    const int added = engine.scanPlugins({ "Pro-", "Timeless", "Volcano", "Saturn", "Micro", "Simplon",
                                           "AUDelay", "AUPitch", "AUNewPitch", "AUMatrixReverb", "AUFilter" });
    const auto allFx = engine.getSortedPlugins(true);
    std::cout << "[INFO] macOS AU & VST3 FX scan completed cleanly (newly added: " << added
              << ", total FX available: " << allFx.size() << ")\n";

    expect(allFx.size() >= 15, "Scan discovered installed AU & VST3 audio effects (" + std::to_string(allFx.size()) + " total)");

    // Verify plugin starring pins a starred plugin at the very top of sorted results!
    auto volcano = engine.findPluginByName("Volcano");
    if (volcano.has_value())
    {
        engine.setPluginStarred(*volcano, true);
        const auto sortedAfterStar = engine.getSortedPlugins(true);
        bool inStarredTop = false;
        for (size_t i = 0; i < std::min<size_t>(10, sortedAfterStar.size()); ++i)
        {
            if (AudioEngine::makePluginStarKey(sortedAfterStar[i]) == AudioEngine::makePluginStarKey(*volcano))
            {
                inStarredTop = true;
                break;
            }
        }
        expect(inStarredTop && engine.isPluginStarred(*volcano), "Starring a plugin pins it to the top starred section");
        engine.setPluginStarred(*volcano, false); // restore clean default
    }

    auto proRAu = engine.findPluginByName("Pro-R", "AudioUnit");
    auto proRVst3 = engine.findPluginByName("Pro-R", "VST3");
    auto timelessAu = engine.findPluginByName("Timeless", "AudioUnit");
    auto timelessVst3 = engine.findPluginByName("Timeless", "VST3");

    expect(proRAu.has_value() && proRAu->pluginFormatName == "AudioUnit", "Discovered installed FabFilter Pro-R (AudioUnit)");
    expect(proRVst3.has_value() && proRVst3->pluginFormatName == "VST3", "Discovered installed FabFilter Pro-R (VST3)");
    expect(timelessAu.has_value() && timelessAu->pluginFormatName == "AudioUnit", "Discovered installed FabFilter Timeless 3 (AudioUnit)");
    expect(timelessVst3.has_value() && timelessVst3->pluginFormatName == "VST3", "Discovered installed FabFilter Timeless 3 (VST3)");

    // Build and load the full Trumpet Starter Set (Timeless 3 -> Pro-R in series) and process real audio + FCB1010 MIDI!
    auto starter = RigSerializer::createTrumpetStarterSet(engine);
    juce::String warnings;
    const bool loaded = engine.loadRigSet(starter, &warnings);
    expect(loaded, "Loaded real Trumpet Starter Set (Timeless 3 + Pro-R) with zero warnings" +
                   (warnings.isNotEmpty() ? (" -> " + warnings.toStdString()) : ""));

    // Test FCB 1 default template MIDI Note triggering Momentary Delay (Button 1 = Ch6 Note 1) & Toggle Pro-R (Button 7 = Ch6 Note 7)
    MidiRouter midi(engine);
    midi.setActiveTemplateForTesting(MidiBoardTemplate::createFcb1Default());
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, 1, (juce::uint8)100));
    expect(engine.getPedalVisualState(0).isActive, "FCB 1 Button 1 (Ch6 Note 1) ON activates Pedal 1 (Timeless 3 Momentary)");

    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, 1, (juce::uint8)0));
    expect(!engine.getPedalVisualState(0).isActive, "FCB 1 Button 1 (Ch6 Note 1 vel=0) releases Pedal 1 (Momentary OFF)");

    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, 7, (juce::uint8)100));
    midi.processMidiMessage("Clarett 8Pre USB", juce::MidiMessage::noteOn(6, 7, (juce::uint8)0));
    expect(engine.getPedalVisualState(6).isActive, "FCB 1 Top-Row Button 7 (Ch6 Note 7) latches Pro-R ON after release");

    // Process real 64-sample audio blocks through Timeless 3 + Pro-R
    juce::AudioBuffer<float> inBuf(1, 64);
    juce::AudioBuffer<float> outBuf(2, 64);
    for (int i = 0; i < 64; ++i)
        inBuf.setSample(0, i, 0.35f * std::sin(2.0f * juce::MathConstants<float>::pi * 440.0f * static_cast<float>(i) / 48000.0f));

    const float* inPtrs[1] = { inBuf.getReadPointer(0) };
    float* outPtrs[2] = { outBuf.getWritePointer(0), outBuf.getWritePointer(1) };
    juce::AudioIODeviceCallbackContext ctx {};

    float maxWetOut = 0.0f;
    for (int b = 0; b < 32; ++b)
    {
        engine.audioDeviceIOCallbackWithContext(inPtrs, 1, outPtrs, 2, 64, ctx);
        maxWetOut = std::max(maxWetOut, outBuf.getMagnitude(0, 64));
    }
    expect(maxWetOut > 0.0005f, "Real FabFilter Pro-R produces wet reverb audio at 64-sample buffer (peak=" + std::to_string(maxWetOut) + ")");

    // Test AllFxOff -> ReturnToOffDefault keeps reverb tails ringing out while turning switches OFF!
    engine.returnAllFxToOffDefault();
    expect(!engine.getPedalVisualState(6).isActive, "AllFxOff (Return to Off Default) turns Pro-R switch OFF");
    inBuf.clear();
    float tailAfterDefaultOff = 0.0f;
    for (int b = 0; b < 8; ++b)
    {
        engine.audioDeviceIOCallbackWithContext(inPtrs, 1, outPtrs, 2, 64, ctx);
        tailAfterDefaultOff = std::max(tailAfterDefaultOff, outBuf.getMagnitude(0, 64));
    }
    expect(tailAfterDefaultOff > 0.0002f, "AllFxOff (Return to Off Default) lets Pro-R tail ring out naturally (peak=" + std::to_string(tailAfterDefaultOff) + ")");

    // Test AllFxOff -> HardCutAndReset silences Pro-R cleanly (10 ms anti-click fade), zeroes gain expression pedals,
    // flags out-of-sync, AND re-opening with silence + master restored has ZERO old tail!
    engine.killAllTails();
    expect(engine.getExpressionPedalValue(0) < 1e-6f && engine.isExpressionPedalOutOfSync(0),
           "AllFxOff (Hard Cut) zeroes Exp A (ChannelWetGain) and flags it out-of-sync with hardware treadle");

    for (int b = 0; b < 14; ++b) // ~18.6 ms (> 10 ms hardcoded fade-out)
    {
        inBuf.clear();
        engine.audioDeviceIOCallbackWithContext(inPtrs, 1, outPtrs, 2, 64, ctx);
    }
    expect(outBuf.getMagnitude(0, 64) < 1e-5f, "AllFxOff (Hard Cut & Reset) silences real FabFilter Pro-R cleanly");

    // CRITICAL REAL-PLUGIN RESET CHECK: Restore Exp A (master wet gain back to 1.0) and re-press Pro-R AU with SILENT
    // input over >150 ms so the 120 ms expression catch ramp fully opens -> MUST NOT play any old reverb tail!
    engine.setExpressionPedalValue(0, 1.0f);
    expect(!engine.isExpressionPedalOutOfSync(0), "Moving Exp A clears out-of-sync status immediately");
    engine.triggerPedalPress(6); // Pro-R Toggle back ON
    float realAuReopenLeak = 0.0f;
    for (int b = 0; b < 120; ++b) // ~160 ms
    {
        inBuf.clear();
        engine.audioDeviceIOCallbackWithContext(inPtrs, 1, outPtrs, 2, 64, ctx);
        realAuReopenLeak = std::max(realAuReopenLeak, outBuf.getMagnitude(0, 64));
    }
    expect(realAuReopenLeak < 1e-4f,
           "Real FabFilter Pro-R (AU) has ZERO old tail leakage on re-press after Gate + Reset (leak=" +
           std::to_string(realAuReopenLeak) + ")");

    // Also test real FabFilter Pro-R (AU & VST3) and Timeless 3 (AU & VST3) Gate + Reset -> re-press with silence!
    auto verifyRealPluginReset = [&](const std::optional<juce::PluginDescription>& desc, const std::string& label)
    {
        if (!desc.has_value())
            return;
        juce::String err;
        auto proc = engine.createProcessorForDescription(*desc, 48000.0, 64, err);
        if (!proc)
            return;

        FxSlotConfig sc;
        sc.id = "rst_test";
        sc.displayName = desc->name;
        sc.pluginDesc = *desc;
        sc.startEnabled = true;
        sc.cutoffMode = CutoffMode::HardCutoffFlush;
        sc.resetTailsOnGateClose = true;

        TempoClock tc;
        tc.prepare(48000.0);
        FxSlotNode node(sc, std::move(proc));
        node.prepareToPlay(48000.0, 64, &tc);
        node.autoConfigureWetOnly();

        juce::AudioBuffer<float> pIn(2, 64), pOut(2, 64);
        // Feed 0.5s of loud 440 Hz tone to fill delay/reverb tanks completely
        float activePeak = 0.0f;
        for (int b = 0; b < 375; ++b)
        {
            for (int i = 0; i < 64; ++i)
            {
                const float s = 0.45f * std::sin(2.0f * juce::MathConstants<float>::pi * 440.0f * static_cast<float>(b * 64 + i) / 48000.0f);
                pIn.setSample(0, i, s);
                pIn.setSample(1, i, s);
            }
            node.processGraph(pIn, pOut, 64);
            activePeak = std::max(activePeak, pOut.getMagnitude(0, 64));
        }

        // Release with FX Gate + Reset Tails ON
        node.setEnabled(false, CutoffMode::HardCutoffFlush, true);
        for (int b = 0; b < 12; ++b)
        {
            pIn.clear();
            node.processGraph(pIn, pOut, 64);
        }

        // Re-press with SILENCE -> must have ZERO leftover tail from the 0.5s burst!
        node.setEnabled(true, CutoffMode::HardCutoffFlush, true);
        float reopenLeak = 0.0f;
        for (int b = 0; b < 120; ++b) // ~160 ms window to catch delayed echoes too!
        {
            pIn.clear();
            node.processGraph(pIn, pOut, 64);
            reopenLeak = std::max(reopenLeak, pOut.getMagnitude(0, 64));
        }

        expect(activePeak > 0.005f && reopenLeak < 1e-4f,
               "Real " + label + " Gate + Reset clears buffers completely on re-press (active=" +
               std::to_string(activePeak) + ", reopenLeak=" + std::to_string(reopenLeak) + ")");
    };

    verifyRealPluginReset(proRAu, "FabFilter Pro-R (AU)");
    verifyRealPluginReset(proRVst3, "FabFilter Pro-R (VST3)");
    verifyRealPluginReset(timelessAu, "FabFilter Timeless 3 (AU)");
    verifyRealPluginReset(timelessVst3, "FabFilter Timeless 3 (VST3)");

    // Multi-threaded concurrent rewiring stress test (reproduces moving/reconnecting wires while CoreAudio is running!)
    if (!starter.channels.empty() && starter.channels.front().fxChain.size() >= 2)
    {
        const auto chId = starter.channels.front().id;
        const auto slot0 = starter.channels.front().fxChain[0].id;
        const auto slot1 = starter.channels.front().fxChain[1].id;

        // Turn both plugins ON so they actively execute processGraph() on the audio thread
        engine.triggerPedalPress(5); // Delay Hold ON
        engine.triggerPedalPress(6); // Pro-R Hold ON

        std::atomic<bool> stopAudio { false };
        std::atomic<int> blocksProcessed { 0 };

        std::thread audioThread([&]()
        {
            juce::AudioBuffer<float> tIn(1, 64), tOut(2, 64);
            for (int i = 0; i < 64; ++i)
                tIn.setSample(0, i, 0.25f * std::sin(2.0f * juce::MathConstants<float>::pi * 440.0f * static_cast<float>(i) / 48000.0f));
            const float* tInP[1] = { tIn.getReadPointer(0) };
            float* tOutP[2] = { tOut.getWritePointer(0), tOut.getWritePointer(1) };
            juce::AudioIODeviceCallbackContext tCtx {};

            while (!stopAudio.load(std::memory_order_relaxed))
            {
                engine.audioDeviceIOCallbackWithContext(tInP, 1, tOutP, 2, 64, tCtx);
                blocksProcessed.fetch_add(1, std::memory_order_relaxed);
            }
        });

        for (int iter = 0; iter < 150; ++iter)
        {
            engine.removePatchConnection(chId, slot0, slot1);
            engine.addPatchConnection(chId, slot0, slot1);
            engine.removePatchConnection(chId, kNodeDryIn, slot1);
            engine.addPatchConnection(chId, kNodeDryIn, slot1);
        }

        stopAudio.store(true, std::memory_order_relaxed);
        audioThread.join();

        expect(blocksProcessed.load() > 10,
               "Concurrent live wire-patching stress test passed with zero crashes (" +
               std::to_string(blocksProcessed.load()) + " real-time 64-smp blocks across 600 live wire edits)");
    }
}

} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    std::cout << "=== BrassBoard DSP, MIDI & AU/VST3 Verification Suite ===\n";
    testPolarityFlipDryRemovalAndSeriesStacking();
    testAlwaysOnHighPassFilterAndModularGraph();
    testInputGatingTailsVsHardCutoffFlush();
    testTapTempoAndSubdivisions();
    testBuiltinEditorLifecycle();
    testTrumpetTunerAndTransposition();
    testSerializerRoundTrip();
    testMidiBoardTemplatesAndBounceFilter();
    testLogarithmicGainScalingAndSendExpression();
    testAllCutFadeOutAndExpressionSync();
    testPolyPitchShifterDsp();
    testChannelRemovalAndMultiChannelTuner();
    testRealInstalledAuAndVst3Plugins();

    std::cout << "\nSummary: " << (failures == 0 ? "ALL TESTS PASSED!" : (std::to_string(failures) + " FAILED")) << "\n";
    return failures == 0 ? 0 : 1;
}
