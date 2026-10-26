#pragma once
#include <array>
#include <fftw3.h>
#include <rnnoise.h>

namespace hear {
constexpr int Rate = 48000, Frame = 480, Bands = 10, SpectrumBands = 48;
constexpr std::array<float, Bands> Frequencies{63,   125,  250,  500,  1000,
                                               2000, 4000, 6000, 8000, 12000};
struct Settings {
  float inputDb = 12, outputDb = -18, ceilingDb = -6;
  float highpass = 80, lowpass = 14000, denoise = 65;
  float gateDb = -65, gateRange = 12;
  float thresholdDb = -24, ratio = 3, attackMs = 8, releaseMs = 180,
        makeupDb = 0;
  float agcTarget = -28, agcMax = 12;
  float leftDb = 0, rightDb = 0;
  int hum = 0;
  bool noiseOn = true, gateOn = false, compressorOn = true, agcOn = false;
  bool bypass = false, muted = false;
  std::array<float, Bands> eq{}, leftEq{}, rightEq{};
};
struct Telemetry {
  float inputDb = -100, outputDb = -100, reductionDb = 0, speech = 0,
        autoGainDb = 0;
  std::array<float, SpectrumBands> spectrum{};
  unsigned long frames = 0, clipped = 0;
};
struct Biquad {
  double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
  float process(float x);
  void configure(int type, float frequency, float q, float db = 0);
};
class Dsp {
public:
  Dsp();
  ~Dsp();
  Dsp(const Dsp &) = delete;
  void reset();
  void configure(const Settings &s);
  void process(const float *mono, float *stereo);
  const Telemetry &telemetry() const { return meters; }

private:
  Settings settings;
  Telemetry meters;
  DenoiseState *noise = nullptr;
  Biquad hp, lp;
  std::array<Biquad, 3> hum;
  std::array<Biquad, Bands> equalizer, left, right;
  std::array<float, Frame> previous{};
  float compressorEnv = 0, compGain = 1, gateGain = 1, agcDb = 0,
        limiterGain = 1;
  std::array<float, 1024> fftInput{}, history{};
  std::array<fftwf_complex, 513> fftOutput{};
  fftwf_plan fft = nullptr;
};
float gain(float db);
float db(float value);
} // namespace hear
