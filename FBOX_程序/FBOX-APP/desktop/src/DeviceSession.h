#pragma once
#include "DeviceTransport.h"
#include "ProtocolClient.h"
#include <QQueue>

/** Exclusive device session. Requests are serialized and never survive reconnect. */
class DeviceSession final : public QObject {
    Q_OBJECT
  public:
    explicit DeviceSession(QObject *parent = nullptr);
    DeviceTransport transport;
    void command(const QString &name, const QJsonObject &args = {});
    void disconnectDevice();
    /** 调试：本机会话模拟已连接设备，不访问串口或蓝牙。 */
    void simulate();
    bool connected() const {
        return connected_;
    }
  signals:
    void connectedChanged(bool connected);
    void identity(const QJsonObject &value);
    void config(const QJsonObject &value);
    void telemetry(const QJsonObject &value);
    void status(const QString &text);
    void error(const QString &text);

  private:
    struct Command {
        QString name;
        QJsonObject args;
    };
    void pump();
    void clear();
    void handleResponse(const QString &name, const QJsonObject &data);
    void respond(const QString &name, const QJsonObject &args);
    ProtocolClient protocol_;
    QQueue<Command> queue_;
    QTimer heartbeat_;
    bool connected_ = false, handshaking_ = false;
    bool restarting_ = false, simulated_ = false;
};
