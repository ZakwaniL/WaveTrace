#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <setupapi.h>
#include <initguid.h>
#include <bluetoothleapis.h>
#include <devpkey.h>

#include "winble.h"
#include <QObject>
#include <QRegularExpression>
#include <QUuid>
#include <cstring>
#include <map>
#include <mutex>
#include <vector>

namespace WinBle {
namespace {
struct Interface {
    Device device;
    QUuid container;
};

struct DeviceSet {
    HDEVINFO handle;
    ~DeviceSet() {
        if (handle != INVALID_HANDLE_VALUE)
            SetupDiDestroyDeviceInfoList(handle);
    }
};

struct File {
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~File() { close(); }
    void close() {
        if (handle != INVALID_HANDLE_VALUE)
            CloseHandle(handle);
        handle = INVALID_HANDLE_VALUE;
    }
    bool open(const QString &path, DWORD access = GENERIC_READ | GENERIC_WRITE) {
        close();
        handle =
            CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()), access, FILE_SHARE_READ | FILE_SHARE_WRITE,
                        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        return handle != INVALID_HANDLE_VALUE;
    }
};

QString describe(const QString &step, HRESULT hr) {
    wchar_t message[384]{};
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, DWORD(hr), 0, message,
                   DWORD(std::size(message)), nullptr);
    return QString("BLE · %1  (0x%2)  %3")
        .arg(step)
        .arg(quint32(hr), 8, 16, QChar('0'))
        .arg(QString::fromWCharArray(message).trimmed())
        .trimmed();
}

QList<Interface> interfaces(const GUID &type, QString *error = nullptr) {
    QList<Interface> result;
    DeviceSet set{SetupDiGetClassDevsW(&type, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE)};
    if (set.handle == INVALID_HANDLE_VALUE) {
        if (error)
            *error = describe("无法枚举设备", HRESULT_FROM_WIN32(GetLastError()));
        return {};
    }
    for (DWORD i = 0;; ++i) {
        SP_DEVICE_INTERFACE_DATA iface{};
        iface.cbSize = sizeof(iface);
        if (!SetupDiEnumDeviceInterfaces(set.handle, nullptr, &type, i, &iface)) {
            DWORD reason = GetLastError();
            if (error && reason != ERROR_NO_MORE_ITEMS)
                *error = describe("枚举设备失败", HRESULT_FROM_WIN32(reason));
            break;
        }
        DWORD bytes = 0;
        SetupDiGetDeviceInterfaceDetailW(set.handle, &iface, nullptr, 0, &bytes, nullptr);
        if (bytes < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W))
            continue;
        std::vector<BYTE> buffer(bytes);
        auto detail = reinterpret_cast<PSP_DEVICE_INTERFACE_DETAIL_DATA_W>(buffer.data());
        detail->cbSize = sizeof(*detail);
        SP_DEVINFO_DATA info{};
        info.cbSize = sizeof(info);
        if (!SetupDiGetDeviceInterfaceDetailW(set.handle, &iface, detail, bytes, nullptr, &info))
            continue;
        QString path = QString::fromWCharArray(detail->DevicePath);
        wchar_t title[512]{};
        DEVPROPTYPE prop = 0;
        if (!SetupDiGetDeviceRegistryPropertyW(set.handle, &info, SPDRP_FRIENDLYNAME, nullptr,
                                               reinterpret_cast<PBYTE>(title), sizeof(title) - 2, nullptr) &&
            !SetupDiGetDevicePropertyW(set.handle, &info, &DEVPKEY_Device_BusReportedDeviceDesc, &prop,
                                       reinterpret_cast<PBYTE>(title), sizeof(title) - 2, nullptr, 0))
            SetupDiGetDeviceRegistryPropertyW(set.handle, &info, SPDRP_DEVICEDESC, nullptr,
                                              reinterpret_cast<PBYTE>(title), sizeof(title) - 2, nullptr);
        GUID id{};
        if (!SetupDiGetDevicePropertyW(set.handle, &info, &DEVPKEY_Device_ContainerId, &prop,
                                       reinterpret_cast<PBYTE>(&id), sizeof(id), nullptr, 0) ||
            prop != DEVPROP_TYPE_GUID)
            id = {};
        QString name = QString::fromWCharArray(title).trimmed();
        if (name.isEmpty())
            name = "BLE";
        static const QRegularExpression address("dev_([0-9a-f]{12})",
                                                QRegularExpression::CaseInsensitiveOption);
        auto match = address.match(path);
        if (match.hasMatch())
            name += " · " + match.captured(1).toUpper();
        result.append(Interface{{name, path}, QUuid(id)});
    }
    return result;
}

QUuid uuid(QString s) {
    s = s.trimmed();
    if (s.startsWith("0x", Qt::CaseInsensitive))
        s.remove(0, 2);
    static const QRegularExpression shortForm("^(?:[0-9a-fA-F]{4}|[0-9a-fA-F]{8})$");
    if (shortForm.match(s).hasMatch())
        s = s.rightJustified(8, '0') + "-0000-1000-8000-00805f9b34fb";
    return QUuid::fromString(s);
}

QUuid uuid(const BTH_LE_UUID &id) {
    if (!id.IsShortUuid)
        return QUuid(id.Value.LongUuid);
    GUID canonical = BTH_LE_ATT_BLUETOOTH_BASE_GUID;
    canonical.Data1 = id.Value.ShortUuid;
    return QUuid(canonical);
}

template <class Item, class Query> HRESULT discover(std::vector<Item> &list, Query query) {
    USHORT count = 0;
    HRESULT hr = query(0, nullptr, &count);
    if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_MORE_DATA))
        return hr;
    if (!count)
        return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
    list.resize(count);
    USHORT actual = 0;
    hr = query(count, list.data(), &actual);
    if (FAILED(hr))
        return hr;
    if (!actual || actual > count)
        return HRESULT_FROM_WIN32(ERROR_INVALID_DATA);
    list.resize(actual);
    return S_OK;
}

// Use opaque subscription IDs. A native callback still in flight after closing
// or reopening a client cannot dereference a deleted session or reach a new one.
struct Receiver {
    QObject *context;
    std::function<void(QByteArray)> receive;
};
std::mutex receiversLock;
std::map<quintptr, std::shared_ptr<Receiver>> receivers;
quintptr nextReceiver = 1;

void CALLBACK changed(BTH_LE_GATT_EVENT_TYPE type, PVOID event, PVOID token) {
    if (type != CharacteristicValueChangedEvent || !event)
        return;
    auto payload = static_cast<PBLUETOOTH_GATT_VALUE_CHANGED_EVENT>(event)->CharacteristicValue;
    if (!payload || !payload->DataSize || payload->DataSize > BTH_LE_ATT_MAX_VALUE_SIZE)
        return;
    QByteArray data(reinterpret_cast<const char *>(payload->Data), payload->DataSize);
    std::lock_guard lock(receiversLock);
    auto it = receivers.find(reinterpret_cast<quintptr>(token));
    if (it == receivers.end())
        return;
    std::weak_ptr<Receiver> ref = it->second;
    QMetaObject::invokeMethod(
        it->second->context,
        [ref, data] {
            if (auto target = ref.lock())
                target->receive(data);
        },
        Qt::QueuedConnection);
}
} // namespace

QList<Device> devices(QString *error) {
    if (error)
        error->clear();
    QList<Device> result;
    for (const auto &row : interfaces(GUID_BLUETOOTHLE_DEVICE_INTERFACE, error))
        result.append(row.device);
    return result;
}

struct Client::Session {
    File device, service;
    HANDLE io = INVALID_HANDLE_VALUE;
    BLUETOOTH_GATT_EVENT_HANDLE event = nullptr;
    BTH_LE_GATT_CHARACTERISTIC tx{};
    BTH_LE_GATT_DESCRIPTOR cccd{};
    quintptr token = 0;
    bool subscribed = false;
    ~Session() {
        if (token) {
            std::lock_guard lock(receiversLock);
            receivers.erase(token);
        }
        if (event)
            BluetoothGATTUnregisterEvent(event, BLUETOOTH_GATT_FLAG_NONE);
        if (subscribed)
            configure(false, false);
    }
    HRESULT configure(bool notification, bool indication) {
        BTH_LE_GATT_DESCRIPTOR_VALUE value{};
        value.DescriptorType = ClientCharacteristicConfiguration;
        value.DescriptorUuid = cccd.DescriptorUuid;
        value.ClientCharacteristicConfiguration.IsSubscribeToNotification = notification;
        value.ClientCharacteristicConfiguration.IsSubscribeToIndication = indication;
        return BluetoothGATTSetDescriptorValue(io, &cccd, &value, BLUETOOTH_GATT_FLAG_NONE);
    }
};

Client::Client() = default;
Client::~Client() = default;

bool Client::open(const QString &path, const QString &service, const QString &notify, const QString &write,
                  QObject *context, std::function<void(QByteArray)> receive, QString *error) {
    session.reset();
    if (error)
        error->clear();
    auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return false;
    };
    QUuid serviceId = uuid(service), rxId = uuid(notify), txId = uuid(write);
    if (!context || !receive)
        return fail("BLE 回调无效");
    if (path.isEmpty())
        return fail("请先在 Windows 蓝牙设置中配对设备，然后刷新列表");
    if (serviceId.isNull() || rxId.isNull() || txId.isNull())
        return fail("检查服务、通知和写入 UUID，支持 16、32 或 128 位 UUID");
    Interface selected;
    for (const auto &row : interfaces(GUID_BLUETOOTHLE_DEVICE_INTERFACE, error)) {
        if (row.device.path == path) {
            selected = row;
            break;
        }
    }
    if (selected.device.path.isEmpty()) {
        if (error && !error->isEmpty())
            return false;
        return fail("未找到已配对的 BLE 设备，请刷新列表");
    }
    auto state = std::make_unique<Session>();
    if (!state->device.open(path) && !state->device.open(path, GENERIC_READ))
        return fail(describe("无法打开设备", HRESULT_FROM_WIN32(GetLastError())));
    const HANDLE device = state->device.handle;
    std::vector<BTH_LE_GATT_SERVICE> services;
    HRESULT hr = discover(services, [&](USHORT n, PBTH_LE_GATT_SERVICE p, USHORT *actual) {
        return BluetoothGATTGetServices(device, n, p, actual, BLUETOOTH_GATT_FLAG_NONE);
    });
    if (FAILED(hr))
        return fail(describe("读取服务失败", hr));
    auto parent = std::find_if(services.begin(), services.end(),
                               [&](const auto &item) { return uuid(item.ServiceUuid) == serviceId; });
    if (parent == services.end())
        return fail("设备未提供指定的 BLE 服务，请核对服务 UUID");

    // Prefer a service-specific device interface belonging to the selected
    // container. Some stacks expose the attributes only via the parent handle.
    state->io = device;
    std::vector<BTH_LE_GATT_CHARACTERISTIC> entries;
    auto characteristics = [&](HANDLE handle) {
        return discover(entries, [&](USHORT n, PBTH_LE_GATT_CHARACTERISTIC p, USHORT *actual) {
            return BluetoothGATTGetCharacteristics(handle, &*parent, n, p, actual, BLUETOOTH_GATT_FLAG_NONE);
        });
    };
    if (!selected.container.isNull()) {
        for (const GUID &type : {GUID(serviceId), GUID_BLUETOOTH_GATT_SERVICE_DEVICE_INTERFACE}) {
            for (const auto &row : interfaces(type)) {
                if (row.container != selected.container)
                    continue;
                if (QUuid(type) != serviceId &&
                    !row.device.path.contains(serviceId.toString(QUuid::WithoutBraces), Qt::CaseInsensitive))
                    continue;
                if (!state->service.open(row.device.path))
                    continue;
                if (SUCCEEDED(characteristics(state->service.handle))) {
                    state->io = state->service.handle;
                    break;
                }
                state->service.close();
            }
            if (state->io != device)
                break;
        }
    }
    if (state->io == device && FAILED(hr = characteristics(device)))
        return fail(describe("读取特征失败", hr));
    BTH_LE_GATT_CHARACTERISTIC rx{};
    for (auto &item : entries) {
        if (uuid(item.CharacteristicUuid) == rxId && (item.IsNotifiable || item.IsIndicatable))
            rx = item;
        if (uuid(item.CharacteristicUuid) == txId && (item.IsWritable || item.IsWritableWithoutResponse))
            state->tx = item;
    }
    if (!rx.AttributeHandle)
        return fail("未找到支持通知或指示的特征，请核对通知 UUID");
    if (!state->tx.AttributeHandle)
        return fail("未找到可写特征，请核对写入 UUID");
    std::vector<BTH_LE_GATT_DESCRIPTOR> descriptors;
    hr = discover(descriptors, [&](USHORT n, PBTH_LE_GATT_DESCRIPTOR p, USHORT *actual) {
        return BluetoothGATTGetDescriptors(state->io, &rx, n, p, actual, BLUETOOTH_GATT_FLAG_NONE);
    });
    if (FAILED(hr))
        return fail(describe("读取通知描述符失败", hr));
    for (auto &desc : descriptors) {
        if (desc.DescriptorType == ClientCharacteristicConfiguration) {
            state->cccd = desc;
            break;
        }
    }
    if (!state->cccd.AttributeHandle)
        return fail("通知特征缺少 CCCD 0x2902");
    {
        std::lock_guard lock(receiversLock);
        state->token = nextReceiver++;
        receivers.emplace(state->token, std::make_shared<Receiver>(Receiver{context, std::move(receive)}));
    }
    BLUETOOTH_GATT_VALUE_CHANGED_EVENT_REGISTRATION reg{};
    reg.NumCharacteristics = 1;
    reg.Characteristics[0] = rx;
    hr = BluetoothGATTRegisterEvent(state->io, CharacteristicValueChangedEvent, &reg, &changed,
                                    reinterpret_cast<void *>(state->token), &state->event,
                                    BLUETOOTH_GATT_FLAG_NONE);
    if (FAILED(hr))
        return fail(describe("注册通知失败", hr));
    hr = state->configure(rx.IsNotifiable, !rx.IsNotifiable && rx.IsIndicatable);
    if (FAILED(hr))
        return fail(describe("订阅通知失败，请检查设备权限或配对状态", hr));
    state->subscribed = true;
    session = std::move(state);
    return true;
}

bool Client::send(const QByteArray &data) {
    if (!session || data.isEmpty() || data.size() > BTH_LE_ATT_MAX_VALUE_SIZE)
        return false;
    std::vector<BYTE> storage(sizeof(BTH_LE_GATT_CHARACTERISTIC_VALUE) + size_t(data.size()));
    auto value = reinterpret_cast<PBTH_LE_GATT_CHARACTERISTIC_VALUE>(storage.data());
    value->DataSize = ULONG(data.size());
    std::memcpy(value->Data, data.constData(), size_t(data.size()));
    ULONG flags =
        session->tx.IsWritable ? BLUETOOTH_GATT_FLAG_NONE : BLUETOOTH_GATT_FLAG_WRITE_WITHOUT_RESPONSE;
    return SUCCEEDED(BluetoothGATTSetCharacteristicValue(session->io, &session->tx, value, 0, flags));
}
} // namespace WinBle
