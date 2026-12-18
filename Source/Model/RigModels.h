#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <vector>

namespace brassboard {

inline constexpr const char* kNodeDryIn    = "dry_in";
inline constexpr const char* kNodeInputHpf = "input_hpf";
inline constexpr const char* kNodeWetOut   = "wet_out";

struct PatchConnection
{
    juce::String fromNodeId;
    juce::String toNodeId;

    bool operator==(const PatchConnection& other) const noexcept
    {
        return fromNodeId == other.fromNodeId && toNodeId == other.toNodeId;
    }
};

enum class CutoffMode
{
    InputGateTails = 0,  // Control Input Volume: cuts audio entering the plugin so reverb/delay tails ring out
    HardCutoffFlush = 1  // Control Output Volume: gates output quickly (optionally resets/flushes tails when closed)
};

inline juce::String sanitizeLegalFileName(const juce::String& name, const juce::String& fallback)
{
    auto safe = juce::File::createLegalFileName(name.trim());
    return safe.isEmpty() ? fallback : safe;
}

inline bool isPreFxUtilityPluginName(const juce::String& pluginName)
{
    const auto ln = pluginName.toLowerCase();
    return ln.contains("pro-q") || ln.contains(" eq") || ln.endsWith("eq")
        || ln.contains("equalizer") || ln.contains("high-pass") || ln.contains("highpass")
        || ln.contains("hpf") || ln.contains("pro-c") || ln.contains("pro-g")
        || ln.contains("pro-mb") || ln.contains("soothe");
}

enum class DelaySyncMode
{
    Off = 0,
    HostBpmSync = 1,       // Plugin locks to host AudioPlayHead BPM natively (e.g. Timeless 3)
    BeatFractionParam = 2, // Drives a plugin delay-time parameter from tapped BPM * beat fraction
    FixedMsParam = 3       // Drives a plugin delay-time parameter to a fixed millisecond time
};

enum class BeatFraction
{
    Whole = 0,
    Half,
    DottedHalf,
    TripletHalf,
    Quarter,
    DottedQuarter,
    TripletQuarter,
    Eighth,
    DottedEighth,
    TripletEighth,
    Sixteenth,
    DottedSixteenth,
    TripletSixteenth
};

inline juce::String beatFractionToString(BeatFraction f)
{
    switch (f)
    {
        case BeatFraction::Whole:            return "1/1";
        case BeatFraction::Half:             return "1/2";
        case BeatFraction::DottedHalf:       return "1/2D";
        case BeatFraction::TripletHalf:      return "1/2T";
        case BeatFraction::Quarter:          return "1/4";
        case BeatFraction::DottedQuarter:    return "1/4D";
        case BeatFraction::TripletQuarter:   return "1/4T";
        case BeatFraction::Eighth:           return "1/8";
        case BeatFraction::DottedEighth:     return "1/8D";
        case BeatFraction::TripletEighth:    return "1/8T";
        case BeatFraction::Sixteenth:        return "1/16";
        case BeatFraction::DottedSixteenth:  return "1/16D";
        case BeatFraction::TripletSixteenth: return "1/16T";
    }
    return "1/4";
}

inline double beatFractionQuarterMultiplier(BeatFraction f)
{
    switch (f)
    {
        case BeatFraction::Whole:            return 4.0;
        case BeatFraction::Half:             return 2.0;
        case BeatFraction::DottedHalf:       return 3.0;
        case BeatFraction::TripletHalf:      return 4.0 / 3.0;
        case BeatFraction::Quarter:          return 1.0;
        case BeatFraction::DottedQuarter:    return 1.5;
        case BeatFraction::TripletQuarter:   return 2.0 / 3.0;
        case BeatFraction::Eighth:           return 0.5;
        case BeatFraction::DottedEighth:     return 0.75;
        case BeatFraction::TripletEighth:    return 1.0 / 3.0;
        case BeatFraction::Sixteenth:        return 0.25;
        case BeatFraction::DottedSixteenth:  return 0.375;
        case BeatFraction::TripletSixteenth: return 1.0 / 6.0;
    }
    return 1.0;
}

inline double computeDelayMs(double bpm, BeatFraction fraction)
{
    const double clampedBpm = juce::jlimit(20.0, 300.0, bpm);
    const double quarterMs = 60000.0 / clampedBpm;
    return quarterMs * beatFractionQuarterMultiplier(fraction);
}

struct DelaySyncConfig
{
    DelaySyncMode mode = DelaySyncMode::Off;
    BeatFraction fraction = BeatFraction::DottedEighth;
    double fixedMs = 375.0;
    int targetParamIndex = -1;
    juce::String targetParamName;
    double paramMinMs = 0.0;
    double paramMaxMs = 2000.0;
};

struct FxSlotConfig
{
    juce::String id;
    juce::String displayName;
    juce::PluginDescription pluginDesc;
    juce::String pluginStateBase64;
    bool startEnabled = false;
    bool alwaysOnUtility = false; // Automatically derived from whether any pedal/expression controls input or output volume
    CutoffMode cutoffMode = CutoffMode::InputGateTails;
    bool resetTailsOnGateClose = true; // Used when cutoffMode == HardCutoffFlush (Control Output Volume)
    float wetGain = 1.0f;
    DelaySyncConfig delaySync;

    // Visual node coordinates inside the Patch Graph Editor
    float nodeX = 360.0f;
    float nodeY = 120.0f;
};

struct InputChannelConfig
{
    juce::String id;
    juce::String name = "Trumpet";
    int inputChannelLeft = 0;   // 0-based CoreAudio input channel (Clarett Ch 1 = 0)
    int inputChannelRight = -1; // -1 = Mono input duplicated to stereo FX bus
    int outputChannelLeft = 0;  // 0-based CoreAudio output pair
    int outputChannelRight = 1;
    bool removeDryPolarityFlip = true; // Wet-only mode for Focusrite Clarett zero-latency direct monitor
    float wetMasterGain = 1.0f;
    bool feedTuner = true;

    // Default inline Input High-Pass Filter (post-tuner, pre-FX; no separate graph node required)
    bool hpfEnabled = true;
    float hpfCutoffHz = 100.0f; // 20 Hz .. 400 Hz
    int hpfSlopeDb = 24;        // 12 or 24 dB/oct Butterworth

    // Built-in node positions for the visual Patch Graph Editor
    float dryInX = 24.0f,  dryInY = 96.0f;
    float wetOutX = 620.0f, wetOutY = 96.0f;

    std::vector<FxSlotConfig> fxChain;
    std::vector<PatchConnection> patchConnections;

    FxSlotConfig* findSlot(const juce::String& slotId) noexcept
    {
        for (auto& s : fxChain)
            if (s.id == slotId)
                return &s;
        return nullptr;
    }

    const FxSlotConfig* findSlot(const juce::String& slotId) const noexcept
    {
        for (const auto& s : fxChain)
            if (s.id == slotId)
                return &s;
        return nullptr;
    }

    bool hasConnection(const juce::String& fromId, const juce::String& toId) const
    {
        for (const auto& c : patchConnections)
            if (c.fromNodeId == fromId && c.toNodeId == toId)
                return true;
        return false;
    }

    bool wouldCreateCycle(const juce::String& fromId, const juce::String& toId) const
    {
        if (fromId == toId)
            return true;
        if (toId == kNodeDryIn || fromId == kNodeWetOut)
            return true;

        // BFS/DFS starting at toId: if we can reach fromId, adding fromId -> toId creates a cycle!
        std::vector<juce::String> stack { toId };
        std::vector<juce::String> visited;
        while (!stack.empty())
        {
            auto cur = stack.back();
            stack.pop_back();
            if (cur == fromId)
                return true;
            if (std::find(visited.begin(), visited.end(), cur) != visited.end())
                continue;
            visited.push_back(cur);
            for (const auto& c : patchConnections)
                if (c.fromNodeId == cur)
                    stack.push_back(c.toNodeId);
        }
        return false;
    }

    // Migrates legacy sets that wired through the old mandatory kNodeInputHpf node so
    // they wire cleanly through DRY IN (which now runs the default inline Input HPF).
    void migrateLegacyInputHpfConnections()
    {
        bool hasLegacy = false;
        for (const auto& c : patchConnections)
        {
            if (c.fromNodeId == kNodeInputHpf || c.toNodeId == kNodeInputHpf)
            {
                hasLegacy = true;
                break;
            }
        }
        if (!hasLegacy)
            return;

        std::vector<juce::String> incomingSources;
        std::vector<juce::String> outgoingTargets;
        std::vector<PatchConnection> remaining;

        for (const auto& c : patchConnections)
        {
            if (c.toNodeId == kNodeInputHpf)
            {
                if (c.fromNodeId != kNodeInputHpf
                    && std::find(incomingSources.begin(), incomingSources.end(), c.fromNodeId) == incomingSources.end())
                    incomingSources.push_back(c.fromNodeId);
            }
            else if (c.fromNodeId == kNodeInputHpf)
            {
                if (c.toNodeId != kNodeInputHpf
                    && std::find(outgoingTargets.begin(), outgoingTargets.end(), c.toNodeId) == outgoingTargets.end())
                    outgoingTargets.push_back(c.toNodeId);
            }
            else
            {
                remaining.push_back(c);
            }
        }

        if (incomingSources.empty())
            incomingSources.push_back(kNodeDryIn);

        patchConnections = std::move(remaining);

        for (const auto& src : incomingSources)
        {
            for (const auto& dst : outgoingTargets)
            {
                if (src != dst && !hasConnection(src, dst) && !wouldCreateCycle(src, dst))
                    patchConnections.push_back({ src, dst });
            }
        }
    }

    // Builds clean default series-capable wet-only connections for a list of (slotId, isAlwaysOnUtility) pairs
    static std::vector<PatchConnection> buildDefaultPatchConnections(const std::vector<std::pair<juce::String, bool>>& orderedSlots)
    {
        std::vector<PatchConnection> conns;
        juce::String feedSource = kNodeDryIn;
        std::vector<juce::String> upstreamWetSlots;

        for (const auto& [slotId, isUtility] : orderedSlots)
        {
            if (isUtility)
            {
                conns.push_back({ feedSource, slotId });
                feedSource = slotId;
            }
            else
            {
                conns.push_back({ feedSource, slotId });
                for (const auto& prevWet : upstreamWetSlots)
                    conns.push_back({ prevWet, slotId });
                conns.push_back({ slotId, kNodeWetOut });
                upstreamWetSlots.push_back(slotId);
            }
        }
        return conns;
    }

    // Populates default clean series-capable wet-only connections if patchConnections is empty
    void ensureDefaultPatchConnections()
    {
        if (!patchConnections.empty())
            return;

        std::vector<std::pair<juce::String, bool>> ordered;
        ordered.reserve(fxChain.size());
        for (const auto& slot : fxChain)
            ordered.emplace_back(slot.id, slot.alwaysOnUtility);
        patchConnections = buildDefaultPatchConnections(ordered);
    }

    void autoLayoutNodes()
    {
        dryInX = 22.0f;  dryInY = 96.0f;

        // Simple topological column depth for clean left-to-right stage readability
        auto computeDepth = [&](const juce::String& targetId) -> int
        {
            std::function<int(const juce::String&, int)> dfs = [&](const juce::String& nodeId, int guard) -> int
            {
                if (guard > 16) return 1;
                if (nodeId == kNodeDryIn || nodeId == kNodeInputHpf) return 0;
                int best = 1;
                for (const auto& c : patchConnections)
                {
                    if (c.toNodeId == nodeId)
                        best = std::max(best, dfs(c.fromNodeId, guard + 1) + 1);
                }
                return best;
            };
            return dfs(targetId, 0);
        };

        std::map<int, std::vector<size_t>> cols;
        int maxCol = 1;
        for (size_t i = 0; i < fxChain.size(); ++i)
        {
            int col = computeDepth(fxChain[i].id);
            cols[col].push_back(i);
            maxCol = std::max(maxCol, col);
        }

        const float colStep = 188.0f;
        const float rowStep = 102.0f;
        for (const auto& [col, indices] : cols)
        {
            const float x = 22.0f + static_cast<float>(col) * colStep;
            const float totalH = static_cast<float>(indices.size() - 1) * rowStep;
            const float startY = std::max(24.0f, 96.0f - totalH * 0.5f);
            for (size_t r = 0; r < indices.size(); ++r)
            {
                fxChain[indices[r]].nodeX = x;
                fxChain[indices[r]].nodeY = startY + static_cast<float>(r) * rowStep;
            }
        }

        wetOutX = 22.0f + static_cast<float>(fxChain.empty() ? 1 : (maxCol + 1)) * colStep;
        wetOutY = 96.0f;
    }
};

enum class MidiTriggerType
{
    Note = 0,
    CC = 1,
    ProgramChange = 2,
    BoardTemplate = 3 // Default: resolves named control ("Button 1".."Button 10", "Expr A", "Expr B") via active board template (e.g. "FCB 1")
};

struct MidiTrigger
{
    MidiTriggerType type = MidiTriggerType::BoardTemplate;
    juce::String deviceName;          // Empty = match any connected MIDI input
    int midiChannel = 6;              // 0 = Any channel, 1-16 = specific MIDI channel
    int number = 1;                   // Note 0-127, CC 0-127, or PC 0-127
    juce::String templateControl = "Button 1"; // Named control in active MIDI board template when type == BoardTemplate

    juce::String toShortString() const
    {
        if (type == MidiTriggerType::BoardTemplate)
            return "FCB " + (templateControl.isNotEmpty() ? templateControl : "?");

        juce::String chPrefix = (midiChannel > 0) ? ("Ch" + juce::String(midiChannel) + " ") : "";
        switch (type)
        {
            case MidiTriggerType::Note:
                return chPrefix + "N" + juce::String(number) + " (" + juce::MidiMessage::getMidiNoteName(number, true, true, 4) + ")";
            case MidiTriggerType::CC:
                return chPrefix + "CC " + juce::String(number);
            case MidiTriggerType::ProgramChange:
                return chPrefix + "PC " + juce::String(number);
            case MidiTriggerType::BoardTemplate:
                break;
        }
        return "--";
    }
};

enum class PedalSwitchMode
{
    Momentary = 0,
    Toggle = 1
};

enum class PedalActionType
{
    Unassigned = 0,
    ToggleFxSlot = 1,
    TapTempo = 2,
    AllFxOff = 3 // Cuts all FX hard+reset OR returns all FX to their default off state
};

enum class AllFxOffMode
{
    HardCutAndReset = 0,    // Cuts all FX immediately and flushes tails
    ReturnToOffDefault = 1  // Turns all FX off using each slot's default off behavior (e.g. keeps tails)
};

struct FcbPedalConfig
{
    int pedalNumber = 1; // 1-5 bottom row (Momentary default), 6-10 top row (Toggle default)
    juce::String label;
    juce::uint32 accentColorArgb = 0xFF38BDF8;
    MidiTrigger trigger;
    PedalSwitchMode switchMode = PedalSwitchMode::Momentary;
    PedalActionType action = PedalActionType::Unassigned;
    juce::String targetChannelId;
    juce::String targetSlotId;
    CutoffMode releaseCutoffMode = CutoffMode::InputGateTails; // FX Send (Input / Tails) vs FX Gate (Wet Output)
    bool resetTailsOnGateClose = true;                         // Used with FX Gate: flush plugin tails when closed so re-press starts fresh
    bool fadeInEnabled = false;                                // Optional Ableton-style exponential fade-in when button activates FX
    float fadeInMs = 350.0f;                                   // Exponential fade-in duration (10..5000 ms)
    bool fadeOutEnabled = false;                               // Optional Ableton-style exponential fade-out when button releases FX
    float fadeOutMs = 350.0f;                                  // Exponential fade-out duration (10..5000 ms)
    AllFxOffMode allOffMode = AllFxOffMode::HardCutAndReset;   // Used when action == AllFxOff
};

enum class ExpressionTargetType
{
    Unassigned = 0,
    ChannelWetGain = 1,
    SlotWetGain = 2,   // FX Gate (Wet Output)
    PluginParameter = 3,
    SlotSendGain = 4   // FX Send (Input / Tails)
};

struct ExpressionPedalConfig
{
    int index = 0; // 0 = Exp A, 1 = Exp B
    juce::String label = "EXP A";
    juce::uint32 accentColorArgb = 0xFFF59E0B;
    MidiTrigger trigger;
    ExpressionTargetType targetType = ExpressionTargetType::Unassigned;
    juce::String targetChannelId;
    juce::String targetSlotId;
    int targetParamIndex = -1;
    juce::String targetParamName;
    float minValue = 0.0f;
    float maxValue = 1.0f;
    bool resetTailsOnGateClose = false; // Used with FX Gate (Wet Output): flush plugin tails when closed to -∞ dB
    int zeroThresholdCc = 4;            // Heel deadzone: MIDI CC <= threshold maps cleanly to 0.0 (0..30, default 4/127)
};

// Logarithmic decibel scaling utilities for expression pedals and gain controls.
inline constexpr float kGainSilenceDb = -60.0f; // Slider floor displayed as "-∞ dB" (maps to exact 0.0 linear)
inline constexpr float kGainMaxDb     =   6.0f; // +6.0 dB boost ceiling
inline constexpr float kGainMaxLinear =   2.0f; // Clamped linear ceiling (+6.02 dB)
inline constexpr float kGainMuteEps   =   1e-6f; // -120 dB exact-mute threshold

inline bool isGainExpressionTarget(ExpressionTargetType t) noexcept
{
    return t == ExpressionTargetType::ChannelWetGain
        || t == ExpressionTargetType::SlotSendGain
        || t == ExpressionTargetType::SlotWetGain;
}

// Convert linear gain [0..2] to UI slider dB [kGainSilenceDb..kGainMaxDb] (0.0 -> kGainSilenceDb).
inline float gainToUiDb(float linearGain) noexcept
{
    if (linearGain <= kGainMuteEps)
        return kGainSilenceDb;
    const float db = juce::Decibels::gainToDecibels(linearGain, kGainSilenceDb);
    return juce::jlimit(kGainSilenceDb, kGainMaxDb, db);
}

// Convert UI slider dB [kGainSilenceDb..kGainMaxDb] to linear gain (<= kGainSilenceDb + 0.05 -> exact 0.0).
inline float uiDbToGain(float db) noexcept
{
    if (db <= kGainSilenceDb + 0.05f)
        return 0.0f;
    return juce::jlimit(0.0f, kGainMaxLinear, juce::Decibels::decibelsToGain(db, kGainSilenceDb));
}

// Format a linear gain cleanly in decibels: "-∞ dB", "-18.2 dB", "0.0 dB", "+3.0 dB".
inline juce::String formatGainDb(float linearGain, int decimals = 1)
{
    if (linearGain <= kGainMuteEps)
        return juce::String::fromUTF8("-\xE2\x88\x9E dB");

    const float db = 20.0f * std::log10(linearGain);
    const float scale = (decimals <= 0) ? 1.0f : std::pow(10.0f, static_cast<float>(decimals));
    const float rounded = std::round(db * scale) / scale;
    if (std::abs(rounded) < (0.5f / scale))
        return (decimals <= 0) ? "0 dB" : ("0." + juce::String::repeatedString("0", decimals) + " dB");

    return (rounded > 0.0f ? "+" : "") + juce::String(rounded, std::max(0, decimals)) + " dB";
}

// Psychoacoustic logarithmic (dB-scaled) expression-pedal gain mapping.
// Maps normalized pedal position t in [0..1] between linear gains minGain and maxGain:
// - Exact endpoints: t=0 -> minGain (exact 0.0 / -∞ dB when 0), t=1 -> maxGain.
// - Smooth, strictly monotonic, scale-invariant, and symmetric under min/max reversal.
// - Linear in decibels for finite dB ranges (e.g. -12 dB .. 0 dB -> -6.0 dB at t=0.5).
// - Classic 40 dB audio-taper pot curve when sweeping from -∞ dB (0.0) to maxGain:
//   t=0.00 -> -∞ dB, t=0.10 -> -44.6 dB, t=0.25 -> -33.2 dB,
//   t=0.50 -> -20.8 dB, t=0.75 -> -10.2 dB, t=1.00 -> 0.0 dB.
inline float mapExpressionGainLogarithmic(float normalized01, float minGain, float maxGain) noexcept
{
    const float t = juce::jlimit(0.0f, 1.0f, normalized01);
    const float gMin = std::max(0.0f, minGain);
    const float gMax = std::max(0.0f, maxGain);
    const float peak = std::max(gMin, gMax);

    if (peak <= kGainMuteEps || std::abs(gMax - gMin) <= 1e-7f)
        return (gMin <= kGainMuteEps) ? 0.0f : gMin;
    if (t <= 0.0f)
        return (gMin <= kGainMuteEps) ? 0.0f : gMin;
    if (t >= 1.0f)
        return (gMax <= kGainMuteEps) ? 0.0f : gMax;

    constexpr double kAudioTaperRatio = 100.0; // 40 dB reference span (~10% audio pot feel)
    const double eps = static_cast<double>(peak) / (kAudioTaperRatio - 1.0);
    const double a = static_cast<double>(gMin) + eps;
    const double b = static_cast<double>(gMax) + eps;
    const double mapped = std::exp(std::log(a) * (1.0 - static_cast<double>(t))
                                 + std::log(b) * static_cast<double>(t)) - eps;
    return static_cast<float>(std::max(0.0, mapped));
}

inline float mapExpressionConfigValue(const ExpressionPedalConfig& cfg, float normalized01) noexcept
{
    const float t = juce::jlimit(0.0f, 1.0f, normalized01);
    if (isGainExpressionTarget(cfg.targetType))
        return mapExpressionGainLogarithmic(t, cfg.minValue, cfg.maxValue);
    return cfg.minValue + (cfg.maxValue - cfg.minValue) * t;
}

// Simple heel deadzone rescaling for hardware expression pedals (e.g. FCB1010 optical pedals
// that bottom out around CC 1..4 instead of 0):
// - Values <= zeroThresholdCc / 127 map cleanly to exact 0.0
// - Values from zeroThresholdCc..127 map linearly onto 0.0..1.0
inline float applyExpressionZeroThreshold(float rawNormalized01, int zeroThresholdCc) noexcept
{
    const float clamped = juce::jlimit(0.0f, 1.0f, rawNormalized01);
    const int threshCc = juce::jlimit(0, 64, zeroThresholdCc);
    if (threshCc <= 0)
        return clamped;

    const float threshNorm = static_cast<float>(threshCc) / 127.0f;
    if (clamped <= threshNorm)
        return 0.0f;
    return juce::jlimit(0.0f, 1.0f, (clamped - threshNorm) / (1.0f - threshNorm));
}

// Inverse progress u in [0..1] along the 40 dB exponential gain curve for seamless mid-fade reversals.
inline float inverseExpressionGainProgress(float currentGain, float targetPeak) noexcept
{
    if (targetPeak <= kGainMuteEps || currentGain <= kGainMuteEps)
        return 0.0f;
    if (currentGain >= targetPeak)
        return 1.0f;

    constexpr double kAudioTaperRatio = 100.0; // Matches mapExpressionGainLogarithmic / ExpGainRamp
    const double frac = static_cast<double>(currentGain) / static_cast<double>(targetPeak);
    const double u = std::log(1.0 + (kAudioTaperRatio - 1.0) * frac) / std::log(kAudioTaperRatio);
    return static_cast<float>(juce::jlimit(0.0, 1.0, u));
}

// Allocation-free audio-thread gain ramp supporting both linear anti-click ramps and
// Ableton-style 40 dB exponential (logarithmic-dB) fades / expression catch ramps.
struct ExpGainRamp
{
    float current = 0.0f;
    float startGain = 0.0f;
    float targetGain = 0.0f;
    int totalSamples = 0;
    int elapsedSamples = 0;
    bool exponential = false;
    double expEps = 0.0;
    double expState = 0.0;
    double expStepMul = 1.0;

    void setImmediate(float val) noexcept
    {
        current = startGain = targetGain = val;
        totalSamples = elapsedSamples = 0;
        exponential = false;
        expEps = 0.0;
        expState = 0.0;
        expStepMul = 1.0;
    }

    void startRamp(float newTarget, int numSamples, bool useExponential) noexcept
    {
        startGain = current;
        targetGain = newTarget;
        elapsedSamples = 0;
        totalSamples = std::max(0, numSamples);
        if (totalSamples == 0 || std::abs(targetGain - startGain) <= 1e-7f)
        {
            current = targetGain;
            totalSamples = 0;
            exponential = false;
            return;
        }

        const double peak = static_cast<double>(std::max(std::max(startGain, targetGain), 0.0f));
        if (useExponential && totalSamples > 1 && peak > static_cast<double>(kGainMuteEps))
        {
            exponential = true;
            constexpr double kAudioTaperRatio = 100.0; // 40 dB Ableton-style exponential curve
            expEps = peak / (kAudioTaperRatio - 1.0);
            const double a = static_cast<double>(std::max(0.0f, startGain)) + expEps;
            const double b = static_cast<double>(std::max(0.0f, targetGain)) + expEps;
            expState = a;
            expStepMul = std::exp((std::log(b) - std::log(a)) / static_cast<double>(totalSamples));
        }
        else
        {
            exponential = false;
        }
    }

    bool isSmoothing() const noexcept { return elapsedSamples < totalSamples; }
    float getCurrentValue() const noexcept { return current; }

    float getNextValue() noexcept
    {
        if (elapsedSamples >= totalSamples)
            return current;

        ++elapsedSamples;
        if (elapsedSamples >= totalSamples)
        {
            current = targetGain;
            return current;
        }

        if (exponential)
        {
            expState *= expStepMul;
            current = static_cast<float>(std::max(0.0, expState - expEps));
        }
        else
        {
            const float u = static_cast<float>(elapsedSamples) / static_cast<float>(totalSamples);
            current = startGain + (targetGain - startGain) * u;
        }
        return current;
    }
};

struct RigSet
{
    juce::String id;
    juce::String name = "Trumpet Starter";
    double defaultBpm = 120.0;
    std::vector<InputChannelConfig> channels;
    std::array<FcbPedalConfig, 10> fcbPedals;
    std::array<ExpressionPedalConfig, 2> expressionPedals;

    InputChannelConfig* findChannel(const juce::String& channelId) noexcept
    {
        for (auto& c : channels)
            if (c.id == channelId)
                return &c;
        return nullptr;
    }

    const InputChannelConfig* findChannel(const juce::String& channelId) const noexcept
    {
        for (const auto& c : channels)
            if (c.id == channelId)
                return &c;
        return nullptr;
    }

    static RigSet createEmptyDefault(const juce::String& setName = "New Gig Set")
    {
        RigSet set;
        set.id = juce::Uuid().toString();
        set.name = setName;
        set.defaultBpm = 120.0;

        InputChannelConfig trumpet;
        trumpet.id = juce::Uuid().toString();
        trumpet.name = "Trumpet";
        trumpet.inputChannelLeft = 0;
        trumpet.inputChannelRight = -1;
        trumpet.outputChannelLeft = 0;
        trumpet.outputChannelRight = 1;
        trumpet.removeDryPolarityFlip = true;
        trumpet.wetMasterGain = 1.0f;
        trumpet.feedTuner = true;
        set.channels.push_back(trumpet);

        static constexpr juce::uint32 defaultColors[10] = {
            0xFF38BDF8, // 1: Sky Cyan
            0xFFA855F7, // 2: Electric Violet
            0xFFFB7185, // 3: Coral Red
            0xFF34D399, // 4: Emerald
            0xFFF59E0B, // 5: Amber (Tap Tempo default)
            0xFF22D3EE, // 6: Bright Cyan
            0xFFC084FC, // 7: Soft Violet
            0xFFF472B6, // 8: Pink
            0xFF4ADE80, // 9: Lime Green
            0xFFFB923C  // 10: Orange
        };

        for (int i = 0; i < 10; ++i)
        {
            auto& p = set.fcbPedals[static_cast<size_t>(i)];
            p.pedalNumber = i + 1;
            p.accentColorArgb = defaultColors[i];
            p.trigger.type = MidiTriggerType::BoardTemplate;
            p.trigger.templateControl = "Button " + juce::String(i + 1);
            p.trigger.midiChannel = 6;
            p.trigger.number = (i < 9) ? (i + 1) : 0; // FCB 1 fallback: Buttons 1-9 = Notes 1-9, Button 10 = Note 0 on Ch 6
            // Bottom row (1-5): Momentary; Top row (6-10): Toggle
            p.switchMode = (i < 5) ? PedalSwitchMode::Momentary : PedalSwitchMode::Toggle;
            p.action = PedalActionType::Unassigned;
            p.label = "PEDAL " + juce::String(i + 1);
        }

        // Default Pedal 5 (bottom-right) as Tap Tempo
        set.fcbPedals[4].action = PedalActionType::TapTempo;
        set.fcbPedals[4].label = "TAP TEMPO";
        set.fcbPedals[4].switchMode = PedalSwitchMode::Momentary;

        // Default Pedal 10 (top-right) as All FX Off / Hard Cut
        set.fcbPedals[9].action = PedalActionType::AllFxOff;
        set.fcbPedals[9].allOffMode = AllFxOffMode::HardCutAndReset;
        set.fcbPedals[9].label = "ALL FX CUT";
        set.fcbPedals[9].switchMode = PedalSwitchMode::Momentary;
        set.fcbPedals[9].accentColorArgb = 0xFFEF4444;

        // Expression Pedals A & B (default to FCB template Expr A / Expr B)
        set.expressionPedals[0].index = 0;
        set.expressionPedals[0].label = "EXP A";
        set.expressionPedals[0].accentColorArgb = 0xFFF59E0B;
        set.expressionPedals[0].trigger.type = MidiTriggerType::BoardTemplate;
        set.expressionPedals[0].trigger.templateControl = "Expr A";
        set.expressionPedals[0].trigger.midiChannel = 6;
        set.expressionPedals[0].trigger.number = 1;
        set.expressionPedals[0].targetType = ExpressionTargetType::ChannelWetGain;
        set.expressionPedals[0].targetChannelId = trumpet.id;
        set.expressionPedals[0].minValue = 0.0f;
        set.expressionPedals[0].maxValue = 1.0f;

        set.expressionPedals[1].index = 1;
        set.expressionPedals[1].label = "EXP B";
        set.expressionPedals[1].accentColorArgb = 0xFF38BDF8;
        set.expressionPedals[1].trigger.type = MidiTriggerType::BoardTemplate;
        set.expressionPedals[1].trigger.templateControl = "Expr B";
        set.expressionPedals[1].trigger.midiChannel = 6;
        set.expressionPedals[1].trigger.number = 2;
        set.expressionPedals[1].targetType = ExpressionTargetType::Unassigned;
        set.expressionPedals[1].minValue = 0.0f;
        set.expressionPedals[1].maxValue = 1.0f;

        return set;
    }
};

} // namespace brassboard
