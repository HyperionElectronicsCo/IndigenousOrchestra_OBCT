// Obct - DSP engine. Header-only, plain portable C++17, no SIMD intrinsics, no
// allocation on the audio thread. Builds unchanged for x86_64 (tests) and AArch64.
//
// Architecture (a "big wavetable synth" layout, original implementation):
//   3 wavetable oscillators (unison, warp modes) + noise + modulation oscillator
//   -> 2 multimode filters (serial/parallel) -> amp envelope
//   4 ADSR envelopes, 2 LFOs, 8 macros, 10-slot modulation matrix
//   -> 2 insert FX -> stereo delay -> reverb -> master + soft limiter
#pragma once
#include "obct_params.h"
#include "obct_wavetables.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#if defined(__SSE2__)
#include <xmmintrin.h>
#endif

namespace obct {

constexpr int   kNumVoices = 16;
constexpr int   kCtrlBlock = 8;     // control-rate block (samples)
constexpr float kPi    = 3.14159265358979f;
constexpr float kTwoPi = 6.28318530717959f;

// ---- small helpers ----------------------------------------------------------------
struct ScopedFlushDenormals {  // avoid denormal slowdowns (matters a lot on ARM)
#if defined(__SSE2__)
  unsigned saved;
  ScopedFlushDenormals() { saved = _mm_getcsr(); _mm_setcsr(saved | 0x8040u); }
  ~ScopedFlushDenormals() { _mm_setcsr(saved); }
#elif defined(__aarch64__)
  uint64_t saved;
  ScopedFlushDenormals() {
    asm volatile("mrs %0, fpcr" : "=r"(saved));
    const uint64_t v = saved | (1ull << 24);  // FPCR.FZ
    asm volatile("msr fpcr, %0" ::"r"(v));
  }
  ~ScopedFlushDenormals() { asm volatile("msr fpcr, %0" ::"r"(saved)); }
#else
  ScopedFlushDenormals() {}
#endif
  ScopedFlushDenormals(const ScopedFlushDenormals&) = delete;
  ScopedFlushDenormals& operator=(const ScopedFlushDenormals&) = delete;
};

inline float fastExp2(float x) {  // 2^x, rel. error ~2e-6
  x = clampf(x, -100.f, 100.f);
  const float n = std::floor(x + 0.5f);
  const float f = x - n;
  const float p = 1.f + f * (0.693147181f + f * (0.240226507f + f * (0.0555041087f + f * (0.00961812911f + f * 0.00133335581f))));
  const int32_t bits = ((int32_t)n + 127) << 23;
  float scale;
  std::memcpy(&scale, &bits, 4);
  return p * scale;
}
inline float fastTanh(float x) {
  x = clampf(x, -3.f, 3.f);
  return x * (27.f + x * x) / (27.f + 9.f * x * x);
}
inline float triFold(float x) {  // identity on [-1,1], reflects beyond
  float t = x * 0.25f + 0.25f;
  t -= std::floor(t);
  return 1.f - std::fabs(4.f * t - 2.f);
}
inline float hermite(float xm1, float x0, float x1, float x2, float t) {
  const float c = (x1 - xm1) * 0.5f, v = x0 - x1, w = c + v;
  const float a = w + v + (x2 - x0) * 0.5f, b = w + a;
  return ((a * t - b) * t + c) * t + x0;
}
inline float tableRead(const float* tbl, int size, float ph) {  // ph in [0,1)
  const float x = ph * (float)size;
  const int i = (int)x;
  const float f = x - (float)i;
  const int m = size - 1;
  return hermite(tbl[(i - 1) & m], tbl[i & m], tbl[(i + 1) & m], tbl[(i + 2) & m], f);
}
struct Rng {
  uint32_t s = 0x9E3779B9u;
  inline float bip() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float)(int32_t)s * (1.f / 2147483648.f); }
  inline float uni() { return bip() * 0.5f + 0.5f; }
};

// ---- envelope (analog-style RC segments) --------------------------------------------
struct EnvCoef { float a = 0.01f, d = 0.01f, s = 0.7f, r = 0.01f; };
struct Env {
  enum Stage : uint8_t { Idle, Attack, Decay, Sustain, Release };
  Stage stage = Idle;
  float level = 0.f;
  void gateOn()  { stage = Attack; }  // continues from current level: no click when retriggering
  void gateOff() { if (stage != Idle) stage = Release; }
  void kill()    { stage = Idle; level = 0.f; }
  inline float tick(const EnvCoef& c) {
    switch (stage) {
      case Attack:  level += (1.3f - level) * c.a; if (level >= 1.f) { level = 1.f; stage = Decay; } break;
      case Decay:   level += (c.s - level) * c.d;  if (level <= c.s + 1e-4f) { level = c.s; stage = Sustain; } break;
      case Sustain: level = c.s; break;
      case Release: level -= level * c.r;          if (level < 1e-5f) { level = 0.f; stage = Idle; } break;
      default: break;
    }
    return level;
  }
};

// ---- LFO ----------------------------------------------------------------------------
struct Lfo {
  float phase = 0.f, prev = 0.f, next = 0.f, sh = 0.f;
  Rng rng;
  inline float tick(int shape, float rate, float dt) {
    phase += rate * dt;
    bool wrapped = false;
    if (phase >= 1.f) { phase -= std::floor(phase); wrapped = true; }
    switch (shape) {
      case 0: return std::sin(kTwoPi * phase);
      case 1: { float t = phase + 0.25f; t -= std::floor(t); return 1.f - 4.f * std::fabs(t - 0.5f); }
      case 2: return 2.f * phase - 1.f;
      case 3: return phase < 0.5f ? 1.f : -1.f;
      case 4: if (wrapped) sh = rng.bip(); return sh;
      default: {
        if (wrapped) { prev = next; next = rng.bip(); }
        const float s = phase * phase * (3.f - 2.f * phase);
        return prev + (next - prev) * s;
      }
    }
  }
};

// ---- filters ------------------------------------------------------------------------
struct FilterCoef {
  int type = 0;
  float g = 0, k = 1, a1 = 1, a2 = 0, a3 = 0;  // TPT state-variable
  float G = 0, ginv = 1, kl = 0;               // ladder
  float drive = 0, dg = 1, dn = 1;
};
inline void makeFilterCoef(FilterCoef& c, int type, float fc, float res, float drive, float sr) {
  c.type = type;
  fc = clampf(fc, 20.f, 0.45f * sr);
  c.g = std::tan(kPi * fc / sr);
  res = clampf(res, 0.f, 1.f);
  const float kmap = 2.f * std::pow(1.f - res, 1.3f) + 0.02f;
  const bool two = (type == 1 || type == 3);
  c.k = two ? std::sqrt(2.f * kmap) : kmap;
  c.a1 = 1.f / (1.f + c.g * (c.g + c.k));
  c.a2 = c.g * c.a1;
  c.a3 = c.g * c.a2;
  c.G = c.g / (1.f + c.g);
  c.ginv = 1.f / (1.f + c.g);
  c.kl = 3.95f * res;
  c.drive = drive;
  c.dg = 1.f + 7.f * drive;
  c.dn = 1.f / (0.8f + 0.2f * c.dg);
}
struct StereoFilter {
  float ic1[2][2] = {}, ic2[2][2] = {};  // [stage][channel]
  float ls[2][4] = {};                   // ladder [channel][stage]
  inline float svf(const FilterCoef& c, int st, int ch, float x, int mode) {
    const float v3 = x - ic2[st][ch];
    const float v1 = c.a1 * ic1[st][ch] + c.a2 * v3;
    const float v2 = ic2[st][ch] + c.a2 * ic1[st][ch] + c.a3 * v3;
    ic1[st][ch] = 2.f * v1 - ic1[st][ch];
    ic2[st][ch] = 2.f * v2 - ic2[st][ch];
    switch (mode) {
      case 0: return v2;                      // LP
      case 1: return x - c.k * v1 - v2;       // HP
      case 2: return c.k * v1;                // BP (constant peak gain)
      default: return x - c.k * v1;           // notch
    }
  }
  inline float run(const FilterCoef& c, int ch, float x) {
    if (c.drive > 0.f) x = fastTanh(x * c.dg) * c.dn;
    switch (c.type) {
      case 0: return svf(c, 0, ch, x, 0);
      case 1: return svf(c, 1, ch, svf(c, 0, ch, x, 0), 0);
      case 2: return svf(c, 0, ch, x, 1);
      case 3: return svf(c, 1, ch, svf(c, 0, ch, x, 1), 1);
      case 4: return svf(c, 0, ch, x, 2);
      case 5: return svf(c, 0, ch, x, 3);
      default: {  // zero-delay-feedback 4-pole ladder with tanh in the loop
        float* s = ls[ch];
        const float G = c.G, G2 = G * G, G4 = G2 * G2;
        const float S = (G2 * G * s[0] + G2 * s[1] + G * s[2] + s[3]) * c.ginv;
        const float y4 = (G4 * x + S) / (1.f + c.kl * G4);
        float in = fastTanh(x - c.kl * y4);
        for (int i = 0; i < 4; ++i) {
          const float v = (in - s[i]) * G, y = v + s[i];
          s[i] = y + v;
          in = y;
        }
        return in * (1.f + 0.6f * c.kl);
      }
    }
  }
  inline void process(const FilterCoef& c, float& l, float& r) { l = run(c, 0, l); r = run(c, 1, r); }
};

// ---- effects ------------------------------------------------------------------------
struct InsertFx {
  int type = 0;
  float amt = 0.5f, mix = 1.f, sr = 44100.f;
  float holdL = 0, holdR = 0, crushQ = 4096.f;
  int holdCnt = 0, holdN = 1;
  std::vector<float> bufL, bufR;
  int w = 0;
  float ph = 0.f;
  void prepare(float s) { sr = s; const int n = (int)(s * 0.05f) + 8; bufL.assign((size_t)n, 0.f); bufR.assign((size_t)n, 0.f); w = 0; }
  void reset() { std::fill(bufL.begin(), bufL.end(), 0.f); std::fill(bufR.begin(), bufR.end(), 0.f); holdL = holdR = 0; ph = 0; }
  void set(int t, float a, float m) {
    type = t; amt = a; mix = m;
    crushQ = std::exp2(15.f - a * 13.5f) ;
    holdN = 1 + (int)(a * 31.f);
  }
  inline float rd(const std::vector<float>& b, float delay) const {
    const int n = (int)b.size();
    float p = (float)w - delay;
    while (p < 0.f) p += (float)n;
    const int i0 = (int)p;
    const float f = p - (float)i0;
    const int i1 = (i0 + 1) % n;
    return b[(size_t)(i0 % n)] * (1.f - f) + b[(size_t)i1] * f;
  }
  inline void process(float& l, float& r) {
    if (type == 0 || mix <= 0.0005f) return;
    float wl = l, wr = r;
    switch (type) {
      case 1: { const float d = 1.f + amt * 24.f, n = 0.9f / (1.f + 0.15f * (d - 1.f));
                wl = fastTanh(l * d) * n; wr = fastTanh(r * d) * n; break; }
      case 2: { const float g = 1.f + amt * 5.f; wl = triFold(l * g); wr = triFold(r * g); break; }
      case 3: wl = std::floor(l * crushQ + 0.5f) / crushQ; wr = std::floor(r * crushQ + 0.5f) / crushQ; break;
      case 4: if (++holdCnt >= holdN) { holdCnt = 0; holdL = l; holdR = r; } wl = holdL; wr = holdR; break;
      default: {  // chorus
        const int n = (int)bufL.size();
        bufL[(size_t)w] = l; bufR[(size_t)w] = r;
        ph += 0.7f / sr; if (ph >= 1.f) ph -= 1.f;
        const float base = 0.012f * sr, depth = amt * 0.006f * sr;
        wl = rd(bufL, base + depth * std::sin(kTwoPi * ph));
        wr = rd(bufR, base + depth * std::sin(kTwoPi * (ph + 0.5f)));
        if (++w >= n) w = 0;
      }
    }
    l = l * (1.f - mix) + wl * mix;
    r = r * (1.f - mix) + wr * mix;
  }
};

struct StereoDelay {
  std::vector<float> bl, br;
  int w = 0;
  float sr = 44100.f, dly = 0.f, dlyTarget = 0.f, fb = 0.f, mix = 0.f, lpA = 1.f, lpl = 0, lpr = 0;
  bool ping = true;
  void prepare(float s) { sr = s; const int n = (int)(s * 1.6f) + 8; bl.assign((size_t)n, 0.f); br.assign((size_t)n, 0.f); w = 0; }
  void reset() { std::fill(bl.begin(), bl.end(), 0.f); std::fill(br.begin(), br.end(), 0.f); lpl = lpr = 0; }
  void set(float timeS, float feedback, float toneHz, bool pp, float m) {
    dlyTarget = clampf(timeS * sr, 8.f, (float)bl.size() - 4.f);
    fb = feedback; mix = m; ping = pp;
    lpA = 1.f - std::exp(-kTwoPi * toneHz / sr);
  }
  inline float rd(const std::vector<float>& b) const {
    const int n = (int)b.size();
    float p = (float)w - dly;
    if (p < 0.f) p += (float)n;
    const int i0 = (int)p;
    const float f = p - (float)i0;
    return b[(size_t)(i0 % n)] * (1.f - f) + b[(size_t)((i0 + 1) % n)] * f;
  }
  inline void process(float& l, float& r) {
    if (mix <= 0.0005f && fb <= 0.f) { bl[(size_t)w] = br[(size_t)w] = 0.f; if (++w >= (int)bl.size()) w = 0; return; }
    dly += (dlyTarget - dly) * 0.0008f;
    float dl = rd(bl), dr = rd(br);
    lpl += (dl - lpl) * lpA; lpr += (dr - lpr) * lpA;
    dl = lpl; dr = lpr;
    if (ping) { bl[(size_t)w] = (l + r) * 0.5f + dr * fb; br[(size_t)w] = dl * fb; }
    else      { bl[(size_t)w] = l + dl * fb;              br[(size_t)w] = r + dr * fb; }
    if (++w >= (int)bl.size()) w = 0;
    l += dl * mix; r += dr * mix;
  }
};

struct Reverb {  // Schroeder/Moorer style (parallel combs + series allpasses, public-domain topology)
  struct Comb {
    std::vector<float> b; int i = 0; float st = 0;
    inline float run(float in, float fb, float damp) {
      const float o = b[(size_t)i];
      st = o * (1.f - damp) + st * damp;
      b[(size_t)i] = in + st * fb;
      if (++i >= (int)b.size()) i = 0;
      return o;
    }
  };
  struct Ap {
    std::vector<float> b; int i = 0;
    inline float run(float in) {
      const float o = b[(size_t)i];
      b[(size_t)i] = in + o * 0.5f;
      if (++i >= (int)b.size()) i = 0;
      return o - in;
    }
  };
  Comb cl[8], cr[8];
  Ap al[4], ar[4];
  float fb = 0.8f, damp = 0.2f, mix = 0.f;
  void prepare(float sr) {
    static const int ct[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
    static const int at[4] = {556, 441, 341, 225};
    const float sc = sr / 44100.f;
    for (int i = 0; i < 8; ++i) {
      cl[i].b.assign((size_t)std::max(8, (int)(ct[i] * sc)), 0.f);
      cr[i].b.assign((size_t)std::max(8, (int)((ct[i] + 23) * sc)), 0.f);
    }
    for (int i = 0; i < 4; ++i) {
      al[i].b.assign((size_t)std::max(8, (int)(at[i] * sc)), 0.f);
      ar[i].b.assign((size_t)std::max(8, (int)((at[i] + 23) * sc)), 0.f);
    }
  }
  void reset() {
    for (auto& c : cl) { std::fill(c.b.begin(), c.b.end(), 0.f); c.st = 0; }
    for (auto& c : cr) { std::fill(c.b.begin(), c.b.end(), 0.f); c.st = 0; }
    for (auto& a : al) std::fill(a.b.begin(), a.b.end(), 0.f);
    for (auto& a : ar) std::fill(a.b.begin(), a.b.end(), 0.f);
  }
  void set(float size, float dmp, float m) { fb = 0.7f + 0.28f * size; damp = 0.4f * dmp; mix = m; }
  inline void process(float& l, float& r) {
    if (mix <= 0.0005f) return;
    const float in = (l + r) * 0.015f;
    float ol = 0.f, orr = 0.f;
    for (int i = 0; i < 8; ++i) { ol += cl[i].run(in, fb, damp); orr += cr[i].run(in, fb, damp); }
    for (int i = 0; i < 4; ++i) { ol = al[i].run(ol); orr = ar[i].run(orr); }
    l += ol * mix * 3.f; r += orr * mix * 3.f;
  }
};

// ---- voice --------------------------------------------------------------------------
struct Voice {
  bool active = false, gate = false, sustained = false;
  int note = 60;
  float vel = 0.8f;
  uint32_t age = 0;
  float pitch = 60.f, pitchTarget = 60.f;
  float phase[3][kMaxUnison] = {};
  float inc[3][kMaxUnison] = {};
  float modPhase = 0.f, modInc = 0.f, modAmt = 0.f;
  int modMode = 0;
  Env env[4];
  Lfo lfo[2];
  float lfoVal[2] = {0.f, 0.f};
  float dstLfoRate[2] = {0.f, 0.f};
  float rnd = 0.f;
  Rng rng;
  StereoFilter filt[2];
  FilterCoef fc[2];
  // cached per control block
  float level[3] = {}, warp[3] = {}, ff[3] = {};
  int uni[3] = {1, 1, 1}, warpMode[3] = {}, route[3] = {}, tsize[3] = {256, 256, 256};
  const float* fa[3] = {};
  const float* fb[3] = {};
  float noiseLevel = 0.f, nLp = 0.f, nPrev = 0.f;
  int noiseRoute = 0;
  float filtMix = 0.5f, ampGain = 1.f, panL = 1.f, panR = 1.f;
  bool serial = true;
};

// =====================================================================================
class Synth {
 public:
  Synth() {
    for (int i = 0; i < kNumParams; ++i) target_[i] = sm_[i] = kParamTable[i].defV;
  }

  void prepare(double sampleRate, int /*maxBlock*/) {
    sr_ = (float)sampleRate;
    wt_ = &WaveTables::get();
    smoothCoef_ = 1.f - std::exp(-(float)kCtrlBlock / (0.005f * sr_));
    dtCtrl_ = (float)kCtrlBlock / sr_;
    ins_[0].prepare(sr_); ins_[1].prepare(sr_);
    delay_.prepare(sr_);
    reverb_.prepare(sr_);
    reset();
  }
  void reset() {
    for (auto& v : voices_) v = Voice();
    for (int i = 0; i < kNumParams; ++i) sm_[i] = target_[i];
    ins_[0].reset(); ins_[1].reset(); delay_.reset(); reverb_.reset();
    heldCount_ = 0; ctrlPos_ = 0; sustain_ = false; lastPitchValid_ = false;
    gLfo_[0] = Lfo(); gLfo_[1] = Lfo();
    gLfo_[0].rng.s = 0xA5A5A5A5u; gLfo_[1].rng.s = 0x5A5A5A5Au;
    controlUpdate();
  }

  void setParam(int id, float plain, bool snap = false) {
    if (id < 0 || id >= kNumParams) return;
    const ParamInfo& p = kParamTable[id];
    plain = clampf(plain, p.minV, p.maxV);
    if (id == P_SustainPedal) {
      const bool on = plain >= 0.5f;
      if (sustain_ && !on) releaseSustained();
      sustain_ = on;
    }
    target_[id] = plain;
    if (snap) sm_[id] = plain;
  }
  float getParam(int id) const { return (id >= 0 && id < kNumParams) ? target_[id] : 0.f; }

  void noteOn(int note, float velocity) {
    if (note < 0 || note > 127) return;
    velocity = clampf(velocity, 0.f, 1.f);
    const int mode = (int)std::lround(target_[P_VoiceMode]);
    if (mode == 0) {
      startVoice(allocVoice(), note, velocity, true);
    } else {
      const bool overlap = heldCount_ > 0 && voices_[0].active && voices_[0].gate;
      pushHeld(note);
      startVoice(0, note, velocity, !(mode == 2 && overlap));
    }
  }
  void noteOff(int note) {
    const int mode = (int)std::lround(target_[P_VoiceMode]);
    if (mode == 0) {
      for (auto& v : voices_)
        if (v.active && v.gate && v.note == note) { v.gate = false; if (sustain_) v.sustained = true; else release(v); }
      return;
    }
    removeHeld(note);
    Voice& v = voices_[0];
    if (!v.active) return;
    if (heldCount_ > 0) {  // fall back to the previous held key
      if (v.note == note) {
        const int n = held_[heldCount_ - 1];
        v.note = n; v.pitchTarget = (float)n;
        if (mode == 1) { for (auto& e : v.env) e.gateOn(); }
      }
    } else if (v.gate) {
      v.gate = false;
      if (sustain_) v.sustained = true; else release(v);
    }
  }
  void allNotesOff() {
    heldCount_ = 0;
    for (auto& v : voices_) if (v.active) { v.gate = false; v.sustained = false; release(v); }
  }
  int activeVoices() const { int n = 0; for (auto& v : voices_) n += v.active ? 1 : 0; return n; }

  void process(float* outL, float* outR, int n) {
    ScopedFlushDenormals fz;
    int pos = 0;
    while (pos < n) {
      if (ctrlPos_ == 0) controlUpdate();
      const int chunk = std::min(n - pos, kCtrlBlock - ctrlPos_);
      float mixL[kCtrlBlock] = {}, mixR[kCtrlBlock] = {};
      for (auto& v : voices_) if (v.active) renderVoice(v, chunk, mixL, mixR);
      const float master = sm_[P_MasterVol];
      for (int i = 0; i < chunk; ++i) {
        float l = mixL[i] * kVoiceGain, r = mixR[i] * kVoiceGain;
        ins_[0].process(l, r);
        ins_[1].process(l, r);
        delay_.process(l, r);
        reverb_.process(l, r);
        outL[pos + i] = softLimit(l * master);
        outR[pos + i] = softLimit(r * master);
      }
      ctrlPos_ = (ctrlPos_ + chunk) % kCtrlBlock;
      pos += chunk;
    }
  }

 private:
  static constexpr float kVoiceGain = 1.0f;
  static inline float softLimit(float x) {
    const float a = std::fabs(x);
    if (a < 0.6f) return x;
    const float y = 0.6f + 0.4f * fastTanh((a - 0.6f) * 2.5f);
    return x < 0.f ? -y : y;
  }
  inline float P(int id) const { return sm_[id]; }

  // ---- note handling ----
  int allocVoice() {
    for (int i = 0; i < kNumVoices; ++i) if (!voices_[i].active) return i;
    int best = -1; float bestLevel = 2.f;
    for (int i = 0; i < kNumVoices; ++i)
      if (!voices_[i].gate && voices_[i].env[0].level < bestLevel) { bestLevel = voices_[i].env[0].level; best = i; }
    if (best >= 0) return best;
    best = 0;
    for (int i = 1; i < kNumVoices; ++i) if (voices_[i].age < voices_[best].age) best = i;
    return best;
  }
  void startVoice(int vi, int note, float vel, bool retrigger) {
    Voice& v = voices_[vi];
    const bool wasActive = v.active;
    const float glide = P(P_Glide);
    v.note = note; v.vel = vel; v.age = ++ageCounter_;
    v.pitchTarget = (float)note;
    if (!wasActive || retrigger) v.pitch = (glide > 0.f && lastPitchValid_) ? lastPitch_ : (float)note;
    if (retrigger) {
      v.gate = true; v.sustained = false;
      if (!wasActive) {
        for (auto& e : v.env) e.kill();
        v.filt[0] = StereoFilter(); v.filt[1] = StereoFilter();
        v.nLp = v.nPrev = 0.f;
        v.rng.s = 0x1234567u + (uint32_t)(ageCounter_ * 2654435761u);
        for (int o = 0; o < 3; ++o) for (int u = 0; u < kMaxUnison; ++u) v.phase[o][u] = (u == 0) ? 0.f : v.rng.uni();
        v.modPhase = 0.f;
        v.lfo[0] = Lfo(); v.lfo[1] = Lfo();
        v.lfo[0].rng.s = v.rng.s ^ 0xDEADBEEFu; v.lfo[1].rng.s = v.rng.s ^ 0xBADC0FFEu;
      }
      for (auto& e : v.env) e.gateOn();
      v.rnd = v.rng.bip();
      v.active = true;
    } else {
      v.gate = true;
    }
    lastPitch_ = (float)note; lastPitchValid_ = true;
    updateControl(v);
  }
  void release(Voice& v) { for (auto& e : v.env) e.gateOff(); }
  void releaseSustained() {
    for (auto& v : voices_) if (v.active && v.sustained) { v.sustained = false; release(v); }
  }
  void pushHeld(int n) { removeHeld(n); if (heldCount_ < 32) held_[heldCount_++] = n; }
  void removeHeld(int n) {
    int j = 0;
    for (int i = 0; i < heldCount_; ++i) if (held_[i] != n) held_[j++] = held_[i];
    heldCount_ = j;
  }

  // ---- parameter blocks ----
  struct OscP { int level, table, pos, coarse, fine, warpMode, warp, uni, detune, spread, route; };
  static OscP oscP(int o) {
    const int s = o * kOscStride;
    return {P_Osc1Level + s, P_Osc1Table + s, P_Osc1Pos + s, P_Osc1Coarse + s, P_Osc1Fine + s, P_Osc1WarpMode + s,
            P_Osc1Warp + s, P_Osc1Uni + s, P_Osc1Detune + s, P_Osc1Spread + s, P_Osc1Route + s};
  }
  static float warpSlope(int mode, float w) {  // worst-case local frequency multiplier of the phase warp
    switch (mode) {
      case 1: return 1.f + 7.f * w;
      case 2: case 3: return 1.f + w;
      case 4: return std::max(1.f + w, std::fabs(1.f - 3.f * w));
      case 5: return 1.f / (1.f - 0.8f * w);
      case 6: return 1.f + 3.f * w;
      default: return 1.f;
    }
  }
  static inline float warpPhase(int mode, float w, float ph) {
    switch (mode) {
      case 1: { const float x = ph * (1.f + 7.f * w); return x - (float)(int)x; }
      case 2: return ph + w * (ph * ph - ph);
      case 3: { const float q = 1.f - ph; return ph + w * ((1.f - q * q) - ph); }
      case 4: { const float tri = ph < 0.5f ? ph * 2.f : 2.f - ph * 2.f; return ph + w * (tri - ph); }
      case 5: { const float d = 0.5f - 0.4f * w; return ph < d ? ph * (0.5f / d) : 0.5f + (ph - d) * (0.5f / (1.f - d)); }
      default: return ph;
    }
  }

  // ---- control rate ----
  void controlUpdate() {
    for (int i = 0; i < kNumParams; ++i) {
      if (kParamTable[i].steps > 0) sm_[i] = target_[i];
      else sm_[i] += (target_[i] - sm_[i]) * smoothCoef_;
    }
    for (int e = 0; e < 4; ++e) {
      const int b = P_Env1Attack + e * kEnvStride;
      EnvCoef& c = envCoef_[e];
      c.a = 1.f - std::exp(-1.466f / (std::max(P(b), 0.0003f) * sr_));
      c.d = 1.f - std::exp(-6.9f / (std::max(P(b + 1), 0.0005f) * sr_));
      c.s = clampf(P(b + 2), 0.f, 1.f);
      c.r = 1.f - std::exp(-6.9f / (std::max(P(b + 3), 0.0005f) * sr_));
    }
    for (int i = 0; i < 2; ++i) {
      const int b = P_Lfo1Shape + i * kLfoStride;
      gLfoVal_[i] = gLfo_[i].tick((int)std::lround(P(b)), P(b + 1), dtCtrl_);
    }
    nSlots_ = 0;
    for (int i = 0; i < kNumModSlots; ++i) {
      const int b = P_Mod1Src + i * kModStride;
      const int s = (int)std::lround(P(b)), d = (int)std::lround(P(b + 1));
      const float a = P(b + 2);
      if (s != SrcNone && d != DstNone && a != 0.f) { slotSrc_[nSlots_] = s; slotDst_[nSlots_] = d; slotAmt_[nSlots_] = a; ++nSlots_; }
    }
    // unison stereo gains (shared by all voices)
    for (int o = 0; o < 3; ++o) {
      const OscP op = oscP(o);
      const int U = (int)std::lround(P(op.uni));
      const float spread = P(op.spread), norm = 1.f / std::sqrt((float)U);
      for (int u = 0; u < U; ++u) {
        const float pan = U > 1 ? spread * (2.f * (float)u / (float)(U - 1) - 1.f) : 0.f;
        const float ang = (pan + 1.f) * kPi * 0.25f;
        uniGL_[o][u] = norm * std::cos(ang) * 1.41421356f;
        uniGR_[o][u] = norm * std::sin(ang) * 1.41421356f;
      }
    }
    // noise colour
    {
      const float c = P(P_NoiseColor);
      if (c < 0.5f) {
        const float m = c * 2.f;
        noiseA_ = 0.01f + 0.99f * m * m;
        noiseNorm_ = 1.f / std::sqrt(noiseA_ / (2.f - noiseA_));
        noiseHigh_ = 0.f;
      } else {
        noiseA_ = 1.f; noiseNorm_ = 1.f; noiseHigh_ = (c - 0.5f) * 2.f;
      }
    }
    const float glide = P(P_Glide);
    glideCoef_ = glide <= 0.0005f ? 1.f : 1.f - std::exp(-4.f * (float)kCtrlBlock / (glide * sr_));
    // effects
    ins_[0].set((int)std::lround(P(P_Ins1Type)), P(P_Ins1Amt), P(P_Ins1Mix));
    ins_[1].set((int)std::lround(P(P_Ins2Type)), P(P_Ins2Amt), P(P_Ins2Mix));
    delay_.set(P(P_DlyTime), P(P_DlyFeedback), P(P_DlyTone), P(P_DlyPing) >= 0.5f, P(P_DlyMix));
    reverb_.set(P(P_RevSize), P(P_RevDamp), P(P_RevMix));

    for (auto& v : voices_) {
      if (!v.active) continue;
      v.pitch += (v.pitchTarget - v.pitch) * glideCoef_;
      updateControl(v);
    }
  }

  void updateControl(Voice& v) {
    // --- sources ---
    for (int i = 0; i < 2; ++i) {
      const int b = P_Lfo1Shape + i * kLfoStride;
      v.lfoVal[i] = (P(b + 2) >= 0.5f)
          ? v.lfo[i].tick((int)std::lround(P(b)), P(b + 1) * fastExp2(3.f * v.dstLfoRate[i]), dtCtrl_)
          : gLfoVal_[i];
    }
    float src[kNumSrc];
    src[SrcNone] = 0.f;
    for (int e = 0; e < 4; ++e) src[SrcEnv1 + e] = v.env[e].level;
    src[SrcLfo1] = v.lfoVal[0]; src[SrcLfo2] = v.lfoVal[1];
    src[SrcVelocity] = v.vel;
    src[SrcKeytrack] = clampf((v.pitch - 60.f) / 60.f, -1.f, 1.f);
    src[SrcModWheel] = P(P_ModWheel);
    src[SrcAftertouch] = P(P_Aftertouch);
    src[SrcPitchBend] = P(P_PitchBend);
    for (int m = 0; m < 8; ++m) src[SrcMacro1 + m] = P(P_Macro1 + m);
    src[SrcRandom] = v.rnd;
    float dst[kNumDst] = {};
    for (int i = 0; i < nSlots_; ++i) dst[slotDst_[i]] += src[slotSrc_[i]] * slotAmt_[i];
    v.dstLfoRate[0] = dst[DstLfo1Rate]; v.dstLfoRate[1] = dst[DstLfo2Rate];

    // --- oscillators ---
    const float bend = P(P_PitchBend) * P(P_BendRange);
    for (int o = 0; o < 3; ++o) {
      const OscP op = oscP(o);
      const float lvl = clampf(P(op.level) + dst[DstOsc1Level + o], 0.f, 1.5f);
      v.level[o] = lvl;
      if (lvl < 1e-4f) continue;
      const int table = std::max(0, std::min(kNumTables - 1, (int)std::lround(P(op.table))));
      const float pos = clampf(P(op.pos) + dst[DstOsc1Pos + o], 0.f, 1.f);
      const float fpos = pos * (float)(kFramesPerTable - 1);
      const int f0 = std::min((int)fpos, kFramesPerTable - 2);
      v.ff[o] = fpos - (float)f0;
      v.warpMode[o] = (int)std::lround(P(op.warpMode));
      v.warp[o] = clampf(P(op.warp) + dst[DstOsc1Warp + o], 0.f, 1.f);
      v.route[o] = (int)std::lround(P(op.route));
      const float semis = v.pitch + P(op.coarse) + P(op.fine) * 0.01f + bend + dst[DstPitchAll] * 24.f + dst[DstOsc1Pitch + o] * 24.f;
      const float base = 440.f * fastExp2((semis - 69.f) / 12.f);
      const int U = std::max(1, std::min(kMaxUnison, (int)std::lround(P(op.uni))));
      v.uni[o] = U;
      const float det = clampf(P(op.detune) + dst[DstUniDetune], 0.f, 1.f) * 0.5f;  // max +-50 cents
      const float maxRatio = U > 1 ? fastExp2(det / 12.f) : 1.f;
      const int mip = wt_->pickMip(base * maxRatio * warpSlope(v.warpMode[o], v.warp[o]), sr_);
      v.fa[o] = wt_->frame(table, f0, mip);
      v.fb[o] = wt_->frame(table, f0 + 1, mip);
      v.tsize[o] = WaveTables::mipSize(mip);
      for (int u = 0; u < U; ++u) {
        const float dev = U > 1 ? det * (2.f * (float)u / (float)(U - 1) - 1.f) : 0.f;
        v.inc[o][u] = std::min(0.45f, base * fastExp2(dev / 12.f) / sr_);
      }
    }
    v.modMode = (int)std::lround(P(P_ModOscMode));
    v.modAmt = clampf(P(P_ModOscAmt) + dst[DstModOscAmt], 0.f, 1.f);
    {
      const float ms = v.pitch + P(P_ModOscSemi) + bend + dst[DstPitchAll] * 24.f;
      v.modInc = std::min(0.45f, 440.f * fastExp2((ms - 69.f) / 12.f) / sr_);
    }
    v.noiseLevel = clampf(P(P_NoiseLevel) + dst[DstNoiseLevel], 0.f, 1.f);
    v.noiseRoute = (int)std::lround(P(P_NoiseRoute));

    // --- filters ---
    for (int f = 0; f < 2; ++f) {
      const int b = P_F1Type + f * kFiltStride;
      const float oct = dst[DstF1Cutoff + f] * 7.f + P(b + 4) * (v.pitch - 60.f) / 12.f;
      makeFilterCoef(v.fc[f], (int)std::lround(P(b)), P(b + 1) * fastExp2(clampf(oct, -12.f, 12.f)),
                     P(b + 2) + dst[DstF1Res + f], P(b + 3), sr_);
    }
    v.serial = P(P_FilterRouting) < 0.5f;
    v.filtMix = clampf(P(P_FilterMix) + dst[DstFilterMix], 0.f, 1.f);

    // --- amp / pan ---
    const float vs = P(P_VelSens);
    v.ampGain = (1.f - vs + vs * v.vel) * clampf(1.f + dst[DstAmp], 0.f, 2.f);
    const float pan = clampf(dst[DstPan], -1.f, 1.f);
    if (pan == 0.f) { v.panL = v.panR = 1.f; }
    else { const float a = (pan + 1.f) * kPi * 0.25f; v.panL = std::cos(a) * 1.41421356f; v.panR = std::sin(a) * 1.41421356f; }
  }

  // ---- audio rate ----
  void renderVoice(Voice& v, int nS, float* mixL, float* mixR) {
    const float w1 = std::min(1.f, 2.f * (1.f - v.filtMix)), w2 = std::min(1.f, 2.f * v.filtMix);
    for (int s = 0; s < nS; ++s) {
      float aL = 0.f, aR = 0.f, bL = 0.f, bR = 0.f;
      float modOut = 0.f;
      if (v.modMode != 0 && v.modAmt > 0.f) {
        modOut = std::sin(kTwoPi * v.modPhase);
        v.modPhase += v.modInc;
        if (v.modPhase >= 1.f) v.modPhase -= 1.f;
      }
      for (int o = 0; o < 3; ++o) {
        if (v.level[o] < 1e-4f) continue;
        const bool pm = v.modAmt > 0.f && ((v.modMode == 1 && o == 0) || (v.modMode == 2 && o == 1) || (v.modMode == 3 && o < 2));
        const bool ring = v.modAmt > 0.f && ((v.modMode == 4 && o == 0) || (v.modMode == 5 && o == 1));
        const float pmOff = pm ? modOut * v.modAmt * v.modAmt * 2.f : 0.f;
        const int wm = v.warpMode[o];
        const float ww = v.warp[o];
        float sL = 0.f, sR = 0.f;
        for (int u = 0; u < v.uni[o]; ++u) {
          float ph = v.phase[o][u];
          float pw = ph + pmOff;
          pw -= std::floor(pw);
          const float wph = warpPhase(wm, ww, pw);
          float smp = tableRead(v.fa[o], v.tsize[o], wph);
          if (v.ff[o] > 1e-4f) smp += (tableRead(v.fb[o], v.tsize[o], wph) - smp) * v.ff[o];
          if (wm == 6) smp = triFold(smp * (1.f + 3.f * ww));
          sL += smp * uniGL_[o][u];
          sR += smp * uniGR_[o][u];
          ph += v.inc[o][u];
          if (ph >= 1.f) ph -= 1.f;
          v.phase[o][u] = ph;
        }
        if (ring) { sL += (sL * modOut - sL) * v.modAmt; sR += (sR * modOut - sR) * v.modAmt; }
        sL *= v.level[o]; sR *= v.level[o];
        switch (v.route[o]) {
          case 0: aL += sL; aR += sR; break;
          case 1: bL += sL; bR += sR; break;
          default: aL += sL * 0.70710678f; aR += sR * 0.70710678f; bL += sL * 0.70710678f; bR += sR * 0.70710678f;
        }
      }
      if (v.noiseLevel > 1e-4f) {
        const float wn = v.rng.bip();
        float nz;
        if (noiseHigh_ > 0.f) { nz = (1.f - noiseHigh_) * wn + noiseHigh_ * (wn - v.nPrev) * 0.70710678f; v.nPrev = wn; nz *= 1.7320508f; }
        else { v.nLp += (wn - v.nLp) * noiseA_; nz = v.nLp * noiseNorm_ * 1.7320508f; }
        nz *= v.noiseLevel * 0.5f;
        switch (v.noiseRoute) {
          case 0: aL += nz; aR += nz; break;
          case 1: bL += nz; bR += nz; break;
          default: aL += nz * 0.70710678f; aR += nz * 0.70710678f; bL += nz * 0.70710678f; bR += nz * 0.70710678f;
        }
      }
      float yL, yR;
      if (v.serial) {
        v.filt[0].process(v.fc[0], aL, aR);
        float xL = aL + bL, xR = aR + bR;
        v.filt[1].process(v.fc[1], xL, xR);
        yL = xL; yR = xR;
      } else {
        v.filt[0].process(v.fc[0], aL, aR);
        v.filt[1].process(v.fc[1], bL, bR);
        yL = aL * w1 + bL * w2; yR = aR * w1 + bR * w2;
      }
      float e0 = 0.f;
      for (int e = 0; e < 4; ++e) { const float lv = v.env[e].tick(envCoef_[e]); if (e == 0) e0 = lv; }
      const float g = e0 * v.ampGain;
      mixL[s] += yL * g * v.panL;
      mixR[s] += yR * g * v.panR;
    }
    if (v.env[0].stage == Env::Idle) v.active = false;
  }

  // ---- state ----
  float sr_ = 44100.f, smoothCoef_ = 0.1f, dtCtrl_ = 0.0002f, glideCoef_ = 1.f;
  const WaveTables* wt_ = nullptr;
  float target_[kNumParams], sm_[kNumParams];
  Voice voices_[kNumVoices];
  EnvCoef envCoef_[4];
  Lfo gLfo_[2];
  float gLfoVal_[2] = {0.f, 0.f};
  int nSlots_ = 0, slotSrc_[kNumModSlots] = {}, slotDst_[kNumModSlots] = {};
  float slotAmt_[kNumModSlots] = {};
  float uniGL_[3][kMaxUnison] = {}, uniGR_[3][kMaxUnison] = {};
  float noiseA_ = 1.f, noiseNorm_ = 1.f, noiseHigh_ = 0.f;
  InsertFx ins_[2];
  StereoDelay delay_;
  Reverb reverb_;
  int ctrlPos_ = 0;
  uint32_t ageCounter_ = 0;
  int held_[32] = {}, heldCount_ = 0;
  bool sustain_ = false, lastPitchValid_ = false;
  float lastPitch_ = 60.f;
};

}  // namespace obct
