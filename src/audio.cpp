#include "audio.h"
#include <QElapsedTimer>
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>

namespace {
bool waitContext(pa_mainloop *m, pa_context *c, int timeout = 2500) {
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < timeout) {
    auto s = pa_context_get_state(c);
    if (s == PA_CONTEXT_READY)
      return true;
    if (!PA_CONTEXT_IS_GOOD(s))
      return false;
    pa_mainloop_iterate(m, 0, nullptr);
    QThread::msleep(1);
  }
  return false;
}
bool waitOperation(pa_mainloop *m, pa_operation *op) {
  if (!op)
    return false;
  QElapsedTimer timer;
  timer.start();
  while (pa_operation_get_state(op) == PA_OPERATION_RUNNING &&
         timer.elapsed() < 2500) {
    pa_mainloop_iterate(m, 0, nullptr);
    QThread::msleep(1);
  }
  bool ok = pa_operation_get_state(op) == PA_OPERATION_DONE;
  if (!ok)
    pa_operation_cancel(op);
  pa_operation_unref(op);
  return ok;
}
} // namespace
DeviceList Audio::devices() {
  DeviceList result;
  auto *m = pa_mainloop_new();
  auto *c = pa_context_new(pa_mainloop_get_api(m), "QindaHear devices");
  if (pa_context_connect(c, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0 ||
      !waitContext(m, c))
    result.error = "Cannot connect to the audio server.";
  else {
    bool inputsOk = waitOperation(
        m, pa_context_get_source_info_list(
               c,
               [](pa_context *, const pa_source_info *i, int end, void *data) {
                 if (end || !i || i->monitor_of_sink != PA_INVALID_INDEX)
                   return;
                 auto *r = static_cast<DeviceList *>(data);
                 r->inputs.append({QString::fromUtf8(i->name),
                                   QString::fromUtf8(i->description), false});
               },
               &result));
    bool outputsOk = waitOperation(
        m, pa_context_get_sink_info_list(
               c,
               [](pa_context *, const pa_sink_info *i, int end, void *data) {
                 if (end || !i)
                   return;
                 auto *r = static_cast<DeviceList *>(data);
                 QString name = QString::fromUtf8(i->name),
                         label = QString::fromUtf8(i->description);
                 QString port = i->active_port
                                    ? QString::fromUtf8(i->active_port->name)
                                    : QString();
                 bool phones = name.contains("bluez") ||
                               port.contains("headphone") ||
                               label.contains("headphone", Qt::CaseInsensitive);
                 r->outputs.append({name, label, phones});
               },
               &result));
    if (!inputsOk || !outputsOk)
      result.error = "Audio device discovery timed out. Refresh to retry.";
  }
  pa_context_disconnect(c);
  pa_context_unref(c);
  pa_mainloop_free(m);
  return result;
}
void Audio::setSettings(const hear::Settings &s) {
  std::lock_guard lock(mutex);
  settings = s;
}
AudioStats Audio::stats() {
  std::lock_guard lock(mutex);
  return snapshot;
}
void Audio::startAudio(QString input, QString output, int ms) {
  stop();
  inputName = input;
  outputName = output;
  latency = ms;
  stopping = false;
  {
    std::lock_guard lock(mutex);
    snapshot = {};
  }
  start();
}
void Audio::stop() {
  stopping = true;
  if (isRunning())
    wait();
}
void Audio::readCallback(pa_stream *, size_t, void *data) {
  static_cast<Audio *>(data)->capture();
}
void Audio::writeCallback(pa_stream *, size_t bytes, void *data) {
  static_cast<Audio *>(data)->playback(bytes);
}
void Audio::enqueue(const float *data, size_t samples) {
  // Bound queued sound to 60 ms. A stalled output must never build an old-audio
  // backlog.
  constexpr size_t maxQueued = 5760;
  if (filled + samples > maxQueued) {
    size_t discard = filled + samples - maxQueued;
    tail = (tail + discard) % ring.size();
    filled -= discard;
    dropped++;
  }
  for (size_t i = 0; i < samples; i++) {
    ring[head] = data[i];
    head = (head + 1) % ring.size();
  }
  filled += samples;
}
void Audio::capture() {
  if (!devicesVerified || deviceMoved)
    return;
  const void *data = nullptr;
  size_t bytes = 0;
  while (pa_stream_readable_size(record) > 0) {
    if (pa_stream_peek(record, &data, &bytes) < 0 || !bytes)
      return;
    auto *in = static_cast<const float *>(data);
    for (size_t i = 0; i < bytes / sizeof(float); i++) {
      pending[pendingCount++] = in ? in[i] : 0;
      if (pendingCount == hear::Frame) {
        std::array<float, hear::Frame * 2> out{};
        hear::Settings s;
        {
          std::lock_guard lock(mutex);
          s = settings;
        }
        dsp->configure(s);
        dsp->process(pending.data(), out.data());
        if (s.muted != previousMute) {
          head = tail = filled = 0;
          ramp = 0;
          if (s.muted && pa_stream_get_state(play) == PA_STREAM_READY) {
            auto *operation = pa_stream_flush(play, nullptr, nullptr);
            if (operation)
              pa_operation_unref(operation);
          }
          previousMute = s.muted;
        }
        for (int n = 0; n < hear::Frame; n++) {
          ramp = std::min(1.f, ramp + 1.f / (hear::Rate * .15f));
          out[2 * n] *= ramp;
          out[2 * n + 1] *= ramp;
        }
        enqueue(out.data(), out.size());
        pendingCount = 0;
        pa_usec_t inputLatency = 0, outputLatency = 0;
        int negative = 0;
        bool known =
            pa_stream_get_latency(record, &inputLatency, &negative) == 0 &&
            pa_stream_get_latency(play, &outputLatency, &negative) == 0;
        std::lock_guard lock(mutex);
        snapshot.dsp = dsp->telemetry();
        snapshot.underruns = underruns;
        snapshot.dropped = dropped;
        snapshot.latencyKnown = known;
        snapshot.latencyMs = float(inputLatency + outputLatency) / 1000 + 20 +
                             float(filled) / 2 / hear::Rate * 1000;
      }
    }
    pa_stream_drop(record);
  }
  if (play && pa_stream_get_state(play) == PA_STREAM_READY) {
    size_t writable = pa_stream_writable_size(play);
    if (writable != size_t(-1))
      playback(writable);
  }
}
void Audio::playback(size_t bytes) {
  if (!devicesVerified || deviceMoved || !play ||
      pa_stream_get_state(play) != PA_STREAM_READY)
    return;
  // Write only available sound; prebuffering handles startup and short
  // scheduling gaps.
  size_t samples = std::min(bytes / sizeof(float), filled);
  samples -= samples % 2;
  while (samples) {
    size_t n = std::min(samples, ring.size() - tail);
    if (pa_stream_write(play, ring.data() + tail, n * sizeof(float), nullptr, 0,
                        PA_SEEK_RELATIVE) < 0) {
      writeFailed = true;
      return;
    }
    tail = (tail + n) % ring.size();
    filled -= n;
    samples -= n;
  }
}
void Audio::run() {
  std::unique_ptr<hear::Dsp> processor;
  try {
    processor = std::make_unique<hear::Dsp>();
  } catch (const std::exception &e) {
    emit failed(QString::fromUtf8(e.what()));
    return;
  }
  dsp = processor.get();
  pendingCount = 0;
  head = tail = filled = 0;
  underruns = dropped = 0;
  ramp = 0;
  previousMute = false;
  writeFailed = false;
  devicesVerified = false;
  deviceMoved = false;
  auto *m = pa_mainloop_new();
  auto *props = pa_proplist_new();
  pa_proplist_sets(props, PA_PROP_APPLICATION_NAME, "QindaHear");
  pa_proplist_sets(props, PA_PROP_APPLICATION_ICON_NAME, "qindahear");
  pa_proplist_sets(props, PA_PROP_MEDIA_ROLE, "production");
  auto *c =
      pa_context_new_with_proplist(pa_mainloop_get_api(m), "QindaHear", props);
  pa_proplist_free(props);
  QString error;
  if (pa_context_connect(c, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr) < 0 ||
      !waitContext(m, c))
    error = "Cannot connect to PipeWire/PulseAudio.";
  else {
    pa_sample_spec in{PA_SAMPLE_FLOAT32NE, hear::Rate, 1},
        out{PA_SAMPLE_FLOAT32NE, hear::Rate, 2};
    record = pa_stream_new(c, "QindaHear · Razer capture", &in, nullptr);
    play = pa_stream_new(c, "QindaHear · enhanced listening", &out, nullptr);
    pa_stream_set_read_callback(record, readCallback, this);
    pa_stream_set_write_callback(play, writeCallback, this);
    auto moved = [](pa_stream *, void *data) {
      auto *audio = static_cast<Audio *>(data);
      audio->deviceMoved = true;
      if (audio->play) {
        auto *op = pa_stream_cork(audio->play, 1, nullptr, nullptr);
        if (op)
          pa_operation_unref(op);
      }
    };
    pa_stream_set_moved_callback(record, moved, this);
    pa_stream_set_moved_callback(play, moved, this);
    pa_stream_set_underflow_callback(
        play,
        [](pa_stream *, void *p) { static_cast<Audio *>(p)->underruns++; },
        this);
    pa_buffer_attr inputAttr{uint32_t(-1), uint32_t(-1), uint32_t(-1),
                             uint32_t(-1), 1920};
    pa_buffer_attr outputAttr{uint32_t(hear::Rate * 8 / 4),
                              uint32_t(hear::Rate * 8 * latency / 1000), 3840,
                              1920, uint32_t(-1)};
    auto flags = pa_stream_flags_t(
        PA_STREAM_ADJUST_LATENCY | PA_STREAM_AUTO_TIMING_UPDATE |
        PA_STREAM_INTERPOLATE_TIMING | PA_STREAM_DONT_MOVE |
        PA_STREAM_START_CORKED);
    pa_cvolume volume;
    pa_cvolume_set(&volume, 2, PA_VOLUME_NORM);
    if (pa_stream_connect_playback(play, outputName.toUtf8().constData(),
                                   &outputAttr, flags, &volume, nullptr) < 0 ||
        pa_stream_connect_record(record, inputName.toUtf8().constData(),
                                 &inputAttr, flags) < 0)
      error = "Could not open the selected audio devices.";
    bool announced = false;
    QElapsedTimer timer;
    timer.start();
    while (error.isEmpty() && !stopping) {
      int result = pa_mainloop_iterate(m, 0, nullptr);
      if (deviceMoved) {
        error = "The selected audio route changed. Monitoring stopped instead "
                "of using another device.";
        break;
      }
      if (writeFailed) {
        error = "The selected output stopped accepting audio.";
        break;
      }
      auto rs = pa_stream_get_state(record), ps = pa_stream_get_state(play);
      if (result < 0 || !PA_CONTEXT_IS_GOOD(pa_context_get_state(c)) ||
          !PA_STREAM_IS_GOOD(rs) || !PA_STREAM_IS_GOOD(ps)) {
        error = "Audio device disconnected or the audio server stopped. "
                "Refresh devices and start again.";
        break;
      }
      if (!announced && rs == PA_STREAM_READY && ps == PA_STREAM_READY) {
        const char *actualInput = pa_stream_get_device_name(record);
        const char *actualOutput = pa_stream_get_device_name(play);
        if (!actualInput || !actualOutput ||
            QString::fromUtf8(actualInput) != inputName ||
            QString::fromUtf8(actualOutput) != outputName) {
          error = "The audio server could not open the exact selected devices. "
                  "Refresh and select connected devices; default-device "
                  "fallback was blocked.";
          break;
        }
        devicesVerified = true;
        auto *inputOp = pa_stream_cork(record, 0, nullptr, nullptr);
        auto *outputOp = pa_stream_cork(play, 0, nullptr, nullptr);
        if (!inputOp || !outputOp)
          error = "Cannot start the selected audio route.";
        if (inputOp)
          pa_operation_unref(inputOp);
        if (outputOp)
          pa_operation_unref(outputOp);
        announced = true;
        emit ready();
      }
      if (!announced && timer.elapsed() > 5000) {
        error = "Timed out opening the selected devices.";
        break;
      }
      if (announced &&
          (pa_stream_is_suspended(record) > 0 ||
           pa_stream_is_suspended(play) > 0) &&
          timer.elapsed() > 2500) {
        error =
            "The selected audio device was suspended. Monitoring has stopped.";
        break;
      }
      msleep(1);
    }
  }
  if (record) {
    pa_stream_set_read_callback(record, nullptr, nullptr);
    pa_stream_disconnect(record);
    pa_stream_unref(record);
    record = nullptr;
  }
  if (play) {
    pa_stream_set_write_callback(play, nullptr, nullptr);
    pa_stream_disconnect(play);
    pa_stream_unref(play);
    play = nullptr;
  }
  pa_context_disconnect(c);
  pa_context_unref(c);
  pa_mainloop_free(m);
  dsp = nullptr;
  if (!error.isEmpty() && !stopping)
    emit failed(error);
}
