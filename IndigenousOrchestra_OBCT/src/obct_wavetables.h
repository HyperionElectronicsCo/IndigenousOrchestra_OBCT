// Obct - procedural wavetables.
// 10 tables x 32 frames, each frame stored as 10 band-limited "mip" versions so the
// oscillator can pick the version whose highest harmonic stays below Nyquist.
// All content is generated here from maths (no sampled data, nothing copied from any product).
#pragma once
#include "obct_params.h"
#include <cmath>
#include <vector>

namespace obct {

namespace wtdetail {
constexpr int kMaxHarm = 1023;
constexpr int harmonics(int m) { return kMaxHarm >> m; }  // 1023, 511, 255, 127, 63, 31, 15, 7, 3, 1
// Stored length of each mip. What matters for read-out quality is samples-per-cycle of the TOP
// harmonic (size / harmonics): >=16 for mips 2..9, 8 for mip 1. Mip 0 (only used below ~21 Hz,
// i.e. below the musical range) is kept small on purpose.
constexpr int kSizes[10] = {2048, 4096, 4096, 2048, 1024, 1024, 512, 512, 512, 512};
constexpr int size(int m) { return kSizes[m]; }
constexpr int maxSize() { int n = 0; for (int s : kSizes) n = s > n ? s : n; return n; }
}  // namespace wtdetail

class WaveTables {
 public:
  static constexpr int kNumMips  = 10;
  static constexpr int kMaxHarm  = wtdetail::kMaxHarm;
  static constexpr int kBaseSize = wtdetail::maxSize();  // FFT / analysis length
  static constexpr int mipHarmonics(int m) { return wtdetail::harmonics(m); }
  static constexpr int mipSize(int m) { return wtdetail::size(m); }

  // Built once, thread-safe (C++11 magic static). Call from a non-realtime thread.
  static const WaveTables& get() { static const WaveTables wt; return wt; }

  const float* frame(int table, int fr, int mip) const {
    return data_.data() + ((size_t)table * kFramesPerTable + (size_t)fr) * (size_t)stride_ + (size_t)offset_[mip];
  }
  // smallest mip whose top harmonic (times f) is still below Nyquist
  int pickMip(float freqHz, float sampleRate) const {
    const float hmax = 0.5f * sampleRate / (freqHz > 1.f ? freqHz : 1.f);
    for (int m = 0; m < kNumMips; ++m) if ((float)mipHarmonics(m) <= hmax) return m;
    return kNumMips - 1;
  }

 private:
  struct C { double r, i; };

  static const std::vector<C>& twiddles() {
    static const std::vector<C> t = [] {
      std::vector<C> v((size_t)kBaseSize / 2);
      for (int k = 0; k < kBaseSize / 2; ++k) {
        const double a = -2.0 * M_PI * k / (double)kBaseSize;
        v[(size_t)k] = {std::cos(a), std::sin(a)};
      }
      return v;
    }();
    return t;
  }
  static void fft(C* a, int n, bool inverse) {
    const auto& tw = twiddles();
    for (int i = 1, j = 0; i < n; ++i) {
      int bit = n >> 1;
      for (; j & bit; bit >>= 1) j ^= bit;
      j ^= bit;
      if (i < j) std::swap(a[i], a[j]);
    }
    for (int len = 2; len <= n; len <<= 1) {
      const int half = len >> 1, step = kBaseSize / len;
      for (int i = 0; i < n; i += len)
        for (int k = 0; k < half; ++k) {
          C w = tw[(size_t)(k * step)];
          if (inverse) w.i = -w.i;
          const C u = a[i + k], x = a[i + k + half];
          const C v = {x.r * w.r - x.i * w.i, x.r * w.i + x.i * w.r};
          a[i + k] = {u.r + v.r, u.i + v.i};
          a[i + k + half] = {u.r - v.r, u.i - v.i};
        }
    }
  }

  // Synthesise two real waveforms at once from sine/cosine harmonic coefficients:
  //   x[n] = sum_k sb[k]*sin(2*pi*k*n/N) + sc[k]*cos(2*pi*k*n/N)
  static void synthPair(const double* sbA, const double* scA, const double* sbB, const double* scB,
                        int H, int N, std::vector<C>& z, double* xa, double* xb) {
    z.assign((size_t)N, C{0, 0});
    for (int k = 1; k <= H; ++k) {
      const C A = {scA[k] * 0.5, -sbA[k] * 0.5};   // (sc - i*sb)/2
      const C B = {scB[k] * 0.5, -sbB[k] * 0.5};
      z[(size_t)k]       = {A.r - B.i, A.i + B.r};   // A + iB
      z[(size_t)(N - k)] = {A.r + B.i, -A.i + B.r};  // conj(A) + i*conj(B)
    }
    fft(z.data(), N, true);
    for (int n = 0; n < N; ++n) { xa[n] = z[(size_t)n].r; xb[n] = z[(size_t)n].i; }
  }

  // ---- basic shapes as (sin, cos) coefficients, each ~unit peak --------------------
  static void shapeCoef(int shape, int k, double& b, double& c) {
    const double pi = M_PI;
    b = c = 0.0;
    switch (shape) {
      case 0: b = (k == 1) ? 1.0 : 0.0; break;                                   // sine
      case 1: if (k & 1) b = ((((k - 1) / 2) & 1) ? -1.0 : 1.0) * 8.0 / (pi * pi) / ((double)k * k); break;  // triangle
      case 2: b = (2.0 / pi) / k; break;                                         // saw
      case 3: if (k & 1) b = (4.0 / pi) / k; break;                              // square
      default: {                                                                 // 12.5% pulse = saw - shifted saw
        const double th = 2.0 * pi * 0.125;
        b = (2.0 / (pi * k)) * (1.0 - std::cos(k * th));
        c = (2.0 / (pi * k)) * std::sin(k * th);
      }
    }
  }

  void build(int table, double t, double* sb, double* sc) const {
    std::fill(sb, sb + 1024, 0.0);
    std::fill(sc, sc + 1024, 0.0);
    const double pi = M_PI;
    switch (table) {
      case 0: {  // sine -> triangle -> saw -> square -> pulse
        const double seg = t * 4.0;
        const int s = std::min((int)seg, 3);
        const double u = seg - s;
        for (int k = 1; k <= kMaxHarm; ++k) {
          double b0, c0, b1, c1;
          shapeCoef(s, k, b0, c0);
          shapeCoef(s + 1, k, b1, c1);
          sb[k] = b0 + (b1 - b0) * u;
          sc[k] = c0 + (c1 - c0) * u;
        }
        break;
      }
      case 1: {  // pulse width sweep (saw minus phase-shifted saw)
        const double th = 2.0 * pi * (0.5 - 0.47 * t);
        for (int k = 1; k <= kMaxHarm; ++k) {
          sb[k] = (2.0 / (pi * k)) * (1.0 - std::cos(k * th));
          sc[k] = (2.0 / (pi * k)) * std::sin(k * th);
        }
        break;
      }
      case 2: {  // resonant low-pass sweep over a saw
        const double kc = 1.0 + 40.0 * t * t;
        for (int k = 1; k <= kMaxHarm; ++k) {
          const double x = k / kc, roll = 1.0 / std::sqrt(1.0 + x * x * x * x);
          const double d = (k - kc) / (0.5 + 0.1 * kc);
          sb[k] = (2.0 / pi) / k * roll * (1.0 + 3.0 * std::exp(-0.5 * d * d));
        }
        break;
      }
      case 3: {  // vowel formants A-E-I-O-U
        static const double F[5][3] = {{800, 1150, 2900}, {400, 1600, 2700}, {350, 1700, 2700}, {450, 800, 2830}, {325, 700, 2530}};
        static const double bw[3] = {90, 120, 170}, gn[3] = {1.0, 0.55, 0.3};
        const double v = t * 4.0;
        const int i = std::min((int)v, 3);
        const double u = v - i, f0 = 130.0;
        double fm[3];
        for (int f = 0; f < 3; ++f) fm[f] = F[i][f] + (F[i + 1][f] - F[i][f]) * u;
        for (int k = 1; k <= kMaxHarm; ++k) {
          double a = 0.03;
          for (int f = 0; f < 3; ++f) { const double d = (k * f0 - fm[f]) / bw[f]; a += gn[f] * std::exp(-0.5 * d * d); }
          sb[k] = a * std::pow((double)k, -0.5);
        }
        break;
      }
      case 4: {  // drawbar organ registrations
        static const int ks[10] = {1, 2, 3, 4, 5, 6, 8, 10, 12, 16};
        static const double reg[5][10] = {{1, 0, 0, 0, 0, 0, 0, 0, 0, 0},
                                          {1, .75, 0, 0, 0, 0, 0, 0, 0, 0},
                                          {1, .8, .6, .5, 0, .3, 0, 0, 0, 0},
                                          {1, 0, .9, 0, .7, 0, .5, 0, .35, .2},
                                          {1, 1, 1, 1, .8, .8, .7, .6, .5, .4}};
        const double v = t * 4.0;
        const int i = std::min((int)v, 3);
        const double u = v - i;
        for (int d = 0; d < 10; ++d) sb[ks[d]] = reg[i][d] + (reg[i + 1][d] - reg[i][d]) * u;
        break;
      }
      case 5: case 6: break;  // time-domain tables, handled in the constructor
      case 7: {               // "digital": morph between four seeded random spectra
        const double v = t * 3.0;
        const int i = std::min((int)v, 2);
        const double u = v - i;
        for (int k = 1; k <= kMaxHarm; ++k) {
          sb[k] = keysB_[(size_t)i][(size_t)k] + (keysB_[(size_t)i + 1][(size_t)k] - keysB_[(size_t)i][(size_t)k]) * u;
          sc[k] = keysC_[(size_t)i][(size_t)k] + (keysC_[(size_t)i + 1][(size_t)k] - keysC_[(size_t)i][(size_t)k]) * u;
        }
        break;
      }
      case 8: {  // clarinet: odd harmonics, even ones fade in
        for (int k = 1; k <= kMaxHarm; ++k)
          sb[k] = (k & 1) ? std::pow((double)k, -(1.5 - 0.6 * t)) : t * 0.9 * std::pow((double)k, -1.2);
        break;
      }
      default: {  // metal: comb-shaped spectrum
        const double P = 2.0 + 10.0 * t;
        for (int k = 1; k <= kMaxHarm; ++k) {
          const double c = 0.5 + 0.5 * std::cos(2.0 * pi * k / P);
          sb[k] = std::pow((double)k, -0.9) * c * c + 0.05 / k;
        }
      }
    }
  }

  std::vector<float> data_;
  int offset_[kNumMips];
  int stride_ = 0;
  std::vector<std::vector<double>> keysB_, keysC_;

  WaveTables() {
    // seeded random key spectra for table 7 (deterministic)
    uint32_t s = 0x1234567u;
    auto rnd = [&s] { s = s * 1664525u + 1013904223u; return (double)(s >> 8) / 16777216.0; };
    keysB_.assign(4, std::vector<double>(1024, 0.0));
    keysC_ = keysB_;
    for (int i = 0; i < 4; ++i)
      for (int k = 1; k <= kMaxHarm; ++k) {
        for (auto* arr : {&keysB_, &keysC_}) {
          double a = 0.0;
          if (rnd() > 0.35) a = std::pow((double)k, -0.85) * (0.4 + 0.6 * rnd()) * (rnd() < 0.5 ? -1.0 : 1.0);
          (*arr)[(size_t)i][(size_t)k] = a;
        }
      }

    int off = 0;
    for (int m = 0; m < kNumMips; ++m) { offset_[m] = off; off += mipSize(m); }
    stride_ = off;
    data_.assign((size_t)kNumTables * kFramesPerTable * (size_t)stride_, 0.f);

    static_assert(kFramesPerTable % 2 == 0, "frames are processed in pairs");
    std::vector<double> sbA(1024), scA(1024), sbB(1024), scB(1024), xa(kBaseSize), xb(kBaseSize);
    std::vector<C> z;
    std::vector<C> td((size_t)kBaseSize);

    for (int tb = 0; tb < kNumTables; ++tb) {
      for (int f = 0; f < kFramesPerTable; f += 2) {
        double* sbs[2] = {sbA.data(), sbB.data()};
        double* scs[2] = {scA.data(), scB.data()};
        for (int j = 0; j < 2; ++j) {
          const double t = (f + j) / (double)(kFramesPerTable - 1);
          if (tb == 5 || tb == 6) {  // time-domain definition -> forward FFT -> harmonics
            for (int n = 0; n < kBaseSize; ++n) {
              const double ph = 2.0 * M_PI * n / kBaseSize;
              double y;
              if (tb == 5) y = std::sin(ph + (0.05 + 8.5 * t) * std::sin(3.0 * ph));
              else         y = std::sin((0.4 + 10.0 * t) * std::sin(ph));
              td[(size_t)n] = {y, 0.0};
            }
            fft(td.data(), kBaseSize, false);
            std::fill(sbs[j], sbs[j] + 1024, 0.0);
            std::fill(scs[j], scs[j] + 1024, 0.0);
            for (int k = 1; k <= kMaxHarm; ++k) {
              scs[j][k] = 2.0 / kBaseSize * td[(size_t)k].r;
              sbs[j][k] = -2.0 / kBaseSize * td[(size_t)k].i;
            }
          } else {
            build(tb, t, sbs[j], scs[j]);
          }
        }
        double gain[2] = {0, 0};
        for (int m = 0; m < kNumMips; ++m) {
          const int N = mipSize(m), H = mipHarmonics(m);
          synthPair(sbA.data(), scA.data(), sbB.data(), scB.data(), H, N, z, xa.data(), xb.data());
          if (m == 0) {  // equal-RMS normalisation with a peak cap, from the full-band version
            double* xs[2] = {xa.data(), xb.data()};
            for (int j = 0; j < 2; ++j) {
              double pk = 0, e = 0;
              for (int n = 0; n < N; ++n) { pk = std::max(pk, std::fabs(xs[j][n])); e += xs[j][n] * xs[j][n]; }
              const double rms = std::sqrt(e / N);
              gain[j] = pk > 1e-9 ? std::min(0.95 / pk, 0.5 / std::max(rms, 1e-9)) : 0.0;
            }
          }
          float* da = data_.data() + ((size_t)tb * kFramesPerTable + (size_t)f) * (size_t)stride_ + (size_t)offset_[m];
          float* db = da + stride_;
          for (int n = 0; n < N; ++n) { da[n] = (float)(xa[n] * gain[0]); db[n] = (float)(xb[n] * gain[1]); }
        }
      }
    }
  }
};

}  // namespace obct
