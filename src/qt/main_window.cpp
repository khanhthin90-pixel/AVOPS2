#include "main_window.hpp"
#include <QApplication>
#include <QAudioDevice>
#include <QDateTime>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMediaDevices>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QStackedWidget>
#include <QStatusBar>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>
#include <fstream>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <xinput.h>
#else
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace {
std::filesystem::path fs_path(const QString& s) {
#ifdef _WIN32
    return std::filesystem::path(s.toStdWString());
#else
    return std::filesystem::path(s.toStdString());
#endif
}
// Processor time used by this process so far, in seconds, and the memory it holds now, in MB
void process_usage(double& cpu_s, double& mb) {
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
        auto seconds = [](const FILETIME& t) { return ((ULONGLONG)t.dwHighDateTime << 32 | t.dwLowDateTime) / 1e7; };
        cpu_s = seconds(kernel) + seconds(user);
    }
    PROCESS_MEMORY_COUNTERS memory{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof memory)) mb = memory.WorkingSetSize / 1048576.0;
#else
    rusage u{};
    if (!getrusage(RUSAGE_SELF, &u)) cpu_s = u.ru_utime.tv_sec + u.ru_stime.tv_sec + (u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1e6;
    long size = 0, resident = 0;
    std::ifstream("/proc/self/statm") >> size >> resident;
    mb = resident * (double)sysconf(_SC_PAGESIZE) / 1048576.0;
#endif
}
struct KeyMap { int key; int pad; };
const KeyMap KEYS[] = {
    {Qt::Key_Up, 0x10}, {Qt::Key_Right, 0x20}, {Qt::Key_Down, 0x40}, {Qt::Key_Left, 0x80},
    {Qt::Key_Z, 0x4000}, {Qt::Key_X, 0x2000}, {Qt::Key_A, 0x8000}, {Qt::Key_S, 0x1000},
    {Qt::Key_Q, 0x400}, {Qt::Key_W, 0x800}, {Qt::Key_E, 0x100}, {Qt::Key_R, 0x200},
    {Qt::Key_Return, 0x8}, {Qt::Key_Backspace, 0x1}, {Qt::Key_C, 0x2}, {Qt::Key_V, 0x4}};
constexpr int NUMPAD = 0x40000000;   // tells numpad digits from the top row
}

// ---------------- widgets ----------------
void VideoWidget::show_frame(const std::vector<ps2::u32>& pixels, int w, int h) {
    if (w <= 0 || h <= 0 || pixels.size() < (size_t)w * h) return;
    img = QImage(reinterpret_cast<const uchar*>(pixels.data()), w, h, w * 4, QImage::Format_RGB32).copy();
    update();
}
void VideoWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), Qt::black);
    if (!img.isNull()) {
        int w = width(), h = height();
        if (w * 3 > h * 4) w = h * 4 / 3; else h = w * 3 / 4;
        p.drawImage(QRect((width() - w) / 2, (height() - h) / 2, w, h), img);
    }
    if (osd && !osd_lines.isEmpty()) draw_osd(p);
}
void VideoWidget::add_frame_times(const std::vector<float>& ms) {
    times.insert(times.end(), ms.begin(), ms.end());
    if (times.size() > GRAPH_FRAMES) times.erase(times.begin(), times.end() - GRAPH_FRAMES);
}
float VideoWidget::worst_ms() const { return times.empty() ? 0 : *std::max_element(times.begin(), times.end()); }
void VideoWidget::draw_osd(QPainter& p) {
    QFont font(QStringLiteral("Consolas"));
    font.setStyleHint(QFont::Monospace);
    font.setPixelSize(std::clamp(height() / 48, 12, 18));
    p.setFont(font);
    const QFontMetrics fm(font);
    constexpr int MARGIN = 10, PAD = 8;
    const int line = fm.height(), graph = line * 2;
    int text = fm.horizontalAdvance(QString(32, QChar('0')));   // a fixed minimum, so the box does not breathe
    for (const QString& s : osd_lines) text = std::max(text, fm.horizontalAdvance(s));
    const QRect box(MARGIN, MARGIN, text + 2 * PAD, (int)osd_lines.size() * line + graph + 3 * PAD);
    p.fillRect(box, QColor(0, 0, 0, 175));
    for (int i = 0; i < osd_lines.size(); i++) {
        font.setBold(i == 0);
        p.setFont(font);
        p.setPen(i == 0 ? osd_first : QColor(235, 235, 235));
        p.drawText(box.left() + PAD, box.top() + PAD + i * line + fm.ascent(), osd_lines[i]);
    }
    // one bar per frame; the dashed line is the time a frame may take at full speed
    const QRectF g(box.left() + PAD, box.bottom() + 1 - PAD - graph, box.width() - 2 * PAD, graph);
    const float budget = 1000.0f / 60, top = std::max(2 * budget, worst_ms());
    const double step = g.width() / GRAPH_FRAMES;
    for (size_t i = 0; i < times.size(); i++) {
        const double h = std::max(1.0, (double)(times[i] / top) * g.height());
        p.fillRect(QRectF(g.left() + (GRAPH_FRAMES - times.size() + i) * step, g.bottom() - h, step, h),
                   times[i] > budget ? QColor(248, 113, 113) : QColor(74, 222, 128));
    }
    p.setPen(QPen(QColor(255, 255, 255, 140), 1, Qt::DashLine));
    const double y = g.bottom() - (double)(budget / top) * g.height();
    p.drawLine(QPointF(g.left(), y), QPointF(g.right(), y));
}

Graph::Graph(const QString& t, const QString& u, QWidget* parent) : QWidget(parent), title(t), unit(u) { setMinimumHeight(110); }
void Graph::push(double v) {
    values.push_back(v);
    if (values.size() > 120) values.erase(values.begin());
    update();
}
void Graph::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), palette().base());
    double top = 1;
    for (double v : values) top = std::max(top, v);
    p.setPen(palette().text().color());
    p.drawText(8, 16, values.empty() ? title + QStringLiteral(": no data yet")
                                     : QString("%1: %2 %3   (peak %4)").arg(title).arg(values.back(), 0, 'f', 1).arg(unit).arg(top, 0, 'f', 1));
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(palette().highlight().color(), 2));
    const double step = (width() - 16) / 119.0;
    for (size_t i = 1; i < values.size(); i++) {
        auto at = [&](size_t k) { return QPointF(8 + k * step, height() - 8 - values[k] / top * (height() - 32)); };
        p.drawLine(at(i - 1), at(i));
    }
}

// ---------------- audio ----------------
AudioOutput::~AudioOutput() { if (sink) sink->stop(); }
bool AudioOutput::open() {
    QAudioFormat f;
    f.setSampleRate(48000); f.setChannelCount(2); f.setSampleFormat(QAudioFormat::Int16);
    const QAudioDevice dev = QMediaDevices::defaultAudioOutput();
    if (dev.isNull() || !dev.isFormatSupported(f)) return false;
    sink = std::make_unique<QAudioSink>(dev, f);
    sink->setBufferSize(48000 * 4 * 130 / 1000);
    device = sink->start();
    return device != nullptr;
}
void AudioOutput::stop() {
    pending.clear();
    stretch.clear();
    if (!sink) return;
    sink->stop();
    device = sink->start();
}
void AudioOutput::push(const std::vector<ps2::s16>& pcm) {
    if (!device) return;
    stretch.push(pcm.data(), pcm.size());
    // make only as much as the device can take now; slow emulation is stretched, not padded with silence
    std::vector<ps2::s16> out;
    while (pending.size() + (qsizetype)out.size() * 2 < sink->bytesFree() && stretch.pull(out)) {}
    pending.append(reinterpret_cast<const char*>(out.data()), (qsizetype)(out.size() * 2));
    const qsizetype n = std::min<qsizetype>(pending.size(), sink->bytesFree()) & ~qsizetype(3);
    if (n > 0) {
        const qint64 wrote = device->write(pending.constData(), n);
        if (wrote > 0) pending.remove(0, (qsizetype)wrote);
    }
}

// ---------------- main window ----------------
MainWindow::MainWindow() {
    exe_dir = QApplication::applicationDirPath();
    QDir::setCurrent(exe_dir);   // the core writes its reports into the current folder
    setWindowTitle("AVOPS2");
    resize(1100, 780);
    setAcceptDrops(true);
    build_pages();
    build_actions();
    state_label = new QLabel;
    statusBar()->addWidget(state_label, 1);
    qApp->installEventFilter(this);
    if (!audio.open()) extra_log += "[UI] khong mo duoc thiet bi am thanh\n";
    QSettings ini(exe_dir + "/avops2.ini", QSettings::IniFormat);
    sound_on = ini.value("emu/sound", 1).toInt() != 0;
    auto* sound = toggle(QStringLiteral("Sound"), QKeySequence("Ctrl+M"), sound_on, [this](bool on) {
        sound_on = on;
        if (!on) audio.stop();
        QSettings(exe_dir + "/avops2.ini", QSettings::IniFormat).setValue("emu/sound", on ? 1 : 0);
    });
    menuBar()->actions().at(1)->menu()->addAction(sound);
    const bool overlay = ini.value("view/osd", 1).toInt() != 0;
    video->set_osd(overlay);
    menuBar()->actions().at(2)->menu()->addAction(toggle(QStringLiteral("Performance OSD"), QKeySequence("F1"), overlay, [this](bool on) {
        video->set_osd(on);
        QSettings(exe_dir + "/avops2.ini", QSettings::IniFormat).setValue("view/osd", on ? 1 : 0);
    }));
    usage_clock.start();
    auto* timer = new QTimer(this);
    timer->setTimerType(Qt::PreciseTimer);
    connect(timer, &QTimer::timeout, this, [this] { poll(); });
    timer->start(5);
    status_clock.start();
    QTimer::singleShot(0, this, [this] { find_bios(); });
}

void MainWindow::build_pages() {
    auto* central = new QWidget;
    auto* row = new QHBoxLayout(central);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);
    sidebar = new QListWidget;
    sidebar->setObjectName("sidebar");
    sidebar->setFixedWidth(170);
    sidebar->setFocusPolicy(Qt::NoFocus);
    sidebar->addItems({"Dashboard", QStringLiteral("Game screen"), "Performance Monitor", "Debug Console", QStringLiteral("Settings")});
    for (int i = 0; i < sidebar->count(); i++) sidebar->item(i)->setSizeHint(QSize(0, 40));
    pages = new QStackedWidget;
    row->addWidget(sidebar);
    row->addWidget(pages, 1);
    setCentralWidget(central);

    auto* dash = new QWidget;
    auto* dl = new QVBoxLayout(dash);
    dashboard = new QLabel;
    dashboard->setTextInteractionFlags(Qt::TextSelectableByMouse);
    dl->addWidget(dashboard);
    auto button = [&](const QString& text, auto fn) {
        auto* b = new QPushButton(text);
        b->setFocusPolicy(Qt::NoFocus);
        connect(b, &QPushButton::clicked, this, fn);
        dl->addWidget(b, 0, Qt::AlignLeft);
    };
    button(QStringLiteral("Open game disc..."), [this] { choose_disc(); });
    button(QStringLiteral("Select BIOS..."), [this] { choose_bios(); });
    dl->addStretch();
    pages->addWidget(dash);

    video = new VideoWidget;
    video->setFocusPolicy(Qt::StrongFocus);
    pages->addWidget(video);

    auto* perf = new QWidget;
    auto* pl = new QVBoxLayout(perf);
    fps_graph = new Graph("FPS", QStringLiteral("frames/s"));
    time_graph = new Graph(QStringLiteral("Time per frame"), "ms");
    gs_graph = new Graph(QStringLiteral("GS (emulation thread)"), "%");
    vu_graph = new Graph("VU", "%");
    for (Graph* g : {fps_graph, time_graph, gs_graph, vu_graph}) pl->addWidget(g);
    pages->addWidget(perf);

    log_view = new QPlainTextEdit;
    log_view->setReadOnly(true);
    log_view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    pages->addWidget(log_view);

    pages->addWidget(new QWidget);   // Settings, filled in build_actions
    connect(sidebar, &QListWidget::currentRowChanged, this, [this](int i) {
        pages->setCurrentIndex(i);
        keys.clear();
        if (i == Game) video->setFocus();
    });
    sidebar->setCurrentRow(Dashboard);
}

QAction* MainWindow::toggle(const QString& text, const QKeySequence& key, bool on, std::function<void(bool)> fn) {
    auto* a = new QAction(text, this);
    a->setCheckable(true);
    a->setChecked(on);
    a->setShortcut(key);
    addAction(a);   // shortcuts keep working while the menu bar is hidden
    connect(a, &QAction::toggled, this, fn);
    // the same switch on the settings page
    auto* page = pages->widget(Settings);
    if (!page->layout()) { auto* l = new QVBoxLayout(page); l->addStretch(); }
    auto* b = new QPushButton;
    b->setCheckable(true);
    b->setFocusPolicy(Qt::NoFocus);
    auto label = [b, text, key](bool v) {
        b->setChecked(v);
        b->setText(text + (v ? QStringLiteral(": ON") : QStringLiteral(": OFF")) + (key.isEmpty() ? QString() : "   [" + key.toString() + "]"));
    };
    label(on);
    connect(a, &QAction::toggled, b, label);
    connect(b, &QPushButton::clicked, a, &QAction::setChecked);
    auto* l = static_cast<QVBoxLayout*>(page->layout());
    l->insertWidget(l->count() - 1, b);
    return a;
}

void MainWindow::build_actions() {
    auto add = [this](QMenu* m, const QString& text, const QKeySequence& key, auto fn) {
        QAction* a = m->addAction(text);
        a->setShortcut(key);
        addAction(a);
        connect(a, &QAction::triggered, this, fn);
        return a;
    };
    QMenu* file = menuBar()->addMenu(QStringLiteral("&File"));
    add(file, QStringLiteral("Open game disc..."), QKeySequence("Ctrl+O"), [this] { choose_disc(); });
    add(file, QStringLiteral("Eject disc"), {}, [this] { session.eject_disc(); disc_name.clear(); audio.stop(); });
    add(file, QStringLiteral("Select BIOS..."), {}, [this] { choose_bios(); });
    add(file, QStringLiteral("Exit"), {}, [this] { close(); });

    QMenu* emu = menuBar()->addMenu(QStringLiteral("&Emulation"));
    add(emu, QStringLiteral("Reset"), QKeySequence("F5"), [this] { reset_machine(); });
    act_pause = toggle(QStringLiteral("Pause"), QKeySequence("F2"), false, [this](bool on) { session.set_paused(on); });
    emu->addAction(act_pause);
    emu->addAction(toggle(QStringLiteral("Speed limit"), QKeySequence("F4"), true, [this](bool on) { session.set_limiter(on); }));
    emu->addAction(toggle(QStringLiteral("Fast boot disc"), {}, true, [this](bool on) { session.set_fast_boot(on); }));
    emu->addAction(toggle("JIT EE", QKeySequence("F8"), true, [this](bool on) { session.set_ee_jit(on); }));
    emu->addAction(toggle("JIT VU1", QKeySequence("Shift+F8"), true, [this](bool on) { session.set_vu_jit(on); }));
    emu->addAction(toggle("Flag hack VU1", QKeySequence("F7"), true, [this](bool on) { session.set_vu_flag_hack(on); }));
    emu->addAction(toggle(QStringLiteral("Skip videos"), {}, false, [this](bool on) { session.set_skip_fmv(on); }));
    act_gs = add(emu, QStringLiteral("Change GS threads (now: 0)"), QKeySequence("F6"), [this] { next_gs_threads(); });

    QMenu* view = menuBar()->addMenu(QStringLiteral("&View"));
    add(view, "Debug Console", QKeySequence("F3"), [this] { sidebar->setCurrentRow(sidebar->currentRow() == Console ? Game : Console); });
    act_full = add(view, QStringLiteral("Full screen"), QKeySequence("F11"), [this] { toggle_fullscreen(); });
    add(view, QStringLiteral("Screenshot"), QKeySequence("F12"), [this] { save_screenshot(video->image()); });
    add(view, QStringLiteral("Capture GS state of this frame"), QKeySequence("F9"), [this] { session.capture_gs(); });

    QMenu* help = menuBar()->addMenu(QStringLiteral("&Help"));
    add(help, QStringLiteral("BIOS information"), {}, [this] { show_bios_info(); });
    add(help, QStringLiteral("Controls"), {}, [this] {
        QMessageBox::information(this, QStringLiteral("Controls"), QStringLiteral(
            "Arrow keys: D-pad\nZ: Cross   X: Circle\nA: Square  S: Triangle\nQ/W: L1/R1  E/R: L2/R2\nEnter: Start  Backspace: Select\n"
            "I J K L: left stick   Numpad 8 4 5 6: right stick\nC: L3   V: R3\nF1: performance OSD on/off\nXInput gamepad (Windows).\nGame keys work only on the Game screen page."));
    });
}

// ---------------- BIOS and disc ----------------
bool MainWindow::set_bios(const QString& path) {
    if (path.isEmpty() || !session.load_bios(fs_path(path))) return false;
    QSettings(exe_dir + "/avops2.ini", QSettings::IniFormat).setValue("emu/bios", path);
    audio.stop();
    act_pause->setChecked(false);
    return true;
}
void MainWindow::find_bios() {
    if (session.status().have_bios) return;
    if (set_bios(QSettings(exe_dir + "/avops2.ini", QSettings::IniFormat).value("emu/bios").toString())) return;
    for (const QFileInfo& f : QDir(exe_dir).entryInfoList(QDir::Files))
        if (f.size() == 4 << 20 && set_bios(f.absoluteFilePath())) return;
}
void MainWindow::choose_bios() {
    const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("Select PS2 BIOS (4 MB)"), {}, "BIOS PS2 (*.bin *.rom)");
    if (!f.isEmpty() && !set_bios(f)) QMessageBox::warning(this, "AVOPS2", QStringLiteral("This file is not a 4 MB PS2 BIOS."));
}
void MainWindow::choose_disc() {
    const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("Open PS2 game disc"), {}, QStringLiteral("PS2 disc (*.iso *.bin *.cue)"));
    if (!f.isEmpty()) open_disc(f);
}
void MainWindow::open_disc(const QString& path) {
    if (!session.status().have_bios) {
        QMessageBox::information(this, "AVOPS2", QStringLiteral("Select a BIOS first."));
        return;
    }
    std::string error;
    const bool ok = session.insert_disc(fs_path(path), error);
    disc_name = ok ? QFileInfo(path).fileName() : QString();
    audio.stop();
    act_pause->setChecked(false);
    if (ok) sidebar->setCurrentRow(Game);
    else QMessageBox::warning(this, QStringLiteral("Cannot open the disc"), QString::fromStdString(error));
}
void MainWindow::reset_machine() {
    if (!session.status().have_bios) return;
    session.reset();
    audio.stop();
    extra_log.clear();
    act_pause->setChecked(false);
}
void MainWindow::show_bios_info() {
    if (!session.status().have_bios) return;
    std::string text;
    session.call([&](ps2::System& s) {
        text = "\n--- ROMDIR, ROMVER " + s.romver() + " ---\n";
        for (const auto& e : s.romdir()) {
            char line[96];
            std::snprintf(line, sizeof line, "%-10s offset %06X  size %u\n", e.name.c_str(), e.offset, e.size);
            text += line;
        }
    });
    extra_log = text;
    core_log.clear();
    session.call([&](ps2::System& s) { core_log = s.tty; });
    log_view->setPlainText(QString::fromStdString(core_log + extra_log));
    sidebar->setCurrentRow(Console);
}

// ---------------- view ----------------
void MainWindow::next_gs_threads() {
    const int most = std::clamp(QThread::idealThreadCount() - 1, 0, 4);
    const int n = (session.status().gs_threads + 1) % (most + 1);
    session.set_gs_threads(n);
    if (!notice) {
        notice = new QLabel(pages);
        notice->setStyleSheet("background: rgba(0, 0, 0, 200); color: white; font-size: 22px; font-weight: bold; padding: 8px 14px;");
        notice->setAttribute(Qt::WA_TransparentForMouseEvents);
        notice_timer = new QTimer(this);
        notice_timer->setSingleShot(true);
        connect(notice_timer, &QTimer::timeout, notice, &QWidget::hide);
    }
    notice->setText(most == 0 ? QStringLiteral("GS threads: 0 (this CPU has no spare cores)")
                              : QStringLiteral("GS threads: %1%2   (max %3)").arg(n).arg(n ? QString() : QStringLiteral(" (off)")).arg(most));
    notice->adjustSize();
    notice->move(12, pages->height() - notice->height() - 12);   // the top left corner belongs to the OSD
    notice->show();
    notice->raise();
    notice_timer->start(2000);
    update_status();   // the status bar and the menu follow at once
}

void MainWindow::toggle_fullscreen() {
    const bool full = !isFullScreen();
    if (full) sidebar->setCurrentRow(Game);
    menuBar()->setVisible(!full);
    statusBar()->setVisible(!full);
    sidebar->setVisible(!full);
    if (full) showFullScreen(); else showNormal();
}
void MainWindow::save_screenshot(const QImage& img) {
    if (!img.isNull()) img.save(QString("%1/shot_%2.bmp").arg(exe_dir).arg(QDateTime::currentMSecsSinceEpoch()));
}

// ---------------- input ----------------
bool MainWindow::eventFilter(QObject* o, QEvent* e) {
    if (e->type() == QEvent::ApplicationDeactivate) keys.clear();
    if ((e->type() == QEvent::KeyPress || e->type() == QEvent::KeyRelease) && isActiveWindow() && pages->currentIndex() == Game) {
        auto* k = static_cast<QKeyEvent*>(e);
        const bool press = e->type() == QEvent::KeyPress;
        if (press && k->key() == Qt::Key_Escape && isFullScreen()) { toggle_fullscreen(); return true; }
        if (press && (k->modifiers() & (Qt::ControlModifier | Qt::AltModifier))) return false;
        int code = k->key() == Qt::Key_Enter ? (int)Qt::Key_Return : k->key();
        if (k->modifiers() & Qt::KeypadModifier && code >= Qt::Key_0 && code <= Qt::Key_9) code |= NUMPAD;
        bool mapped = code == Qt::Key_I || code == Qt::Key_J || code == Qt::Key_K || code == Qt::Key_L
                      || code == (Qt::Key_8 | NUMPAD) || code == (Qt::Key_4 | NUMPAD) || code == (Qt::Key_5 | NUMPAD) || code == (Qt::Key_6 | NUMPAD);
        for (const auto& m : KEYS) mapped |= m.key == code;
        if (mapped) {
            if (!k->isAutoRepeat()) {
                if (press) { keys.insert(code); session.set_input(read_input()); }   // latch short taps
                else keys.remove(code);
            }
            return true;
        }
    }
    return QMainWindow::eventFilter(o, e);
}

app::Input MainWindow::read_input() {
    app::Input in;
    if (!isActiveWindow()) { keys.clear(); return in; }
    for (const auto& m : KEYS) if (keys.contains(m.key)) in.buttons |= (ps2::u16)m.pad;
    auto axis = [&](int lo, int hi) { return (ps2::u8)(keys.contains(lo) == keys.contains(hi) ? 0x80 : keys.contains(lo) ? 0x00 : 0xFF); };
    in.stick[0] = axis(Qt::Key_4 | NUMPAD, Qt::Key_6 | NUMPAD);
    in.stick[1] = axis(Qt::Key_8 | NUMPAD, Qt::Key_5 | NUMPAD);
    in.stick[2] = axis(Qt::Key_J, Qt::Key_L);
    in.stick[3] = axis(Qt::Key_I, Qt::Key_K);
#ifdef _WIN32
    static ULONGLONG retry = 0;   // polling an empty XInput slot is slow
    XINPUT_STATE s{};
    if (GetTickCount64() >= retry) {
        if (XInputGetState(0, &s) != ERROR_SUCCESS) retry = GetTickCount64() + 1000;
        else {
            static const KeyMap map[] = {
                {XINPUT_GAMEPAD_DPAD_UP, 0x10}, {XINPUT_GAMEPAD_DPAD_RIGHT, 0x20}, {XINPUT_GAMEPAD_DPAD_DOWN, 0x40},
                {XINPUT_GAMEPAD_DPAD_LEFT, 0x80}, {XINPUT_GAMEPAD_A, 0x4000}, {XINPUT_GAMEPAD_B, 0x2000},
                {XINPUT_GAMEPAD_X, 0x8000}, {XINPUT_GAMEPAD_Y, 0x1000}, {XINPUT_GAMEPAD_LEFT_SHOULDER, 0x400},
                {XINPUT_GAMEPAD_RIGHT_SHOULDER, 0x800}, {XINPUT_GAMEPAD_START, 0x8}, {XINPUT_GAMEPAD_BACK, 0x1},
                {XINPUT_GAMEPAD_LEFT_THUMB, 0x2}, {XINPUT_GAMEPAD_RIGHT_THUMB, 0x4}};
            for (const auto& m : map) if (s.Gamepad.wButtons & m.key) in.buttons |= (ps2::u16)m.pad;
            if (s.Gamepad.bLeftTrigger > 40) in.buttons |= 0x100;
            if (s.Gamepad.bRightTrigger > 40) in.buttons |= 0x200;
            const int raw[4] = {s.Gamepad.sThumbRX, -s.Gamepad.sThumbRY, s.Gamepad.sThumbLX, -s.Gamepad.sThumbLY};
            for (int k = 0; k < 4; k++) if (raw[k] > 7800 || raw[k] < -7800) in.stick[k] = (ps2::u8)std::clamp(128 + raw[k] / 256, 0, 255);
        }
    }
#endif
    return in;
}

void MainWindow::dragEnterEvent(QDragEnterEvent* e) { if (e->mimeData()->hasUrls()) e->acceptProposedAction(); }
void MainWindow::dropEvent(QDropEvent* e) {
    const auto urls = e->mimeData()->urls();
    if (!urls.isEmpty() && urls.first().isLocalFile()) open_disc(urls.first().toLocalFile());
}

// ---------------- periodic ----------------
void MainWindow::poll() {
    // as before, a minimised window does not run the machine
    if (isMinimized() && !minimized_pause && !act_pause->isChecked()) { minimized_pause = true; session.set_paused(true); }
    else if (!isMinimized() && minimized_pause) { minimized_pause = false; session.set_paused(act_pause->isChecked()); }

    session.set_input(read_input());
    std::vector<ps2::u32> pixels; int w = 0, h = 0;
    std::vector<float> times;
    session.take_frame_times(times);
    video->add_frame_times(times);
    if (session.take_frame(pixels, w, h)) video->show_frame(pixels, w, h);
    std::vector<ps2::s16> pcm;
    session.take_audio(pcm);
    if (sound_on) audio.push(pcm);
    app::Capture cap;
    if (session.take_capture(cap)) {
        std::ofstream(fs_path(exe_dir + "/avops2_gs.txt"), std::ios::binary) << cap.gs_report;
        std::ofstream(fs_path(exe_dir + "/avops2_dump.bin"), std::ios::binary).write((const char*)cap.dump.data(), (std::streamsize)cap.dump.size());
        save_screenshot(QImage(reinterpret_cast<const uchar*>(cap.image.data()), cap.w, cap.h, cap.w * 4, QImage::Format_RGB32));
    }
    if (status_clock.elapsed() >= 250) { status_clock.restart(); update_status(); }
}

void MainWindow::update_status() {
    if (session.take_log(core_log)) {
        log_view->setPlainText(QString::fromLatin1((core_log + extra_log).c_str()));
        log_view->moveCursor(QTextCursor::End);
    }
    const app::Status s = session.status();
    const QString disc = disc_name.isEmpty() ? QStringLiteral("no disc") : disc_name;
    const QString run = !s.error.empty() ? QStringLiteral("Error: ") + QString::fromStdString(s.error)
                        : !s.have_bios ? QStringLiteral("No BIOS") : s.paused ? QStringLiteral("Paused") : QStringLiteral("Running");
    const QString gs = s.vulkan ? QStringLiteral("GS: Vulkan, GPU wait %1%, CPU fallback %2/frame").arg(s.vk_wait_pct, 0, 'f', 0).arg(s.vk_cpu_draws, 0, 'f', 0)
                                : QStringLiteral("GS: CPU, %1 threads").arg(s.gs_threads);
    state_label->setText(QStringLiteral("%1  |  %2 FPS  |  GS %3%  VU %4%  |  %5  |  %6  |  EE %7  IOP %8")
        .arg(run).arg(s.fps, 0, 'f', 1).arg(s.gs_pct, 0, 'f', 0).arg(s.vu_pct, 0, 'f', 0).arg(gs).arg(disc)
        .arg(s.ee_pc, 8, 16, QChar('0')).arg(s.iop_pc, 8, 16, QChar('0')));
    act_gs->setText(QStringLiteral("Change GS threads (now: %1)").arg(s.gs_threads));
    update_osd(s);
    dashboard->setText(QStringLiteral("<h2>AVOPS2</h2><p>State: %1<br>Disc: %2<br>Boot program: %3<br>Frames: %4<br>CD sectors read: %5<br>GS threads: %6</p>")
        .arg(run.toHtmlEscaped(), disc.toHtmlEscaped(), QString::fromStdString(s.disc_boot).toHtmlEscaped())
        .arg(s.frames).arg(s.cd_sectors).arg(s.gs_threads));
    if (s.samples != seen_samples) {
        seen_samples = s.samples;
        fps_graph->push(s.fps); time_graph->push(s.frame_ms); gs_graph->push(s.gs_pct); vu_graph->push(s.vu_pct);
    }
}

void MainWindow::update_osd(const app::Status& s) {
    const qint64 ms = usage_clock.elapsed();
    if (ms >= 1000 || ram_mb == 0) {
        double cpu_s = usage_cpu_s;
        process_usage(cpu_s, ram_mb);
        if (ms >= 1000) {
            cpu_pct = 100000.0 * (cpu_s - usage_cpu_s) / ms / std::max(1, QThread::idealThreadCount());
            usage_cpu_s = cpu_s;
            usage_clock.restart();
        }
    }
    const QColor white(235, 235, 235);
    if (!s.error.empty() || !s.have_bios) {
        video->set_osd_text({!s.have_bios ? QStringLiteral("No BIOS") : QStringLiteral("Emulation stopped on an error")}, white);
        return;
    }
    // full speed is one emulated frame every 1/60 s
    const double speed = s.fps / 60.0 * 100;
    const QColor color = s.paused || !s.samples ? white : speed >= 95 ? QColor(74, 222, 128) : speed >= 75 ? QColor(250, 204, 21) : QColor(248, 113, 113);
    QStringList lines;
    lines << (s.paused ? QStringLiteral("PAUSED")
              : !s.samples ? QStringLiteral("measuring...")
                           : QStringLiteral("%1 FPS  |  speed %2%").arg(s.fps, 0, 'f', 1).arg(speed, 0, 'f', 0));
    lines << QStringLiteral("Frame %1 ms, worst %2 ms").arg(s.frame_ms, 0, 'f', 1).arg(video->worst_ms(), 0, 'f', 1);
    lines << QStringLiteral("VU %1%  GS %2%  EE+other %3%").arg(s.vu_pct, 0, 'f', 0).arg(s.gs_pct, 0, 'f', 0)
                 .arg(std::max(0.0, 100 - s.vu_pct - s.gs_pct), 0, 'f', 0);
    lines << (s.vulkan ? QStringLiteral("Vulkan: GPU wait %1%, CPU fallback %2").arg(s.vk_wait_pct, 0, 'f', 0).arg(s.vk_cpu_draws, 0, 'f', 0)
                       : QStringLiteral("Software GS, %1 threads").arg(s.gs_threads));
    lines << QStringLiteral("AVOPS2 CPU %1%, RAM %2 MB").arg(cpu_pct, 0, 'f', 0).arg(ram_mb, 0, 'f', 0);
    if (!video->image().isNull()) lines << QStringLiteral("Picture %1 x %2").arg(video->image().width()).arg(video->image().height());
    video->set_osd_text(lines, color);
}
