#include "ConsoleWindow.h"
#include <QApplication>
#include <QFont>
#include <QFontDatabase>
#include <QTimer>

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    // Offscreen QA has no native Windows font discovery; load the system font explicitly.
    if (QApplication::platformName() == "offscreen") {
        QFontDatabase::addApplicationFont("C:/Windows/Fonts/msyh.ttc");
        app.setFont(QFont("Microsoft YaHei UI"));
    }
    app.setApplicationName("FBOX Console");
    app.setApplicationVersion("0.1.0");
    app.setStyle("Fusion");
    // Warm palette inherited from the existing Web configuration page.
    app.setStyleSheet(R"QSS(
        QWidget { background:#faf7f1; color:#3b3025; font-family:'Microsoft YaHei UI'; font-size:14px; }
        QWidget#drawer { background:#f3ede2; border:1px solid #ece4d3; border-radius:24px; }
        QLabel { background:transparent; }
        QLabel#drawerBrand { color:#b45309; font-size:23px; font-weight:bold; padding:8px 0; }
        QLabel#muted { color:#8a7d6b; }
        QLineEdit,QSpinBox,QComboBox { background:#fffdf9; padding:9px 13px; border:1px solid #e3d9c4; border-radius:17px; selection-background-color:#d97706; }
        QLineEdit:focus,QSpinBox:focus,QComboBox:focus { border:1px solid #d97706; }
        QComboBox::drop-down { border:none; width:24px; }
        QSpinBox::up-button,QSpinBox::down-button { border:none; width:20px; background:transparent; }
        QLineEdit:disabled,QSpinBox:disabled { color:#a39582; background:#f7f2e9; }
        QPushButton { padding:10px 16px; background:#fffdf9; border:1px solid #e3d9c4; border-radius:19px; }
        QPushButton:hover { color:#b45309; background:#f6e9d4; border-color:#d97706; }
        QPushButton:pressed { background:#ecd4ad; }
        QPushButton:disabled { color:#b8ac99; border-color:#ece4d3; }
        QPushButton#navigation { text-align:left; padding:14px 15px; border:none; border-radius:22px; background:transparent; }
        QPushButton#navigation:checked { background:#d97706; color:white; font-weight:bold; }
        QPushButton#drawerToggle { border:none; background:transparent; text-align:left; font-size:22px; }
        QGroupBox { background:#fffdf9; border:1px solid #ece4d3; border-radius:22px; margin-top:17px; padding:22px 14px 14px; }
        QGroupBox::title { subcontrol-origin:margin; left:20px; color:#8a7d6b; padding:0 5px; }
        QScrollArea,QTabWidget::pane { border:none; background:transparent; }
        QScrollBar:vertical { background:#f3ede2; width:8px; border-radius:4px; margin:0; }
        QScrollBar::handle:vertical { background:#d6c5a9; min-height:26px; border-radius:4px; }
        QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical { height:0; }
        QSlider::groove:horizontal { height:5px; background:#ece4d3; border-radius:2px; }
        QSlider::sub-page:horizontal { background:#d97706; border-radius:2px; }
        QSlider::handle:horizontal { width:16px; margin:-6px 0; border-radius:8px; background:#d97706; }
        QCheckBox::indicator { width:17px; height:17px; border-radius:6px; border:1px solid #d6c5a9; background:#fffdf9; }
        QCheckBox::indicator:checked { background:#d97706; border-color:#b45309; }
    )QSS");
    ConsoleWindow window;
    window.show();
    const auto args = app.arguments();
    if (args.contains("--simulate"))
        window.simulateDevice();
    if (args.contains("--smoke-test")) {
        QTimer::singleShot(800, &app, [&] {
            const int index = args.indexOf("--screenshot");
            if (index >= 0 && index + 1 < args.size())
                window.grab().save(args[index + 1]);
            app.quit();
        });
    }
    return app.exec();
}
