#include "main_window.hpp"
#include <QApplication>
#include <QPalette>
#include <QStyleFactory>

static void dark_theme(QApplication& a) {
    a.setStyle(QStyleFactory::create("Fusion"));
    QPalette p;
    const QColor window(30, 32, 38), base(22, 24, 29), text(220, 223, 228), accent(61, 132, 246);
    p.setColor(QPalette::Window, window); p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, base); p.setColor(QPalette::AlternateBase, window);
    p.setColor(QPalette::Text, text); p.setColor(QPalette::Button, QColor(42, 45, 53));
    p.setColor(QPalette::ButtonText, text); p.setColor(QPalette::ToolTipBase, base); p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::Highlight, accent); p.setColor(QPalette::HighlightedText, Qt::white);
    a.setPalette(p);
    a.setStyleSheet("#sidebar { border: 0; padding-top: 8px; } #sidebar::item { padding-left: 12px; }");
}

int main(int argc, char** argv) {
    QApplication a(argc, argv);
    dark_theme(a);
    MainWindow w;
    w.show();
    return a.exec();
}
