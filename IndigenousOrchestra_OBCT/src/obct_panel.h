// Indigenous Orchestra's - OBCT : front-panel renderer.
//
// Draws the whole instrument panel (header with the product name in the TOP-RIGHT corner, three
// oscillator cards, two filters, envelopes, mod matrix, effects) into a plain RGBA framebuffer.
// Header-only, no dependencies beyond obct_params.h, no allocation, no platform calls.
//
// Why a framebuffer and not a VST3 IPlugView?  VST3 only defines embedding for HWND / NSView /
// UIView / X11 windows. It defines nothing for Android, so there is no portable window to hand to
// a plug-in there. This renderer gives whatever host you are targeting something it can blit:
//
//     std::vector<uint32_t> fb(obct::panel::kWidth * obct::panel::kHeight);
//     obct::panel::render(fb.data(), plainValues);      // plainValues[obct::kNumParams], or nullptr
//
// Pixel format: 32-bit little-endian words whose BYTES are R,G,B,A in memory order, i.e. exactly
// Android's WINDOW_FORMAT_RGBA_8888 / Bitmap.Config.ARGB_8888 byte layout. Fixed size
// kWidth x kHeight; scale it on the host side.
#pragma once
#include "obct_branding.h"
#include "obct_params.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

namespace obct {
namespace panel {

constexpr int kWidth = 1200;
constexpr int kHeight = 620;

inline constexpr uint32_t rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
  return (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24);
}

namespace theme {
constexpr uint32_t bg      = rgba(16, 18, 23);
constexpr uint32_t header  = rgba(24, 27, 34);
constexpr uint32_t card    = rgba(28, 31, 39);
constexpr uint32_t border  = rgba(48, 53, 64);
constexpr uint32_t track   = rgba(52, 57, 68);
constexpr uint32_t knob    = rgba(38, 42, 52);
constexpr uint32_t accent  = rgba(232, 163, 61);   // warm amber
constexpr uint32_t text    = rgba(226, 229, 236);
constexpr uint32_t dim     = rgba(128, 135, 150);
constexpr uint32_t chip    = rgba(44, 49, 60);
}  // namespace theme

// ---- 5x7 bitmap font (upper-case; lower-case is mapped up) -------------------------------
struct Glyph { char c; uint8_t r[7]; };
inline const Glyph kFont[] = {
  {' ', {0, 0, 0, 0, 0, 0, 0}},
  {'A', {0b01110, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001}},
  {'B', {0b11110, 0b10001, 0b10001, 0b11110, 0b10001, 0b10001, 0b11110}},
  {'C', {0b01110, 0b10001, 0b10000, 0b10000, 0b10000, 0b10001, 0b01110}},
  {'D', {0b11110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b11110}},
  {'E', {0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b11111}},
  {'F', {0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b10000}},
  {'G', {0b01110, 0b10001, 0b10000, 0b10111, 0b10001, 0b10001, 0b01111}},
  {'H', {0b10001, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001}},
  {'I', {0b01110, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110}},
  {'J', {0b00111, 0b00010, 0b00010, 0b00010, 0b00010, 0b10010, 0b01100}},
  {'K', {0b10001, 0b10010, 0b10100, 0b11000, 0b10100, 0b10010, 0b10001}},
  {'L', {0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b11111}},
  {'M', {0b10001, 0b11011, 0b10101, 0b10101, 0b10001, 0b10001, 0b10001}},
  {'N', {0b10001, 0b11001, 0b10101, 0b10011, 0b10001, 0b10001, 0b10001}},
  {'O', {0b01110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110}},
  {'P', {0b11110, 0b10001, 0b10001, 0b11110, 0b10000, 0b10000, 0b10000}},
  {'Q', {0b01110, 0b10001, 0b10001, 0b10001, 0b10101, 0b10010, 0b01101}},
  {'R', {0b11110, 0b10001, 0b10001, 0b11110, 0b10100, 0b10010, 0b10001}},
  {'S', {0b01111, 0b10000, 0b10000, 0b01110, 0b00001, 0b00001, 0b11110}},
  {'T', {0b11111, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100}},
  {'U', {0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110}},
  {'V', {0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01010, 0b00100}},
  {'W', {0b10001, 0b10001, 0b10001, 0b10101, 0b10101, 0b10101, 0b01010}},
  {'X', {0b10001, 0b10001, 0b01010, 0b00100, 0b01010, 0b10001, 0b10001}},
  {'Y', {0b10001, 0b10001, 0b01010, 0b00100, 0b00100, 0b00100, 0b00100}},
  {'Z', {0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b10000, 0b11111}},
  {'0', {0b01110, 0b10001, 0b10011, 0b10101, 0b11001, 0b10001, 0b01110}},
  {'1', {0b00100, 0b01100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110}},
  {'2', {0b01110, 0b10001, 0b00001, 0b00010, 0b00100, 0b01000, 0b11111}},
  {'3', {0b11110, 0b00001, 0b00001, 0b01110, 0b00001, 0b00001, 0b11110}},
  {'4', {0b00010, 0b00110, 0b01010, 0b10010, 0b11111, 0b00010, 0b00010}},
  {'5', {0b11111, 0b10000, 0b11110, 0b00001, 0b00001, 0b10001, 0b01110}},
  {'6', {0b00110, 0b01000, 0b10000, 0b11110, 0b10001, 0b10001, 0b01110}},
  {'7', {0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b01000, 0b01000}},
  {'8', {0b01110, 0b10001, 0b10001, 0b01110, 0b10001, 0b10001, 0b01110}},
  {'9', {0b01110, 0b10001, 0b10001, 0b01111, 0b00001, 0b00010, 0b01100}},
  {'.', {0, 0, 0, 0, 0, 0b01100, 0b01100}},
  {',', {0, 0, 0, 0, 0b01100, 0b00100, 0b01000}},
  {'-', {0, 0, 0, 0b11111, 0, 0, 0}},
  {'+', {0, 0b00100, 0b00100, 0b11111, 0b00100, 0b00100, 0}},
  {'\'', {0b00100, 0b00100, 0b01000, 0, 0, 0, 0}},
  {'%', {0b11001, 0b11010, 0b00010, 0b00100, 0b01000, 0b01011, 0b10011}},
  {'>', {0b10000, 0b01000, 0b00100, 0b00010, 0b00100, 0b01000, 0b10000}},
  {'(', {0b00010, 0b00100, 0b01000, 0b01000, 0b01000, 0b00100, 0b00010}},
  {')', {0b01000, 0b00100, 0b00010, 0b00010, 0b00010, 0b00100, 0b01000}},
  {'&', {0b01100, 0b10010, 0b10100, 0b01000, 0b10101, 0b10010, 0b01101}},
  {'/', {0b00001, 0b00001, 0b00010, 0b00100, 0b01000, 0b10000, 0b10000}},
  {':', {0, 0b01100, 0b01100, 0, 0b01100, 0b01100, 0}},
  {'?', {0b01110, 0b10001, 0b00001, 0b00010, 0b00100, 0, 0b00100}},
};

class Canvas {
 public:
  Canvas(uint32_t* px, int w, int h) : px_(px), w_(w), h_(h) {}

  void blend(int x, int y, uint32_t c, float cov) {
    if (x < 0 || y < 0 || x >= w_ || y >= h_ || cov <= 0.f) return;
    cov = std::min(1.f, cov) * (float)(c >> 24) * (1.f / 255.f);
    uint32_t& d = px_[(size_t)y * (size_t)w_ + (size_t)x];
    const float inv = 1.f - cov;
    const auto mix = [&](int sh) { return (uint32_t)((float)((c >> sh) & 255) * cov + (float)((d >> sh) & 255) * inv + 0.5f); };
    d = rgba((uint8_t)mix(0), (uint8_t)mix(8), (uint8_t)mix(16));
  }
  void fillRect(int x, int y, int w, int h, uint32_t c) {
    for (int j = y; j < y + h; ++j) for (int i = x; i < x + w; ++i) blend(i, j, c, 1.f);
  }
  void roundRect(float x, float y, float w, float h, float r, uint32_t c) {
    const float cx = x + w * 0.5f, cy = y + h * 0.5f, hx = w * 0.5f - r, hy = h * 0.5f - r;
    for (int j = (int)std::floor(y); j < (int)std::ceil(y + h); ++j)
      for (int i = (int)std::floor(x); i < (int)std::ceil(x + w); ++i) {
        const float qx = std::fabs((float)i + 0.5f - cx) - hx, qy = std::fabs((float)j + 0.5f - cy) - hy;
        const float d = std::sqrt(std::max(qx, 0.f) * std::max(qx, 0.f) + std::max(qy, 0.f) * std::max(qy, 0.f)) +
                        std::min(std::max(qx, qy), 0.f) - r;
        blend(i, j, c, 0.5f - d);
      }
  }
  void disc(float cx, float cy, float r, uint32_t c) {
    for (int j = (int)(cy - r - 1); j <= (int)(cy + r + 1); ++j)
      for (int i = (int)(cx - r - 1); i <= (int)(cx + r + 1); ++i) {
        const float d = std::hypot((float)i + 0.5f - cx, (float)j + 0.5f - cy);
        blend(i, j, c, r - d + 0.5f);
      }
  }
  // Knob-style arc: t in [0,1] maps 225deg (bottom-left) -> -45deg (bottom-right), clockwise.
  void arc(float cx, float cy, float r0, float r1, float t0, float t1, uint32_t c) {
    for (int j = (int)(cy - r1 - 1); j <= (int)(cy + r1 + 1); ++j)
      for (int i = (int)(cx - r1 - 1); i <= (int)(cx + r1 + 1); ++i) {
        const float dx = (float)i + 0.5f - cx, dy = (float)j + 0.5f - cy, d = std::hypot(dx, dy);
        const float cov = std::min(r1 - d + 0.5f, d - r0 + 0.5f);
        if (cov <= 0.f) continue;
        float deg = std::atan2(-dy, dx) * 57.2957795f;
        float u = std::fmod(225.f - deg + 720.f, 360.f) / 270.f;
        if (u > 1.f || u < t0 || u > t1) continue;
        blend(i, j, c, cov);
      }
  }
  void line(float x0, float y0, float x1, float y1, float th, uint32_t c) {
    const float minx = std::min(x0, x1) - th - 1, maxx = std::max(x0, x1) + th + 1;
    const float miny = std::min(y0, y1) - th - 1, maxy = std::max(y0, y1) + th + 1;
    const float vx = x1 - x0, vy = y1 - y0, L2 = vx * vx + vy * vy;
    for (int j = (int)miny; j <= (int)maxy; ++j)
      for (int i = (int)minx; i <= (int)maxx; ++i) {
        const float px = (float)i + 0.5f - x0, py = (float)j + 0.5f - y0;
        const float t = L2 > 0.f ? std::min(1.f, std::max(0.f, (px * vx + py * vy) / L2)) : 0.f;
        const float d = std::hypot(px - t * vx, py - t * vy);
        blend(i, j, c, th * 0.5f - d + 0.5f);
      }
  }

  static const Glyph* glyph(char ch) {
    ch = (char)std::toupper((unsigned char)ch);
    for (const Glyph& g : kFont) if (g.c == ch) return &g;
    return &kFont[sizeof(kFont) / sizeof(kFont[0]) - 1];  // '?'
  }
  static int textWidth(const std::string& s, int scale) { return s.empty() ? 0 : (int)s.size() * 6 * scale - scale; }
  void text(int x, int y, const std::string& s, int scale, uint32_t c) {
    for (char ch : s) {
      const Glyph* g = glyph(ch);
      for (int row = 0; row < 7; ++row)
        for (int col = 0; col < 5; ++col)
          if (g->r[row] & (1 << (4 - col))) fillRect(x + col * scale, y + row * scale, scale, scale, c);
      x += 6 * scale;
    }
  }
  void textRight(int xRight, int y, const std::string& s, int scale, uint32_t c) { text(xRight - textWidth(s, scale), y, s, scale, c); }
  void textCentre(int xc, int y, const std::string& s, int scale, uint32_t c) { text(xc - textWidth(s, scale) / 2, y, s, scale, c); }

 private:
  uint32_t* px_;
  int w_, h_;
};

namespace detail {
inline std::string shortValue(int id, float v) {  // formatParam without spaces: "1.20 kHz" -> "1.20kHz"
  char buf[64];
  formatParam(id, v, buf, 64);
  std::string s;
  for (char* p = buf; *p; ++p) if (*p != ' ') s.push_back(*p);
  return s;
}
inline std::string fullValue(int id, float v) { char buf[64]; formatParam(id, v, buf, 64); return buf; }

struct Ctx {
  Canvas& cv;
  const float* v;
  float plain(int id) const { return v ? v[id] : kParamTable[id].defV; }
};

inline void card(Ctx& c, int x, int y, int w, int h, const char* title) {
  c.cv.roundRect((float)x, (float)y, (float)w, (float)h, 7.f, theme::border);
  c.cv.roundRect((float)x + 1, (float)y + 1, (float)w - 2, (float)h - 2, 6.f, theme::card);
  c.cv.text(x + 14, y + 10, title, 2, theme::accent);
  c.cv.fillRect(x + 14, y + 28, w - 28, 1, theme::border);
}
inline void chip(Ctx& c, int xRight, int y, const std::string& s) {
  const int w = Canvas::textWidth(s, 2) + 16;
  c.cv.roundRect((float)(xRight - w), (float)y, (float)w, 20.f, 5.f, theme::chip);
  c.cv.text(xRight - w + 8, y + 3, s, 2, theme::text);
}
inline void knob(Ctx& c, int cx, int top, int id, const char* label) {
  const ParamInfo& p = kParamTable[id];
  const float val = c.plain(id), t = plainToNorm(id, val);
  const float r = 19.f, cy = (float)top + r + 2.f;
  c.cv.arc((float)cx, cy, r - 3.f, r + 1.f, 0.f, 1.f, theme::track);
  const bool bipolar = p.minV < 0.f && p.maxV > 0.f && p.steps != 1;
  if (bipolar) c.cv.arc((float)cx, cy, r - 3.f, r + 1.f, std::min(0.5f, t), std::max(0.5f, t), theme::accent);
  else         c.cv.arc((float)cx, cy, r - 3.f, r + 1.f, 0.f, t, theme::accent);
  c.cv.disc((float)cx, cy, r - 6.f, theme::knob);
  const float a = (225.f - 270.f * t) * 0.0174532925f;
  c.cv.line((float)cx + std::cos(a) * 4.f, cy - std::sin(a) * 4.f, (float)cx + std::cos(a) * (r - 7.f), cy - std::sin(a) * (r - 7.f), 2.f, theme::text);
  c.cv.textCentre(cx, (int)(cy + r + 6), shortValue(id, val), 2, theme::text);
  c.cv.textCentre(cx, (int)(cy + r + 24), label, 2, theme::dim);
}
}  // namespace detail

// Draws the full panel. `plain` = array of kNumParams plain values (or nullptr for defaults).
inline void render(uint32_t* pixels, const float* plain = nullptr) {
  using namespace detail;
  Canvas cv(pixels, kWidth, kHeight);
  Ctx c{cv, plain};
  for (int i = 0; i < kWidth * kHeight; ++i) pixels[i] = theme::bg;

  // ---- header: product name in the TOP-RIGHT corner --------------------------------------
  cv.fillRect(0, 0, kWidth, 58, theme::header);
  cv.fillRect(0, 58, kWidth, 2, theme::accent);
  cv.fillRect(24, 20, 6, 22, theme::accent);
  cv.text(40, 22, "WAVETABLE SYNTHESIZER", 2, theme::dim);
  {
    // "INDIGENOUS ORCHESTRA'S - " in small type, then the product tag large, bottom-aligned.
    const std::string lead = std::string(kVendorName) + " - ", tag = kProductTag;
    const int right = kWidth - 26, tagScale = 4, leadScale = 2;
    const int tagW = Canvas::textWidth(tag, tagScale);
    const int leadW = Canvas::textWidth(lead, leadScale) + leadScale;  // + trailing glyph gap
    const int bottom = 46;
    cv.text(right - tagW, bottom - 7 * tagScale, tag, tagScale, theme::accent);
    cv.text(right - tagW - leadW - 4, bottom - 7 * leadScale, lead, leadScale, theme::text);
  }

  const int M = 18, G = 14;
  int y = 74;

  // ---- row A: three oscillators ------------------------------------------------------------
  {
    const int w = (kWidth - 2 * M - 2 * G) / 3, h = 232;
    for (int o = 0; o < 3; ++o) {
      const int x = M + o * (w + G), s = o * kOscStride;
      card(c, x, y, w, h, (std::string("OSC ") + (char)('1' + o)).c_str());
      chip(c, x + w - 12, y + 34, fullValue(P_Osc1Table + s, c.plain(P_Osc1Table + s)));
      cv.text(x + 14, y + 38, std::string("UNISON ") + (char)('0' + std::max(1, std::min(9, (int)std::lround(c.plain(P_Osc1Uni + s))))), 2, theme::dim);
      const int colW = (w - 24) / 3;
      const int ids[6] = {P_Osc1Level, P_Osc1Pos, P_Osc1Coarse, P_Osc1Fine, P_Osc1Warp, P_Osc1Detune};
      const char* lab[6] = {"LEVEL", "POS", "COARSE", "FINE", "WARP", "DETUNE"};
      for (int k = 0; k < 6; ++k)
        knob(c, x + 12 + colW / 2 + (k % 3) * colW, y + 66 + (k / 3) * 80, ids[k] + s, lab[k]);
    }
    y += h + G;
  }
  // ---- row B: two filters + env 1 -----------------------------------------------------------
  {
    const int h = 130, wf = 392, we = kWidth - 2 * M - 2 * G - 2 * wf;
    for (int f = 0; f < 2; ++f) {
      const int x = M + f * (wf + G), s = f * kFiltStride;
      card(c, x, y, wf, h, (std::string("FILTER ") + (char)('1' + f)).c_str());
      chip(c, x + wf - 12, y + 5, fullValue(P_F1Type + s, c.plain(P_F1Type + s)));
      const int colW = (wf - 24) / 4;
      const int ids[4] = {P_F1Cutoff, P_F1Res, P_F1Drive, P_F1Keytrack};
      const char* lab[4] = {"CUTOFF", "RES", "DRIVE", "KEY"};
      for (int k = 0; k < 4; ++k) knob(c, x + 12 + colW / 2 + k * colW, y + 34, ids[k] + s, lab[k]);
    }
    const int x = M + 2 * (wf + G);
    card(c, x, y, we, h, "ENV 1 - AMP");
    const int colW = (we - 24) / 4;
    const char* lab[4] = {"A", "D", "S", "R"};
    for (int k = 0; k < 4; ++k) knob(c, x + 12 + colW / 2 + k * colW, y + 34, P_Env1Attack + k, lab[k]);
    y += h + G;
  }
  // ---- row C: env 2, mod matrix, effects ----------------------------------------------------
  {
    const int h = 130, we = 352, wm = 440, wx = kWidth - 2 * M - 2 * G - we - wm;
    card(c, M, y, we, h, "ENV 2");
    {
      const int colW = (we - 24) / 4;
      const char* lab[4] = {"A", "D", "S", "R"};
      for (int k = 0; k < 4; ++k) knob(c, M + 12 + colW / 2 + k * colW, y + 34, P_Env2Attack + k, lab[k]);
    }
    const int xm = M + we + G;
    card(c, xm, y, wm, h, "MOD MATRIX");
    {
      int line = 0;
      for (int i = 0; i < kNumModSlots && line < 5; ++i) {
        const int b = P_Mod1Src + i * kModStride;
        const int sidx = (int)std::lround(c.plain(b)), didx = (int)std::lround(c.plain(b + 1));
        const float amt = c.plain(b + 2);
        if (sidx == SrcNone || didx == DstNone || amt == 0.f) continue;
        const int ty = y + 36 + line * 18;
        cv.text(xm + 14, ty, std::string(kModSrcNames[sidx]) + " > " + kModDstNames[didx], 2, theme::text);
        cv.textRight(xm + wm - 14, ty, fullValue(b + 2, amt), 2, theme::accent);
        ++line;
      }
      if (line == 0) cv.text(xm + 14, y + 40, "NO ASSIGNMENTS", 2, theme::dim);
    }
    const int xf = xm + wm + G;
    card(c, xf, y, wx, h, "DELAY + REVERB");
    {
      const int colW = (wx - 24) / 5;
      const int ids[5] = {P_DlyTime, P_DlyFeedback, P_DlyMix, P_RevSize, P_RevMix};
      const char* lab[5] = {"TIME", "FDBK", "MIX", "SIZE", "MIX"};
      for (int k = 0; k < 5; ++k) knob(c, xf + 12 + colW / 2 + k * colW, y + 34, ids[k], lab[k]);
    }
  }
}

}  // namespace panel
}  // namespace obct
