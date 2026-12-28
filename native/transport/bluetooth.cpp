#include "link.h"

#include <QComboBox>
#include <QLineEdit>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QUuid>
#ifdef Q_OS_WIN
#include "winble.h"
#include <QFutureWatcher>
#include <QPromise>
#include <QThreadPool>
#elif defined(Q_OS_MACOS)
#include <QCoreApplication>
#include <QPermissions>
#include <QtBluetooth/QBluetoothDeviceDiscoveryAgent>
#include <QtBluetooth/QLowEnergyController>
#include <QtBluetooth/QLowEnergyService>
#endif

namespace {
// 每个已枚举设备只向网页公开一个会话内 ID。Windows 路径始终留在原生控件中。
constexpr int idRole = Qt::UserRole + 1;

QString normalizedUuid(QString text) {
    text = text.trimmed();
    static const QRegularExpression abbreviated(
        R"(\A(?:0[xX])?([0-9a-fA-F]{4}|[0-9a-fA-F]{8})\z)");
    const auto match = abbreviated.match(text);
    if (match.hasMatch()) {
        const auto shortId = match.captured(1);
        if (!shortId.toUInt(nullptr, 16))
            return {};
        text = shortId.rightJustified(8, '0') + "-0000-1000-8000-00805f9b34fb";
    }
    if (text.startsWith('{') && text.endsWith('}'))
        text = text.mid(1, text.size() - 2);
    const auto uuid = QUuid::fromString(text);
    if (uuid.isNull() || text.size() != 36)
        return {};
    const auto result = uuid.toString(QUuid::WithoutBraces);
    return result.compare(text, Qt::CaseInsensitive) == 0 ? result : QString();
}

bool readable(const QJsonArray &services, const QString &service, const QString &characteristic) {
    if (service.isEmpty() || characteristic.isEmpty())
        return false;
    int serviceCount = 0, attributeCount = 0;
    for (const auto &item : services) {
        const auto record = item.toObject();
        if (record["uuid"] != service)
            continue;
        ++serviceCount;
        for (const auto &attribute : record["characteristics"].toArray()) {
            const auto object = attribute.toObject();
            if (object["uuid"] != characteristic)
                continue;
            if (!object["read"].toBool())
                return false;
            ++attributeCount;
        }
    }
    return serviceCount == 1 && attributeCount == 1;
}

#ifdef Q_OS_WIN
struct Discovery {
    QList<WinBle::Device> devices;
    QJsonArray services;
    QByteArray value;
    QString error;
};

// SetupAPI 和 GATT 的阻塞工作不触碰 QWidget。窗口销毁时 watcher 会自动解除回调。
template <class Done>
void query(QObject *owner, const QString &path, Done done, const QString &service = {},
           const QString &characteristic = {}) {
    auto *watcher = new QFutureWatcher<Discovery>(owner);
    QObject::connect(watcher, &QFutureWatcher<Discovery>::finished, owner, [watcher, done] {
        watcher->deleteLater();
        done(watcher->result());
    });
    // Qt 6.5 的线程池接受可复制的任务。
    auto promise = std::make_shared<QPromise<Discovery>>();
    promise->start();
    watcher->setFuture(promise->future());
    QThreadPool::globalInstance()->start([promise, path, service, characteristic] {
        Discovery result;
        if (path.isEmpty())
            result.devices = WinBle::devices(&result.error);
        else if (!characteristic.isEmpty())
            result.value = WinBle::readValue(path, service, characteristic, &result.error);
        else
            result.services = WinBle::services(path, &result.error);
        promise->addResult(std::move(result));
        promise->finish();
    });
}
#elif defined(Q_OS_MACOS)
QBluetoothPermission bluetoothAccess() {
    QBluetoothPermission permission;
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    permission.setCommunicationModes(QBluetoothPermission::Access);
#endif
    return permission;
}

const auto permissionDenied = QStringLiteral("请在“系统设置 → 隐私与安全性 → 蓝牙”中允许 WaveTrace 访问蓝牙");

// Preview and one-shot reads use a short-lived central. Neither operation
// changes the terminal's current data source or enables notifications.
class GattQuery final : public QObject {
    using Done = std::function<void(const QJsonArray &, const QByteArray &, const QString &)>;
    Done done;
    QLowEnergyController *controller;
    QList<QBluetoothUuid> pending;
    QJsonArray results;
    QString service, characteristic;
    int remaining = 1024;

    void finish(const QString &error = {}, const QByteArray &value = {}) {
        if (!done)
            return;
        auto completed = std::move(done);
        done = {};
        if (controller) {
            disconnect(controller, nullptr, this, nullptr);
            controller->disconnectFromDevice();
        }
        deleteLater();
        completed(results, value, error);
    }

    void inspect(QLowEnergyService *gatt) {
        if (!done)
            return;
        const auto attributes = gatt->characteristics();
        if (!characteristic.isEmpty()) {
            QLowEnergyCharacteristic target;
            for (const auto &ch : attributes) {
                if (ch.uuid().toString(QUuid::WithoutBraces) != characteristic)
                    continue;
                if (target.isValid() || !ch.properties().testFlag(QLowEnergyCharacteristic::Read))
                    return finish("特征不可读或不唯一，请重新发现服务");
                target = ch;
            }
            if (!target.isValid())
                return finish("未找到特征，请重新发现服务");
            connect(gatt, &QLowEnergyService::characteristicRead, this,
                    [this, target](const QLowEnergyCharacteristic &ch, const QByteArray &value) {
                        if (ch == target)
                            finish({}, value);
                    });
            gatt->readCharacteristic(target);
            return;
        }
        QJsonArray list;
        for (const auto &attr : attributes) {
            if (remaining-- <= 0)
                return finish("设备服务过多，已限制为 1024 个特征");
            using C = QLowEnergyCharacteristic;
            const auto p = attr.properties();
            list.append(QJsonObject{{"uuid", attr.uuid().toString(QUuid::WithoutBraces)},
                                    {"notify", p.testFlag(C::Notify) || p.testFlag(C::Indicate)},
                                    {"write", p.testFlag(C::Write) || p.testFlag(C::WriteNoResponse)},
                                    {"read", p.testFlag(C::Read)}});
        }
        results.append(QJsonObject{{"uuid", gatt->serviceUuid().toString(QUuid::WithoutBraces)},
                                   {"characteristics", list}});
        disconnect(gatt, nullptr, this, nullptr);
        QTimer::singleShot(0, this, [this] { next(); });
    }

    void next() {
        if (!done)
            return;
        if (pending.isEmpty())
            return finish();
        if (results.size() >= 128)
            return finish("设备服务过多，已限制为 128 个服务");
        auto *gatt = controller->createServiceObject(pending.takeFirst(), this);
        if (!gatt)
            return finish("无法访问 BLE 服务，请重新发现服务");
        connect(gatt, &QLowEnergyService::errorOccurred, this, [this] {
            finish("无法读取 BLE 服务，请检查配对状态和特征权限");
        });
        if (gatt->state() == QLowEnergyService::RemoteServiceDiscovered)
            return inspect(gatt);
        connect(gatt, &QLowEnergyService::stateChanged, this, [this, gatt](auto state) {
            if (state == QLowEnergyService::RemoteServiceDiscovered)
                inspect(gatt);
            else if (state == QLowEnergyService::InvalidService)
                finish("BLE 服务已失效");
        });
        gatt->discoverDetails(QLowEnergyService::SkipValueDiscovery);
    }

public:
    GattQuery(QObject *owner, const QBluetoothDeviceInfo &device, Done callback,
              const QString &sid = {}, const QString &cid = {})
        : QObject(owner), done(std::move(callback)), controller(QLowEnergyController::createCentral(device, this)),
          service(sid), characteristic(cid) {}

    void start() {
        if (!controller)
            return finish("无法创建蓝牙连接");
        connect(controller, &QLowEnergyController::errorOccurred, this, [this] {
            finish("蓝牙连接失败 · " + controller->errorString());
        });
        connect(controller, &QLowEnergyController::disconnected, this, [this] { finish("BLE 已断开"); });
        connect(controller, &QLowEnergyController::connected, controller, &QLowEnergyController::discoverServices);
        connect(controller, &QLowEnergyController::discoveryFinished, this, [this] {
            pending = controller->services();
            if (!service.isEmpty()) {
                const QBluetoothUuid uuid{QUuid(service)};
                if (pending.count(uuid) != 1)
                    return finish("设备服务已变化，请重新发现服务");
                pending = {uuid};
            }
            next();
        });
        QTimer::singleShot(30000, this, [this] { finish("读取 BLE 服务超时，请检查设备后重试"); });
        controller->connectToDevice();
    }
};
#endif
} // namespace

QJsonObject LinkPanel::bluetoothState() const {
    QJsonArray list;
    for (int i = 0; i < ble->count(); ++i)
        list.append(QJsonObject{{"id", ble->itemData(i, idRole).toString()}, {"name", ble->itemText(i)}});
    return {{"devices", list},
            {"device", ble->currentData(idRole).toString()},
            {"service", get("service")},
            {"notify", get("notify")},
            {"writable", get("writable")},
            {"busy", bleBusy},
            {"serviceDevice", bleServiceDevice},
            {"services", bleServices},
            {"maxWrite", bleWriteLimit}};
}

QString LinkPanel::refreshBluetooth() {
    if (active() || bleBusy)
        return "请先断开连接并等待扫描结束";
#ifdef Q_OS_WIN
    bleBusy = true;
    emit stateChanged();
    query(this, {}, [this](const Discovery &result) {
        bleBusy = false;
        const auto oldPath = ble->currentData().toString();
        QMap<QString, QString> ids;
        for (int i = 0; i < ble->count(); ++i)
            ids.insert(ble->itemData(i).toString(), ble->itemData(i, idRole).toString());
        {
            QSignalBlocker block(ble);
            ble->clear();
            for (const auto &device : result.devices) {
                auto id = ids.value(device.path);
                if (id.isEmpty())
                    id = QUuid::createUuid().toString(QUuid::WithoutBraces);
                ble->addItem(device.name, device.path);
                ble->setItemData(ble->count() - 1, device.name, Qt::ToolTipRole);
                ble->setItemData(ble->count() - 1, id, idRole);
            }
            const int index = oldPath.isEmpty() && ble->count() == 1 ? 0 : ble->findData(oldPath);
            ble->setCurrentIndex(index);
        }
        bleServices = {};
        bleServiceDevice.clear();
        emit stateChanged();
        if (!result.error.isEmpty())
            emit message(result.error, true);
        else
            emit message(ble->count() ? QString("找到 %1 个 BLE 设备").arg(ble->count())
                                      : QStringLiteral("未找到 BLE 设备，请在 Windows 设置中配对后刷新"),
                         false);
    });
#elif defined(Q_OS_MACOS)
    const auto permission = bluetoothAccess();
    const auto access = QCoreApplication::instance()->checkPermission(permission);
    if (access == Qt::PermissionStatus::Denied)
        return permissionDenied;
    bleBusy = true;
    emit stateChanged();
    if (access == Qt::PermissionStatus::Undetermined) {
        QCoreApplication::instance()->requestPermission(permission, this, [this](const QPermission &result) {
            bleBusy = false;
            if (result.status() != Qt::PermissionStatus::Granted) {
                emit message(permissionDenied, true);
            } else if (!active()) {
                const auto error = refreshBluetooth();
                if (!error.isEmpty())
                    emit message(error, true);
            }
            emit stateChanged();
        });
        return {};
    }
    auto *agent = new QBluetoothDeviceDiscoveryAgent(this);
    scanner = agent;
    agent->setLowEnergyDiscoveryTimeout(6000);
    const auto finish = [this, agent](const QString &error) {
        if (scanner != agent)
            return;
        scanner = nullptr;
        bleBusy = false;
        agent->deleteLater();
        if (!error.isEmpty()) {
            emit stateChanged();
            emit message(error, true);
            return;
        }
        // CoreBluetooth 不提供 MAC 地址，原生层以系统 UUID 去重，网页仅接收会话内 ID。
        const auto old = ble->currentData().toString();
        QMap<QString, QString> ids;
        for (int i = 0; i < ble->count(); ++i)
            ids.insert(ble->itemData(i).toString(), ble->itemData(i, idRole).toString());
        {
            QSignalBlocker block(ble);
            bleList.clear();
            ble->clear();
            const auto found = agent->discoveredDevices();
            for (const auto &device : found) {
                if (!device.isValid() || device.deviceUuid().isNull() ||
                    !device.coreConfigurations().testFlag(QBluetoothDeviceInfo::LowEnergyCoreConfiguration))
                    continue;
                const auto key = device.deviceUuid().toString(QUuid::WithoutBraces);
                if (ble->findData(key) >= 0)
                    continue;
                auto id = ids.value(key);
                if (id.isEmpty())
                    id = QUuid::createUuid().toString(QUuid::WithoutBraces);
                const auto name = device.name().simplified().left(96);
                bleList.append(device);
                ble->addItem((name.isEmpty() ? QStringLiteral("BLE") : name) + " · " + id.left(6), key);
                ble->setItemData(ble->count() - 1, id, idRole);
            }
            ble->setCurrentIndex(old.isEmpty() && ble->count() == 1 ? 0 : ble->findData(old));
        }
        bleServices = {};
        bleServiceDevice.clear();
        emit stateChanged();
        emit message(ble->count() ? QString("找到 %1 个 BLE 设备").arg(ble->count())
                                  : QStringLiteral("未发现 BLE 设备，请确认设备正在广播后重试"), false);
    };
    connect(agent, &QBluetoothDeviceDiscoveryAgent::finished, this, [finish] { finish({}); });
    connect(agent, &QBluetoothDeviceDiscoveryAgent::canceled, this, [finish] { finish("蓝牙扫描已取消"); });
    connect(agent, &QBluetoothDeviceDiscoveryAgent::errorOccurred, this, [agent, finish](auto error) {
        finish(error == QBluetoothDeviceDiscoveryAgent::MissingPermissionsError ? permissionDenied
               : error == QBluetoothDeviceDiscoveryAgent::PoweredOffError ? QStringLiteral("请先打开系统蓝牙")
               : QStringLiteral("蓝牙扫描失败 · ") + agent->errorString());
    });
    QTimer::singleShot(15000, agent, [agent, finish] {
        finish("扫描 BLE 设备超时");
        agent->stop();
    });
    agent->start(QBluetoothDeviceDiscoveryAgent::LowEnergyMethod);
#else
    kind->setCurrentIndex(kind->findData("ble"));
    scan();
#endif
    return {};
}

QString LinkPanel::discoverBluetooth(const QString &id) {
    if (active() || bleBusy)
        return "请先断开连接并等待扫描结束";
    const int index = ble->findData(id, idRole);
    if (id.isEmpty() || index < 0)
        return "请选择列表中的 BLE 设备";
#ifdef Q_OS_WIN
    const auto path = ble->itemData(index).toString();
    if (path.isEmpty())
        return "请重新刷新已配对设备";
    ble->setCurrentIndex(index);
    bleBusy = true;
    bleServices = {};
    bleServiceDevice.clear();
    emit stateChanged();
    query(this, path, [this, id](const Discovery &result) {
        bleBusy = false;
        bleServices = result.services;
        bleServiceDevice = id;
        emit stateChanged();
        if (!result.error.isEmpty())
            emit message(result.error, true);
        else
            emit message(QString("读取到 %1 个 GATT 服务").arg(bleServices.size()), false);
    });
    return {};
#elif defined(Q_OS_MACOS)
    if (QCoreApplication::instance()->checkPermission(bluetoothAccess()) != Qt::PermissionStatus::Granted)
        return permissionDenied;
    if (index >= bleList.size())
        return "请重新扫描 BLE 设备";
    ble->setCurrentIndex(index);
    bleBusy = true;
    bleServices = {};
    bleServiceDevice.clear();
    emit stateChanged();
    auto *probe = new GattQuery(this, bleList.at(index), [this, id](const QJsonArray &services,
                                                                   const QByteArray &, const QString &error) {
        bleBusy = false;
        bleServices = services;
        bleServiceDevice = id;
        emit stateChanged();
        if (!error.isEmpty())
            emit message(error, true);
        else
            emit message(QString("读取到 %1 个 GATT 服务").arg(bleServices.size()), false);
    });
    probe->start();
    return {};
#else
    return "当前系统不支持预览 GATT 服务，请手动填写 UUID";
#endif
}

QString LinkPanel::readBluetooth(const QString &id, const QString &service, const QString &characteristic) {
    if (active() || bleBusy)
        return "请先断开连接并等待蓝牙操作结束";
    const int index = ble->findData(id, idRole);
    if (id.isEmpty() || index < 0 || id != bleServiceDevice)
        return "请先为当前设备发现 GATT 服务";
    const auto sid = normalizedUuid(service), cid = normalizedUuid(characteristic);
    if (!readable(bleServices, sid, cid))
        return "请选择已发现且可读的唯一特征";
#ifdef Q_OS_WIN
    const auto path = ble->itemData(index).toString();
    if (path.isEmpty())
        return "请重新刷新已配对设备";
    bleBusy = true;
    emit stateChanged();
    query(this, path, [this, id, sid, cid](const Discovery &result) {
        bleBusy = false;
        emit stateChanged();
        if (!result.error.isEmpty())
            emit message(result.error, true);
        else if (!active() && bleServiceDevice == id)
            emit bluetoothValue(id, sid, cid, result.value);
    }, sid, cid);
    return {};
#elif defined(Q_OS_MACOS)
    if (QCoreApplication::instance()->checkPermission(bluetoothAccess()) != Qt::PermissionStatus::Granted)
        return permissionDenied;
    if (index >= bleList.size())
        return "请重新扫描 BLE 设备";
    bleBusy = true;
    emit stateChanged();
    auto *probe = new GattQuery(this, bleList.at(index),
        [this, id, sid, cid](const QJsonArray &, const QByteArray &value, const QString &error) {
            bleBusy = false;
            emit stateChanged();
            if (!error.isEmpty())
                emit message(error, true);
            else if (!active() && bleServiceDevice == id)
                emit bluetoothValue(id, sid, cid, value);
        }, sid, cid);
    probe->start();
    return {};
#else
    return "当前系统不支持 GATT 单次读取";
#endif
}

QString LinkPanel::configureBluetooth(const QJsonObject &config) {
    if (active() || bleBusy)
        return "请先断开连接并等待扫描结束";
#ifdef Q_OS_MACOS
    if (QCoreApplication::instance()->checkPermission(bluetoothAccess()) != Qt::PermissionStatus::Granted)
        return "请先允许 WaveTrace 访问蓝牙并刷新设备列表";
#endif
    const auto id = config["device"].toString();
    const int index = ble->findData(id, idRole);
    if (id.isEmpty() || index < 0)
        return "请选择列表中的 BLE 设备";
    const auto service = normalizedUuid(config["service"].toString());
    const auto notify = normalizedUuid(config["notify"].toString());
    const auto writable = normalizedUuid(config["writable"].toString());
    if (service.isEmpty() || notify.isEmpty() || writable.isEmpty())
        return "请填写有效的服务、通知和写入 UUID，支持 16、32 或 128 位";
    // 全部验证通过后再更新，不改变串口、网络和其他数据源的设置。
    ble->setCurrentIndex(index);
    static_cast<QLineEdit *>(fields["service"])->setText(service);
    static_cast<QLineEdit *>(fields["notify"])->setText(notify);
    static_cast<QLineEdit *>(fields["writable"])->setText(writable);
    kind->setCurrentIndex(kind->findData("ble"));
    return {};
}
