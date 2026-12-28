// Qt front end. Talks to the core only through app::Session.
#pragma once
#include "../app/session.hpp"
#include "../app/stretch.hpp"
#include <QAudioSink>
#include <QColor>
#include <QElapsedTimer>
#include <QImage>
#include <QMainWindow>
#include <QSet>
#include <QStringList>
#include <memory>

class QAction;
class QLabel;
class QListWidget;
class QPainter;
class QPlainTextEdit;
class QStackedWidget;
class QTimer;

class VideoWidget : public QWidget {
public:
    using QWidget::QWidget;
    void show_frame(const std::vector<ps2::u32>& pixels, int w, int h);
    const QImage& image() const { return img; }
    // Performance overlay (OSD) in the top left corner: text lines and a graph of the last frame times
    void set_osd(bool on) { osd = on; update(); }
    void set_osd_text(const QStringList& lines, const QColor& first) { osd_lines = lines; osd_first = first; if (osd) update(); }
    void add_frame_times(const std::vector<float>& ms);
    float worst_ms() const;   // the longest of the frames on the graph
protected:
    void paintEvent(QPaintEvent*) override;
private:
    void draw_osd(QPainter& p);
    static constexpr int GRAPH_FRAMES = 150;
    QImage img;
    bool osd{};
    QStringList osd_lines;
    QColor osd_first;
    std::vector<float> times;
};

class Graph : public QWidget {   // the last 120 one-second samples of one measured value
public:
    Graph(const QString& title, const QString& unit, QWidget* parent = nullptr);
    void push(double v);
protected:
    void paintEvent(QPaintEvent*) override;
private:
    QString title, unit;
    std::vector<double> values;
};

class AudioOutput {
public:
    ~AudioOutput();
    bool open();
    void stop();
    void push(const std::vector<ps2::s16>& pcm);
private:
    std::unique_ptr<QAudioSink> sink;
    QIODevice* device{};
    QByteArray pending;
    app::Stretch stretch;
};

class MainWindow : public QMainWindow {
public:
    MainWindow();
    void open_disc(const QString& path);
protected:
    bool eventFilter(QObject*, QEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dropEvent(QDropEvent*) override;
private:
    enum Page { Dashboard, Game, Performance, Console, Settings };
    void build_pages();
    void build_actions();
    QAction* toggle(const QString& text, const QKeySequence& key, bool on, std::function<void(bool)> fn);
    void find_bios();
    void choose_bios();
    bool set_bios(const QString& path);
    void choose_disc();
    void reset_machine();
    void show_bios_info();
    void toggle_fullscreen();
    void save_screenshot(const QImage& img);
    void next_gs_threads();   // F6
    void poll();
    void update_status();
    void update_osd(const app::Status& s);
    app::Input read_input();

    app::Session session;
    AudioOutput audio;
    QString exe_dir, disc_name;
    QStackedWidget* pages{};
    QListWidget* sidebar{};
    VideoWidget* video{};
    QPlainTextEdit* log_view{};
    QLabel* dashboard{};
    QLabel* state_label{};
    Graph *fps_graph{}, *time_graph{}, *gs_graph{}, *vu_graph{};
    QAction *act_pause{}, *act_full{}, *act_gs{};
    QLabel* notice{};        // short message over the current page, also visible in full screen
    QTimer* notice_timer{};
    QSet<int> keys;
    std::string extra_log, core_log;
    bool sound_on{true}, minimized_pause{};
    ps2::u64 seen_samples{};
    QElapsedTimer usage_clock;          // how much processor time and memory the program itself takes
    double usage_cpu_s{}, cpu_pct{}, ram_mb{};
    QElapsedTimer status_clock;
};
