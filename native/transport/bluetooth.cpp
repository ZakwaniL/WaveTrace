#include "link.h"

#include <QComboBox>
#include <QLineEdit>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QUuid>
#ifdef Q_OS_WIN
#include "winble.h"
#include <QFutureWatcher>
#include <QPromise>
#include <QThreadPool>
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
            {"maxWrite", 512}};
}

QString LinkPanel::refreshBluetooth() {
    if (active() || bleBusy)
        return "请先断开连接并等待扫描结束";
    if (QStandardPaths::isTestModeEnabled())
        return "离线测试不访问蓝牙设备";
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
    if (QStandardPaths::isTestModeEnabled())
        return "离线测试不访问蓝牙设备";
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
    if (QStandardPaths::isTestModeEnabled())
        return "离线测试不访问蓝牙设备";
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
#else
    return "当前系统不支持 GATT 单次读取";
#endif
}

QString LinkPanel::configureBluetooth(const QJsonObject &config) {
    if (active() || bleBusy)
        return "请先断开连接并等待扫描结束";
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

QString bluetoothSettingsTest() {
    if (normalizedUuid("0x180F") != "0000180f-0000-1000-8000-00805f9b34fb" ||
        normalizedUuid("12345678") != "12345678-0000-1000-8000-00805f9b34fb" ||
        normalizedUuid("{6E400001-B5A3-F393-E0A9-E50E24DCCA9E}") != "6e400001-b5a3-f393-e0a9-e50e24dcca9e" ||
        !normalizedUuid("123").isEmpty() || !normalizedUuid("0000").isEmpty() ||
        !normalizedUuid("6e400001-b5a3-f393-e0a9-e50e24dcca9e!").isEmpty())
        return "BLE UUID 格式校验失败";
    const auto battery = normalizedUuid("180f"), level = normalizedUuid("2a19");
    const auto writeOnly = normalizedUuid("ff01");
    const QJsonArray attributes{QJsonObject{{"uuid", level}, {"read", true}},
                                QJsonObject{{"uuid", writeOnly}, {"read", false}}};
    const QJsonObject service{{"uuid", battery}, {"characteristics", attributes}};
    if (!readable({service}, battery, level) || readable({service}, battery, writeOnly) ||
        readable({service}, level, battery) || readable({service, service}, battery, level) ||
        readable({service}, battery, {}) || readable({}, battery, level))
        return "BLE 单次读取的服务和特征校验失败";
    LinkPanel panel;
    const auto state = panel.bluetoothState();
    auto config = state;
    config["device"] = "not-enumerated";
    if (panel.configureBluetooth(config).isEmpty() || panel.discoverBluetooth("not-enumerated").isEmpty() ||
        panel.readBluetooth("not-enumerated", battery, level).isEmpty() ||
        panel.active() || panel.type() != "serial" || panel.bluetoothState() != state)
        return "非法 BLE 设备标识改变了连接状态";
    return {};
}
