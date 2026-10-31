#include "ConsoleWindow.h"
#include <QCloseEvent>
#include <QFormLayout>
#include <QGraphicsOpacityEffect>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QMessageBox>
#include <QPainter>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSet>
#include <QTabBar>
#include <QVBoxLayout>

namespace {
QPushButton *button(const QString &text, QBoxLayout *layout, const std::function<void()> &action) {
    auto *b = new QPushButton(text);
    layout->addWidget(b);
    QObject::connect(b, &QPushButton::clicked, b, action);
    return b;
}
QGroupBox *group(const QString &text, QVBoxLayout *parent) {
    auto *box = new QGroupBox(text);
    parent->addWidget(box);
    return box;
}
} // namespace

ConsoleWindow::ConsoleWindow(QWidget *parent) : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("FBOX 控制台"));
    resize(1320, 900);
    setMinimumSize(1120, 760);
    auto *root = new QWidget;
    auto *shell = new QHBoxLayout(root);
    shell->setContentsMargins(16, 16, 16, 16);
    shell->setSpacing(16);
    drawer_ = new QWidget;
    drawer_->setObjectName("drawer");
    drawer_->setFixedWidth(212);
    auto *menu = new QVBoxLayout(drawer_);
    menu->setContentsMargins(16, 20, 16, 18);
    menu->setSpacing(12);
    auto *fold = button({}, menu, [this] { toggleDrawer(); });
    // Draw the navigation icon so deployment does not depend on symbol-font fallback.
    QPixmap menuIcon(24, 24);
    menuIcon.fill(Qt::transparent);
    QPainter iconPainter(&menuIcon);
    iconPainter.setRenderHint(QPainter::Antialiasing);
    iconPainter.setPen(QPen(QColor("#3b3025"), 2.5, Qt::SolidLine, Qt::RoundCap));
    for (int y : {6, 12, 18}) iconPainter.drawLine(4, y, 20, y);
    iconPainter.end();
    fold->setIcon(QIcon(menuIcon));
    fold->setIconSize(QSize(24, 24));
    fold->setToolTip(QStringLiteral("展开 / 收起导航"));
    fold->setObjectName("drawerToggle");
    drawerCaption_ = new QLabel(QStringLiteral("FBOX\n设备控制台"));
    drawerCaption_->setObjectName("drawerBrand");
    menu->addWidget(drawerCaption_);
    menu->addSpacing(20);
    const QStringList captions{QStringLiteral("设备配置"), QStringLiteral("传感器"),
                               QStringLiteral("调试模式")};
    for (int i = 0; i < 3; ++i) {
        navigation_[i] = button(captions[i], menu, [this, i] { selectPage(i); });
        navigation_[i]->setObjectName("navigation");
        navigation_[i]->setCheckable(true);
        navigation_[i]->setToolTip(captions[i]);
        navigation_[i]->setMinimumWidth(0);
    }
    navigation_[0]->setChecked(true);
    menu->addStretch();
    auto *version = new QLabel("0.1.0");
    version->setObjectName("muted");
    menu->addWidget(version);
    shell->addWidget(drawer_);
    auto *content = new QWidget;
    shell->addWidget(content, 1);
    auto *main = new QVBoxLayout(content);
    connect(&drawerAnimation_, &QVariantAnimation::valueChanged, this,
            [this](const QVariant &width) { drawer_->setFixedWidth(width.toInt()); });
    drawerAnimation_.setDuration(180);
    drawerAnimation_.setEasingCurve(QEasingCurve::Linear);
    main->setContentsMargins(8, 8, 8, 8);
    main->setSpacing(14);
    auto *header = new QHBoxLayout;
    auto *title = new QLabel("FBOX");
    title->setStyleSheet("font-size:28px;font-weight:bold;color:#b45309");
    header->addWidget(title);
    header->addWidget(new QLabel(QStringLiteral("设备控制台  /  USB + BLE")));
    header->addStretch();
    identity_ = new QLabel(QStringLiteral("未连接设备"));
    header->addWidget(identity_);
    main->addLayout(header);
    auto *connection = new QHBoxLayout;
    main->addLayout(connection);
    kind_ = new QComboBox;
    kind_->addItems({"USB", QStringLiteral("蓝牙")});
    connection->addWidget(kind_);
    devices_ = new QComboBox;
    devices_->setMinimumWidth(190);
    connection->addWidget(devices_, 1);
    button(QStringLiteral("搜索设备"), connection,
           [this] { session_.transport.scan(kind_->currentIndex() == 1); });
    button(QStringLiteral("连接"), connection,
           [this] { session_.transport.open(devices_->currentIndex(), kind_->currentIndex() == 1); });
    button(QStringLiteral("断开"), connection, [this] { session_.disconnectDevice(); });
    button(QStringLiteral("解除绑定"), connection, [this] {
        if (QMessageBox::question(this, QStringLiteral("解除系统绑定"),
                                  QStringLiteral("解除后下次连接需要重新输入设备 PIN，是否继续？")) ==
            QMessageBox::Yes)
            session_.transport.unpair();
    });
    connect(kind_, &QComboBox::currentIndexChanged, this, [this] { devices_->clear(); });
    status_ =
        new QLabel(QStringLiteral("设备屏幕朝上保持 3 秒开启蓝牙；首次连接使用 Windows 系统配对窗口。"));
    status_->setWordWrap(true);
    main->addWidget(status_);
    tabs_ = new QTabWidget;
    tabs_->tabBar()->hide();
    main->addWidget(tabs_, 1);
    settings_ = new QWidget;
    sensors_ = new QWidget;
    debug_ = new QWidget;
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidget(settings_);
    tabs_->addTab(scroll, QStringLiteral("设备配置"));
    tabs_->addTab(sensors_, QStringLiteral("传感器"));
    tabs_->addTab(debug_, QStringLiteral("调试模式"));
    buildSettings();
    buildSensors();
    buildDebug();
    main->addWidget(
        new QLabel(QStringLiteral("FBOX Console 0.1.0 · 配置保存到设备 · 调试覆盖仅在当前会话有效")));
    setCentralWidget(root);
    settings_->setEnabled(false);
    tabs_->setTabEnabled(1, false);
    tabs_->setTabEnabled(2, false);
    navigation_[1]->setEnabled(false);
    navigation_[2]->setEnabled(false);
    connect(&session_.transport, &DeviceTransport::devicesFound, this, [this](const QStringList &names) {
        devices_->clear();
        devices_->addItems(names);
    });
    connect(&session_, &DeviceSession::status, status_, &QLabel::setText);
    connect(&session_, &DeviceSession::error, this,
            [this](const QString &message) { status_->setText(QStringLiteral("操作失败：") + message); });
    connect(&session_, &DeviceSession::identity, this, [this](const QJsonObject &device) {
        device_ = device;
        identity_->setText(device["name"].toString() + " · " + device["productId"].toString() + " · " +
                           device["firmware"].toString());
    });
    connect(&session_, &DeviceSession::connectedChanged, this, [this](bool online) {
        settings_->setEnabled(online);
        const auto caps = device_["capabilities"].toArray();
        tabs_->setTabEnabled(1, online && caps.contains("imu"));
        tabs_->setTabEnabled(2, online && caps.contains("debug"));
        navigation_[1]->setEnabled(online && caps.contains("imu"));
        navigation_[2]->setEnabled(online && caps.contains("debug"));
        if (!online) {
            previewTimer_.stop();
            tabs_->setCurrentIndex(0);
            identity_->setText(QStringLiteral("未连接设备"));
            for (auto *p : passwords_)
                p->clear();
            weatherKey_->clear();
        }
    });
    connect(&session_, &DeviceSession::config, this, &ConsoleWindow::populate);
    connect(&session_, &DeviceSession::telemetry, this, &ConsoleWindow::showTelemetry);
    connect(tabs_, &QTabWidget::currentChanged, this, [this](int index) {
        for (int i = 0; i < 3; ++i)
            navigation_[i]->setChecked(i == index);
        if (session_.connected())
            session_.command("telemetry.subscribe", {{"enabled", index == 1}});
    });
    previewTimer_.setSingleShot(true);
    previewTimer_.setInterval(180);
    connect(&previewTimer_, &QTimer::timeout, this, [this] {
        if (session_.connected())
            session_.command("led.preview", ledValue());
    });
}

void ConsoleWindow::simulateDevice() {
    session_.simulate();
}

void ConsoleWindow::buildSettings() {
    auto *layout = new QVBoxLayout(settings_);
    layout->setSpacing(14);
    auto *basic = group(QStringLiteral("基本设置"), layout);
    auto *form = new QFormLayout(basic);
    name_ = new QLineEdit;
    name_->setMaxLength(31);
    form->addRow(QStringLiteral("设备名称"), name_);
    auto *durations = new QHBoxLayout;
    focus_ = new QSpinBox;
    focus_->setRange(1, 180);
    focus_->setValue(30);
    focus_->setSuffix(QStringLiteral(" 分钟"));
    rest_ = new QSpinBox;
    rest_->setRange(1, 60);
    rest_->setValue(5);
    rest_->setSuffix(QStringLiteral(" 分钟"));
    durations->addWidget(focus_);
    durations->addWidget(new QLabel(QStringLiteral("休息")));
    durations->addWidget(rest_);
    form->addRow(QStringLiteral("专注"), durations);
    weatherKey_ = new QLineEdit;
    weatherKey_->setEchoMode(QLineEdit::Password);
    weatherKey_->setPlaceholderText(QStringLiteral("留空保留设备现有 Key"));
    form->addRow(QStringLiteral("天气 API Key"), weatherKey_);
    clearKey_ = new QCheckBox(QStringLiteral("清除天气 Key"));
    form->addRow(clearKey_);
    auto *networks = group(QStringLiteral("WiFi · 空白名称行不保存；已有密码留空保留"), layout);
    auto *grid = new QGridLayout(networks);
    for (int i = 0; i < 5; ++i) {
        grid->addWidget(new QLabel(QStringLiteral("网络 %1").arg(i + 1)), i, 0);
        ssids_[i] = new QLineEdit;
        ssids_[i]->setPlaceholderText("SSID");
        grid->addWidget(ssids_[i], i, 1);
        passwords_[i] = new QLineEdit;
        passwords_[i]->setEchoMode(QLineEdit::Password);
        passwords_[i]->setPlaceholderText(QStringLiteral("新密码（可留空）"));
        grid->addWidget(passwords_[i], i, 2);
        clearPasswords_[i] = new QCheckBox(QStringLiteral("清空密码 / 开放网络"));
        grid->addWidget(clearPasswords_[i], i, 3);
    }
    auto *led = group(QStringLiteral("灯光 · 滑动预览，保存才写入设备"), layout);
    auto *ll = new QVBoxLayout(led);
    fixed_ = new QCheckBox(QStringLiteral("固定颜色（取消则自动）"));
    ll->addWidget(fixed_);
    connect(fixed_, &QCheckBox::toggled, this, [this] {
        if (!populating_)
            previewTimer_.start();
    });
    auto *sliders = new QHBoxLayout;
    ll->addLayout(sliders);
    QStringList labels{QStringLiteral("红"), QStringLiteral("绿"), QStringLiteral("蓝"),
                       QStringLiteral("亮度")};
    for (int i = 0; i < 4; ++i) {
        auto *column = new QVBoxLayout;
        sliders->addLayout(column);
        auto *label = new QLabel(labels[i]);
        column->addWidget(label);
        lights_[i] = new QSlider(Qt::Horizontal);
        lights_[i]->setRange(0, 255);
        column->addWidget(lights_[i]);
        connect(lights_[i], &QSlider::valueChanged, this, [this, label, base = labels[i]](int value) {
            label->setText(base + "  " + QString::number(value));
            if (!populating_)
                previewTimer_.start();
        });
    }
    auto *actions = new QHBoxLayout;
    layout->addLayout(actions);
    button(QStringLiteral("重新读取"), actions, [this] { session_.command("config.get"); });
    actions->addStretch();
    button(QStringLiteral("仅重启"), actions, [this] { session_.command("system.reboot"); });
    button(QStringLiteral("保存并重启设备"), actions, [this] { save(); });
    layout->addStretch();
}

void ConsoleWindow::buildSensors() {
    auto *layout = new QVBoxLayout(sensors_);
    layout->setContentsMargins(18, 18, 18, 18);
    auto *hint = new QLabel(
        QStringLiteral("仅此页可见时订阅。加速度姿态、陀螺仪相对角、融合姿态分别显示；相对积分角会漂移。"));
    hint->setWordWrap(true);
    layout->addWidget(hint);
    const QStringList labels{
        QStringLiteral("加速度 XYZ / g"),           QStringLiteral("加速度姿态：俯仰、横滚 / °"),
        QStringLiteral("陀螺仪 XYZ 角速度 / °/s"),  QStringLiteral("陀螺仪相对积分角 XYZ / °"),
        QStringLiteral("融合姿态：俯仰、横滚 / °"), QStringLiteral("真实温湿度与 CO₂")};
    for (int i = 0; i < 6; ++i) {
        auto *box = group(labels[i], layout);
        auto *row = new QVBoxLayout(box);
        values_[i] = new QLabel("—");
        values_[i]->setStyleSheet("font-size:22px;font-family:Consolas");
        row->addWidget(values_[i]);
    }
    button(QStringLiteral("相对积分角归零"), layout, [this] { session_.command("imu.zero"); });
    layout->addStretch();
}

void ConsoleWindow::buildDebug() {
    auto *layout = new QVBoxLayout(debug_);
    layout->setContentsMargins(18, 18, 18, 18);
    auto *hint = new QLabel(QStringLiteral(
        "进入调试后硬件显示斜向“调试模式”水印。模拟值与真实数据分离；退出、断连或心跳超时恢复原状态。"));
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto *actions = new QHBoxLayout;
    layout->addLayout(actions);
    button(QStringLiteral("进入调试模式"), actions, [this] { session_.command("debug.enter"); });
    button(QStringLiteral("退出并恢复"), actions, [this] { session_.command("debug.exit"); });
    actions->addStretch();
    auto *co2 = group(QStringLiteral("CO₂ 档位联动测试（模拟输入）"), layout);
    auto *levels = new QHBoxLayout(co2);
    const int samples[] = {600, 1000, 1500, 2000, -1};
    const QStringList names{QStringLiteral("绿 · 600"), QStringLiteral("黄 · 1000"),
                            QStringLiteral("橙 · 1500"), QStringLiteral("红 · 2000"),
                            QStringLiteral("真实值")};
    for (int i = 0; i < 5; ++i)
        button(names[i], levels, [this, value = samples[i]] {
            session_.command("debug.set", {{"co2", value}, {"scene", "clock"}});
        });
    auto *scenes = group(QStringLiteral("直接切换场景（忽略物理翻转）"), layout);
    auto *scenesRow = new QHBoxLayout(scenes);
    const QStringList commands{"clock", "focus", "break", "timeout"},
        captions{QStringLiteral("时钟"), QStringLiteral("专注"), QStringLiteral("休息"),
                 QStringLiteral("到点提醒")};
    for (int i = 0; i < 4; ++i)
        button(captions[i], scenesRow,
               [this, scene = commands[i]] { session_.command("debug.set", {{"scene", scene}}); });
    auto *weather = group(QStringLiteral("天气图标"), layout);
    auto *row = new QHBoxLayout(weather);
    auto *icon = new QComboBox;
    icon->addItems({QStringLiteral("晴"), QStringLiteral("晴间多云"), QStringLiteral("多云"),
                    QStringLiteral("雾"), QStringLiteral("毛毛雨"), QStringLiteral("小雨"),
                    QStringLiteral("中雨"), QStringLiteral("大雨"), QStringLiteral("阵雨"),
                    QStringLiteral("冻雨"), QStringLiteral("小雪"), QStringLiteral("中雪"),
                    QStringLiteral("大雪"), QStringLiteral("雷暴"), QStringLiteral("冰雹")});
    row->addWidget(icon);
    button(QStringLiteral("显示图标"), row, [this, icon] {
        session_.command("debug.set", {{"weather", icon->currentIndex()}, {"scene", "clock"}});
    });
    button(QStringLiteral("恢复真实天气"), row, [this] { session_.command("debug.set", {{"weather", -1}}); });
    layout->addStretch();
}

QJsonObject ConsoleWindow::ledValue() const {
    return {{"mode", fixed_->isChecked() ? 1 : 0},
            {"r", lights_[0]->value()},
            {"g", lights_[1]->value()},
            {"b", lights_[2]->value()},
            {"brightness", lights_[3]->value()}};
}

void ConsoleWindow::populate(const QJsonObject &config) {
    populating_ = true;
    config_ = config;
    name_->setText(config["name"].toString());
    focus_->setValue(config["focusMinutes"].toInt(30));
    rest_->setValue(config["breakMinutes"].toInt(5));
    weatherKey_->clear();
    clearKey_->setChecked(false);
    const auto networks = config["wifi"].toArray();
    for (int i = 0; i < 5; ++i) {
        ssids_[i]->setText(i < networks.size() ? networks[i].toObject()["ssid"].toString() : QString());
        passwords_[i]->clear();
        clearPasswords_[i]->setChecked(false);
    }
    const auto led = config["led"].toObject();
    fixed_->setChecked(led["mode"].toInt() == 1);
    const char *keys[] = {"r", "g", "b", "brightness"};
    for (int i = 0; i < 4; ++i)
        lights_[i]->setValue(led[keys[i]].toInt());
    populating_ = false;
}

void ConsoleWindow::save() {
    auto reject = [this](const QString &reason) { status_->setText(reason); };
    const auto name = name_->text().trimmed();
    if (!QRegularExpression("^[A-Za-z0-9](?:[A-Za-z0-9-]{0,29}[A-Za-z0-9])?$").match(name).hasMatch()) {
        reject(QStringLiteral("设备名称须为 1–31 位字母、数字或中间连字符"));
        return;
    }
    QJsonArray networks;
    QSet<QString> used;
    for (int i = 0; i < 5; ++i) {
        const auto ssid = ssids_[i]->text();
        if (ssid.isEmpty())
            continue;
        if (ssid.toUtf8().size() > 32 || used.contains(ssid)) {
            reject(QStringLiteral("WiFi 名称重复或超过 32 字节"));
            return;
        }
        used.insert(ssid);
        QJsonObject network{{"ssid", ssid}};
        const auto password = passwords_[i]->text();
        if (clearPasswords_[i]->isChecked())
            network["password"] = "";
        else if (!password.isEmpty()) {
            if (password.toUtf8().size() < 8 || password.toUtf8().size() > 63) {
                reject(QStringLiteral("WiFi 密码须为 8–63 字节"));
                return;
            }
            network["password"] = password;
        }
        networks.append(network);
    }
    QJsonObject value{
        {"revision", config_["revision"]}, {"name", name},     {"focusMinutes", focus_->value()},
        {"breakMinutes", rest_->value()},  {"wifi", networks}, {"led", ledValue()}};
    if (clearKey_->isChecked())
        value["weatherKey"] = "";
    else if (!weatherKey_->text().isEmpty())
        value["weatherKey"] = weatherKey_->text().trimmed();
    if (value["weatherKey"].toString().toUtf8().size() > 47) {
        reject(QStringLiteral("天气 Key 过长"));
        return;
    }
    previewTimer_.stop();
    session_.command("config.save", value);
}

void ConsoleWindow::showTelemetry(const QJsonObject &data) {
    const char *keys[] = {"accelG", "gravityDeg", "gyroDps", "gyroRelativeDeg", "fusedDeg"};
    for (int i = 0; i < 5; ++i) {
        QStringList numbers;
        for (const auto &number : data[keys[i]].toArray())
            numbers << QString::number(number.toDouble(), 'f', 2);
        values_[i]->setText(data["imuValid"].toBool() ? numbers.join("  /  ")
                                                      : QStringLiteral("等待有效 IMU 数据"));
    }
    values_[5]->setText(QStringLiteral("%1 °C    %2 %    %3 ppm%4")
                            .arg(data["temperature"].toDouble(), 0, 'f', 1)
                            .arg(data["humidity"].toDouble(), 0, 'f', 0)
                            .arg(data["co2"].toInt())
                            .arg(data["co2Ready"].toBool() ? QString() : QStringLiteral("（未就绪）")));
}

void ConsoleWindow::closeEvent(QCloseEvent *event) {
    if (closing_ || !session_.connected()) {
        event->accept();
        return;
    }
    event->ignore();
    closing_ = true;
    session_.disconnectDevice();
    QTimer::singleShot(1900, this, &QWidget::close);
}

/** Drawer width and page crossfade use linear 180 ms transitions without blocking I/O. */
void ConsoleWindow::toggleDrawer() {
    drawerAnimation_.stop();
    drawerExpanded_ = !drawerExpanded_;
    const QStringList labels =
        drawerExpanded_
            ? QStringList{QStringLiteral("设备配置"), QStringLiteral("传感器"), QStringLiteral("调试模式")}
            : QStringList{QStringLiteral("配"), QStringLiteral("感"), QStringLiteral("调")};
    for (int i = 0; i < 3; ++i)
        navigation_[i]->setText(labels[i]);
    drawerCaption_->setText(drawerExpanded_ ? QStringLiteral("FBOX\n设备控制台") : QStringLiteral("F"));
    drawerAnimation_.setStartValue(drawer_->width());
    drawerAnimation_.setEndValue(drawerExpanded_ ? 212 : 76);
    drawerAnimation_.start();
}

void ConsoleWindow::selectPage(int index) {
    if (index == tabs_->currentIndex() || !tabs_->isTabEnabled(index))
        return;
    auto *cover = new QLabel(tabs_);
    cover->setPixmap(tabs_->grab());
    cover->setGeometry(tabs_->rect());
    cover->setAttribute(Qt::WA_TransparentForMouseEvents);
    tabs_->setCurrentIndex(index);
    cover->show();
    cover->raise();
    auto *opacity = new QGraphicsOpacityEffect(cover);
    cover->setGraphicsEffect(opacity);
    auto *animation = new QPropertyAnimation(opacity, "opacity", cover);
    animation->setDuration(180);
    animation->setEasingCurve(QEasingCurve::Linear);
    animation->setStartValue(1.0);
    animation->setEndValue(0.0);
    connect(animation, &QPropertyAnimation::finished, cover, &QObject::deleteLater);
    animation->start();
}
