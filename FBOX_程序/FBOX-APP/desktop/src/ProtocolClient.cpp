#include "ProtocolClient.h"
#include <QJsonDocument>

ProtocolClient::ProtocolClient(QObject *parent) : QObject(parent) {
    deadline_.setSingleShot(true);
    deadline_.setInterval(12000);
    connect(&deadline_, &QTimer::timeout, this, [this] {
        pending_ = 0;
        emit failed(QStringLiteral("设备响应超时，操作结果未知；请重连后读取配置"));
    });
}

bool ProtocolClient::request(const QString &command, const QJsonObject &arguments) {
    if (pending_)
        return false;
    sequence_ = sequence_ >= 2147483646 ? 1 : sequence_ + 1;
    const QJsonObject message{{"v", 1}, {"id", sequence_}, {"cmd", command}, {"args", arguments}};
    auto bytes = QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
    if (bytes.size() > 4096) {
        emit failed(QStringLiteral("请求超过 4096 字节"));
        return false;
    }
    pending_ = sequence_;
    command_ = command;
    deadline_.start();
    emit writeRequested(bytes);
    return true;
}

void ProtocolClient::acceptBytes(const QByteArray &bytes, bool usb) {
    for (const char byte : bytes) {
        if (byte == '\n') {
            if (!overflow_ && !buffer_.isEmpty())
                parse(buffer_, usb);
            buffer_.clear();
            overflow_ = false;
        } else if (!overflow_) {
            if (buffer_.size() >= (usb ? 4102 : 4096)) {
                buffer_.clear();
                overflow_ = true;
            } else
                buffer_.append(byte);
        }
    }
}

void ProtocolClient::parse(QByteArray frame, bool usb) {
    if (usb) {
        if (!frame.startsWith("@FBOX "))
            return;
        frame.remove(0, 6);
    }
    const auto object = QJsonDocument::fromJson(frame).object();
    if (object.value("v").toInt() != 1)
        return;
    if (object.value("event").toString() == "telemetry") {
        emit telemetry(object.value("data").toObject());
        return;
    }
    if (!pending_ || object.value("id").toInt() != pending_)
        return;
    pending_ = 0;
    deadline_.stop();
    if (!object.value("ok").toBool())
        emit failed(object.value("error").toString());
    else
        emit completed(command_, object.value("data").toObject());
}

void ProtocolClient::reset() {
    deadline_.stop();
    pending_ = 0;
    buffer_.clear();
    overflow_ = false;
}
