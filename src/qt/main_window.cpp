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
#include <xinput.h>
#endif

namespace {
std::filesystem::path fs_path(const QString& s) {
#ifdef _WIN32
    return std::filesystem::path(s.toStdWString());
#else
    return std::filesystem::path(s.toStdString());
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
    if (img.isNull()) return;
    int w = width(), h = height();
    if (w * 3 > h * 4) w = h * 4 / 3; else h = w * 3 / 4;
    p.drawImage(QRect((width() - w) / 2, (height() - h) / 2, w, h), img);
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
    p.drawText(8, 16, values.empty() ? title + QStringLiteral(": chưa có số đo")
                                     : QString("%1: %2 %3   (đỉnh %4)").arg(title).arg(values.back(), 0, 'f', 1).arg(unit).arg(top, 0, 'f', 1));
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
    auto* sound = toggle(QStringLiteral("Âm thanh"), QKeySequence("Ctrl+M"), sound_on, [this](bool on) {
        sound_on = on;
        if (!on) audio.stop();
        QSettings(exe_dir + "/avops2.ini", QSettings::IniFormat).setValue("emu/sound", on ? 1 : 0);
    });
    menuBar()->actions().at(1)->menu()->addAction(sound);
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
    sidebar->addItems({"Dashboard", QStringLiteral("Màn hình game"), "Performance Monitor", "Debug Console", QStringLiteral("Cài đặt")});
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
    button(QStringLiteral("Mở đĩa game..."), [this] { choose_disc(); });
    button(QStringLiteral("Chọn BIOS..."), [this] { choose_bios(); });
    dl->addStretch();
    pages->addWidget(dash);

    video = new VideoWidget;
    video->setFocusPolicy(Qt::StrongFocus);
    pages->addWidget(video);

    auto* perf = new QWidget;
    auto* pl = new QVBoxLayout(perf);
    fps_graph = new Graph("FPS", QStringLiteral("khung/giây"));
    time_graph = new Graph(QStringLiteral("Thời gian mỗi khung"), "ms");
    gs_graph = new Graph(QStringLiteral("GS (luồng giả lập)"), "%");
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
        b->setText(text + (v ? QStringLiteral(": BẬT") : QStringLiteral(": TẮT")) + (key.isEmpty() ? QString() : "   [" + key.toString() + "]"));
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
    QMenu* file = menuBar()->addMenu(QStringLiteral("&Tệp"));
    add(file, QStringLiteral("Mở đĩa game..."), QKeySequence("Ctrl+O"), [this] { choose_disc(); });
    add(file, QStringLiteral("Tháo đĩa"), {}, [this] { session.eject_disc(); disc_name.clear(); audio.stop(); });
    add(file, QStringLiteral("Chọn BIOS..."), {}, [this] { choose_bios(); });
    add(file, QStringLiteral("Thoát"), {}, [this] { close(); });

    QMenu* emu = menuBar()->addMenu(QStringLiteral("&Giả lập"));
    add(emu, QStringLiteral("Khởi động lại"), QKeySequence("F5"), [this] { reset_machine(); });
    act_pause = toggle(QStringLiteral("Tạm dừng"), QKeySequence("F2"), false, [this](bool on) { session.set_paused(on); });
    emu->addAction(act_pause);
    emu->addAction(toggle(QStringLiteral("Giới hạn tốc độ"), QKeySequence("F4"), true, [this](bool on) { session.set_limiter(on); }));
    emu->addAction(toggle(QStringLiteral("Khởi động nhanh đĩa"), {}, false, [this](bool on) { session.set_fast_boot(on); }));
    // Kept in avops2.ini so that the first boot after starting the program already has the towers
    const bool towers = QSettings(exe_dir + "/avops2.ini", QSettings::IniFormat).value("emu/full_towers", 0).toInt() != 0;
    session.set_full_towers(towers);
    emu->addAction(toggle(QStringLiteral("Đủ tháp khi khởi động (áp dụng sau F5)"), {}, towers, [this](bool on) {
        session.set_full_towers(on);
        QSettings(exe_dir + "/avops2.ini", QSettings::IniFormat).setValue("emu/full_towers", on ? 1 : 0);
    }));
    emu->addAction(toggle("JIT EE", QKeySequence("F8"), true, [this](bool on) { session.set_ee_jit(on); }));
    emu->addAction(toggle("JIT VU1", QKeySequence("Shift+F8"), true, [this](bool on) { session.set_vu_jit(on); }));
    emu->addAction(toggle("Flag hack VU1", QKeySequence("F7"), true, [this](bool on) { session.set_vu_flag_hack(on); }));
    emu->addAction(toggle(QStringLiteral("Bỏ qua video"), {}, false, [this](bool on) { session.set_skip_fmv(on); }));
    act_gs = add(emu, QStringLiteral("Đổi số luồng GS (đang: 0)"), QKeySequence("F6"), [this] { next_gs_threads(); });

    QMenu* view = menuBar()->addMenu(QStringLiteral("&Hiển thị"));
    add(view, "Debug Console", QKeySequence("F3"), [this] { sidebar->setCurrentRow(sidebar->currentRow() == Console ? Game : Console); });
    act_full = add(view, QStringLiteral("Toàn màn hình"), QKeySequence("F11"), [this] { toggle_fullscreen(); });
    add(view, QStringLiteral("Chụp màn hình"), QKeySequence("F12"), [this] { save_screenshot(video->image()); });
    add(view, QStringLiteral("Ghi trạng thái GS của khung này"), QKeySequence("F9"), [this] { session.capture_gs(); });

    QMenu* help = menuBar()->addMenu(QStringLiteral("T&rợ giúp"));
    add(help, QStringLiteral("Thông tin BIOS"), {}, [this] { show_bios_info(); });
    add(help, QStringLiteral("Phím điều khiển"), {}, [this] {
        QMessageBox::information(this, QStringLiteral("Phím điều khiển"), QStringLiteral(
            "Mũi tên: D-pad\nZ: Cross   X: Circle\nA: Square  S: Triangle\nQ/W: L1/R1  E/R: L2/R2\nEnter: Start  Backspace: Select\n"
            "I J K L: cần trái   Numpad 8 4 5 6: cần phải\nC: L3   V: R3\nTay cầm XInput (Windows).\nPhím game chỉ có tác dụng ở trang Màn hình game."));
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
    const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("Chọn BIOS PS2 (4 MB)"), {}, "BIOS PS2 (*.bin *.rom)");
    if (!f.isEmpty() && !set_bios(f)) QMessageBox::warning(this, "AVOPS2", QStringLiteral("File này không phải BIOS PS2 4 MB."));
}
void MainWindow::choose_disc() {
    const QString f = QFileDialog::getOpenFileName(this, QStringLiteral("Mở đĩa game PS2"), {}, QStringLiteral("Đĩa PS2 (*.iso *.bin *.cue)"));
    if (!f.isEmpty()) open_disc(f);
}
void MainWindow::open_disc(const QString& path) {
    if (!session.status().have_bios) {
        QMessageBox::information(this, "AVOPS2", QStringLiteral("Hãy chọn BIOS trước."));
        return;
    }
    std::string error;
    const bool ok = session.insert_disc(fs_path(path), error);
    disc_name = ok ? QFileInfo(path).fileName() : QString();
    audio.stop();
    act_pause->setChecked(false);
    if (ok) {
        sidebar->setCurrentRow(Game);
        if (!error.empty()) QMessageBox::information(this, "AVOPS2", QString::fromStdString(error));   // PS1 disc
    } else QMessageBox::warning(this, QStringLiteral("Không mở được đĩa"), QString::fromStdString(error));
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
    notice->setText(most == 0 ? QStringLiteral("Luồng GS: 0 (CPU này không đủ nhân để thêm luồng)")
                              : QStringLiteral("Luồng GS: %1%2   (tối đa %3)").arg(n).arg(n ? QString() : QStringLiteral(" (tắt)")).arg(most));
    notice->adjustSize();
    notice->move(12, 12);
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
    const QString disc = disc_name.isEmpty() ? QStringLiteral("không có đĩa") : disc_name;
    const QString run = !s.error.empty() ? QStringLiteral("Lỗi: ") + QString::fromStdString(s.error)
                        : !s.have_bios ? QStringLiteral("Chưa có BIOS") : s.paused ? QStringLiteral("Tạm dừng") : QStringLiteral("Đang chạy");
    const QString gs = s.vulkan ? QStringLiteral("GS: Vulkan, chờ GPU %1%, CPU vẽ bù %2/khung").arg(s.vk_wait_pct, 0, 'f', 0).arg(s.vk_cpu_draws, 0, 'f', 0)
                                : QStringLiteral("GS: CPU, %1 luồng").arg(s.gs_threads);
    const QString cpu = QStringLiteral("EE~%1%  IOP~%2%  SPU~%3%").arg(s.ee_pct, 0, 'f', 0).arg(s.iop_pct, 0, 'f', 0).arg(s.spu_pct, 0, 'f', 0);
    state_label->setText(QStringLiteral("%1  |  %2 FPS  |  GS %3%  VU %4%  %9  |  %5  |  %6  |  EE %7  IOP %8")
        .arg(run).arg(s.fps, 0, 'f', 1).arg(s.gs_pct, 0, 'f', 0).arg(s.vu_pct, 0, 'f', 0).arg(gs).arg(disc)
        .arg(s.ee_pc, 8, 16, QChar('0')).arg(s.iop_pc, 8, 16, QChar('0')).arg(cpu));
    act_gs->setText(QStringLiteral("Đổi số luồng GS (đang: %1)").arg(s.gs_threads));
    dashboard->setText(QStringLiteral("<h2>AVOPS2</h2><p>Trạng thái: %1<br>Đĩa: %2<br>Chương trình khởi động: %3<br>Số khung: %4<br>Sector CD đã đọc: %5<br>Luồng GS: %6</p>")
        .arg(run.toHtmlEscaped(), disc.toHtmlEscaped(), QString::fromStdString(s.disc_boot).toHtmlEscaped())
        .arg(s.frames).arg(s.cd_sectors).arg(s.gs_threads));
    if (s.samples != seen_samples) {
        seen_samples = s.samples;
        fps_graph->push(s.fps); time_graph->push(s.frame_ms); gs_graph->push(s.gs_pct); vu_graph->push(s.vu_pct);
    }
}
