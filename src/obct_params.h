// Obct - parameter table.
// Single source of truth for the DSP core AND the VST3 wrapper: every parameter is
// declared exactly once in OBCT_PARAM_LIST below.
//
// IMPORTANT: parameter IDs are the position in the list. Only ever APPEND new
// parameters at the end, otherwise saved sessions will map to the wrong controls.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace obct {

constexpr int kNumTables      = 10;
constexpr int kFramesPerTable = 32;
constexpr int kMaxUnison      = 5;
constexpr int kNumModSlots    = 10;

enum class Curve : uint8_t { Linear, Exp, Cubic };

// ---- modulation matrix endpoints --------------------------------------------------
enum ModSrc : int {
  SrcNone, SrcEnv1, SrcEnv2, SrcEnv3, SrcEnv4, SrcLfo1, SrcLfo2, SrcVelocity, SrcKeytrack,
  SrcModWheel, SrcAftertouch, SrcPitchBend,
  SrcMacro1, SrcMacro2, SrcMacro3, SrcMacro4, SrcMacro5, SrcMacro6, SrcMacro7, SrcMacro8,
  SrcRandom, kNumSrc
};
enum ModDst : int {
  DstNone, DstPitchAll, DstOsc1Pitch, DstOsc2Pitch, DstOsc3Pitch,
  DstOsc1Pos, DstOsc2Pos, DstOsc3Pos, DstOsc1Warp, DstOsc2Warp, DstOsc3Warp,
  DstOsc1Level, DstOsc2Level, DstOsc3Level, DstNoiseLevel,
  DstF1Cutoff, DstF2Cutoff, DstF1Res, DstF2Res, DstFilterMix, DstModOscAmt,
  DstAmp, DstPan, DstUniDetune, DstLfo1Rate, DstLfo2Rate, kNumDst
};

// ---- groups (become VST3 "units") -------------------------------------------------
enum Group : int {
  kGrpGlobal, kGrpMacros, kGrpOsc1, kGrpOsc2, kGrpOsc3, kGrpModOsc, kGrpFilter,
  kGrpEnv1, kGrpEnv2, kGrpEnv3, kGrpEnv4, kGrpLfo1, kGrpLfo2, kGrpMatrix,
  kGrpInsert, kGrpDelay, kGrpReverb, kNumGroups
};
inline constexpr const char* kGroupNames[kNumGroups] = {
  "Global", "Macros", "Osc 1", "Osc 2", "Osc 3", "Mod Osc + Noise", "Filters",
  "Env 1 (Amp)", "Env 2", "Env 3", "Env 4", "LFO 1", "LFO 2", "Mod Matrix",
  "Insert FX", "Delay", "Reverb"
};

// ---- names for enumerated parameters ----------------------------------------------
inline constexpr const char* const kOnOff[]       = {"Off", "On"};
inline constexpr const char* const kVoiceModes[]  = {"Poly", "Mono", "Legato"};
inline constexpr const char* const kTableNames[]  = {"Morph Basic", "PWM Sweep", "Filter Sweep", "Vowel",
                                                     "Organ", "FM Glass", "Sine Fold", "Digital",
                                                     "Clarinet", "Metal"};
inline constexpr const char* const kWarpModes[]   = {"Off", "Sync", "Bend +", "Bend -", "Mirror", "Squeeze", "Fold"};
inline constexpr const char* const kRoutes[]      = {"Filter 1", "Filter 2", "Both"};
inline constexpr const char* const kModOscModes[] = {"Off", "PM > Osc1", "PM > Osc2", "PM > Osc1+2", "Ring > Osc1", "Ring > Osc2"};
inline constexpr const char* const kFilterTypes[] = {"LP 12", "LP 24", "HP 12", "HP 24", "BP 12", "Notch", "Ladder LP"};
inline constexpr const char* const kFilterRouting[] = {"Serial", "Parallel"};
inline constexpr const char* const kLfoShapes[]   = {"Sine", "Triangle", "Saw", "Square", "Sample&Hold", "Smooth Random"};
inline constexpr const char* const kFxTypes[]     = {"Off", "Soft Dist", "Wavefold", "Bitcrush", "Downsample", "Chorus"};
inline constexpr const char* const kModSrcNames[] = {"None", "Env 1 (Amp)", "Env 2", "Env 3", "Env 4", "LFO 1", "LFO 2",
                                                     "Velocity", "Keytrack", "Mod Wheel", "Aftertouch", "Pitch Bend",
                                                     "Macro 1", "Macro 2", "Macro 3", "Macro 4", "Macro 5", "Macro 6",
                                                     "Macro 7", "Macro 8", "Random"};
inline constexpr const char* const kModDstNames[] = {"None", "Pitch (all)", "Osc1 Pitch", "Osc2 Pitch", "Osc3 Pitch",
                                                     "Osc1 Position", "Osc2 Position", "Osc3 Position",
                                                     "Osc1 Warp", "Osc2 Warp", "Osc3 Warp",
                                                     "Osc1 Level", "Osc2 Level", "Osc3 Level", "Noise Level",
                                                     "Filter1 Cutoff", "Filter2 Cutoff", "Filter1 Res", "Filter2 Res",
                                                     "Filter Mix", "ModOsc Amount", "Amp Level", "Pan",
                                                     "Unison Detune", "LFO1 Rate", "LFO2 Rate"};
template <class T, size_t N> constexpr int countOf(const T (&)[N]) { return (int)N; }
static_assert(countOf(kTableNames) == kNumTables, "table names");
static_assert(countOf(kModSrcNames) == kNumSrc, "mod source names");
static_assert(countOf(kModDstNames) == kNumDst, "mod destination names");
static_assert(countOf(kWarpModes) == 7 && countOf(kFilterTypes) == 7 && countOf(kFxTypes) == 6 &&
              countOf(kLfoShapes) == 6 && countOf(kModOscModes) == 6, "enum sizes");

struct ParamInfo {
  const char* key;               // C identifier, e.g. "Osc1Level"
  const char* name;              // display name
  float minV, maxV, defV;        // plain-value range
  int steps;                     // 0 = continuous; N = N+1 integer values (maxV-minV == N)
  Curve curve;
  const char* units;             // "pct", "Hz", "s", "st", "ct" or ""
  int group;
  const char* const* choices;    // names for enumerated params, else nullptr
  uint8_t flags;                 // bit0 = hidden from generic UI
};

// ---- the list ---------------------------------------------------------------------
// X(key, name, min, max, default, steps, curve, units, group, choices, flags)
#define OBCT_GLOBAL_PARAMS(X) \
  X(MasterVol,    "Master Volume", 0.f, 1.f, 0.7f, 0, Curve::Linear, "pct", kGrpGlobal, nullptr, 0) \
  X(Glide,        "Glide",         0.f, 2.f, 0.f,  0, Curve::Cubic,  "s",   kGrpGlobal, nullptr, 0) \
  X(VoiceMode,    "Voice Mode",    0.f, 2.f, 0.f,  2, Curve::Linear, "",    kGrpGlobal, kVoiceModes, 0) \
  X(BendRange,    "Bend Range",    0.f, 24.f, 2.f, 24, Curve::Linear, "st", kGrpGlobal, nullptr, 0) \
  X(VelSens,      "Velocity Sens", 0.f, 1.f, 0.6f, 0, Curve::Linear, "pct", kGrpGlobal, nullptr, 0) \
  X(PitchBend,    "Pitch Bend",   -1.f, 1.f, 0.f,  0, Curve::Linear, "",    kGrpGlobal, nullptr, 1) \
  X(ModWheel,     "Mod Wheel",     0.f, 1.f, 0.f,  0, Curve::Linear, "pct", kGrpGlobal, nullptr, 0) \
  X(Aftertouch,   "Aftertouch",    0.f, 1.f, 0.f,  0, Curve::Linear, "pct", kGrpGlobal, nullptr, 1) \
  X(SustainPedal, "Sustain Pedal", 0.f, 1.f, 0.f,  1, Curve::Linear, "",    kGrpGlobal, kOnOff, 1)

#define OBCT_MACRO_PARAM(X, N) \
  X(Macro##N, "Macro " #N, 0.f, 1.f, 0.f, 0, Curve::Linear, "pct", kGrpMacros, nullptr, 0)

#define OBCT_OSC_PARAMS(X, N, LVL, COARSE, FINE) \
  X(Osc##N##Level,   "Osc " #N " Level",    0.f, 1.f, LVL, 0, Curve::Linear, "pct", kGrpOsc##N, nullptr, 0) \
  X(Osc##N##Table,   "Osc " #N " Table",    0.f, float(kNumTables - 1), 0.f, kNumTables - 1, Curve::Linear, "", kGrpOsc##N, kTableNames, 0) \
  X(Osc##N##Pos,     "Osc " #N " Position", 0.f, 1.f, 0.5f, 0, Curve::Linear, "pct", kGrpOsc##N, nullptr, 0) \
  X(Osc##N##Coarse,  "Osc " #N " Coarse",  -36.f, 36.f, COARSE, 72, Curve::Linear, "st", kGrpOsc##N, nullptr, 0) \
  X(Osc##N##Fine,    "Osc " #N " Fine",   -100.f, 100.f, FINE, 0, Curve::Linear, "ct", kGrpOsc##N, nullptr, 0) \
  X(Osc##N##WarpMode,"Osc " #N " Warp Mode", 0.f, 6.f, 0.f, 6, Curve::Linear, "", kGrpOsc##N, kWarpModes, 0) \
  X(Osc##N##Warp,    "Osc " #N " Warp",     0.f, 1.f, 0.f, 0, Curve::Linear, "pct", kGrpOsc##N, nullptr, 0) \
  X(Osc##N##Uni,     "Osc " #N " Unison",   1.f, float(kMaxUnison), 1.f, kMaxUnison - 1, Curve::Linear, "", kGrpOsc##N, nullptr, 0) \
  X(Osc##N##Detune,  "Osc " #N " Detune",   0.f, 1.f, 0.25f, 0, Curve::Linear, "pct", kGrpOsc##N, nullptr, 0) \
  X(Osc##N##Spread,  "Osc " #N " Spread",   0.f, 1.f, 0.5f, 0, Curve::Linear, "pct", kGrpOsc##N, nullptr, 0) \
  X(Osc##N##Route,   "Osc " #N " Route",    0.f, 2.f, 0.f, 2, Curve::Linear, "", kGrpOsc##N, kRoutes, 0)

#define OBCT_MODOSC_PARAMS(X) \
  X(ModOscMode,   "ModOsc Mode",   0.f, 5.f, 0.f, 5, Curve::Linear, "", kGrpModOsc, kModOscModes, 0) \
  X(ModOscSemi,   "ModOsc Pitch", -24.f, 48.f, 12.f, 72, Curve::Linear, "st", kGrpModOsc, nullptr, 0) \
  X(ModOscAmt,    "ModOsc Amount", 0.f, 1.f, 0.f, 0, Curve::Linear, "pct", kGrpModOsc, nullptr, 0) \
  X(NoiseLevel,   "Noise Level",   0.f, 1.f, 0.f, 0, Curve::Linear, "pct", kGrpModOsc, nullptr, 0) \
  X(NoiseColor,   "Noise Color",   0.f, 1.f, 0.5f, 0, Curve::Linear, "pct", kGrpModOsc, nullptr, 0) \
  X(NoiseRoute,   "Noise Route",   0.f, 2.f, 0.f, 2, Curve::Linear, "", kGrpModOsc, kRoutes, 0)

#define OBCT_FILTER_PARAMS(X, N, TYPE, CUT, RES, KEY) \
  X(F##N##Type,     "Filter " #N " Type",     0.f, 6.f, TYPE, 6, Curve::Linear, "", kGrpFilter, kFilterTypes, 0) \
  X(F##N##Cutoff,   "Filter " #N " Cutoff",  20.f, 20000.f, CUT, 0, Curve::Exp, "Hz", kGrpFilter, nullptr, 0) \
  X(F##N##Res,      "Filter " #N " Resonance", 0.f, 1.f, RES, 0, Curve::Linear, "pct", kGrpFilter, nullptr, 0) \
  X(F##N##Drive,    "Filter " #N " Drive",    0.f, 1.f, 0.f, 0, Curve::Linear, "pct", kGrpFilter, nullptr, 0) \
  X(F##N##Keytrack, "Filter " #N " Keytrack", 0.f, 1.f, KEY, 0, Curve::Linear, "pct", kGrpFilter, nullptr, 0)

#define OBCT_FILTER_COMMON(X) \
  X(FilterRouting, "Filter Routing", 0.f, 1.f, 0.f, 1, Curve::Linear, "", kGrpFilter, kFilterRouting, 0) \
  X(FilterMix,     "Filter Mix",     0.f, 1.f, 0.5f, 0, Curve::Linear, "pct", kGrpFilter, nullptr, 0)

#define OBCT_ENV_PARAMS(X, N, A, D, S, R) \
  X(Env##N##Attack,  "Env " #N " Attack",  0.0005f, 10.f, A, 0, Curve::Exp, "s", kGrpEnv##N, nullptr, 0) \
  X(Env##N##Decay,   "Env " #N " Decay",   0.001f,  10.f, D, 0, Curve::Exp, "s", kGrpEnv##N, nullptr, 0) \
  X(Env##N##Sustain, "Env " #N " Sustain", 0.f,      1.f, S, 0, Curve::Linear, "pct", kGrpEnv##N, nullptr, 0) \
  X(Env##N##Release, "Env " #N " Release", 0.001f,  10.f, R, 0, Curve::Exp, "s", kGrpEnv##N, nullptr, 0)

#define OBCT_LFO_PARAMS(X, N, SHAPE, RATE) \
  X(Lfo##N##Shape,   "LFO " #N " Shape",   0.f, 5.f, SHAPE, 5, Curve::Linear, "", kGrpLfo##N, kLfoShapes, 0) \
  X(Lfo##N##Rate,    "LFO " #N " Rate",    0.02f, 40.f, RATE, 0, Curve::Exp, "Hz", kGrpLfo##N, nullptr, 0) \
  X(Lfo##N##KeySync, "LFO " #N " Key Sync", 0.f, 1.f, 0.f, 1, Curve::Linear, "", kGrpLfo##N, kOnOff, 0)

#define OBCT_MOD_PARAMS(X, N, SRC, DST, AMT) \
  X(Mod##N##Src, "Mod " #N " Source", 0.f, float(kNumSrc - 1), float(SRC), kNumSrc - 1, Curve::Linear, "", kGrpMatrix, kModSrcNames, 0) \
  X(Mod##N##Dst, "Mod " #N " Dest",   0.f, float(kNumDst - 1), float(DST), kNumDst - 1, Curve::Linear, "", kGrpMatrix, kModDstNames, 0) \
  X(Mod##N##Amt, "Mod " #N " Amount", -1.f, 1.f, AMT, 0, Curve::Linear, "pct", kGrpMatrix, nullptr, 0)

#define OBCT_FX_PARAMS(X) \
  X(Ins1Type, "Insert 1 Type",   0.f, 5.f, 0.f, 5, Curve::Linear, "", kGrpInsert, kFxTypes, 0) \
  X(Ins1Amt,  "Insert 1 Amount", 0.f, 1.f, 0.5f, 0, Curve::Linear, "pct", kGrpInsert, nullptr, 0) \
  X(Ins1Mix,  "Insert 1 Mix",    0.f, 1.f, 1.f, 0, Curve::Linear, "pct", kGrpInsert, nullptr, 0) \
  X(Ins2Type, "Insert 2 Type",   0.f, 5.f, 0.f, 5, Curve::Linear, "", kGrpInsert, kFxTypes, 0) \
  X(Ins2Amt,  "Insert 2 Amount", 0.f, 1.f, 0.5f, 0, Curve::Linear, "pct", kGrpInsert, nullptr, 0) \
  X(Ins2Mix,  "Insert 2 Mix",    0.f, 1.f, 1.f, 0, Curve::Linear, "pct", kGrpInsert, nullptr, 0) \
  X(DlyTime,  "Delay Time",      0.02f, 1.5f, 0.375f, 0, Curve::Exp, "s", kGrpDelay, nullptr, 0) \
  X(DlyFeedback, "Delay Feedback", 0.f, 0.95f, 0.35f, 0, Curve::Linear, "pct", kGrpDelay, nullptr, 0) \
  X(DlyTone,  "Delay Tone",      500.f, 16000.f, 6000.f, 0, Curve::Exp, "Hz", kGrpDelay, nullptr, 0) \
  X(DlyPing,  "Delay Ping-Pong", 0.f, 1.f, 1.f, 1, Curve::Linear, "", kGrpDelay, kOnOff, 0) \
  X(DlyMix,   "Delay Mix",       0.f, 1.f, 0.15f, 0, Curve::Linear, "pct", kGrpDelay, nullptr, 0) \
  X(RevSize,  "Reverb Size",     0.f, 1.f, 0.6f, 0, Curve::Linear, "pct", kGrpReverb, nullptr, 0) \
  X(RevDamp,  "Reverb Damping",  0.f, 1.f, 0.5f, 0, Curve::Linear, "pct", kGrpReverb, nullptr, 0) \
  X(RevMix,   "Reverb Mix",      0.f, 1.f, 0.12f, 0, Curve::Linear, "pct", kGrpReverb, nullptr, 0)

#define OBCT_PARAM_LIST(X) \
  OBCT_GLOBAL_PARAMS(X) \
  OBCT_MACRO_PARAM(X, 1) OBCT_MACRO_PARAM(X, 2) OBCT_MACRO_PARAM(X, 3) OBCT_MACRO_PARAM(X, 4) \
  OBCT_MACRO_PARAM(X, 5) OBCT_MACRO_PARAM(X, 6) OBCT_MACRO_PARAM(X, 7) OBCT_MACRO_PARAM(X, 8) \
  OBCT_OSC_PARAMS(X, 1, 0.8f, 0.f,   0.f) \
  OBCT_OSC_PARAMS(X, 2, 0.6f, 0.f,   8.f) \
  OBCT_OSC_PARAMS(X, 3, 0.0f, -12.f, 0.f) \
  OBCT_MODOSC_PARAMS(X) \
  OBCT_FILTER_PARAMS(X, 1, 1.f, 2200.f,  0.2f, 0.4f) \
  OBCT_FILTER_PARAMS(X, 2, 0.f, 20000.f, 0.0f, 0.0f) \
  OBCT_FILTER_COMMON(X) \
  OBCT_ENV_PARAMS(X, 1, 0.005f, 0.4f,  0.7f, 0.3f) \
  OBCT_ENV_PARAMS(X, 2, 0.001f, 0.45f, 0.2f, 0.3f) \
  OBCT_ENV_PARAMS(X, 3, 0.01f,  0.3f,  0.5f, 0.3f) \
  OBCT_ENV_PARAMS(X, 4, 0.01f,  0.3f,  0.5f, 0.3f) \
  OBCT_LFO_PARAMS(X, 1, 0.f, 4.5f) \
  OBCT_LFO_PARAMS(X, 2, 1.f, 0.3f) \
  OBCT_MOD_PARAMS(X, 1,  SrcEnv2,    DstF1Cutoff, 0.35f) \
  OBCT_MOD_PARAMS(X, 2,  SrcLfo1,    DstPitchAll, 0.0f) \
  OBCT_MOD_PARAMS(X, 3,  SrcModWheel, DstF1Cutoff, 0.0f) \
  OBCT_MOD_PARAMS(X, 4,  SrcNone,    DstNone, 0.0f) \
  OBCT_MOD_PARAMS(X, 5,  SrcNone,    DstNone, 0.0f) \
  OBCT_MOD_PARAMS(X, 6,  SrcNone,    DstNone, 0.0f) \
  OBCT_MOD_PARAMS(X, 7,  SrcNone,    DstNone, 0.0f) \
  OBCT_MOD_PARAMS(X, 8,  SrcNone,    DstNone, 0.0f) \
  OBCT_MOD_PARAMS(X, 9,  SrcNone,    DstNone, 0.0f) \
  OBCT_MOD_PARAMS(X, 10, SrcNone,    DstNone, 0.0f) \
  OBCT_FX_PARAMS(X)

enum ParamId : int {
#define X(key, ...) P_##key,
  OBCT_PARAM_LIST(X)
#undef X
  kNumParams
};

inline const ParamInfo kParamTable[] = {
#define X(key, name, mn, mx, df, st, cv, un, gp, ch, fl) {#key, name, mn, mx, df, st, cv, un, gp, ch, fl},
  OBCT_PARAM_LIST(X)
#undef X
};
static_assert(sizeof(kParamTable) / sizeof(kParamTable[0]) == kNumParams, "param table size");

// strides between repeated blocks (checked below)
constexpr int kOscStride = P_Osc2Level - P_Osc1Level;
constexpr int kFiltStride = P_F2Type - P_F1Type;
constexpr int kEnvStride = P_Env2Attack - P_Env1Attack;
constexpr int kLfoStride = P_Lfo2Shape - P_Lfo1Shape;
constexpr int kModStride = P_Mod2Src - P_Mod1Src;
static_assert(P_Osc3Level - P_Osc2Level == kOscStride, "osc stride");
static_assert(P_Env4Attack - P_Env3Attack == kEnvStride, "env stride");
static_assert(P_Mod10Src - P_Mod9Src == kModStride, "mod stride");

// ---- plain <-> normalised -----------------------------------------------------------
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

inline float normToPlain(int id, float n) {
  const ParamInfo& p = kParamTable[id];
  n = clampf(n, 0.f, 1.f);
  if (p.steps > 0) return p.minV + std::floor(n * (float)p.steps + 0.5f) * ((p.maxV - p.minV) / (float)p.steps);
  switch (p.curve) {
    case Curve::Exp:   return p.minV * std::pow(p.maxV / p.minV, n);
    case Curve::Cubic: return p.minV + (p.maxV - p.minV) * n * n * n;
    default:           return p.minV + (p.maxV - p.minV) * n;
  }
}
inline float plainToNorm(int id, float v) {
  const ParamInfo& p = kParamTable[id];
  v = clampf(v, p.minV, p.maxV);
  if (p.steps > 0) return (std::floor(v - p.minV + 0.5f)) / (float)p.steps;
  switch (p.curve) {
    case Curve::Exp:   return std::log(v / p.minV) / std::log(p.maxV / p.minV);
    case Curve::Cubic: return std::cbrt((v - p.minV) / (p.maxV - p.minV));
    default:           return (v - p.minV) / (p.maxV - p.minV);
  }
}

inline void formatParam(int id, float v, char* out, int n) {
  const ParamInfo& p = kParamTable[id];
  if (p.choices) {
    int i = (int)std::lround(v - p.minV);
    i = std::max(0, std::min(i, p.steps));
    std::snprintf(out, (size_t)n, "%s", p.choices[i]);
    return;
  }
  const char* u = p.units;
  if (!std::strcmp(u, "Hz"))       { if (v >= 1000.f) std::snprintf(out, (size_t)n, "%.2f kHz", v / 1000.f);
                                     else if (v >= 100.f) std::snprintf(out, (size_t)n, "%.0f Hz", v);
                                     else std::snprintf(out, (size_t)n, "%.2f Hz", v); }
  else if (!std::strcmp(u, "s"))   { if (v < 0.01f) std::snprintf(out, (size_t)n, "%.1f ms", v * 1000.f);
                                     else if (v < 1.f) std::snprintf(out, (size_t)n, "%.0f ms", v * 1000.f);
                                     else std::snprintf(out, (size_t)n, "%.2f s", v); }
  else if (!std::strcmp(u, "st"))  std::snprintf(out, (size_t)n, "%+.0f st", v);
  else if (!std::strcmp(u, "ct"))  std::snprintf(out, (size_t)n, "%+.1f ct", v);
  else if (!std::strcmp(u, "pct")) std::snprintf(out, (size_t)n, p.minV < 0.f ? "%+.0f %%" : "%.0f %%", v * 100.f);
  else if (p.steps > 0)            std::snprintf(out, (size_t)n, "%d", (int)std::lround(v));
  else                             std::snprintf(out, (size_t)n, "%.2f", v);
}

inline int findParamByKey(const char* key) {
  for (int i = 0; i < kNumParams; ++i) if (!std::strcmp(kParamTable[i].key, key)) return i;
  return -1;
}

}  // namespace obct
