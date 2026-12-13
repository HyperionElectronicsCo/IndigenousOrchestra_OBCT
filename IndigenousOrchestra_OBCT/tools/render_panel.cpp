// Renders the OBCT front panel to a PPM image (host build only).
//   render_panel out.ppm           -> init patch
//   render_panel out.ppm --pad     -> a populated example patch (shows more of the UI)
#include "../src/obct_panel.h"
#include <cstdio>
#include <cstring>
#include <vector>
using namespace obct;
static void P(std::vector<float>& v, const char* key, float x) { const int id = findParamByKey(key); if (id < 0) { std::fprintf(stderr, "bad key %s\n", key); std::exit(2); } v[(size_t)id] = x; }
int main(int argc, char** argv) {
  const char* out = argc > 1 ? argv[1] : "panel.ppm";
  std::vector<float> v(kNumParams);
  for (int i = 0; i < kNumParams; ++i) v[(size_t)i] = kParamTable[i].defV;
  if (argc > 2 && !std::strcmp(argv[2], "--pad")) {
    P(v, "Osc1Table", 2); P(v, "Osc1Pos", 0.62f); P(v, "Osc1Uni", 5); P(v, "Osc1Detune", 0.45f); P(v, "Osc1Warp", 0.3f); P(v, "Osc1WarpMode", 4);
    P(v, "Osc2Table", 3); P(v, "Osc2Pos", 0.35f); P(v, "Osc2Coarse", 12); P(v, "Osc2Fine", -14); P(v, "Osc2Uni", 3);
    P(v, "Osc3Table", 5); P(v, "Osc3Level", 0.3f); P(v, "Osc3Coarse", -24); P(v, "Osc3Pos", 0.8f);
    P(v, "F1Type", 6); P(v, "F1Cutoff", 780); P(v, "F1Res", 0.55f); P(v, "F1Drive", 0.3f);
    P(v, "F2Type", 3); P(v, "F2Cutoff", 120); P(v, "F2Res", 0.1f);
    P(v, "Env1Attack", 0.45f); P(v, "Env1Decay", 0.8f); P(v, "Env1Sustain", 0.8f); P(v, "Env1Release", 1.2f);
    P(v, "Env2Attack", 0.02f); P(v, "Env2Decay", 0.35f); P(v, "Env2Sustain", 0.3f);
    P(v, "Mod2Src", SrcLfo1); P(v, "Mod2Dst", DstOsc1Pos); P(v, "Mod2Amt", -0.4f);
    P(v, "Mod3Src", SrcModWheel); P(v, "Mod3Dst", DstF1Cutoff); P(v, "Mod3Amt", 0.6f);
    P(v, "Mod4Src", SrcEnv1); P(v, "Mod4Dst", DstF2Cutoff); P(v, "Mod4Amt", 0.25f);
    P(v, "Mod5Src", SrcAftertouch); P(v, "Mod5Dst", DstUniDetune); P(v, "Mod5Amt", 0.5f);
    P(v, "DlyTime", 0.42f); P(v, "DlyMix", 0.3f); P(v, "RevSize", 0.85f); P(v, "RevMix", 0.35f);
  }
  std::vector<uint32_t> fb((size_t)panel::kWidth * panel::kHeight);
  panel::render(fb.data(), v.data());
  FILE* f = std::fopen(out, "wb");
  std::fprintf(f, "P6\n%d %d\n255\n", panel::kWidth, panel::kHeight);
  for (uint32_t px : fb) { const unsigned char rgb[3] = {(unsigned char)(px & 255), (unsigned char)((px >> 8) & 255), (unsigned char)((px >> 16) & 255)}; std::fwrite(rgb, 1, 3, f); }
  std::fclose(f);
  std::printf("wrote %s (%dx%d)\n", out, panel::kWidth, panel::kHeight);
}
