// Native (host) tests for the Obct DSP core. Build:
//   g++ -std=c++17 -O2 -fsanitize=address,undefined -I src tests/test_core.cpp -o test_core && ./test_core
#include "../src/obct_synth.h"
#include "../src/obct_panel.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <complex>
#include <random>
#include <vector>

using namespace obct;
static int g_fail = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++g_fail; std::printf("  FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static void setK(Synth& s, const char* key, float v, bool snap = true) {
  const int id = findParamByKey(key);
  if (id < 0) { std::printf("unknown param %s\n", key); std::exit(2); }
  s.setParam(id, v, snap);
}
static std::vector<std::complex<double>> dft(const std::vector<double>& x) {  // radix-2 FFT
  size_t n = x.size();
  std::vector<std::complex<double>> a(n);
  for (size_t i = 0; i < n; ++i) a[i] = x[i];
  for (size_t i = 1, j = 0; i < n; ++i) { size_t bit = n >> 1; for (; j & bit; bit >>= 1) j ^= bit; j ^= bit; if (i < j) std::swap(a[i], a[j]); }
  for (size_t len = 2; len <= n; len <<= 1) {
    std::complex<double> wl = std::polar(1.0, -2 * M_PI / (double)len);
    for (size_t i = 0; i < n; i += len) { std::complex<double> w = 1; for (size_t k = 0; k < len / 2; ++k) { auto u = a[i + k], v = a[i + k + len / 2] * w; a[i + k] = u + v; a[i + k + len / 2] = u - v; w *= wl; } }
  }
  return a;
}
static void renderAll(Synth& s, std::vector<float>& L, std::vector<float>& R, int block = 64) {
  for (size_t p = 0; p < L.size(); p += (size_t)block) s.process(L.data() + p, R.data() + p, (int)std::min((size_t)block, L.size() - p));
}
static void dryPatch(Synth& s) {  // no FX, simple saw
  setK(s, "DlyMix", 0); setK(s, "DlyFeedback", 0); setK(s, "RevMix", 0);
  setK(s, "Mod1Amt", 0);
}

int main() {
  // ---------------------------------------------------------------- T1 parameter table
  std::printf("T1 parameter table (%d params)\n", (int)kNumParams);
  for (int i = 0; i < kNumParams; ++i) {
    const ParamInfo& p = kParamTable[i];
    CHECK(p.minV < p.maxV, "%s range", p.key);
    CHECK(p.defV >= p.minV && p.defV <= p.maxV, "%s default %g outside [%g,%g]", p.key, p.defV, p.minV, p.maxV);
    if (p.steps > 0) CHECK(std::fabs((p.maxV - p.minV) - (float)p.steps) < 1e-6f, "%s stepped range != steps", p.key);
    if (p.choices) { CHECK(p.steps > 0, "%s choices need steps", p.key); for (int c = 0; c <= p.steps; ++c) CHECK(p.choices[c] != nullptr, "%s choice %d", p.key, c); }
    if (p.curve == Curve::Exp) CHECK(p.minV > 0.f, "%s exp min", p.key);
    for (float n : {0.f, 0.13f, 0.5f, 0.77f, 1.f}) {
      const float pl = normToPlain(i, n), n2 = plainToNorm(i, pl);
      const float pl2 = normToPlain(i, n2);
      CHECK(std::fabs(pl - pl2) <= 1e-4f * std::max(1.f, std::fabs(pl)), "%s roundtrip %g -> %g -> %g", p.key, n, pl, pl2);
    }
    char buf[64]; formatParam(i, p.defV, buf, 64); CHECK(buf[0] != 0, "%s format", p.key);
  }
  { // fastExp2 accuracy
    double worst = 0;
    for (float x = -20.f; x < 20.f; x += 0.0137f) worst = std::max(worst, std::fabs((double)fastExp2(x) / std::exp2((double)x) - 1.0));
    std::printf("  fastExp2 worst rel. error: %.2e\n", worst);
    CHECK(worst < 5e-6, "fastExp2 accuracy");
  }

  // ---------------------------------------------------------------- T2 wavetables
  std::printf("T2 wavetables\n");
  auto t0 = std::chrono::steady_clock::now();
  const WaveTables& wt = WaveTables::get();
  double genMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  std::printf("  generation time: %.0f ms (x86 desktop)\n", genMs);
  double worstLeak = 0, worstPeak = 0;
  for (int tb = 0; tb < kNumTables; ++tb)
    for (int fr : {0, 9, 17, 31})
      for (int m = 0; m < WaveTables::kNumMips; ++m) {
        const int N = WaveTables::mipSize(m), H = WaveTables::mipHarmonics(m);
        const float* f = wt.frame(tb, fr, m);
        std::vector<double> x(f, f + N);
        for (double v : x) { CHECK(std::isfinite(v), "tbl %d fr %d mip %d NaN", tb, fr, m); worstPeak = std::max(worstPeak, std::fabs(v)); }
        auto X = dft(x);
        double tot = 0, leak = 0;
        for (int k = 1; k < N / 2; ++k) { double e = std::norm(X[(size_t)k]); tot += e; if (k > H) leak += e; }
        if (tot > 1e-12) worstLeak = std::max(worstLeak, leak / tot);
        double dc = std::abs(X[0]) / N;
        CHECK(dc < 1e-4, "tbl %d fr %d mip %d DC=%g", tb, fr, m, dc);
      }
  std::printf("  worst out-of-band energy fraction: %.2e, worst peak: %.3f\n", worstLeak, worstPeak);
  CHECK(worstLeak < 1e-9, "mip band-limiting");
  CHECK(worstPeak < 1.2, "table peak");

  // ---------------------------------------------------------------- T3 pitch + level
  std::printf("T3 pitch / level\n");
  {
    Synth s; s.prepare(44100, 512); dryPatch(s);
    setK(s, "F1Cutoff", 20000); setK(s, "F1Res", 0); setK(s, "F1Keytrack", 0); setK(s, "Osc2Level", 0);
    s.noteOn(57, 1.0f);  // A3 = 220 Hz
    std::vector<float> L(1 << 16), R(1 << 16);
    renderAll(s, L, R);
    double pk = 0, e = 0; for (float v : L) { pk = std::max(pk, (double)std::fabs(v)); e += v * v; }
    std::printf("  A3 saw: peak %.3f rms %.3f\n", pk, std::sqrt(e / L.size()));
    CHECK(pk > 0.05 && pk <= 1.0001, "level sane");
    std::vector<double> x(L.begin() + 16384, L.begin() + 16384 + 32768);
    for (size_t i = 0; i < x.size(); ++i) x[i] *= 0.5 - 0.5 * std::cos(2 * M_PI * (double)i / (double)x.size());
    auto X = dft(x);
    size_t best = 1; for (size_t k = 1; k < x.size() / 2; ++k) if (std::abs(X[k]) > std::abs(X[best])) best = k;
    double f = (double)best * 44100.0 / (double)x.size();
    std::printf("  dominant frequency: %.2f Hz (expect 220)\n", f);
    CHECK(std::fabs(f - 220.0) < 2.0, "pitch");
  }

  { // precise tuning: pure sine, count positive-going zero crossings over 4 s
    for (int note : {33, 57, 69, 81, 100}) {
      Synth s; s.prepare(48000, 512); dryPatch(s);
      setK(s, "Osc1Table", 0); setK(s, "Osc1Pos", 0); setK(s, "Osc2Level", 0); setK(s, "F1Cutoff", 20000); setK(s, "F1Res", 0);
      setK(s, "F1Keytrack", 0); setK(s, "Env1Sustain", 1); setK(s, "VelSens", 0);
      s.noteOn(note, 1.f);
      std::vector<float> L(48000 * 4), R(48000 * 4);
      renderAll(s, L, R);
      int cross = 0; size_t first = 0, last = 0;
      for (size_t i = 9600; i + 1 < L.size(); ++i) if (L[i] <= 0.f && L[i + 1] > 0.f) {
        // linear-interpolated crossing position
        const double pos = (double)i + (double)(-L[i]) / (double)(L[i + 1] - L[i]);
        if (!cross) first = (size_t)(pos * 1000), last = first; else last = (size_t)(pos * 1000);
        ++cross;
      }
      const double hz = (cross - 1) * 48000.0 * 1000.0 / (double)(last - first);
      const double want = 440.0 * std::pow(2.0, (note - 69) / 12.0);
      const double cents = 1200.0 * std::log2(hz / want);
      std::printf("  note %3d: %.4f Hz (want %.4f) -> %+.3f cents\n", note, hz, want, cents);
      CHECK(std::fabs(cents) < 0.5, "tuning error %f cents at note %d", cents, note);
    }
  }

  // ---------------------------------------------------------------- T4 aliasing
  // Saw, filter wide open, full keyboard sweep. Blackman-Harris window (sidelobes < -92 dB) so the
  // measurement floor is well below what we assert. Energy further than 8 bins from any harmonic of
  // the fundamental counts as "inharmonic" (aliasing / interpolation images).
  std::printf("T4 aliasing (saw, filter open, keyboard sweep)\n");
  for (int note : {24, 36, 48, 60, 72, 84, 96, 108}) {
    Synth s; s.prepare(44100, 512); dryPatch(s);
    setK(s, "F1Cutoff", 20000); setK(s, "F1Res", 0); setK(s, "F1Keytrack", 0); setK(s, "Osc2Level", 0);
    setK(s, "Env1Attack", 0.0005f); setK(s, "Env1Sustain", 1.f); setK(s, "VelSens", 0);
    s.noteOn(note, 1.f);
    const size_t N = 1 << 16;
    std::vector<float> L(N + 8192), R(N + 8192);
    renderAll(s, L, R);
    std::vector<double> x(N);
    for (size_t i = 0; i < N; ++i) {
      const double t = (double)i / (double)N;
      const double w = 0.35875 - 0.48829 * std::cos(2 * M_PI * t) + 0.14128 * std::cos(4 * M_PI * t) - 0.01168 * std::cos(6 * M_PI * t);
      x[i] = (double)L[i + 8192] * w;
    }
    auto X = dft(x);
    const double f0 = 440.0 * std::pow(2.0, (note - 69) / 12.0), bin = 44100.0 / (double)N;
    double tot = 0, bad = 0;
    for (size_t k = 1; k < N / 2; ++k) {
      double e = std::norm(X[k]); tot += e;
      double h = std::round((double)k * bin / f0), dist = std::fabs((double)k * bin - h * f0) / bin;
      if (h < 1 || dist > 8) bad += e;
    }
    double db = 10 * std::log10(bad / tot + 1e-20);
    std::printf("  note %3d (%7.1f Hz): inharmonic energy %6.1f dB\n", note, f0, db);
    CHECK(db < -75.0, "aliasing at note %d: %.1f dB", note, db);
  }

  // ---------------------------------------------------------------- T5 voice management
  std::printf("T5 voices / release\n");
  {
    Synth s; s.prepare(48000, 512);
    setK(s, "Env1Release", 0.05f);
    std::mt19937 rng(7);
    std::vector<float> L(480), R(480);
    for (int i = 0; i < 300; ++i) {
      int n = 36 + (int)(rng() % 60);
      if (rng() % 3) s.noteOn(n, 0.3f + 0.7f * (rng() % 100) / 100.f); else s.noteOff(n);
      s.process(L.data(), R.data(), 1 + (int)(rng() % 480));
      for (float v : L) CHECK(std::isfinite(v), "NaN in poly stress");
    }
    CHECK(s.activeVoices() <= kNumVoices, "voice count");
    s.allNotesOff();
    for (int i = 0; i < 400; ++i) s.process(L.data(), R.data(), 480);  // 4 s
    std::printf("  active voices after release: %d\n", s.activeVoices());
    CHECK(s.activeVoices() == 0, "voices freed after release");
  }

  // ---------------------------------------------------------------- T6 sustain + mono/legato
  std::printf("T6 sustain pedal / mono\n");
  {
    Synth s; s.prepare(44100, 512); dryPatch(s);
    setK(s, "Env1Release", 0.02f);
    std::vector<float> L(4410), R(4410);
    setK(s, "SustainPedal", 1);
    s.noteOn(60, 1); s.process(L.data(), R.data(), 2000); s.noteOff(60);
    for (int i = 0; i < 20; ++i) s.process(L.data(), R.data(), 4410);
    CHECK(s.activeVoices() == 1, "pedal should hold note (active=%d)", s.activeVoices());
    setK(s, "SustainPedal", 0);
    for (int i = 0; i < 20; ++i) s.process(L.data(), R.data(), 4410);
    CHECK(s.activeVoices() == 0, "pedal release frees voice (active=%d)", s.activeVoices());
    setK(s, "VoiceMode", 2);
    s.noteOn(60, 1); s.noteOn(64, 1); s.noteOn(67, 1);
    s.process(L.data(), R.data(), 512);
    CHECK(s.activeVoices() == 1, "legato uses one voice");
    s.noteOff(67); s.noteOff(64); s.noteOff(60);
    for (int i = 0; i < 20; ++i) s.process(L.data(), R.data(), 4410);
    CHECK(s.activeVoices() == 0, "legato frees voice");
  }

  // ---------------------------------------------------------------- T7 determinism + block independence
  std::printf("T7 determinism / block-size independence\n");
  {
    auto run = [](int block) {
      Synth s; s.prepare(44100, 512);
      setK(s, "Osc1Uni", 3); setK(s, "Osc1WarpMode", 2); setK(s, "Osc1Warp", 0.5f); setK(s, "Ins1Type", 5);
      setK(s, "Mod2Amt", 0.05f); setK(s, "Lfo1KeySync", 1);
      std::vector<float> L(20000), R(20000);
      size_t pos = 0;
      const struct { size_t at; int note; bool on; } ev[] = {{0, 48, true}, {3000, 55, true}, {9000, 48, false}, {12000, 60, true}};
      size_t ei = 0;
      while (pos < L.size()) {
        while (ei < 4 && ev[ei].at <= pos) { if (ev[ei].on) s.noteOn(ev[ei].note, 0.9f); else s.noteOff(ev[ei].note); ++ei; }
        size_t end = ei < 4 ? ev[ei].at : L.size();
        end = std::min(end, pos + (size_t)block);
        s.process(L.data() + pos, R.data() + pos, (int)(end - pos));
        pos = end;
      }
      return L;
    };
    auto a = run(64), b = run(64), c = run(7), d = run(513);
    CHECK(a == b, "same input, same output");
    CHECK(a == c, "block size 7 differs from 64");
    CHECK(a == d, "block size 513 differs from 64");
    double e = 0; for (float v : a) e += v * v;
    CHECK(e > 1e-3, "render not silent");
  }

  // ---------------------------------------------------------------- T8 fuzz
  std::printf("T8 fuzz (random params + random MIDI, 3 sample rates)\n");
  {
    std::mt19937 rng(12345);
    auto u01 = [&] { return (rng() & 0xFFFFFF) / 16777216.f; };
    int trials = 0; double worst = 0;
    for (int t = 0; t < 240; ++t) {
      const double srs[3] = {44100, 48000, 96000};
      Synth s; s.prepare(srs[t % 3], 512);
      for (int i = 0; i < kNumParams; ++i) {
        float n = u01();
        if (rng() % 4 == 0) n = (rng() & 1) ? 1.f : 0.f;  // hit the extremes often
        s.setParam(i, normToPlain(i, n), true);
      }
      s.setParam(P_SustainPedal, (rng() % 4 == 0) ? 1.f : 0.f, true);
      std::vector<float> L(1024), R(1024);
      for (int blk = 0; blk < 40; ++blk) {
        for (int k = 0; k < 3; ++k) {
          if (rng() % 2) s.noteOn(12 + (int)(rng() % 108), u01()); else s.noteOff(12 + (int)(rng() % 108));
        }
        if (rng() % 9 == 0) s.setParam((int)(rng() % kNumParams), normToPlain((int)(rng() % kNumParams), u01()));
        s.process(L.data(), R.data(), 1 + (int)(rng() % 1024));
        for (size_t i = 0; i < L.size(); ++i) {
          const float a = L[i], b = R[i];
          if (!std::isfinite(a) || !std::isfinite(b)) { CHECK(false, "NaN/Inf trial %d", t); goto next_trial; }
          worst = std::max(worst, (double)std::max(std::fabs(a), std::fabs(b)));
        }
      }
    next_trial:
      ++trials;
    }
    std::printf("  %d trials, worst |sample| = %.4f\n", trials, worst);
    CHECK(worst <= 1.0001, "limiter bound exceeded: %f", worst);
  }

  // ---------------------------------------------------------------- T9 effects sanity
  std::printf("T9 effects (reverb/delay stability + tail)\n");
  {
    Synth s; s.prepare(44100, 512);
    setK(s, "RevMix", 1.f); setK(s, "RevSize", 1.f); setK(s, "DlyMix", 0.5f); setK(s, "DlyFeedback", 0.95f);
    s.noteOn(60, 1.f);
    std::vector<float> L(4410), R(4410);
    for (int i = 0; i < 4; ++i) s.process(L.data(), R.data(), 4410);
    s.noteOff(60);
    double late = 0;
    for (int i = 0; i < 100; ++i) { s.process(L.data(), R.data(), 4410); for (float v : L) { CHECK(std::isfinite(v), "fx NaN"); late = std::max(late, (double)std::fabs(v)); } }
    std::printf("  peak during 10 s after worst-case feedback: %.4f\n", late);
    CHECK(late <= 1.0001, "fx bounded");
  }

  // ---------------------------------------------------------------- T10 CPU
  std::printf("T10 CPU load (x86 desktop; phones are slower - use ratios, not absolutes)\n");
  {
    Synth s; s.prepare(44100, 512);
    for (int o = 1; o <= 3; ++o) { char k[32]; std::snprintf(k, 32, "Osc%dUni", o); setK(s, k, 5); std::snprintf(k, 32, "Osc%dLevel", o); setK(s, k, 0.5f); }
    setK(s, "F1Type", 6); setK(s, "F2Type", 1); setK(s, "Ins1Type", 5);
    for (int n = 0; n < 16; ++n) s.noteOn(36 + n * 3, 1.f);
    std::vector<float> L(512), R(512);
    auto t1 = std::chrono::steady_clock::now();
    const int blocks = 600;  // 6.97 s of audio
    for (int i = 0; i < blocks; ++i) s.process(L.data(), R.data(), 512);
    double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count();
    double audio = blocks * 512.0 / 44100.0;
    std::printf("  worst case (16 voices x 3 osc x 5 unison): %.1f%% of one core (real-time factor %.1fx)\n", 100.0 * sec / audio, audio / sec);
  }

  // ---------------------------------------------------------------- T11 panel + branding
  std::printf("T11 front panel / branding\n");
  {
    using namespace obct::panel;
    // the factory/branding strings are exactly what was asked for
    CHECK(std::string(obct::kPluginName) == "Indigenous Orchestra's - OBCT", "plugin name '%s'", obct::kPluginName);
    CHECK(std::strlen(obct::kPluginName) + 11 < 64, "VST3 class-name length limit");
    const size_t N = (size_t)kWidth * kHeight;
    // guard words around the framebuffer: ASan catches overruns, this catches silent ones too
    std::vector<uint32_t> buf(N + 2, 0xDEADBEEFu);
    render(buf.data() + 1, nullptr);
    CHECK(buf[0] == 0xDEADBEEFu && buf[N + 1] == 0xDEADBEEFu, "panel wrote outside its framebuffer");
    // brand must be in the TOP-RIGHT corner: accent/text pixels present in the right 40% of the header...
    auto isBg = [](uint32_t px) { return px == theme::header; };
    int rightInk = 0, leftBrandInk = 0, firstInkX = kWidth;
    for (int y = 0; y < 58; ++y)
      for (int x = 0; x < kWidth; ++x) {
        const uint32_t px = buf[1 + (size_t)y * kWidth + (size_t)x];
        if (isBg(px)) continue;
        if (x >= kWidth * 6 / 10) { ++rightInk; firstInkX = std::min(firstInkX, x); }
        else if (x > 340) ++leftBrandInk;   // nothing should sit in the middle of the header
      }
    std::printf("  header ink in right 40%%: %d px, leftmost brand pixel at x=%d of %d\n", rightInk, firstInkX, kWidth);
    CHECK(rightInk > 1500, "brand not drawn in top-right");
    CHECK(leftBrandInk == 0, "unexpected ink in header middle");
    // ...and the brand text fits inside the header without running into the left title
    const std::string full = std::string(obct::kVendorName) + " - " + obct::kProductTag;
    CHECK(firstInkX > 40 + Canvas::textWidth("WAVETABLE SYNTHESIZER", 2) + 40, "brand collides with left title (x=%d)", firstInkX);
    CHECK(std::string(obct::kVendorName) + " - " == "Indigenous Orchestra's - ", "vendor/brand composition");
    // random parameter sets: nothing out of bounds, nothing throws
    std::mt19937 prng(99);
    std::vector<float> v((size_t)kNumParams);
    for (int t = 0; t < 40; ++t) {
      for (int i = 0; i < kNumParams; ++i) v[(size_t)i] = normToPlain(i, (prng() & 0xFFFF) / 65535.f);
      std::fill(buf.begin(), buf.end(), 0xDEADBEEFu);
      render(buf.data() + 1, v.data());
      CHECK(buf[0] == 0xDEADBEEFu && buf[N + 1] == 0xDEADBEEFu, "panel overrun with random params (trial %d)", t);
    }
    // every character the panel can display exists in the font (no '?' fallbacks for our own strings)
    int missing = 0;
    auto chk = [&](const char* str) { for (const char* p = str; *p; ++p) if (Canvas::glyph(*p)->c == '?' && *p != '?') { ++missing; std::printf("  missing glyph '%c' in \"%s\"\n", *p, str); } };
    for (int i = 0; i < kNumSrc; ++i) chk(kModSrcNames[i]);
    for (int i = 0; i < kNumDst; ++i) chk(kModDstNames[i]);
    for (int i = 0; i < kNumParams; ++i) {
      const ParamInfo& p = kParamTable[i];
      if (p.choices) for (int c = 0; c <= p.steps; ++c) chk(p.choices[c]);
      for (float n : {0.f, 0.37f, 1.f}) { char b[64]; formatParam(i, normToPlain(i, n), b, 64); chk(b); }
    }
    chk(obct::kPluginName); chk("WAVETABLE SYNTHESIZER");
    CHECK(missing == 0, "%d glyphs missing from the panel font", missing);
  }

  std::printf("\n%s (%d failure%s)\n", g_fail ? "TESTS FAILED" : "ALL TESTS PASSED", g_fail, g_fail == 1 ? "" : "s");
  return g_fail ? 1 : 0;
}
