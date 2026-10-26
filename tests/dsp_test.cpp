#include "dsp.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <random>
#include <stdexcept>

using namespace hear;
void require(bool ok, const char *name) {
  if (!ok)
    throw std::runtime_error(name);
  std::cout << "PASS " << name << '\n';
}
Settings transparent() {
  Settings s;
  s.noiseOn = false;
  s.compressorOn = false;
  s.inputDb = 0;
  s.outputDb = -12;
  s.highpass = 20;
  s.lowpass = 22000;
  s.ceilingDb = -1;
  return s;
}
double render(Settings s, float hz, float amplitude, int frames = 150,
              bool right = false) {
  Dsp d;
  d.configure(s);
  double sum = 0;
  int count = 0;
  std::array<float, Frame> in;
  std::array<float, Frame * 2> out;
  for (int block = 0; block < frames; block++) {
    for (int i = 0; i < Frame; i++)
      in[i] = amplitude *
              std::sin(2 * std::numbers::pi * hz * (block * Frame + i) / Rate);
    d.process(in.data(), out.data());
    if (block < frames - 30)
      continue;
    for (int i = 0; i < Frame; i++) {
      float v = out[2 * i + (right ? 1 : 0)];
      sum += v * v;
      count++;
    }
  }
  return std::sqrt(sum / count);
}
int main() {
  try {
    auto s = transparent();
    double baseline = render(s, 1000, .1f);
    require(std::abs(db(float(baseline) / (.1f / std::sqrt(2.f))) -
                     s.outputDb) < .2,
            "transparent path amplitude");
    auto boost = s;
    boost.inputDb = 12;
    require(std::abs(db(float(render(boost, 1000, .1f) / baseline)) - 12) < .2,
            "12 dB microphone boost");
    auto eq = s;
    eq.eq[4] = 9;
    require(std::abs(db(float(render(eq, 1000, .1f) / baseline)) - 9) < .3,
            "10-band equalizer center gain");
    auto hp = s;
    hp.highpass = 300;
    require(render(hp, 50, .1f) < render(s, 50, .1f) * .05,
            "rumble highpass attenuation");
    auto lp = s;
    lp.lowpass = 3000;
    require(render(lp, 12000, .1f) < render(s, 12000, .1f) * .05,
            "high-frequency lowpass attenuation");
    auto ear = s;
    ear.rightDb = -12;
    require(std::abs(db(float(render(ear, 1000, .1f, 150, true) /
                              render(ear, 1000, .1f))) +
                     12) < .2,
            "independent ear gain");
    ear = s;
    ear.rightEq[4] = -9;
    require(std::abs(db(float(render(ear, 1000, .1f, 150, true) / baseline)) +
                     9) < .3,
            "independent ear equalizer");
    auto comp = s;
    comp.compressorOn = true;
    comp.thresholdDb = -30;
    comp.ratio = 6;
    require(render(comp, 1000, .5f) < render(s, 1000, .5f) * .3,
            "compressor loud-signal reduction");
    auto gate = s;
    gate.gateOn = true;
    gate.gateDb = -40;
    gate.gateRange = 30;
    require(render(gate, 1000, .001f) < render(s, 1000, .001f) * .04,
            "soft gate attenuation");
    auto hum = s;
    hum.hum = 60;
    require(render(hum, 60, .1f) < render(s, 60, .1f) * .02, "60 Hz hum notch");
    auto agc = s;
    agc.agcOn = true;
    agc.agcMax = 6;
    agc.agcTarget = -20;
    Dsp d;
    d.configure(agc);
    std::array<float, Frame> in;
    std::array<float, Frame * 2> out;
    for (int j = 0; j < 400; j++) {
      for (int i = 0; i < Frame; i++)
        in[i] = .01f *
                std::sin(2 * std::numbers::pi * 1000 * (j * Frame + i) / Rate);
      d.process(in.data(), out.data());
    }
    require(d.telemetry().autoGainDb > 3 && d.telemetry().autoGainDb <= 6,
            "automatic gain bounded");
    in.fill(0);
    for (int j = 0; j < 400; j++)
      d.process(in.data(), out.data());
    require(d.telemetry().autoGainDb < .01,
            "automatic gain does not rise in silence");
    std::mt19937 rng(42);
    std::uniform_real_distribution<float> noise(-4, 4);
    s = transparent();
    s.inputDb = 36;
    s.outputDb = 0;
    s.ceilingDb = -12;
    s.makeupDb = 18;
    s.leftDb = s.rightDb = 6;
    s.eq.fill(12);
    s.leftEq.fill(12);
    s.rightEq.fill(12);
    d.configure(s);
    d.reset();
    bool bounded = true;
    for (int j = 0; j < 150; j++) {
      for (float &v : in)
        v = noise(rng);
      in[0] = std::numeric_limits<float>::quiet_NaN();
      in[1] = std::numeric_limits<float>::infinity();
      d.process(in.data(), out.data());
      for (float v : out)
        bounded &= std::isfinite(v) && std::abs(v) <= gain(-12) + 1e-6;
    }
    require(bounded, "peak ceiling under extreme gain and nonfinite input");
    s.bypass = true;
    d.configure(s);
    for (int j = 0; j < 10; j++) {
      in.fill(1);
      d.process(in.data(), out.data());
      for (float v : out)
        bounded &= std::abs(v) <= gain(-12) + 1e-6;
    }
    require(bounded, "ceiling remains active during bypass");
    s.muted = true;
    d.configure(s);
    d.process(in.data(), out.data());
    require(std::all_of(out.begin(), out.end(), [](float v) { return v == 0; }),
            "mute produces exact silence");
    auto noiseLevel = [&](bool enabled) {
      Dsp n;
      auto cfg = transparent();
      cfg.noiseOn = enabled;
      cfg.denoise = 100;
      n.configure(cfg);
      std::normal_distribution<float> distribution(0, .015);
      std::mt19937 generator(17);
      double sum = 0;
      int count = 0;
      for (int j = 0; j < 300; j++) {
        for (float &v : in)
          v = distribution(generator);
        n.process(in.data(), out.data());
        if (j > 200)
          for (float v : out) {
            sum += v * v;
            count++;
          }
      }
      return std::sqrt(sum / count);
    };
    require(noiseLevel(true) < noiseLevel(false) * .8,
            "RNNoise reduces stationary noise");
    s = transparent();
    s.bypass = true;
    require(std::abs(db(float(render(s, 1000, .1f) / baseline))) < .2,
            "original comparison preserves unprocessed signal");
    return 0;
  } catch (const std::exception &e) {
    std::cerr << "FAIL " << e.what() << '\n';
    return 1;
  }
}
