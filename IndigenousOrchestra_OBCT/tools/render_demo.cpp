// Offline renderer for the Obct core (host build only).
//   render_demo demo.wav            -> four demo patches rendered to a 16-bit stereo WAV
//   render_demo --tables tables.bin -> dump mip-0 of every wavetable frame as float32 (for plotting)
#include "../src/obct_synth.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace obct;

struct Ev { double t; int note; bool on; };

static void P(Synth& s, const char* key, float v) {
  const int id = findParamByKey(key);
  if (id < 0) { std::fprintf(stderr, "unknown param: %s\n", key); std::exit(2); }
  s.setParam(id, v, true);
}
static void render(Synth& s, const std::vector<Ev>& evs, double seconds, std::vector<float>& L, std::vector<float>& R, double sr) {
  const size_t total = (size_t)(seconds * sr);
  const size_t base = L.size();
  L.resize(base + total); R.resize(base + total);
  size_t pos = 0, ei = 0;
  while (pos < total) {
    while (ei < evs.size() && (size_t)(evs[ei].t * sr) <= pos) { if (evs[ei].on) s.noteOn(evs[ei].note, 0.85f); else s.noteOff(evs[ei].note); ++ei; }
    size_t end = ei < evs.size() ? (size_t)(evs[ei].t * sr) : total;
    end = std::min({end, total, pos + 256});
    if (end <= pos) end = std::min(total, pos + 1);
    s.process(L.data() + base + pos, R.data() + base + pos, (int)(end - pos));
    pos = end;
  }
}
static void writeWav(const char* path, const std::vector<float>& L, const std::vector<float>& R, int sr) {
  FILE* f = std::fopen(path, "wb");
  if (!f) { std::perror(path); std::exit(1); }
  const uint32_t n = (uint32_t)L.size(), dataBytes = n * 4, riff = 36 + dataBytes, rate = (uint32_t)sr, byteRate = rate * 4;
  const uint16_t fmt = 1, ch = 2, align = 4, bits = 16; const uint32_t fmtLen = 16;
  std::fwrite("RIFF", 1, 4, f); std::fwrite(&riff, 4, 1, f); std::fwrite("WAVEfmt ", 1, 8, f);
  std::fwrite(&fmtLen, 4, 1, f); std::fwrite(&fmt, 2, 1, f); std::fwrite(&ch, 2, 1, f); std::fwrite(&rate, 4, 1, f);
  std::fwrite(&byteRate, 4, 1, f); std::fwrite(&align, 2, 1, f); std::fwrite(&bits, 2, 1, f);
  std::fwrite("data", 1, 4, f); std::fwrite(&dataBytes, 4, 1, f);
  for (uint32_t i = 0; i < n; ++i) {
    const int16_t a = (int16_t)std::lround(clampf(L[i], -1.f, 1.f) * 32767.f), b = (int16_t)std::lround(clampf(R[i], -1.f, 1.f) * 32767.f);
    std::fwrite(&a, 2, 1, f); std::fwrite(&b, 2, 1, f);
  }
  std::fclose(f);
}

int main(int argc, char** argv) {
  if (argc >= 3 && !std::strcmp(argv[1], "--tables")) {
    const WaveTables& wt = WaveTables::get();
    FILE* f = std::fopen(argv[2], "wb");
    const int32_t hdr[3] = {kNumTables, kFramesPerTable, WaveTables::mipSize(0)};
    std::fwrite(hdr, 4, 3, f);
    for (int t = 0; t < kNumTables; ++t) for (int fr = 0; fr < kFramesPerTable; ++fr) std::fwrite(wt.frame(t, fr, 0), 4, (size_t)WaveTables::mipSize(0), f);
    std::fclose(f);
    return 0;
  }
  const char* out = argc >= 2 ? argv[1] : "obct_demo.wav";
  const double sr = 44100.0;
  std::vector<float> L, R;

  { // 1. Sub bass - mono, glide, ladder filter with envelope
    Synth s; s.prepare(sr, 512);
    P(s, "VoiceMode", 1); P(s, "Glide", 0.07f);
    P(s, "Osc1Table", 0); P(s, "Osc1Pos", 0.5f); P(s, "Osc1Coarse", -12); P(s, "Osc1Level", 0.8f);
    P(s, "Osc2Table", 0); P(s, "Osc2Pos", 0.0f); P(s, "Osc2Coarse", -24); P(s, "Osc2Fine", 0); P(s, "Osc2Level", 0.9f);
    P(s, "F1Type", 6); P(s, "F1Cutoff", 260); P(s, "F1Res", 0.35f); P(s, "F1Keytrack", 0.3f);
    P(s, "Env1Attack", 0.003f); P(s, "Env1Decay", 0.3f); P(s, "Env1Sustain", 0.85f); P(s, "Env1Release", 0.12f);
    P(s, "Env2Attack", 0.001f); P(s, "Env2Decay", 0.22f); P(s, "Env2Sustain", 0.1f);
    P(s, "Mod1Amt", 0.55f); P(s, "DlyMix", 0); P(s, "RevMix", 0.05f);
    const std::vector<Ev> e = {{0.0, 36, true}, {0.45, 36, false}, {0.5, 36, true}, {0.95, 36, false}, {1.0, 39, true}, {1.45, 39, false},
                               {1.5, 43, true}, {2.2, 43, false}, {2.25, 34, true}, {3.4, 34, false}};
    render(s, e, 4.2, L, R, sr);
  }
  { // 2. Super pad - unison saws, slow filter LFO, chorus, delay, reverb
    Synth s; s.prepare(sr, 512);
    P(s, "Osc1Table", 0); P(s, "Osc1Pos", 0.5f); P(s, "Osc1Uni", 5); P(s, "Osc1Detune", 0.45f); P(s, "Osc1Spread", 0.85f); P(s, "Osc1Level", 0.6f);
    P(s, "Osc2Table", 0); P(s, "Osc2Pos", 0.35f); P(s, "Osc2Uni", 5); P(s, "Osc2Detune", 0.35f); P(s, "Osc2Spread", 0.9f); P(s, "Osc2Fine", -6); P(s, "Osc2Level", 0.5f);
    P(s, "F1Type", 1); P(s, "F1Cutoff", 1300); P(s, "F1Res", 0.18f); P(s, "F1Keytrack", 0.5f);
    P(s, "Env1Attack", 0.9f); P(s, "Env1Decay", 1.0f); P(s, "Env1Sustain", 0.85f); P(s, "Env1Release", 1.8f);
    P(s, "Lfo2Shape", 1); P(s, "Lfo2Rate", 0.22f);
    P(s, "Mod1Src", SrcLfo2); P(s, "Mod1Dst", DstF1Cutoff); P(s, "Mod1Amt", 0.28f);
    P(s, "Ins1Type", 5); P(s, "Ins1Amt", 0.6f); P(s, "Ins1Mix", 0.5f);
    P(s, "DlyMix", 0.18f); P(s, "DlyTime", 0.45f); P(s, "RevSize", 0.85f); P(s, "RevMix", 0.28f);
    std::vector<Ev> e;
    for (int n : {45, 52, 55, 60, 64}) { e.push_back({0.0, n, true}); e.push_back({3.6, n, false}); }
    render(s, e, 6.5, L, R, sr);
  }
  { // 3. Vowel lead - legato, wavetable position swept by LFO, vibrato, delay
    Synth s; s.prepare(sr, 512);
    P(s, "VoiceMode", 2); P(s, "Glide", 0.05f);
    P(s, "Osc1Table", 3); P(s, "Osc1Pos", 0.5f); P(s, "Osc1Level", 0.9f); P(s, "Osc2Level", 0);
    P(s, "F1Type", 0); P(s, "F1Cutoff", 6500); P(s, "F1Res", 0.1f); P(s, "F1Keytrack", 0);
    P(s, "Env1Attack", 0.02f); P(s, "Env1Decay", 0.3f); P(s, "Env1Sustain", 1.f); P(s, "Env1Release", 0.35f);
    P(s, "Lfo1Shape", 0); P(s, "Lfo1Rate", 0.45f); P(s, "Lfo2Shape", 0); P(s, "Lfo2Rate", 5.5f);
    P(s, "Mod1Src", SrcLfo1); P(s, "Mod1Dst", DstOsc1Pos); P(s, "Mod1Amt", 0.5f);
    P(s, "Mod2Src", SrcLfo2); P(s, "Mod2Dst", DstPitchAll); P(s, "Mod2Amt", 0.012f);
    P(s, "Mod3Src", SrcModWheel); P(s, "Mod3Amt", 0.0f);
    P(s, "DlyMix", 0.28f); P(s, "DlyTime", 0.3f); P(s, "DlyFeedback", 0.45f); P(s, "RevMix", 0.15f);
    const std::vector<Ev> e = {{0.0, 64, true}, {0.5, 67, true}, {0.52, 64, false}, {1.0, 71, true}, {1.02, 67, false}, {1.5, 69, true}, {1.52, 71, false},
                               {2.2, 69, false}, {2.4, 62, true}, {3.2, 62, false}};
    render(s, e, 4.6, L, R, sr);
  }
  { // 4. FM glass pluck - envelope sweeps wavetable position, ring-mod sparkle
    Synth s; s.prepare(sr, 512);
    P(s, "Osc1Table", 5); P(s, "Osc1Pos", 0.92f); P(s, "Osc1Level", 0.8f);
    P(s, "Osc2Table", 5); P(s, "Osc2Pos", 0.5f); P(s, "Osc2Coarse", 12); P(s, "Osc2Level", 0.3f); P(s, "Osc2Fine", 3);
    P(s, "F1Type", 0); P(s, "F1Cutoff", 9000); P(s, "F1Res", 0.05f); P(s, "F1Keytrack", 0.4f);
    P(s, "Env1Attack", 0.001f); P(s, "Env1Decay", 0.7f); P(s, "Env1Sustain", 0.f); P(s, "Env1Release", 0.5f);
    P(s, "Env2Attack", 0.001f); P(s, "Env2Decay", 0.4f); P(s, "Env2Sustain", 0.f);
    P(s, "Mod1Src", SrcEnv2); P(s, "Mod1Dst", DstOsc1Pos); P(s, "Mod1Amt", -0.85f);
    P(s, "DlyMix", 0.22f); P(s, "DlyTime", 0.33f); P(s, "RevSize", 0.7f); P(s, "RevMix", 0.3f);
    std::vector<Ev> e;
    const int arp[] = {72, 76, 79, 83, 79, 76, 74, 77, 81, 84, 81, 77};
    for (int i = 0; i < 12; ++i) { e.push_back({i * 0.25, arp[i], true}); e.push_back({i * 0.25 + 0.2, arp[i], false}); }
    render(s, e, 5.0, L, R, sr);
  }

  float pk = 0.f; for (size_t i = 0; i < L.size(); ++i) pk = std::max({pk, std::fabs(L[i]), std::fabs(R[i])});
  const float g = pk > 0.f ? 0.89f / pk : 1.f;  // demo file only: normalise to about -1 dBFS
  for (auto& v : L) v *= g;
  for (auto& v : R) v *= g;
  writeWav(out, L, R, (int)sr);
  std::printf("wrote %s: %.1f s, raw peak %.3f (normalised x%.2f)\n", out, (double)L.size() / sr, pk, g);
  return 0;
}
