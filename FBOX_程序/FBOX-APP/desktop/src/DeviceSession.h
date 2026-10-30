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
    ProtocolClient protocol_;
    QQueue<Command> queue_;
    QTimer heartbeat_;
    bool connected_ = false, handshaking_ = false;
    bool restarting_ = false;
};
