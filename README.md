# Indigenous Orchestra's - OBCT

![Indigenous Orchestra's - OBCT synthesizer front panel](docs/obct-front-panel.png)

A wavetable synthesizer as a **VST3 instrument for Android ARM64 (AArch64)**.
Original DSP and code; it follows the general architecture of big wavetable synths
(3 wavetable oscillators, 2 filters, 4 envelopes, mod matrix, inserts) but contains no code,
samples, wavetables or presets from any other product and is not affiliated with one.

## Output bundle

```
IndigenousOrchestra_OBCT.vst3/
  Contents/
    aarch64-android/
      IndigenousOrchestra_OBCT.so     ELF64 / AArch64 / Android bionic, exports
                                      GetPluginFactory, ModuleEntry, ModuleExit
```

The name hosts display is **Indigenous Orchestra's - OBCT** (class name; vendor field is
"Indigenous Orchestra's"). It lives in `src/obct_branding.h`. The on-disk name is ASCII-safe on
purpose; `-DOBCT_BUNDLE_NAME="Indigenous Orchestra's - OBCT"` forces the literal name (untested).

## Build the Android binary

```bash
git clone --recursive https://github.com/steinbergmedia/vst3sdk.git
export VST3_SDK_ROOT=$PWD/vst3sdk
export ANDROID_NDK_HOME=/path/to/android-ndk      # r26+ recommended
./build_android.sh
```

The script builds `arm64-v8a`, then **checks the result** (ELF64, AArch64, shared object, the three
exports, 16 KB page alignment). No local NDK? Push this folder to GitHub:
`.github/workflows/android.yml` runs the tests, builds the bundle on a runner that already has the
NDK, and uploads it as a downloadable artifact.

## What has and hasn't been verified

| Part | Status |
|---|---|
| DSP engine, parameters, wavetables, panel renderer | **Built and tested natively** (x86-64, ASan + UBSan, `tests/test_core.cpp`): tuning within 0.01 cent, alias floor -82...-94 dB across the keyboard, mip band-limiting, voice allocation/sustain/mono/legato, bit-exact determinism and block-size independence, 240-trial parameter/MIDI fuzz at 44.1/48/96 kHz, FX stability, framebuffer bounds |
| VST3 wrapper `src/obct_vst3.cpp` | **Not compiled against the real SDK** (none available where this was written). Syntax/type-checked only against a hand-written stub of the API. Expect to fix small SDK-version mismatches on first build |
| Android `.so` | **Not built yet.** Run the script or the CI workflow above |
| Running inside an Android VST3 host | **Untested** (see below) |
| CPU on a phone | **Unmeasured.** On x86-64: worst case (16 voices x 3 osc x 5 unison, ladder + LP24, chorus) = ~16% of one core; typical patches are a small fraction of that |

If the first SDK build complains about platform detection, set `-DOBCT_FORCE_GNU_LINUX_MACRO=OFF`
(see `src/android_compat.h`); if sources are "not found", your SDK version has moved files — the list is
at the top of `CMakeLists.txt`.

## Things you should know

* **`aarch64-android` is not an architecture folder defined by the VST3 spec** (it defines
  `x86_64-linux`, `aarch64-linux`, ...). A host will only find this folder if it was written to look for
  that name, and Android has no standard plug-in scan path, so the host app must be written to load it.
* **There is no plug-in GUI inside the `.so`.** VST3 defines window embedding for Windows, macOS, iOS
  and X11 only — nothing for Android. The host shows the plug-in name and a generic parameter list.
  To still have the OBCT branding on a real panel, `src/obct_panel.h` renders the full front panel —
  **"INDIGENOUS ORCHESTRA'S - OBCT" in the top-right corner** — into an RGBA framebuffer
  (`obct::panel::render(pixels, plainValues)`, 1200x620, byte order R,G,B,A = Android
  `RGBA_8888`). Blit it from whatever surface your host provides. Previews: `docs/panel_*.png`.
* The class IDs in `obct_vst3.cpp` are placeholders encoding "OBCT"; generate your own before publishing.

## Instrument

* 16 voices, Poly / Mono / Legato, glide, pitch bend, mod wheel, aftertouch, sustain pedal
* 3 wavetable oscillators: 10 tables x 32 frames (morph, PWM, filter sweep, vowels, organ, FM, fold,
  digital, clarinet, metal), band-limited mips (no aliasing), position morph, coarse/fine,
  6 warp modes (sync, bend +/-, mirror, squeeze, fold), 1-5 voice unison with detune + stereo spread
* Modulation oscillator (phase-mod / ring-mod into Osc 1/2), noise with colour control
* 2 filters: LP12, LP24, HP12, HP24, BP, notch, ladder; serial or parallel; drive; keytrack
* 4 ADSR envelopes (Env 1 = amp), 2 LFOs (6 shapes, free or key-synced), 8 macros
* 10-slot mod matrix: 20 sources -> 25 destinations
* 2 insert FX (soft dist, wavefold, bitcrush, downsample, chorus), stereo/ping-pong delay, reverb
* 134 automatable parameters, grouped into VST3 units, with real-value display ("2.20 kHz", "Ladder LP")

## Layout

```
src/obct_params.h       parameter table (single source of truth) + curves + formatting
src/obct_wavetables.h   procedural mip-mapped wavetables
src/obct_synth.h        DSP engine (header-only, no allocation on the audio thread)
src/obct_panel.h        front-panel renderer (branding top-right)
src/obct_branding.h     product/vendor name
src/obct_vst3.cpp       thin VST3 wrapper: processor, controller, factory, module entry points
tests/test_core.cpp     native test suite        tools/render_demo.cpp  offline demo renderer
```

Host-side tests without any SDK:
`g++ -std=c++17 -O2 -I src tests/test_core.cpp -o test_core && ./test_core`


## CLAP builds

OBCT also provides a native CLAP instrument wrapper sharing the same DSP engine and
parameter table as the VST3 build. It exposes stereo audio output, CLAP/MIDI note input,
the complete automatable parameter set, and CLAP state save/restore.

Build a desktop CLAP module (CMake fetches the pinned CLAP headers):

```bash
cmake -S . -B build-clap -DOBCT_BUILD_PLUGIN=OFF -DOBCT_BUILD_CLAP=ON -DOBCT_BUILD_TOOLS=OFF
cmake --build build-clap --parallel
```

The module is `IndigenousOrchestra_OBCT.clap`. The CLAP workflow builds Linux x86-64
and Android ARM64 variants and publishes separate downloadable artifacts. Android
installation and scanning are host-specific; the host must support CLAP modules on
Android and load the ARM64 binary.
