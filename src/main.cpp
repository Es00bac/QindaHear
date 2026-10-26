#include "window.h"
#include <QApplication>
#include <QDir>
#include <QTabWidget>
#include <QTextStream>
#include <QTimer>
int main(int argc, char **argv) {
  QApplication app(argc, argv);
  QCoreApplication::setOrganizationName("Qinda");
  QCoreApplication::setApplicationName("QindaHear");
  QCoreApplication::setApplicationVersion("0.1.0");
  if (app.arguments().contains("--help")) {
    QTextStream(stdout)
        << "QindaHear — native microphone sound amplifier\nUsage: qindahear "
           "[--self-test] [--devices] [--probe INPUT OUTPUT]\nStarts with "
           "monitoring stopped. Ctrl+Space: start/stop; M: mute; B: compare; "
           "Esc: "
           "stop.\n";
    return 0;
  }
  if (app.arguments().contains("--devices")) {
    auto d = Audio::devices();
    for (auto &i : d.inputs)
      QTextStream(stdout) << "INPUT\t" << i.name << "\t" << i.label << "\n";
    for (auto &o : d.outputs)
      QTextStream(stdout) << "OUTPUT\t" << o.name << "\t" << o.label << "\n";
    return d.error.isEmpty() ? 0 : 1;
  }
  int probe = app.arguments().indexOf("--probe");
  if (probe > 0) {
    if (app.arguments().size() != probe + 3)
      return 2;
    Audio audio;
    hear::Settings s;
    s.muted = true;
    audio.setSettings(s);
    bool ready = false;
    QObject::connect(&audio, &Audio::ready, &app, [&] { ready = true; });
    QObject::connect(&audio, &Audio::failed, &app, [&](QString e) {
      QTextStream(stderr) << e << "\n";
      app.exit(1);
    });
    audio.startAudio(app.arguments()[probe + 1], app.arguments()[probe + 2],
                     40);
    QTimer::singleShot(3000, &app, [&] {
      auto stats = audio.stats();
      audio.stop();
      QTextStream(stdout) << "ready=" << ready << " frames=" << stats.dsp.frames
                          << " input=" << stats.dsp.inputDb
                          << " dBFS output=" << stats.dsp.outputDb
                          << " dBFS latency=" << stats.latencyMs
                          << " ms gaps=" << stats.underruns << "\n";
      app.exit(ready && stats.dsp.frames > 50 && stats.dsp.outputDb <= -99 ? 0
                                                                           : 1);
    });
    return app.exec();
  }
  Window window;
  if (app.arguments().contains("--self-test")) {
    bool ok = window.selfTest();
    QTextStream(stdout) << "UI / preset validation: " << (ok ? "PASS" : "FAIL")
                        << "\n";
    return ok ? 0 : 1;
  }
  int snapshot = app.arguments().indexOf("--snapshot");
  if (snapshot > 0 && app.arguments().size() > snapshot + 1) {
    QString directory = app.arguments()[snapshot + 1];
    QDir().mkpath(directory);
    window.show();
    app.processEvents();
    auto tabWidgets = window.findChildren<QTabWidget *>();
    auto *tabs = tabWidgets.front();
    for (int i = 0; i < tabs->count(); i++) {
      tabs->setCurrentIndex(i);
      app.processEvents();
      window.grab().save(directory + QString("/page-%1.png").arg(i));
    }
    window.resize(880, 680);
    tabs->setCurrentIndex(0);
    app.processEvents();
    window.grab().save(directory + "/compact.png");
    return 0;
  }
  window.show();
  return app.exec();
}
