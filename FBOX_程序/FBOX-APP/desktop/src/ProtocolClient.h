#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QTimer>

/** Transport-neutral FBOX RPC client. All calls belong to its QObject thread.
 * Transport adapters feed bytes and consume writeRequested; no secrets are logged.
 * Mutations are never retried automatically after an ambiguous response timeout.
 */
class ProtocolClient final : public QObject {
    Q_OBJECT
  public:
    explicit ProtocolClient(QObject *parent = nullptr);
    bool request(const QString &command, const QJsonObject &arguments = {});
    void acceptBytes(const QByteArray &bytes, bool usb);
    void reset();
    bool busy() const {
        return pending_ != 0;
    }
  signals:
    void writeRequested(const QByteArray &bytes);
    void completed(const QString &command, const QJsonObject &data);
    void telemetry(const QJsonObject &data);
    void failed(const QString &message);

  private:
    void parse(QByteArray frame, bool usb);
    QByteArray buffer_;
    bool overflow_ = false;
    int sequence_ = 0;
    int pending_ = 0;
    QString command_;
    QTimer deadline_;
};
