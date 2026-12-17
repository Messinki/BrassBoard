# BrassBoard — Live Trumpet FX Pedalboard for macOS

Native Apple Silicon (`arm64`) ultra-low-latency AU & VST3 effects host built for live trumpet performance with a **Focusrite Clarett 8Pre USB** and **Behringer FCB1010** (via the Clarett's 5-pin MIDI port).

## Key Features
- **Wet-Only Series FX Chain (`-Ø` Polarity-Flipped Dry Removal)**:
  - Designed for Focusrite Control zero-latency Direct Monitoring.
  - Effects stack in true series (`Dry → Delay → Reverb → ...`) so downstream FX hear both the live trumpet and upstream FX, and the original live dry signal is mixed back with polarity flipped (`-1.0 × Dry`) at the end of the chain so **only 100% wet FX** leave the Mac.
  - Auto-configures FabFilter **Pro-R** and **Timeless 3** to `100% Mix` + `Lock Mix` so browsing presets never leaks dry signal.
  - Top-bar **AUDITION DRY** toggle lets you audition Dry + Wet at home on laptop speakers or headphones.
- **Native AU & VST3 Hosting**:
  - Hosts both AudioUnit (`.component`) and VST3 (`.vst3`) effects with native floating plugin UI windows and full binary state saving per Set.
  - Pre-configured **Trumpet Starter** set automatically loads **FabFilter Timeless 3** and **FabFilter Pro-R** in series.
- **Input Gating (Tails) & Hard Cutoff + Flush**:
  - Default **Input Gate** cuts audio entering an effect on release while letting delay/reverb tails ring out naturally.
  - Optional **Hard Cutoff + Flush** (per FX slot or overridden per FCB1010 pedal) fades output smoothly over 4 ms and flushes internal plugin buffers so the next press starts 100% fresh with zero leftover tails.
- **FCB1010 Stage Floorboard & MIDI Learn**:
  - Hardware-mirroring **2×5 pedal avatar grid** (Top row 6–10 = Toggle defaults, Bottom row 1–5 = Momentary defaults) + **Expression Pedals A & B**.
  - Supports stock FCB1010 MIDI Notes (`Note On vel > 0` / `Note On vel 0` or `Note Off`), CC triggers, Program Changes, and **1-click MIDI Learn**.
  - Assign any button to an FX slot, **Tap Tempo**, or **Kill All Tails**.
  - Map Expression Pedals A & B to Channel Wet Master, Slot Wet Level, or **any exposed AU/VST3 plugin parameter**.
- **Master Tap Tempo & Timed Delays**:
  - Global `AudioPlayHead` clock synced to your Tap Tempo foot switch, supporting host-BPM synced delays, musical beat fractions (`1/1` through `1/16T`, dotted & triplets), or fixed millisecond delay times.
- **Stage Tuner (`Bb Trumpet` / `Concert C`)**:
  - Always-on YIN pitch detector tapping raw dry trumpet input with a 1-click **`Bb TRUMPET`** (default) ↔ **`CONCERT C`** toggle.
- **Saved Gig Sets & Multi-Input Ready**:
  - Save, switch, duplicate, and manage full gig sets (`~/Library/Application Support/BrassBoard/Sets/`).
  - Structured around independent **Input Channels** so adding additional mics/instruments and extra MIDI controllers later drops right in.

## Build & Launch

First clone JUCE (`9.0.7`) into `third_party/JUCE` (ignored from Git):
```bash
git clone --depth 1 --branch 9.0.7 https://github.com/juce-framework/JUCE.git third_party/JUCE
```

Then configure and build:
```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```

Launch the macOS app:
```bash
open build/BrassBoard_artefacts/Release/BrassBoard.app
```

Run the DSP, MIDI, and AU/VST3 verification suite:
```bash
./build/BrassBoardTests_artefacts/Release/BrassBoardTests
```
