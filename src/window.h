#pragma once
#include "audio.h"
#include <QJsonObject>
#include <QMainWindow>
#include <functional>
class QLabel;
class QPushButton;
class QComboBox;
class QProgressBar;
class QCheckBox;
class Spectrum;
QJsonObject encode(const hear::Settings &);
bool decode(const QJsonObject &, hear::Settings &, QString &error);
class Window : public QMainWindow {
  Q_OBJECT
public:
  Window();
  ~Window() override;
  bool selfTest();

private:
  hear::Settings settings;
  Audio audio;
  DeviceList deviceList;
  QString selectedInput, selectedOutput;
  bool active = false;
  QComboBox *input = nullptr, *output = nullptr, *latency = nullptr,
            *presets = nullptr;
  QPushButton *start = nullptr, *mute = nullptr;
  QCheckBox *bypass = nullptr;
  QLabel *status = nullptr, *latencyText = nullptr, *inputText = nullptr,
         *outputText = nullptr, *reductionText = nullptr, *routeNote = nullptr;
  QProgressBar *inputMeter = nullptr, *outputMeter = nullptr,
               *speechMeter = nullptr;
  Spectrum *spectrum = nullptr;
  QJsonObject customPresets;
  std::vector<std::function<void()>> sync;
  QWidget *control(QString title, float low, float high, float step,
                   QString unit, std::function<float()> get,
                   std::function<void(float)> set);
  QWidget *toggle(QString title, bool hear::Settings::*field);
  QWidget *card(QString title, QString description, QList<QWidget *> children);
  void refreshDevices();
  void toggleAudio();
  void stopped();
  void apply();
  void syncControls();
  void loadPreset();
  void rebuildPresets();
  void saveState();
  void updateMeters();
};
