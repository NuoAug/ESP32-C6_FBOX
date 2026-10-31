#pragma once
#include "DeviceSession.h"
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QVariantAnimation>
#include <array>

/** Reusable FBOX shell. Pages are enabled by device capabilities, not product name. */
class ConsoleWindow final : public QMainWindow {
    Q_OBJECT
  public:
    explicit ConsoleWindow(QWidget *parent = nullptr);
    /** 调试入口：跳过串口/蓝牙，直接进入模拟设备连接状态。 */
    void simulateDevice();

  protected:
    void closeEvent(QCloseEvent *event) override;

  private:
    void buildSettings();
    void buildSensors();
    void buildDebug();
    void populate(const QJsonObject &config);
    void showTelemetry(const QJsonObject &data);
    QJsonObject ledValue() const;
    void save();
    void selectPage(int index);
    void toggleDrawer();
    DeviceSession session_;
    QComboBox *kind_;
    QComboBox *devices_;
    QLabel *status_;
    QLabel *identity_;
    QTabWidget *tabs_;
    QWidget *settings_;
    QWidget *sensors_;
    QWidget *debug_;
    QLineEdit *name_;
    QLineEdit *weatherKey_;
    QCheckBox *clearKey_;
    QSpinBox *focus_;
    QSpinBox *rest_;
    QCheckBox *fixed_;
    std::array<QLineEdit *, 5> ssids_, passwords_;
    std::array<QCheckBox *, 5> clearPasswords_;
    std::array<QSlider *, 4> lights_;
    std::array<QLabel *, 6> values_;
    QJsonObject config_, device_;
    QTimer previewTimer_;
    QWidget *drawer_ = nullptr;
    QLabel *drawerCaption_ = nullptr;
    std::array<QPushButton *, 3> navigation_{};
    QVariantAnimation drawerAnimation_;
    bool drawerExpanded_ = true;
    bool populating_ = false, closing_ = false;
};
