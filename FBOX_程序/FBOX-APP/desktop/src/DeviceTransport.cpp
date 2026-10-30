#include "DeviceTransport.h"
#include <QBluetoothUuid>
#include <QSerialPortInfo>

namespace {
const QBluetoothUuid serviceId(QStringLiteral("fbb00001-6a50-4f42-8a21-65b079080001"));
const QBluetoothUuid rxId(QStringLiteral("fbb00002-6a50-4f42-8a21-65b079080001"));
const QBluetoothUuid txId(QStringLiteral("fbb00003-6a50-4f42-8a21-65b079080001"));
} // namespace

DeviceTransport::DeviceTransport(QObject *parent) : QObject(parent) {
    deadline_.setSingleShot(true);
    connect(&deadline_, &QTimer::timeout, this,
            [this] { fail(QStringLiteral("连接或蓝牙操作超时，请重试")); });
    connect(&serial_, &QSerialPort::readyRead, this, [this] { emit received(serial_.readAll(), true); });
    connect(&serial_, &QSerialPort::errorOccurred, this, [this](QSerialPort::SerialPortError code) {
        if (code == QSerialPort::ResourceError || code == QSerialPort::DeviceNotFoundError)
            fail(QStringLiteral("USB 设备已断开或不可用"));
    });
    scanner_.setLowEnergyDiscoveryTimeout(6000);
    connect(&scanner_, &QBluetoothDeviceDiscoveryAgent::deviceDiscovered, this,
            [this](const QBluetoothDeviceInfo &info) {
                if (!(info.coreConfigurations() & QBluetoothDeviceInfo::LowEnergyCoreConfiguration))
                    return;
                if (!info.serviceUuids().contains(serviceId) && !info.name().startsWith("FBOX-"))
                    return;
                for (const auto &existing : devices_)
                    if (existing.address() == info.address())
                        return;
                devices_.append(info);
            });
    connect(&scanner_, &QBluetoothDeviceDiscoveryAgent::finished, this, [this] {
        QStringList names;
        for (const auto &device : devices_)
            names << device.name() + " · " + device.address().toString();
        emit devicesFound(names);
        emit status(QStringLiteral("搜索完成，共 %1 台设备").arg(names.size()));
    });
    connect(&scanner_, &QBluetoothDeviceDiscoveryAgent::errorOccurred, this,
            [this] { emit error(scanner_.errorString()); });
    connect(&adapter_, &QBluetoothLocalDevice::pairingFinished, this,
            [this](const QBluetoothAddress &address, QBluetoothLocalDevice::Pairing state) {
                if (address != selected_.address())
                    return;
                if (pairing_ && state != QBluetoothLocalDevice::Unpaired) {
                    pairing_ = false;
                    connectGatt();
                } else if (!connecting_ && state == QBluetoothLocalDevice::Unpaired)
                    emit status(QStringLiteral("已解除系统绑定"));
            });
    connect(&adapter_, &QBluetoothLocalDevice::errorOccurred, this, [this] {
        if (pairing_)
            fail(QStringLiteral("系统蓝牙配对失败或被取消；请重试并输入设备 PIN"));
    });
}

void DeviceTransport::scan(bool bluetooth) {
    scanner_.stop();
    devices_.clear();
    ports_.clear();
    if (bluetooth) {
        if (!adapter_.isValid()) {
            emit error(QStringLiteral("未发现可用蓝牙适配器"));
            return;
        }
        emit status(QStringLiteral("搜索中：设备屏幕朝上保持 3 秒"));
        scanner_.start(QBluetoothDeviceDiscoveryAgent::LowEnergyMethod);
    } else {
        QStringList names;
        for (const auto &port : QSerialPortInfo::availablePorts()) {
            ports_ << port.portName();
            names << port.portName() + " · " + port.description();
        }
        emit devicesFound(names);
    }
}

void DeviceTransport::open(int index, bool bluetooth) {
    close();
    scanner_.stop();
    usb_ = !bluetooth;
    if (usb_) {
        if (index < 0 || index >= ports_.size()) {
            emit error(QStringLiteral("请先选择 USB 设备"));
            return;
        }
        serial_.setPortName(ports_[index]);
        serial_.setBaudRate(115200);
        if (!serial_.open(QIODevice::ReadWrite)) {
            emit error(serial_.errorString());
            return;
        }
        serial_.setDataTerminalReady(true);
        ready_ = true;
        QTimer::singleShot(150, this, [this] {
            if (serial_.isOpen())
                emit ready();
        });
        return;
    }
    if (index < 0 || index >= devices_.size()) {
        emit error(QStringLiteral("请先选择蓝牙设备"));
        return;
    }
    selected_ = devices_[index];
    connecting_ = true;
    deadline_.start(90000);
    if (adapter_.pairingStatus(selected_.address()) == QBluetoothLocalDevice::Unpaired) {
        pairing_ = true;
        emit status(QStringLiteral("请在 Windows 系统配对窗口输入设备屏幕上的 PIN"));
        adapter_.requestPairing(selected_.address(), QBluetoothLocalDevice::Paired);
    } else
        connectGatt();
}

void DeviceTransport::connectGatt() {
    if (!connecting_)
        return;
    auto *controller = QLowEnergyController::createCentral(selected_, this);
    controller_ = controller;
    connect(controller, &QLowEnergyController::connected, controller,
            &QLowEnergyController::discoverServices);
    connect(controller, &QLowEnergyController::errorOccurred, this, [this, controller] {
        if (controller_ == controller)
            fail(controller->errorString());
    });
    connect(controller, &QLowEnergyController::disconnected, this, [this, controller] {
        if (controller_ == controller)
            close();
    });
    connect(controller, &QLowEnergyController::discoveryFinished, this, [this, controller] {
        if (controller_ != controller)
            return;
        auto *service = controller->createServiceObject(serviceId, this);
        service_ = service;
        if (!service) {
            fail(QStringLiteral("未发现 FBOX 控制服务，请确认固件版本"));
            return;
        }
        connect(service, &QLowEnergyService::errorOccurred, this, [this, service] {
            if (service_ == service)
                fail(QStringLiteral("GATT 操作失败，请检查系统配对状态后重连"));
        });
        connect(service, &QLowEnergyService::characteristicChanged, this,
                [this](const QLowEnergyCharacteristic &c, const QByteArray &bytes) {
                    if (c.uuid() == txId)
                        emit received(bytes, false);
                });
        connect(service, &QLowEnergyService::characteristicWritten, this,
                [this](const QLowEnergyCharacteristic &, const QByteArray &) {
                    writeInFlight_ = false;
                    writeNext();
                });
        connect(service, &QLowEnergyService::descriptorWritten, this,
                [this](const QLowEnergyDescriptor &, const QByteArray &) {
                    deadline_.stop();
                    connecting_ = false;
                    ready_ = true;
                    emit ready();
                });
        connect(service, &QLowEnergyService::stateChanged, this,
                [this, service](QLowEnergyService::ServiceState state) {
                    if (service_ != service || state != QLowEnergyService::RemoteServiceDiscovered)
                        return;
                    rx_ = service->characteristic(rxId);
                    auto tx = service->characteristic(txId);
                    auto cccd =
                        tx.descriptor(QBluetoothUuid::DescriptorType::ClientCharacteristicConfiguration);
                    if (!rx_.isValid() || !cccd.isValid()) {
                        fail(QStringLiteral("设备控制通道不完整"));
                        return;
                    }
                    service->writeDescriptor(cccd, QByteArray::fromHex("0100"));
                });
        service->discoverDetails();
    });
    controller->connectToDevice();
}

void DeviceTransport::write(const QByteArray &bytes) {
    if (!ready_) {
        emit error(QStringLiteral("连接尚未就绪"));
        return;
    }
    if (usb_) {
        if (serial_.write(bytes) != bytes.size())
            fail(QStringLiteral("USB 写入失败"));
    } else {
        if (!outgoing_.isEmpty()) {
            fail(QStringLiteral("蓝牙发送队列冲突"));
            return;
        }
        outgoing_ = bytes;
        writeNext();
    }
}

void DeviceTransport::writeNext() {
    if (writeInFlight_)
        return;
    if (outgoing_.isEmpty()) {
        deadline_.stop();
        return;
    }
    if (!service_)
        return;
    const auto chunk = outgoing_.left(20);
    outgoing_.remove(0, chunk.size());
    writeInFlight_ = true;
    deadline_.start(10000);
    service_->writeCharacteristic(rx_, chunk, QLowEnergyService::WriteWithResponse);
}

void DeviceTransport::close() {
    const bool active = ready_ || connecting_;
    deadline_.stop();
    connecting_ = pairing_ = ready_ = writeInFlight_ = false;
    outgoing_.clear();
    if (serial_.isOpen())
        serial_.close();
    if (service_) {
        service_->disconnect(this);
        service_->deleteLater();
        service_ = nullptr;
    }
    if (controller_) {
        controller_->disconnect(this);
        controller_->disconnectFromDevice();
        controller_->deleteLater();
        controller_ = nullptr;
    }
    rx_ = {};
    if (active)
        emit closed();
}

void DeviceTransport::unpair() {
    close();
    if (!selected_.isValid()) {
        emit error(QStringLiteral("请先选择或连接过蓝牙设备"));
        return;
    }
    adapter_.requestPairing(selected_.address(), QBluetoothLocalDevice::Unpaired);
}

void DeviceTransport::fail(const QString &message) {
    close();
    emit error(message);
}
