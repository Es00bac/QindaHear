#include "dsp.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace hear {
float gain(float d) { return std::pow(10.f, d / 20.f); }
float db(float x) { return 20.f * std::log10(std::max(std::abs(x), 1e-5f)); }
float Biquad::process(float x) {
  double y = b0 * x + z1;
  z1 = b1 * x - a1 * y + z2;
  z2 = b2 * x - a2 * y;
  if (std::abs(z1) < 1e-25)
    z1 = 0;
  if (std::abs(z2) < 1e-25)
    z2 = 0;
  return float(y);
}
void Biquad::configure(int type, float f, float q, float d) {
  double w = 2 * std::numbers::pi * std::clamp(f, 20.f, 22000.f) / Rate;
  double c = std::cos(w), s = std::sin(w), alpha = s / (2 * q), a0 = 1 + alpha;
  if (type == 0) {
    b0 = (1 + c) / 2;
    b1 = -(1 + c);
    b2 = b0;
    a1 = -2 * c;
    a2 = 1 - alpha;
  } else if (type == 1) {
    b0 = (1 - c) / 2;
    b1 = 1 - c;
    b2 = b0;
    a1 = -2 * c;
    a2 = 1 - alpha;
  } else if (type == 2) {
    b0 = 1;
    b1 = -2 * c;
    b2 = 1;
    a1 = -2 * c;
    a2 = 1 - alpha;
  } else {
    double a = std::pow(10., d / 40.);
    a0 = 1 + alpha / a;
    b0 = 1 + alpha * a;
    b1 = -2 * c;
    b2 = 1 - alpha * a;
    a1 = -2 * c;
    a2 = 1 - alpha / a;
  }
  b0 /= a0;
  b1 /= a0;
  b2 /= a0;
  a1 /= a0;
  a2 /= a0;
}
Dsp::Dsp() {
  if (rnnoise_get_frame_size() != Frame)
    throw std::runtime_error("Unsupported RNNoise frame size");
  noise = rnnoise_create(nullptr);
  fft = fftwf_plan_dft_r2c_1d(1024, fftInput.data(), fftOutput.data(),
                              FFTW_ESTIMATE);
  if (!noise || !fft)
    throw std::runtime_error("Cannot initialize audio processors");
  configure(settings);
  reset();
}
Dsp::~Dsp() {
  if (noise)
    rnnoise_destroy(noise);
  if (fft)
    fftwf_destroy_plan(fft);
}
void Dsp::reset() {
  rnnoise_init(noise, nullptr);
  previous.fill(0);
  history.fill(0);
  compressorEnv = 0;
  compGain = gateGain = limiterGain = 1;
  agcDb = 0;
  hp.z1 = hp.z2 = lp.z1 = lp.z2 = 0;
  for (auto *group : {&equalizer, &left, &right})
    for (auto &f : *group)
      f.z1 = f.z2 = 0;
  for (auto &f : hum)
    f.z1 = f.z2 = 0;
  meters = {};
  meters.spectrum.fill(-100);
}
void Dsp::configure(const Settings &s) {
  settings = s;
  hp.configure(0, s.highpass, .707f);
  lp.configure(1, s.lowpass, .707f);
  for (int i = 0; i < 3; i++)
    hum[i].configure(2, float(std::max(s.hum, 50) * (i + 1)), 22);
  for (int i = 0; i < Bands; i++) {
    equalizer[i].configure(3, Frequencies[i], 1.4f, s.eq[i]);
    left[i].configure(3, Frequencies[i], 1.4f, s.leftEq[i]);
    right[i].configure(3, Frequencies[i], 1.4f, s.rightEq[i]);
  }
}
void Dsp::process(const float *mono, float *stereo) {
  std::array<float, Frame> filtered{}, neural{}, clean{};
  float inputPeak = 0, outputPeak = 0, reduction = 0, energy = 0;
  for (int i = 0; i < Frame; i++) {
    float x = std::isfinite(mono[i]) ? std::clamp(mono[i], -8.f, 8.f) : 0;
    inputPeak = std::max(inputPeak, std::abs(x));
    filtered[i] = settings.bypass ? x : lp.process(hp.process(x));
    if (!settings.bypass && settings.hum)
      for (auto &f : hum)
        filtered[i] = f.process(filtered[i]);
    neural[i] = filtered[i] * 32768;
  }
  // RNNoise returns the previous 10 ms frame. Align the dry path with it.
  if (settings.noiseOn && !settings.bypass)
    meters.speech = rnnoise_process_frame(noise, clean.data(), neural.data());
  else {
    rnnoise_process_frame(noise, clean.data(), neural.data());
    meters.speech = 0;
  }
  float mix =
      settings.noiseOn && !settings.bypass ? settings.denoise / 100.f : 0;
  for (int i = 0; i < Frame; i++) {
    clean[i] = previous[i] * (1 - mix) + clean[i] / 32768 * mix;
    previous[i] = filtered[i];
    energy += clean[i] * clean[i];
  }
  float rms = std::sqrt(energy / Frame);
  if (settings.agcOn && !settings.bypass) {
    // Do not raise gain in silence; fade back to unity instead.
    float target =
        db(rms) > -60
            ? std::clamp(settings.agcTarget - db(rms) - settings.inputDb, 0.f,
                         settings.agcMax)
            : 0;
    agcDb += (target - agcDb) * (target > agcDb ? .003f : .04f);
  } else
    agcDb = 0;
  const float inputGain = gain(settings.bypass ? 0 : settings.inputDb + agcDb);
  const float outputGain = gain(settings.outputDb);
  const float ceiling = gain(settings.ceilingDb);
  float attack = std::exp(-1.f / (Rate * settings.attackMs / 1000)),
        release = std::exp(-1.f / (Rate * settings.releaseMs / 1000));
  float gateTarget =
      (!settings.bypass && settings.gateOn && db(rms) < settings.gateDb)
          ? gain(-settings.gateRange)
          : 1;
  for (int i = 0; i < Frame; i++) {
    float x = clean[i] * inputGain;
    if (!settings.bypass)
      for (auto &f : equalizer)
        x = f.process(x);
    gateGain +=
        (gateTarget - gateGain) * (gateTarget > gateGain ? .004f : .0002f);
    x *= settings.bypass ? 1 : gateGain;
    float level = std::abs(x), coeff = level > compressorEnv ? attack : release;
    compressorEnv = coeff * compressorEnv + (1 - coeff) * level;
    float over = std::max(0.f, db(compressorEnv) - settings.thresholdDb);
    float target = (!settings.bypass && settings.compressorOn)
                       ? gain(-over * (1 - 1 / settings.ratio))
                       : 1;
    float gc = target < compGain ? attack : release;
    compGain = settings.bypass ? 1 : gc * compGain + (1 - gc) * target;
    reduction = std::max(reduction, -db(compGain));
    x *= compGain * gain(settings.bypass ? 0 : settings.makeupDb) * outputGain;
    float l = x, r = x;
    if (!settings.bypass) {
      for (auto &f : left)
        l = f.process(l);
      for (auto &f : right)
        r = f.process(r);
    }
    l *= gain(settings.leftDb);
    r *= gain(settings.rightDb);
    float peak = std::max(std::abs(l), std::abs(r));
    float limit = peak > ceiling ? ceiling / peak : 1;
    limiterGain =
        limit < limiterGain ? limit : limiterGain + .0002f * (1 - limiterGain);
    l *= limiterGain;
    r *= limiterGain;
    if (peak > ceiling)
      meters.clipped++;
    if (settings.muted)
      l = r = 0;
    // Always enforce a finite sample peak ceiling, including in bypass.
    stereo[2 * i] = std::isfinite(l) ? std::clamp(l, -ceiling, ceiling) : 0;
    stereo[2 * i + 1] = std::isfinite(r) ? std::clamp(r, -ceiling, ceiling) : 0;
    outputPeak = std::max(
        {outputPeak, std::abs(stereo[2 * i]), std::abs(stereo[2 * i + 1])});
  }
  std::move(history.begin() + Frame, history.end(), history.begin());
  for (int i = 0; i < Frame; i++)
    history[1024 - Frame + i] = (stereo[2 * i] + stereo[2 * i + 1]) / 2;
  meters.inputDb = db(inputPeak);
  meters.outputDb = db(outputPeak);
  meters.reductionDb = reduction;
  meters.autoGainDb = agcDb;
  meters.frames++;
  if (meters.frames % 5 == 0) {
    for (int i = 0; i < 1024; i++)
      fftInput[i] = history[i] *
                    float(.5 - .5 * std::cos(2 * std::numbers::pi * i / 1023));
    fftwf_execute(fft);
    for (int j = 0; j < SpectrumBands; j++) {
      float f = 40 * std::pow(500.f, float(j) / (SpectrumBands - 1));
      int bin = std::clamp(int(std::round(f * 1024 / Rate)), 1, 511);
      float amplitude = std::hypot(fftOutput[bin][0], fftOutput[bin][1]) / 256;
      meters.spectrum[j] = db(amplitude);
    }
  }
}
} // namespace hear
