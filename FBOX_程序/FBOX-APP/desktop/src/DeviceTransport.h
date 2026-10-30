#pragma once
#include <QBluetoothDeviceDiscoveryAgent>
#include <QBluetoothLocalDevice>
#include <QLowEnergyController>
#include <QLowEnergyService>
#include <QObject>
#include <QPointer>
#include <QSerialPort>
#include <QTimer>

/** USB CDC / authenticated BLE adapters. All operations are asynchronous on the
 * owning Qt thread. Disconnect invalidates GATT objects and discards queued bytes.
 */
class DeviceTransport final : public QObject {
    Q_OBJECT
  public:
    explicit DeviceTransport(QObject *parent = nullptr);
    void scan(bool bluetooth);
    void open(int index, bool bluetooth);
    void close();
    void write(const QByteArray &bytes);
    void unpair();
    bool isUsb() const {
        return usb_;
    }
  signals:
    void devicesFound(const QStringList &names);
    void ready();
    void received(const QByteArray &bytes, bool usb);
    void closed();
    void error(const QString &message);
    void status(const QString &message);

  private:
    void connectGatt();
    void fail(const QString &message);
    void writeNext();
    QSerialPort serial_;
    QBluetoothDeviceDiscoveryAgent scanner_;
    QBluetoothLocalDevice adapter_;
    QList<QBluetoothDeviceInfo> devices_;
    QStringList ports_;
    QBluetoothDeviceInfo selected_;
    QPointer<QLowEnergyController> controller_;
    QPointer<QLowEnergyService> service_;
    QLowEnergyCharacteristic rx_;
    QByteArray outgoing_;
    QTimer deadline_;
    bool usb_ = true, connecting_ = false, pairing_ = false, ready_ = false, writeInFlight_ = false;
};
