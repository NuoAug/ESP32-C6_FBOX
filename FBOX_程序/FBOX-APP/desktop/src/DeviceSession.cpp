#include "DeviceSession.h"
#include <QJsonArray>

DeviceSession::DeviceSession(QObject *parent) : QObject(parent) {
    connect(&transport, &DeviceTransport::received, &protocol_, &ProtocolClient::acceptBytes);
    connect(&protocol_, &ProtocolClient::writeRequested, &transport, &DeviceTransport::write);
    connect(&transport, &DeviceTransport::ready, this, [this] {
        clear();
        handshaking_ = true;
        command("hello");
    });
    connect(&transport, &DeviceTransport::closed, this, &DeviceSession::clear);
    connect(&transport, &DeviceTransport::error, this, &DeviceSession::error);
    connect(&transport, &DeviceTransport::status, this, &DeviceSession::status);
    connect(&protocol_, &ProtocolClient::telemetry, this, &DeviceSession::telemetry);
    connect(&protocol_, &ProtocolClient::failed, this, [this](const QString &message) {
        queue_.clear();
        restarting_ = false;
        emit error(message);
        if (handshaking_ || message.contains(QStringLiteral("超时")) || message.contains("NOT_OWNER"))
            transport.close();
    });
    connect(&protocol_, &ProtocolClient::completed, this, &DeviceSession::handleResponse);
    heartbeat_.setInterval(2000);
    connect(&heartbeat_, &QTimer::timeout, this, [this] {
        if (connected_ && queue_.isEmpty() && !protocol_.busy())
            command("ping");
    });
}
void DeviceSession::command(const QString &name, const QJsonObject &args) {
    // Keep save/acknowledge/reboot atomic from the UI's perspective.
    if (restarting_ && name != "system.reboot" && name != "system.reboot.confirm" && name != "ping")
        return;
    if (!connected_ && !handshaking_) {
        emit error(QStringLiteral("请先连接设备"));
        return;
    }
    if (name == "led.preview")
        for (auto &entry : queue_)
            if (entry.name == name) {
                entry.args = args;
                return;
            }
    if (queue_.size() >= 16) {
        emit error(QStringLiteral("请等待设备响应"));
        return;
    }
    if (name == "config.save" || name == "system.reboot") {
        restarting_ = true;
        queue_.clear();
    }
    queue_.enqueue({name, args});
    pump();
}
void DeviceSession::pump() {
    if (queue_.isEmpty() || (!simulated_ && protocol_.busy()))
        return;
    const auto entry = queue_.dequeue();
    if (simulated_)
        respond(entry.name, entry.args);
    else
        protocol_.request(entry.name, entry.args);
}
void DeviceSession::clear() {
    heartbeat_.stop();
    queue_.clear();
    protocol_.reset();
    connected_ = handshaking_ = false;
    restarting_ = simulated_ = false;
    emit connectedChanged(false);
}
void DeviceSession::disconnectDevice() {
    if (connected_) {
        queue_.clear();
        command("session.release");
    } else
        transport.close();
}
void DeviceSession::simulate() {
    transport.close();
    clear();
    simulated_ = true;
    handshaking_ = true;
    emit status(QStringLiteral("调试模式：模拟设备已连接（无串口/蓝牙链路）"));
    command("hello");
}
void DeviceSession::handleResponse(const QString &name, const QJsonObject &data) {
    if (name == "hello") {
        if (data.value("protocolVersion").toInt() != 1) {
            emit error(QStringLiteral("协议版本不兼容"));
            transport.close();
            return;
        }
        emit identity(data);
        command("session.claim");
    } else if (name == "session.claim") {
        handshaking_ = false;
        connected_ = true;
        heartbeat_.start();
        emit connectedChanged(true);
        command("config.get");
    } else if (name == "config.get") {
        emit config(data);
        emit status(simulated_ ? QStringLiteral("设备配置已读取（模拟设备）")
                               : QStringLiteral("设备配置已读取"));
    } else if (name == "config.save") {
        emit status(QStringLiteral("保存成功，即将重启"));
        command("system.reboot");
    } else if (name == "system.reboot")
        command("system.reboot.confirm", data);
    else if (name == "system.reboot.confirm") {
        if (simulated_)
            clear();
        else
            transport.close();
        emit status(QStringLiteral("设备正在重启；朝上保持 3 秒后可重连"));
    } else if (name == "session.release") {
        if (simulated_)
            clear();
        else
            transport.close();
    } else if (name == "debug.enter")
        emit status(QStringLiteral("调试模式已开启；设备显示斜水印"));
    else if (name == "debug.exit")
        emit status(QStringLiteral("已退出调试并恢复真实状态"));
    QTimer::singleShot(0, this, &DeviceSession::pump);
}
void DeviceSession::respond(const QString &name, const QJsonObject &args) {
    QJsonObject data;
    if (name == "hello")
        data = {{"productId", "FZSZ"},
                {"firmware", "SIM"},
                {"name", "FBOX-SIM"},
                {"deviceId", "000000000000"},
                {"protocolVersion", 1},
                {"capabilities", QJsonArray{"wifi", "weather", "led", "pomodoro", "imu", "debug", "system"}}};
    else if (name == "config.get")
        data = {{"revision", 1},
                {"name", "FBOX-SIM"},
                {"focusMinutes", 25},
                {"breakMinutes", 5},
                {"hasWeatherKey", false},
                {"wifi", QJsonArray{}},
                {"led", QJsonObject{{"mode", 0}, {"r", 255}, {"g", 180}, {"b", 120}, {"brightness", 120}}}};
    // Same shape as a device reply; the handshake chain resumes in handleResponse.
    handleResponse(name, data);
    if (name == "telemetry.subscribe" && args.value("enabled").toBool())
        emit telemetry({{"accelG", QJsonArray{0.0, 0.0, 1.0}},
                        {"gravityDeg", QJsonArray{0.0, 0.0}},
                        {"gyroDps", QJsonArray{0.0, 0.0, 0.0}},
                        {"gyroRelativeDeg", QJsonArray{0.0, 0.0, 0.0}},
                        {"fusedDeg", QJsonArray{0.0, 0.0}},
                        {"imuValid", true},
                        {"temperature", 25.0},
                        {"humidity", 50.0},
                        {"co2", 800},
                        {"co2Ready", true}});
}
