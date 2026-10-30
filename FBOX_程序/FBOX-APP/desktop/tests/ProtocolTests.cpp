#include "ProtocolClient.h"
#include <QCoreApplication>
#include <QJsonDocument>
#include <QTimer>
#include <stdio.h>
#include <stdlib.h>

static void require(bool ok, const char *message) {
    if (!ok) {
        fprintf(stderr, "FAIL: %s\n", message);
        exit(1);
    }
}
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    ProtocolClient client;
    QByteArray sent;
    int count = 0, events = 0, errors = 0;
    QJsonObject result;
    QObject::connect(&client, &ProtocolClient::writeRequested,
                     [&](const QByteArray &value) { sent = value; });
    QObject::connect(&client, &ProtocolClient::completed, [&](const QString &, const QJsonObject &data) {
        ++count;
        result = data;
    });
    QObject::connect(&client, &ProtocolClient::telemetry, [&](const QJsonObject &) { ++events; });
    QObject::connect(&client, &ProtocolClient::failed, [&](const QString &) { ++errors; });
    require(client.request("hello"), "first request accepted");
    require(!client.request("ping"), "single flight enforced");
    auto id = QJsonDocument::fromJson(sent).object()["id"].toInt();
    QByteArray line =
        QJsonDocument(QJsonObject{{"v", 1},
                                  {"id", id},
                                  {"ok", true},
                                  {"data", QJsonObject{{"name", QString::fromUtf8("测试设备")}}}})
            .toJson(QJsonDocument::Compact) +
        '\n';
    for (char byte : line)
        client.acceptBytes(QByteArray(1, byte), false);
    require(count == 1 && result["name"].toString() == QString::fromUtf8("测试设备"),
            "fragmented UTF-8 response");
    client.request("config.get");
    id = QJsonDocument::fromJson(sent).object()["id"].toInt();
    line =
        QJsonDocument(QJsonObject{{"v", 1}, {"id", id}, {"ok", true}}).toJson(QJsonDocument::Compact) + '\n';
    client.acceptBytes("boot log\n", true);
    client.acceptBytes(QByteArray(4103, 'x') + "@FBOX " + line, true);
    require(count == 1, "oversize suffix discarded");
    client.acceptBytes("@FBOX " + line, true);
    require(count == 2, "decoder recovers after oversize");
    client.acceptBytes("{\"v\":1,\"event\":\"telemetry\",\"data\":{}}\n", false);
    require(events == 1, "telemetry independent of RPC");
    client.request("config.save");
    id = QJsonDocument::fromJson(sent).object()["id"].toInt();
    client.acceptBytes(
        QJsonDocument(QJsonObject{{"v", 1}, {"id", id}, {"ok", false}, {"error", "STALE_REVISION"}})
                .toJson(QJsonDocument::Compact) +
            '\n',
        false);
    require(errors == 1 && !client.busy(), "device rejection clears pending request");
    client.request("ping");
    client.reset();
    require(!client.busy(), "disconnect resets pending state");
    puts("Qt protocol tests passed");
    return 0;
}
