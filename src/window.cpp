#include "window.h"
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace {
struct Field {
  const char *key;
  float hear::Settings::*value;
  float low, high;
};
const Field fields[] = {{"inputDb", &hear::Settings::inputDb, -12, 36},
                        {"outputDb", &hear::Settings::outputDb, -60, 0},
                        {"ceilingDb", &hear::Settings::ceilingDb, -30, -1},
                        {"highpass", &hear::Settings::highpass, 20, 500},
                        {"lowpass", &hear::Settings::lowpass, 2000, 22000},
                        {"denoise", &hear::Settings::denoise, 0, 100},
                        {"gateDb", &hear::Settings::gateDb, -90, -20},
                        {"gateRange", &hear::Settings::gateRange, 0, 60},
                        {"thresholdDb", &hear::Settings::thresholdDb, -60, 0},
                        {"ratio", &hear::Settings::ratio, 1, 12},
                        {"attackMs", &hear::Settings::attackMs, 1, 100},
                        {"releaseMs", &hear::Settings::releaseMs, 30, 1500},
                        {"makeupDb", &hear::Settings::makeupDb, 0, 18},
                        {"agcTarget", &hear::Settings::agcTarget, -45, -12},
                        {"agcMax", &hear::Settings::agcMax, 0, 24},
                        {"leftDb", &hear::Settings::leftDb, -30, 6},
                        {"rightDb", &hear::Settings::rightDb, -30, 6}};
struct Flag {
  const char *key;
  bool hear::Settings::*value;
};
const Flag flags[] = {{"noiseOn", &hear::Settings::noiseOn},
                      {"gateOn", &hear::Settings::gateOn},
                      {"compressorOn", &hear::Settings::compressorOn},
                      {"agcOn", &hear::Settings::agcOn},
                      {"bypass", &hear::Settings::bypass}};
QWidget *row(QList<QWidget *> children) {
  auto *w = new QWidget;
  auto *l = new QHBoxLayout(w);
  l->setContentsMargins(0, 0, 0, 0);
  for (auto *c : children)
    l->addWidget(c);
  return w;
}
QLabel *note(QString text) {
  auto *l = new QLabel(text);
  l->setWordWrap(true);
  l->setProperty("muted", true);
  return l;
}
QWidget *scrollPage(QWidget *content) {
  auto *s = new QScrollArea;
  s->setFrameShape(QFrame::NoFrame);
  s->setWidgetResizable(true);
  s->setWidget(content);
  return s;
}
QString level(float db) {
  return db <= -99 ? QStringLiteral("−∞ dBFS")
                   : QString::number(db, 'f', 1) + " dBFS";
}
} // namespace
QJsonObject encode(const hear::Settings &s) {
  QJsonObject o;
  for (auto &f : fields)
    o[f.key] = s.*(f.value);
  for (auto &f : flags)
    o[f.key] = s.*(f.value);
  o["hum"] = s.hum;
  auto array = [](const auto &values) {
    QJsonArray a;
    for (float v : values)
      a.append(v);
    return a;
  };
  o["eq"] = array(s.eq);
  o["leftEq"] = array(s.leftEq);
  o["rightEq"] = array(s.rightEq);
  return o;
}
bool decode(const QJsonObject &o, hear::Settings &result, QString &error) {
  hear::Settings s;
  for (auto &f : fields)
    if (o.contains(f.key)) {
      auto v = o[f.key];
      double d = v.toDouble();
      if (!v.isDouble() || !std::isfinite(d) || d < f.low || d > f.high) {
        error = "Invalid setting: " + QString(f.key);
        return false;
      }
      s.*(f.value) = float(d);
    }
  for (auto &f : flags)
    if (o.contains(f.key)) {
      if (!o[f.key].isBool()) {
        error = "Invalid switch: " + QString(f.key);
        return false;
      }
      s.*(f.value) = o[f.key].toBool();
    }
  if (o.contains("hum")) {
    if (!o["hum"].isDouble() ||
        (o["hum"] != 0 && o["hum"] != 50 && o["hum"] != 60)) {
      error = "Hum filter must be 0, 50 or 60 Hz.";
      return false;
    }
    s.hum = o["hum"].toInt();
  }
  auto read = [&](QString key, auto &values) {
    if (!o.contains(key))
      return true;
    auto a = o[key].toArray();
    if (!o[key].isArray() || a.size() != hear::Bands)
      return false;
    for (int i = 0; i < hear::Bands; i++) {
      double d = a[i].toDouble();
      if (!a[i].isDouble() || !std::isfinite(d) || std::abs(d) > 12)
        return false;
      values[i] = float(d);
    }
    return true;
  };
  if (!read("eq", s.eq) || !read("leftEq", s.leftEq) ||
      !read("rightEq", s.rightEq)) {
    error = "Each EQ must contain ten values between −12 and +12 dB.";
    return false;
  }
  s.muted = false;
  result = s;
  return true;
}
class Spectrum : public QWidget {
public:
  std::array<float, hear::SpectrumBands> values{};
  Spectrum() {
    setMinimumHeight(125);
    values.fill(-100);
    setAccessibleName("Live output spectrum");
  }
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QRectF area = rect().adjusted(10, 8, -10, -25);
    p.setPen(QColor("#283943"));
    for (int i = 0; i < 4; i++) {
      float y = area.top() + i * area.height() / 3;
      p.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
    }
    float step = area.width() / values.size();
    QLinearGradient g(0, area.top(), 0, area.bottom());
    g.setColorAt(0, QColor("#abf4d2"));
    g.setColorAt(1, QColor("#297a72"));
    p.setPen(Qt::NoPen);
    p.setBrush(g);
    for (size_t i = 0; i < values.size(); i++) {
      float h = std::clamp((values[i] + 85) / 85.f, 0.f, 1.f) * area.height();
      p.drawRoundedRect(QRectF(area.left() + i * step, area.bottom() - h,
                               std::max(1.f, step - 3), h),
                        2, 2);
    }
    p.setPen(QColor("#95a8b1"));
    p.drawText(QRectF(10, height() - 22, 100, 20), "40 Hz");
    p.drawText(QRectF(width() / 2 - 40, height() - 22, 80, 20), Qt::AlignCenter,
               "1 kHz");
    p.drawText(QRectF(width() - 110, height() - 22, 100, 20), Qt::AlignRight,
               "20 kHz");
  }
};
QWidget *Window::control(QString title, float low, float high, float step,
                         QString unit, std::function<float()> get,
                         std::function<void(float)> set) {
  auto *w = new QWidget;
  auto *layout = new QVBoxLayout(w);
  layout->setContentsMargins(0, 4, 0, 4);
  layout->setSpacing(5);
  auto *label = new QLabel(title);
  auto *value = new QLabel;
  value->setAlignment(Qt::AlignRight);
  value->setMinimumWidth(75);
  value->setProperty("value", true);
  auto *slider = new QSlider(Qt::Horizontal);
  slider->setRange(int(std::lround(low / step)), int(std::lround(high / step)));
  slider->setAccessibleName(title);
  slider->setPageStep(
      std::max(1, (slider->maximum() - slider->minimum()) / 10));
  layout->addWidget(row({label, value}));
  layout->addWidget(slider);
  auto update = [slider, value, get, step, unit] {
    float v = get();
    QSignalBlocker b(slider);
    slider->setValue(int(std::lround(v / step)));
    value->setText(QString::number(v, 'f', step < 1 ? 1 : 0) + unit);
  };
  sync.push_back(update);
  update();
  connect(slider, &QSlider::valueChanged, this, [=, this](int v) {
    set(v * step);
    value->setText(QString::number(v * step, 'f', step < 1 ? 1 : 0) + unit);
    apply();
  });
  return w;
}
QWidget *Window::toggle(QString title, bool hear::Settings::*field) {
  auto *c = new QCheckBox(title);
  c->setChecked(settings.*field);
  sync.push_back([=, this] {
    QSignalBlocker b(c);
    c->setChecked(settings.*field);
  });
  connect(c, &QCheckBox::toggled, this, [=, this](bool v) {
    settings.*field = v;
    apply();
  });
  return c;
}
QWidget *Window::card(QString title, QString description,
                      QList<QWidget *> children) {
  auto *box = new QGroupBox(title);
  auto *l = new QVBoxLayout(box);
  l->setSpacing(10);
  if (!description.isEmpty())
    l->addWidget(note(description));
  for (auto *c : children) {
    l->addWidget(c);
  }
  l->addStretch();
  return box;
}
Window::Window() {
  setWindowTitle("QindaHear — Sound Amplifier");
  setWindowIcon(QIcon(":/data/qindahear.svg"));
  resize(1230, 920);
  setMinimumSize(860, 650);
  QSettings saved;
  QString error;
  auto stored = QJsonDocument::fromJson(saved.value("settings").toByteArray());
  if (stored.isObject())
    decode(stored.object(), settings, error);
  settings.muted = false;
  settings.bypass = false;
  selectedInput = saved.value("input").toString();
  selectedOutput = saved.value("output").toString();
  customPresets =
      QJsonDocument::fromJson(saved.value("presets").toByteArray()).object();
  auto *root = new QWidget;
  auto *layout = new QVBoxLayout(root);
  layout->setContentsMargins(26, 20, 26, 20);
  layout->setSpacing(15);
  setCentralWidget(root);
  auto *brand = new QLabel("Qinda<span style='color:#9ce7c5'>Hear</span>");
  brand->setStyleSheet("font-size:31px;font-weight:700;");
  auto *tagline = note("YOUR WORLD, WITH MORE CLARITY");
  tagline->setStyleSheet("font-size:10px;letter-spacing:2px;color:#91a7af;");
  auto *brandBox = new QWidget;
  auto *bl = new QVBoxLayout(brandBox);
  bl->setContentsMargins(0, 0, 0, 0);
  bl->addWidget(brand);
  bl->addWidget(tagline);
  status = new QLabel("●  READY TO LISTEN");
  status->setProperty("value", true);
  mute = new QPushButton("Mute  ·  M");
  mute->setCheckable(true);
  mute->setMinimumWidth(115);
  start = new QPushButton("Start listening");
  start->setObjectName("start");
  start->setMinimumSize(165, 44);
  auto *header = row({brandBox, status, mute, start});
  static_cast<QHBoxLayout *>(header->layout())->setStretch(0, 1);
  layout->addWidget(header);
  input = new QComboBox;
  input->setAccessibleName("Microphone");
  output = new QComboBox;
  output->setAccessibleName("Listening output");
  auto *refresh = new QPushButton("↻  Refresh");
  auto *devices = new QGroupBox("AUDIO ROUTE");
  auto *dl = new QGridLayout(devices);
  dl->addWidget(new QLabel("Microphone"), 0, 0);
  dl->addWidget(new QLabel("Listen through"), 0, 1);
  dl->addWidget(input, 1, 0);
  dl->addWidget(output, 1, 1);
  dl->addWidget(refresh, 1, 2);
  dl->setColumnStretch(0, 1);
  dl->setColumnStretch(1, 1);
  routeNote = note("Use headphones to keep amplified sound out of the "
                   "microphone. Bluetooth can add noticeable delay.");
  dl->addWidget(routeNote, 2, 0, 1, 3);
  layout->addWidget(devices);
  spectrum = new Spectrum;
  inputMeter = new QProgressBar;
  outputMeter = new QProgressBar;
  speechMeter = new QProgressBar;
  inputText = new QLabel("−∞ dBFS");
  outputText = new QLabel("−∞ dBFS");
  reductionText = new QLabel("0.0 dB compression");
  for (auto *m : {inputMeter, outputMeter, speechMeter}) {
    m->setRange(0, 100);
    m->setValue(0);
    m->setTextVisible(false);
    m->setMaximumHeight(7);
  }
  auto *met = new QWidget;
  auto *ml = new QVBoxLayout(met);
  ml->setContentsMargins(10, 0, 0, 0);
  ml->addWidget(row({new QLabel("MIC INPUT"), inputText}));
  ml->addWidget(inputMeter);
  ml->addWidget(row({new QLabel("HEADPHONE OUTPUT"), outputText}));
  ml->addWidget(outputMeter);
  ml->addWidget(row({new QLabel("SPEECH ACTIVITY"), reductionText}));
  ml->addWidget(speechMeter);
  auto *viz = row({spectrum, met});
  static_cast<QHBoxLayout *>(viz->layout())->setStretch(0, 3);
  static_cast<QHBoxLayout *>(viz->layout())->setStretch(1, 2);
  layout->addWidget(viz);
  auto *presetRow = new QWidget;
  auto *pr = new QHBoxLayout(presetRow);
  pr->setContentsMargins(0, 0, 0, 0);
  pr->addWidget(new QLabel("SOUND PROFILE"));
  presets = new QComboBox;
  presets->setMinimumWidth(210);
  pr->addWidget(presets);
  pr->addStretch();
  bypass = new QCheckBox("Compare original · B");
  pr->addWidget(bypass);
  layout->addWidget(presetRow);
  auto memberControl = [this](QString title, float low, float high, float step,
                              QString unit, float hear::Settings::*field) {
    return control(
        title, low, high, step, unit, [=, this] { return settings.*field; },
        [=, this](float v) { settings.*field = v; });
  };
  auto *tabs = new QTabWidget;
  layout->addWidget(tabs, 1);
  auto *listen = new QWidget;
  auto *ll = new QGridLayout(listen);
  ll->setContentsMargins(4, 15, 4, 4);
  ll->addWidget(
      card("01   Amplification",
           "Bring quieter details forward. Start low and raise the level "
           "gradually.",
           {memberControl("Microphone boost", -12, 36, .5, " dB",
                          &hear::Settings::inputDb),
            memberControl("Listening volume", -60, 0, .5, " dB",
                          &hear::Settings::outputDb),
            memberControl("Output peak ceiling", -30, -1, .5, " dBFS",
                          &hear::Settings::ceilingDb),
            note("The ceiling limits digital peaks. Actual loudness also "
                 "depends on your headphones and system volume.")}),
      0, 0);
  auto *hum = new QComboBox;
  hum->addItem("Off", 0);
  hum->addItem("50 Hz + harmonics", 50);
  hum->addItem("60 Hz + harmonics", 60);
  sync.push_back([=, this] {
    QSignalBlocker b(hum);
    hum->setCurrentIndex(hum->findData(settings.hum));
  });
  connect(hum, &QComboBox::currentIndexChanged, this, [=, this] {
    settings.hum = hum->currentData().toInt();
    apply();
  });
  ll->addWidget(
      card("02   Clarity",
           "RNNoise suppresses speech-background noise. Lower its strength to "
           "preserve more environmental sound.",
           {toggle("Speech noise reduction", &hear::Settings::noiseOn),
            memberControl("Noise reduction strength", 0, 100, 1, "%",
                          &hear::Settings::denoise),
            memberControl("Remove low rumble below", 20, 500, 5, " Hz",
                          &hear::Settings::highpass),
            memberControl("Soften high frequencies above", 2000, 22000, 100,
                          " Hz", &hear::Settings::lowpass),
            new QLabel("Electrical hum removal"), hum}),
      0, 1);
  ll->setColumnStretch(0, 1);
  ll->setColumnStretch(1, 1);
  tabs->addTab(scrollPage(listen), "Listening");
  auto *eqPage = new QWidget;
  auto *el = new QVBoxLayout(eqPage);
  el->addWidget(note(
      "Shape the shared sound, then fine-tune each ear independently. Filters "
      "add together. Each slider supports arrow keys and Page Up / Down."));
  auto *eqTabs = new QTabWidget;
  el->addWidget(eqTabs, 1);
  for (int group = 0; group < 3; group++) {
    auto *panel = new QWidget;
    auto *pl = new QVBoxLayout(panel);
    auto *bars = new QWidget;
    auto *barsLayout = new QHBoxLayout(bars);
    for (int i = 0; i < hear::Bands; i++) {
      auto *col = new QWidget;
      auto *cl = new QVBoxLayout(col);
      auto *v = new QLabel;
      v->setAlignment(Qt::AlignCenter);
      v->setProperty("value", true);
      auto *sl = new QSlider(Qt::Vertical);
      sl->setRange(-24, 24);
      sl->setMinimumHeight(135);
      sl->setAccessibleName(QString("%1 Hz %2 equalizer")
                                .arg(hear::Frequencies[i])
                                .arg(group == 0   ? "shared"
                                     : group == 1 ? "left"
                                                  : "right"));
      auto get = [=, this]() -> float & {
        return group == 0   ? settings.eq[i]
               : group == 1 ? settings.leftEq[i]
                            : settings.rightEq[i];
      };
      sync.push_back([=] {
        QSignalBlocker b(sl);
        sl->setValue(int(get() * 2));
        v->setText(QString::number(get(), 'f', 1));
      });
      connect(sl, &QSlider::valueChanged, this, [=, this](int n) {
        get() = n * .5f;
        v->setText(QString::number(get(), 'f', 1));
        apply();
      });
      cl->addWidget(v);
      cl->addWidget(sl, 1, Qt::AlignHCenter);
      auto *hz = new QLabel(
          hear::Frequencies[i] >= 1000
              ? QString::number(hear::Frequencies[i] / 1000, 'g', 2) + "k"
              : QString::number(hear::Frequencies[i]));
      hz->setAlignment(Qt::AlignCenter);
      cl->addWidget(hz);
      barsLayout->addWidget(col);
    }
    pl->addWidget(bars, 1);
    auto *flat = new QPushButton("Reset this EQ to flat");
    connect(flat, &QPushButton::clicked, this, [=, this] {
      (group == 0   ? settings.eq
       : group == 1 ? settings.leftEq
                    : settings.rightEq)
          .fill(0);
      syncControls();
      apply();
    });
    pl->addWidget(flat, 0, Qt::AlignRight);
    eqTabs->addTab(panel, group == 0   ? "Shared · 10 bands"
                          : group == 1 ? "Left ear"
                                       : "Right ear");
  }
  el->addWidget(row({memberControl("Left ear trim", -30, 6, .5, " dB",
                                   &hear::Settings::leftDb),
                     memberControl("Right ear trim", -30, 6, .5, " dB",
                                   &hear::Settings::rightDb)}));
  tabs->addTab(scrollPage(eqPage), "Equalizer & ears");
  auto *dynamics = new QWidget;
  auto *dy = new QGridLayout(dynamics);
  dy->addWidget(
      card(
          "Compression", "Reduce the gap between quiet and loud sounds.",
          {toggle("Enable compressor", &hear::Settings::compressorOn),
           memberControl("Threshold", -60, 0, .5, " dB",
                         &hear::Settings::thresholdDb),
           memberControl("Ratio", 1, 12, .1, ":1", &hear::Settings::ratio),
           memberControl("Attack", 1, 100, 1, " ms", &hear::Settings::attackMs),
           memberControl("Release", 30, 1500, 10, " ms",
                         &hear::Settings::releaseMs),
           memberControl("Makeup gain", 0, 18, .5, " dB",
                         &hear::Settings::makeupDb)}),
      0, 0, 2, 1);
  dy->addWidget(card("Quiet-sound boost",
                     "Slowly add gain to quieter signals. Silence does not "
                     "trigger more gain.",
                     {toggle("Automatic gain", &hear::Settings::agcOn),
                      memberControl("Target level", -45, -12, .5, " dB",
                                    &hear::Settings::agcTarget),
                      memberControl("Maximum extra gain", 0, 24, .5, " dB",
                                    &hear::Settings::agcMax)}),
                0, 1);
  dy->addWidget(card("Noise gate",
                     "Turn down low-level sound between words. Leave off when "
                     "listening for quiet environmental details.",
                     {toggle("Enable soft gate", &hear::Settings::gateOn),
                      memberControl("Gate threshold", -90, -20, .5, " dB",
                                    &hear::Settings::gateDb),
                      memberControl("Maximum attenuation", 0, 60, 1, " dB",
                                    &hear::Settings::gateRange)}),
                1, 1);
  dy->setColumnStretch(0, 1);
  dy->setColumnStretch(1, 1);
  tabs->addTab(scrollPage(dynamics), "Dynamics");
  auto *profiles = new QWidget;
  auto *pp = new QVBoxLayout(profiles);
  pp->setSpacing(18);
  auto *save = new QPushButton("Save current as preset…");
  auto *remove = new QPushButton("Delete selected custom preset");
  auto *exportButton = new QPushButton("Export settings…");
  auto *importButton = new QPushButton("Import settings…");
  pp->addWidget(card("Make it yours",
                     "Presets include processing and per-ear settings. Device "
                     "choices stay with this computer.",
                     {row({save, remove}), row({exportButton, importButton})}));
  auto *help = new QLabel(
      "<b>Quick start</b><br>1. Choose the Razer Seiren Mini and your "
      "headphones.<br>2. Start listening, then slowly raise Listening "
      "volume.<br>3. Try Speech focus for conversation or Natural surroundings "
      "for environmental detail.<br><br><b>Keyboard</b> &nbsp; Ctrl+Space: "
      "start / "
      "stop &nbsp; · &nbsp; M: mute &nbsp; · &nbsp; B: compare original &nbsp; "
      "· &nbsp; Esc: stop<br><br><b>Compare original</b> bypasses boost, "
      "filters, EQ, noise reduction, gate and compression. Listening volume, "
      "ear trims and the output ceiling remain active.<br><br><b>Latency</b> "
      "Wired headphones usually give more immediate sound. Bluetooth "
      "headphones may introduce substantial delay. Increase the audio buffer "
      "if you hear gaps.<br><br><b>Privacy</b> Processing stays on this "
      "computer. QindaHear does not record audio, upload audio, or change your "
      "system's default input or output.");
  help->setWordWrap(true);
  pp->addWidget(help);
  pp->addStretch();
  tabs->addTab(scrollPage(profiles), "Presets & guide");
  latency = new QComboBox;
  latency->addItem("20 ms · responsive", 20);
  latency->addItem("40 ms · balanced", 40);
  latency->addItem("80 ms · resilient", 80);
  latency->setCurrentIndex(std::clamp(saved.value("latency", 0).toInt(), 0, 2));
  latencyText = note("48 kHz · mono in / stereo out · monitoring stopped");
  auto *footer = row({new QLabel("Output buffer"), latency, latencyText});
  static_cast<QHBoxLayout *>(footer->layout())->setStretch(2, 1);
  layout->addWidget(footer);
  setStyleSheet(R"(
      QMainWindow,QWidget { background:#101a20; color:#e4edf0; font-size:13px; }
      QGroupBox { border:1px solid #2b3c45; border-radius:10px; margin-top:11px; padding:16px 14px 10px; background:#16232b; font-weight:600; }
      QGroupBox::title { subcontrol-origin:margin; left:15px; padding:0 5px; color:#a5e6cf; }
      QGroupBox QWidget { background:transparent; }
      QLabel[muted="true"] { color:#93a8b2; font-weight:400; font-size:12px; }
      QLabel[value="true"] { color:#a5e6cf; font-weight:600; }
      QComboBox,QPushButton { border:1px solid #344a56; border-radius:6px; padding:8px 12px; background:#1c2e38; }
      QComboBox { padding-right:24px; } QComboBox::drop-down { border:0; width:22px; }
      QPushButton:hover { background:#29434c; border-color:#709c99; }
      QPushButton:checked { background:#804738; color:#fff1d3; }
      QPushButton#start { background:#a4e8c9; color:#102a26; font-weight:700; border:0; }
      QPushButton:disabled,QComboBox:disabled { color:#65777e; background:#18252c; }
      QTabWidget::pane { border:1px solid #2a3c46; border-radius:7px; padding:6px; }
      QTabBar::tab { padding:11px 20px; color:#92a7b0; border-bottom:2px solid transparent; }
      QTabBar::tab:selected { color:#b2f0d5; border-bottom:2px solid #a4e8c9; background:#1c3038; }
      QSlider::groove:horizontal { height:5px; border-radius:2px; background:#30444e; }
      QSlider::sub-page:horizontal { background:#6db99f; border-radius:2px; }
      QSlider::handle:horizontal { width:14px; margin:-5px 0; background:#b3f4d6; border-radius:7px; }
      QSlider::groove:vertical { width:5px; background:#30444e; border-radius:2px; }
      QSlider::handle:vertical { height:14px; margin:0 -5px; background:#b3f4d6; border-radius:7px; }
      QCheckBox { spacing:8px; padding:5px 0; } QCheckBox::indicator { width:17px; height:17px; }
      QCheckBox::indicator:unchecked { background:#263d48; border:1px solid #536e79; border-radius:4px; }
      QCheckBox::indicator:checked { background:#9be5c5; border:1px solid #a4e8c9; border-radius:4px; image:url(none); }
      QProgressBar { border:0; border-radius:3px; background:#30424b; } QProgressBar::chunk { background:#8edbbd; border-radius:3px; }
      QScrollArea { border:0; } QScrollBar:vertical { width:10px; background:#15232a; } QScrollBar::handle:vertical { background:#36525c; min-height:24px; border-radius:4px; }
      QToolTip { background:#263d48; color:white; border:1px solid #5a817e; padding:5px; }
    )");
  connect(refresh, &QPushButton::clicked, this, &Window::refreshDevices);
  connect(start, &QPushButton::clicked, this, &Window::toggleAudio);
  connect(mute, &QPushButton::toggled, this, [this](bool v) {
    settings.muted = v;
    mute->setText(v ? "Unmute · M" : "Mute · M");
    apply();
  });
  connect(bypass, &QCheckBox::toggled, this, [this](bool v) {
    settings.bypass = v;
    apply();
  });
  connect(input, &QComboBox::currentIndexChanged, this,
          [this] { selectedInput = input->currentData().toString(); });
  connect(output, &QComboBox::currentIndexChanged, this,
          [this] { selectedOutput = output->currentData().toString(); });
  connect(presets, &QComboBox::activated, this, [this] { loadPreset(); });
  connect(&audio, &Audio::ready, this, [this] {
    status->setText("●  LISTENING");
    start->setText("Stop listening");
  });
  connect(&audio, &Audio::failed, this, [this](QString text) {
    stopped();
    status->setText("●  STOPPED");
    QMessageBox::warning(this, "Monitoring stopped", text);
  });
  connect(&audio, &QThread::finished, this, [this] {
    if (active)
      stopped();
  });
  connect(save, &QPushButton::clicked, this, [this] {
    bool ok = false;
    QString name = QInputDialog::getText(this, "Save preset", "Preset name",
                                         QLineEdit::Normal, QString(), &ok)
                       .trimmed();
    if (!ok || name.isEmpty())
      return;
    if (name.size() > 80) {
      QMessageBox::warning(this, "Preset name", "Use 80 characters or fewer.");
      return;
    }
    customPresets[name] = encode(settings);
    rebuildPresets();
    presets->setCurrentIndex(presets->findData("custom:" + name));
    saveState();
  });
  connect(remove, &QPushButton::clicked, this, [this] {
    QString key = presets->currentData().toString();
    if (!key.startsWith("custom:"))
      return;
    customPresets.remove(key.mid(7));
    rebuildPresets();
    saveState();
  });
  connect(exportButton, &QPushButton::clicked, this, [this] {
    QString path = QFileDialog::getSaveFileName(
        this, "Export QindaHear settings", "QindaHear.json", "JSON (*.json)");
    if (path.isEmpty())
      return;
    QSaveFile f(path);
    QJsonObject o{{"format", "QindaHear"},
                  {"version", 1},
                  {"settings", encode(settings)}};
    QByteArray bytes = QJsonDocument(o).toJson();
    if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() ||
        !f.commit())
      QMessageBox::warning(this, "Export failed", f.errorString());
  });
  connect(importButton, &QPushButton::clicked, this, [this] {
    QString path = QFileDialog::getOpenFileName(
        this, "Import QindaHear settings", QString(), "JSON (*.json)");
    if (path.isEmpty())
      return;
    QFile f(path);
    QString error;
    hear::Settings s;
    if (!f.open(QIODevice::ReadOnly) || f.size() > 1024 * 1024) {
      QMessageBox::warning(this, "Import failed",
                           "Cannot read the file, or file exceeds 1 MiB.");
      return;
    }
    auto o = QJsonDocument::fromJson(f.readAll()).object();
    if (o["format"] != "QindaHear" || o["version"] != 1 ||
        !o["settings"].isObject() ||
        !decode(o["settings"].toObject(), s, error)) {
      QMessageBox::warning(
          this, "Import failed",
          error.isEmpty() ? "Not a supported QindaHear settings file." : error);
      return;
    }
    s.muted = settings.muted;
    settings = s;
    syncControls();
    apply();
  });
  auto shortcut = [this](QKeySequence key, std::function<void()> fn) {
    auto *s = new QShortcut(key, this);
    connect(s, &QShortcut::activated, this, fn);
  };
  shortcut(QKeySequence(Qt::CTRL | Qt::Key_Space), [this] { toggleAudio(); });
  shortcut(Qt::Key_M, [this] { mute->toggle(); });
  shortcut(Qt::Key_B, [this] { bypass->toggle(); });
  shortcut(Qt::Key_Escape, [this] {
    audio.stop();
    stopped();
  });
  rebuildPresets();
  syncControls();
  apply();
  if (!qApp->arguments().contains("--self-test"))
    refreshDevices();
  auto *timer = new QTimer(this);
  connect(timer, &QTimer::timeout, this, &Window::updateMeters);
  timer->start(50);
}
Window::~Window() {
  audio.stop();
  if (!qApp->arguments().contains("--self-test") &&
      !qApp->arguments().contains("--snapshot"))
    saveState();
}
void Window::apply() { audio.setSettings(settings); }
void Window::syncControls() {
  for (auto &f : sync)
    f();
  QSignalBlocker b(bypass);
  bypass->setChecked(settings.bypass);
}
void Window::saveState() {
  QSettings s;
  s.setValue("settings",
             QJsonDocument(encode(settings)).toJson(QJsonDocument::Compact));
  s.setValue("presets",
             QJsonDocument(customPresets).toJson(QJsonDocument::Compact));
  s.setValue("input", selectedInput);
  s.setValue("output", selectedOutput);
  s.setValue("latency", latency->currentIndex());
}
void Window::refreshDevices() {
  if (active)
    return;
  deviceList = Audio::devices();
  QSignalBlocker bi(input), bo(output);
  input->clear();
  output->clear();
  for (auto &d : deviceList.inputs)
    input->addItem(d.label, d.name);
  for (auto &d : deviceList.outputs)
    output->addItem(d.label, d.name);
  int in = input->findData(selectedInput),
      out = output->findData(selectedOutput);
  if (in < 0)
    for (int i = 0; i < deviceList.inputs.size(); i++)
      if (deviceList.inputs[i].name.contains("Razer", Qt::CaseInsensitive)) {
        in = i;
        break;
      }
  if (out < 0)
    for (int i = 0; i < deviceList.outputs.size(); i++)
      if (deviceList.outputs[i].headphone) {
        out = i;
        break;
      }
  input->setCurrentIndex(in);
  output->setCurrentIndex(out);
  selectedInput = input->currentData().toString();
  selectedOutput = output->currentData().toString();
  if (!deviceList.error.isEmpty())
    status->setText(deviceList.error);
  else if (in < 0 || out < 0)
    status->setText("Choose a microphone and output");
}
void Window::toggleAudio() {
  if (active) {
    audio.stop();
    stopped();
    return;
  }
  if (selectedInput.isEmpty() || selectedOutput.isEmpty()) {
    QMessageBox::information(
        this, "Choose audio devices",
        "Select a microphone and a headphone output first.");
    return;
  }
  active = true;
  input->setEnabled(false);
  output->setEnabled(false);
  latency->setEnabled(false);
  status->setText("●  CONNECTING…");
  start->setText("Stop listening");
  audio.setSettings(settings);
  audio.startAudio(selectedInput, selectedOutput,
                   latency->currentData().toInt());
}
void Window::stopped() {
  active = false;
  input->setEnabled(true);
  output->setEnabled(true);
  latency->setEnabled(true);
  start->setText("Start listening");
  status->setText("●  READY TO LISTEN");
  latencyText->setText("48 kHz · mono in / stereo out · monitoring stopped");
  spectrum->values.fill(-100);
  spectrum->update();
  inputMeter->setValue(0);
  outputMeter->setValue(0);
  speechMeter->setValue(0);
  inputText->setText("−∞ dBFS");
  outputText->setText("−∞ dBFS");
}
void Window::updateMeters() {
  if (!active)
    return;
  auto s = audio.stats();
  inputText->setText(level(s.dsp.inputDb));
  outputText->setText(level(s.dsp.outputDb));
  inputMeter->setValue(
      int(std::clamp((s.dsp.inputDb + 80) / 80 * 100, 0.f, 100.f)));
  outputMeter->setValue(
      int(std::clamp((s.dsp.outputDb + 80) / 80 * 100, 0.f, 100.f)));
  speechMeter->setValue(int(s.dsp.speech * 100));
  reductionText->setText(QString::number(s.dsp.reductionDb, 'f', 1) +
                         " dB compression");
  for (int i = 0; i < hear::SpectrumBands; i++) {
    spectrum->values[i] = std::max(s.dsp.spectrum[i], spectrum->values[i] - 2);
  }
  spectrum->update();
  latencyText->setText(
      QString("48 kHz · %1 · gaps %2 · queue resets %3 · auto +%4 dB")
          .arg(s.latencyKnown
                   ? QString("~%1 ms path estimate").arg(s.latencyMs, 0, 'f', 0)
                   : "measuring latency")
          .arg(s.underruns)
          .arg(s.dropped)
          .arg(s.dsp.autoGainDb, 0, 'f', 1));
  if (settings.muted)
    status->setText("●  MUTED");
  else if (s.dsp.frames)
    status->setText(settings.bypass ? "●  ORIGINAL" : "●  LISTENING");
}
void Window::rebuildPresets() {
  QSignalBlocker b(presets);
  presets->clear();
  presets->addItem("Current settings", "current");
  for (auto name : {"Balanced listening", "Speech focus",
                    "Natural surroundings", "Soft & comfortable"})
    presets->addItem(name, QString("factory:") + name);
  for (auto it = customPresets.begin(); it != customPresets.end(); ++it)
    presets->addItem(it.key() + " · saved", "custom:" + it.key());
}
void Window::loadPreset() {
  QString key = presets->currentData().toString();
  if (key == "current")
    return;
  hear::Settings s;
  if (key.startsWith("custom:")) {
    QString error;
    if (!decode(customPresets[key.mid(7)].toObject(), s, error)) {
      QMessageBox::warning(this, "Preset failed", error);
      return;
    }
  } else if (key.endsWith("Speech focus")) {
    s.inputDb = 18;
    s.denoise = 90;
    s.highpass = 150;
    s.lowpass = 8000;
    s.eq = {-6, -4, -2, 0, 2, 4, 3, 1, -2, -4};
    s.agcOn = true;
    s.agcMax = 9;
  } else if (key.endsWith("Natural surroundings")) {
    s.noiseOn = false;
    s.inputDb = 9;
    s.highpass = 35;
    s.lowpass = 20000;
    s.ratio = 1.5;
    s.thresholdDb = -18;
  } else if (key.endsWith("Soft & comfortable")) {
    s.inputDb = 9;
    s.outputDb = -24;
    s.ceilingDb = -12;
    s.thresholdDb = -35;
    s.ratio = 6;
    s.lowpass = 7000;
    s.eq = {0, 0, 0, 0, 0, -1, -3, -5, -6, -6};
  }
  s.muted = settings.muted;
  settings = s;
  syncControls();
  apply();
}
bool Window::selfTest() {
  QString error;
  hear::Settings decoded;
  auto o = encode(settings);
  if (!decode(o, decoded, error) || encode(decoded) != o)
    return false;
  o["ratio"] = 0;
  if (decode(o, decoded, error))
    return false;
  o = encode(settings);
  o["eq"] = QJsonArray{1, 2};
  if (decode(o, decoded, error))
    return false;
  o = encode(settings);
  o["hum"] = 55;
  if (decode(o, decoded, error))
    return false;
  for (int i = 1; i < 5; i++) {
    presets->setCurrentIndex(i);
    loadPreset();
    if (!decode(encode(settings), decoded, error))
      return false;
  }
  return sync.size() >= 50 && !active;
}
