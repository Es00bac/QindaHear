#pragma once
#include "dsp.h"
#include <QList>
#include <QString>
#include <QThread>
#include <atomic>
#include <mutex>
#include <pulse/pulseaudio.h>

struct Device {
  QString name, label;
  bool headphone = false;
};
struct DeviceList {
  QList<Device> inputs, outputs;
  QString error;
};
struct AudioStats {
  hear::Telemetry dsp;
  float latencyMs = 0;
  unsigned underruns = 0, dropped = 0;
  bool latencyKnown = false;
};
class Audio : public QThread {
  Q_OBJECT
public:
  explicit Audio(QObject *parent = nullptr) : QThread(parent) {}
  ~Audio() override { stop(); }
  static DeviceList devices();
  void startAudio(QString input, QString output, int latency);
  void stop();
  void setSettings(const hear::Settings &s);
  AudioStats stats();
signals:
  void ready();
  void failed(QString message);

protected:
  void run() override;

private:
  void capture();
  void playback(size_t bytes);
  static void readCallback(pa_stream *, size_t, void *data);
  static void writeCallback(pa_stream *, size_t bytes, void *data);
  QString inputName, outputName;
  int latency = 20;
  std::atomic<bool> stopping{false};
  std::mutex mutex;
  hear::Settings settings;
  AudioStats snapshot;
  pa_stream *record = nullptr, *play = nullptr;
  hear::Dsp *dsp = nullptr;
  std::array<float, hear::Frame> pending{};
  int pendingCount = 0;
  std::array<float, 48000 * 2> ring{};
  size_t head = 0, tail = 0, filled = 0;
  unsigned underruns = 0, dropped = 0;
  float ramp = 0;
  bool previousMute = false, writeFailed = false;
  bool devicesVerified = false, deviceMoved = false;
  void enqueue(const float *data, size_t samples);
};
