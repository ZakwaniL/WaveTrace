#include "link.h"
#include "baud.h"
#include "../protocol/hex_input.h"
#include <algorithm>
#include <QtWidgets>
#include <QtNetwork>
#include <QtSerialPort/QSerialPort>
#include <QtSerialPort/QSerialPortInfo>
#include <QtSerialBus/QCanBus>
#include <QtSerialBus/QCanBusDevice>
#include <QtMqtt/QMqttClient>
#include <QtMqtt/QMqttSubscription>
#include <QtBluetooth/QBluetoothDeviceDiscoveryAgent>
#include <QtBluetooth/QLowEnergyController>
#include <QtBluetooth/QLowEnergyService>
#include <hidapi/hidapi.h>
#ifdef Q_OS_WIN
#include <windows.h>
#include "winble.h"
#endif

namespace {
constexpr int maxMqttFilters = 64;
constexpr int maxWillBytes = 32768;
constexpr qint64 maxSessionExpiry = 4294967295LL;
constexpr int maxTcpPeers = 32;
const QMap<QString, QMqttClient::ProtocolVersion> mqttVersions{
    {"3.1", QMqttClient::MQTT_3_1}, {"3.1.1", QMqttClient::MQTT_3_1_1}, {"5.0", QMqttClient::MQTT_5_0}};
const QString mqttVersionError = QStringLiteral("请选择 MQTT 3.1、3.1.1 或 5.0");

QString endpoint(const QHostAddress &address, quint16 port) {
    const auto host = address.toString();
    return (host.contains(':') ? "[" + host + "]" : host) + ":" + QString::number(port);
}

bool validPort(const QJsonValue &value) {
    const int number = value.toInt();
    return number >= 1 && number <= 65535;
}

// WTR 经 candump 解码时，用 8 位区分数值不超过 0x7FF 的扩展帧与标准帧。
QString canFrameNote(const QCanBusFrame &frame) {
    return QString("CAN %1")
        .arg(frame.frameId(), frame.hasExtendedFrameFormat() ? 8 : 3, 16, QChar('0'))
        .toUpper();
}

bool validIpv4(const QString &text) {
    return QHostAddress(text).protocol() == QAbstractSocket::IPv4Protocol;
}

bool validTcpHost(const QString &text) {
    return !text.isEmpty() && text.size() <= 253 && !text.contains(QChar::Null) &&
           !text.contains(QRegularExpression("[\\s/@?#]")) &&
           (!text.contains(':') || !QHostAddress(text).isNull());
}

bool validMqttString(const QString &v) {
    return !v.contains(QChar::Null) && v.size() <= 32767 && v.toUtf8().size() <= 65535;
}

QString checkMqttTopic(const QString &topic, int qos, bool filter) {
    if (qos < 0 || qos > 2)
        return "MQTT QoS 只能为 0、1 或 2";
    if (topic.isEmpty() || !validMqttString(topic) ||
        !(filter ? QMqttTopicFilter(topic).isValid() : QMqttTopicName(topic).isValid()))
        return filter ? "请检查 MQTT 订阅主题及通配符" : "请填写有效的发布主题，不能含有 + 或 #";
    return {};
}

QString checkMqttFilters(const QJsonArray &filters) {
    if (filters.size() > maxMqttFilters)
        return QString("最多订阅 %1 个主题").arg(maxMqttFilters);
    QSet<QString> seen;
    for (const auto entry : filters) {
        const auto item = entry.toObject();
        const auto topic = item["topic"].toString();
        const auto error = checkMqttTopic(topic, item["qos"].toInt(-1), true);
        if (!error.isEmpty())
            return error;
        if (seen.contains(topic))
            return "此 MQTT 主题已经在订阅列表中";
        seen.insert(topic);
    }
    return {};
}

QString decodeMqttWill(const QJsonValue &value, QByteArray &payload) {
    if (value.isUndefined())
        return {};
    const auto will = value.toObject();
    if (!will["enabled"].isBool())
        return "请选择是否启用 MQTT 遗嘱";
    if (!will["enabled"].toBool())
        return {};
    if (!checkMqttTopic(will["topic"].toString(), will["qos"].toInt(-1), false).isEmpty())
        return "请检查遗嘱主题与 QoS，主题不能含有 + 或 #";
    if (!will["retain"].isBool() || !will["payload"].isString())
        return "请检查遗嘱内容与保留选项";
    auto data = will["payload"].toString();
    if (data.size() > 5 * maxWillBytes)
        return "遗嘱消息过长";
    if (will["format"] == "hex") {
        payload = parseHexInput(data);
        if (payload.isEmpty())
            return "遗嘱内容需要完整的 HEX 字节";
    } else if (will["format"] == "text") {
        payload = data.toUtf8();
    } else {
        return "遗嘱仅支持文本或 HEX";
    }
    if (payload.isEmpty() || payload.size() > maxWillBytes)
        return "遗嘱消息限 1 至 32768 字节";
    return {};
}

QString checkMqttConfig(const QJsonObject &config) {
    const auto host = config["broker"].toString();
    const auto port = config["port"].toInt();
    const auto keepAlive = config["keepAlive"].toInt(-1);
    if (!validTcpHost(host.trimmed()) || port < 1 || port > 65535)
        return "请检查 MQTT 主机和端口";
    if (keepAlive < 0 || keepAlive > 65535)
        return "MQTT Keep Alive 范围为 0 至 65535 秒";
    if (!mqttVersions.contains(config["version"].toString()))
        return mqttVersionError;
    if (!config["tls"].isBool() || !config["subscriptions"].isArray() ||
        !config["cleanSession"].isBool() || !config["autoReconnect"].isBool())
        return "MQTT 连接配置格式错误";
    const int timeout = config["connectTimeout"].toInt();
    if (timeout < 1 || timeout > 120)
        return "MQTT 连接超时范围为 1 至 120 秒";
    const auto expiry = config["sessionExpiry"].toInteger(-1);
    if (expiry < 0 || expiry > maxSessionExpiry)
        return "MQTT 会话过期时间范围为 0 至 4294967295 秒";
    if ((!config["cleanSession"].toBool() || (config["version"] == "5.0" && expiry > 0)) &&
        config["clientId"].toString().trimmed().isEmpty())
        return "保留或恢复 MQTT 会话需填写固定 Client ID";
    for (auto key : {"clientId", "username", "topic"})
        if (!config[key].isString() || !validMqttString(config[key].toString()))
            return "请检查 MQTT 客户端 ID、用户名和发布主题";
    const auto qos = config["qos"].toInt(-1);
    if (qos < 0 || qos > 2 || (!config["topic"].toString().isEmpty() &&
                              !QMqttTopicName(config["topic"].toString()).isValid()))
        return "请检查 MQTT 发布主题和 QoS";
    return checkMqttFilters(config["subscriptions"].toArray());
}

// 只保存连接所需的白名单字段。不能把密码、遗嘱正文或动态状态写入工程。
QJsonObject connectionProfile(const QJsonObject &input) {
    QJsonObject saved;
    for (const auto key : {"broker","port","tls","clientId","username","keepAlive","version",
                           "cleanSession","connectTimeout","sessionExpiry","autoReconnect","topic","qos"})
        saved[key] = input[key];
    QJsonArray filters;
    for (const auto entry : input["subscriptions"].toArray()) {
        const auto item = entry.toObject();
        filters.append(QJsonObject{{"topic", item["topic"]}, {"qos", item["qos"]}});
    }
    saved["subscriptions"] = filters;
    return saved;
}

bool profileNameValid(const QString &name) {
    return !name.trimmed().isEmpty() && name.size() <= 48 && !name.contains(QChar::Null);
}

constexpr int maxProfiles = 12, maxProfileBytes = 96 * 1024;
constexpr int maxPendingSessions = 16, maxPendingFilters = 128;
constexpr int maxSessionFilterBytes = 512 * 1024;
QString sessionKey(const QString &host, int port, bool tls, const QString &id, const QString &user) {
    if (id.isEmpty())
        return {};
    return QString::fromUtf8(QJsonDocument(QJsonArray{host.trimmed().toLower(), port, tls, id, user})
                                 .toJson(QJsonDocument::Compact));
}

bool persistent(const QString &version, bool clean, quint32 expiry) {
    return version == "5.0" ? expiry > 0 : !clean;
}
} // namespace

LinkPanel::LinkPanel(QWidget *p) : QWidget(p) {
    auto l = new QVBoxLayout(this);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(8);
    l->addWidget(new QLabel("数据源"));
    l->addWidget(kind = new QComboBox);
    l->addWidget(pages = new QStackedWidget);
    // 通道标识、名称和参数页一起注册。持久化及刷新逻辑只依赖标识，不依赖菜单下标。
    auto page = [&](const QString &id, const QString &caption) {
        kind->addItem(caption, id);
        auto w = new QWidget;
        auto f = new QFormLayout(w);
        f->setContentsMargins(0, 0, 0, 0);
        f->setSpacing(7);
        f->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        f->setRowWrapPolicy(QFormLayout::WrapLongRows);
        pages->addWidget(w);
        return f;
    };
    QFormLayout *f = page("serial", "串口 UART");
    auto choice = [&](QString name, QString key, QStringList items, bool editable = false) {
        auto c = new QComboBox;
        c->addItems(items);
        c->setEditable(editable);
        c->setMinimumContentsLength(5);
        c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        f->addRow(name, c);
        fields[key] = c;
        return c;
    };
    auto field = [&](QString name, QString key, QString text) {
        auto e = new QLineEdit(text);
        e->setMinimumWidth(50);
        f->addRow(name, e);
        fields[key] = e;
        return e;
    };
    auto refresh = [&](QString label) {
        auto b = new QPushButton(label);
        f->addRow(b);
        connect(b, &QPushButton::clicked, this, &LinkPanel::scan);
    };
    serials = choice("端口", "port", {}, true);
    serials->setProperty("webSerialPort", true);
    serials->lineEdit()->setPlaceholderText("请选择串口");
    refresh("刷新串口");
    QStringList rates;
    for (int rate : SerialBaud::presets)
        rates.append(QString::number(rate));
    auto baud = choice("波特率", "baud", rates, true);
    baud->setProperty("webBaud", true);
    baud->setInsertPolicy(QComboBox::NoInsert);
    baud->setCompleter(nullptr);
    setBaudRate(SerialBaud::defaultRate);
    baud->lineEdit()->setPlaceholderText(SerialBaud::requirement());
    choice("数据位", "bits", {"8", "7", "6", "5"});
    choice("校验", "parity", {"N", "E", "O", "M", "S"});
    choice("停止位", "stop", {"1", "1.5", "2"});
    choice("流控", "flow", {"无", "RTS/CTS", "XON/XOFF", "DSR/DTR"});
    f = page("tcp", "TCP 客户端");
    field("主机", "host", "127.0.0.1");
    field("端口", "tcp", "502");
    f = page("server", "TCP 服务端");
    field("监听地址", "listen", "127.0.0.1");
    field("监听端口", "server", "5000");
    f = page("udp", "UDP 数据报");
    field("本地 IP", "bind", "127.0.0.1");
    field("本地端口", "local", "6000");
    field("目标 IP", "peer", "127.0.0.1");
    field("目标端口", "udp", "6001");
    f = page("mqtt", "MQTT 客户端");
    field("主机", "broker", "127.0.0.1");
    field("端口", "mqtt", "1883");
    choice("加密", "tls", {"无", "TLS"});
    field("客户端 ID", "mqttClientId", "")->setPlaceholderText("留空自动生成");
    field("Keep Alive (s)", "mqttKeepAlive", "60");
    choice("协议版本", "mqttVersion", mqttVersions.keys())->setCurrentText("3.1.1");
    field("用户", "user", "");
    field("密码", "password", "")->setEchoMode(QLineEdit::Password);
    field("首个订阅", "sub", "");
    choice("订阅 QoS", "subQos", {"0", "1", "2"});
    field("发布", "pub", "");
    choice("发布 QoS", "qos", {"0", "1", "2"});
    f = page("can", "CAN / CAN FD");
    auto plugins = QCanBus::instance()->plugins();
    auto plugin = choice("适配器", "plugin", plugins);
    choice("接口", "interface", {}, true);
    refresh("查找 CAN 接口");
    connect(plugin, &QComboBox::currentTextChanged, this, [this] {
        if (type() == "can")
            scan();
    });
    choice("位速率", "bitrate", {"500000", "250000", "125000", "1000000"}, true);
    choice("帧格式", "fd", {"CAN", "CAN FD"});
    field("数据速率", "datarate", "2000000");
    auto *sendId = field("发送 ID", "id", "");
    sendId->setPlaceholderText("HEX，留空仅读取");
    sendId->setToolTip("十六进制，超过 7FF 使用扩展帧");
    field("接收 ID", "filter", "")->setPlaceholderText("HEX，空为全部");
    f = page("hid", "USB HID");
    devices = choice("设备", "hid", {});
    refresh("枚举 HID 设备");
    field("报告 ID", "report", "0");
    field("载荷字节", "size", "64");
    f = page("ble", "蓝牙 BLE");
    ble = choice("设备", "ble", {});
#ifdef Q_OS_WIN
    refresh("刷新已配对 BLE 设备");
#else
    refresh("扫描 BLE 设备");
#endif
    field("服务 UUID", "service", "6e400001-b5a3-f393-e0a9-e50e24dcca9e");
    field("通知 UUID", "notify", "6e400003-b5a3-f393-e0a9-e50e24dcca9e");
    field("写入 UUID", "writable", "6e400002-b5a3-f393-e0a9-e50e24dcca9e");
    l->addStretch();
    connect(kind, &QComboBox::currentIndexChanged, this, [this](int ix) {
        pages->setCurrentIndex(ix);
        for (int i = 0; i < pages->count(); i++)
            pages->widget(i)->setSizePolicy(QSizePolicy::Preferred,
                                            i == ix ? QSizePolicy::Preferred : QSizePolicy::Ignored);
        if (type() == "serial" || type() == "can")
            scan();
        emit stateChanged();
    });
    for (int i = 1; i < pages->count(); i++)
        pages->widget(i)->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Ignored);
    scan();
}
LinkPanel::~LinkPanel() {
    stop();
}
QString LinkPanel::get(const QString &k) const {
    if (auto c = qobject_cast<QComboBox *>(fields.value(k)))
        return c->currentText().trimmed();
    if (auto e = qobject_cast<QLineEdit *>(fields.value(k)))
        return e->text();
    return {};
}
quint16 LinkPanel::port(const QString &k) const {
    return get(k).toUShort();
}
QString LinkPanel::type() const {
    return kind->currentData().toString();
}
QString LinkPanel::caption() const {
    return label.isEmpty() ? kind->currentText() : label;
}
QJsonObject LinkPanel::settings() const {
    QJsonObject o{{"type", type()}};
    for (auto it = fields.cbegin(); it != fields.cend(); ++it)
        if (it.key() != "password" && it.key() != "hid" && it.key() != "ble" &&
            it.key() != "sub" && it.key() != "subQos")
            o[it.key()] = get(it.key());
    o["mqttSubscriptions"] = mqttFilters();
    o["mqttCleanSession"] = mqttCleanSession;
    o["mqttSessionExpiry"] = qint64(mqttSessionExpiry);
    o["mqttConnectTimeout"] = mqttConnectTimeout;
    o["mqttAutoReconnect"] = mqttAutoReconnect;
    o["mqttProfiles"] = mqttProfiles;
    QJsonObject removals;
    for (auto it = mqttRemovals.cbegin(); it != mqttRemovals.cend(); ++it)
        removals[it.key()] = QJsonArray::fromStringList(it.value());
    o["mqttRemovals"] = removals;
    o["mqttSessionFilters"] = mqttSessionFilters;
    o["tcpNoDelay"] = noDelay;
    o["tcpKeepAlive"] = keepAlive;
    return o;
}
QWidget *LinkPanel::deviceForm() const {
    // 工具只公开自己的参数页，不把另一套串口或网络入口传给前端。
    return type() == "can" || type() == "hid" ? pages->currentWidget() : nullptr;
}

QString LinkPanel::selectDeviceSource(const QString &source) {
    if (source != "can" && source != "hid")
        return "请选择 CAN 或 USB HID";
    if (active() && type() != source)
        return "请先断开当前数据源，或新建独立会话";
    if (active())
        return {};
    const auto index = kind->findData(source);
    if (index < 0)
        return "此设备类型不可用";
    // 仅切换参数页。恢复工程会重置串口和 MQTT 密码，不能用于导航。
    kind->setCurrentIndex(index);
    // 切到 CAN 时 currentIndexChanged 已经扫描。HID 首次进入时再枚举，保留已有选择。
    if (source == "hid" && !devices->count())
        scan();
    return {};
}
bool LinkPanel::setBaudRate(int rate) {
    if (active() || !SerialBaud::valid(rate))
        return false;
    auto *baud = static_cast<QComboBox *>(fields["baud"]);
    const QString text = QString::number(rate);
    // 自定义值不属于任何预设，不能让前端沿用上一次选中项的下标。
    baud->setCurrentIndex(baud->findText(text));
    baud->setEditText(text);
    return true;
}
void LinkPanel::setSettings(const QJsonObject &o) {
    stop();
    static_cast<QLineEdit *>(fields["password"])->clear();
    clearMqttWill();
    const int channel = kind->findData(o["type"].toString());
    // 未知通道只恢复通信参数，不使用旧工程或上个工程中残留的端口。
    serials->setCurrentIndex(-1);
    serials->clearEditText();
    kind->setCurrentIndex(channel < 0 ? kind->findData("serial") : channel);
    if (!setBaudRate(SerialBaud::fromSettings(o))) {
        auto *baud = static_cast<QComboBox *>(fields["baud"]);
        baud->setCurrentIndex(-1);
        baud->clearEditText();
        emit message("工程中的波特率无效，请重新填写。" + SerialBaud::requirement(), true);
    }
    // 适配器变化会触发接口扫描，先切换插件再恢复工程记录的 CAN 接口。
    if (o.contains("plugin"))
        static_cast<QComboBox *>(fields["plugin"])->setCurrentText(o["plugin"].toString());
    if (o.contains("tcpNoDelay"))
        noDelay = o["tcpNoDelay"].toBool(true);
    if (o.contains("tcpKeepAlive"))
        keepAlive = o["tcpKeepAlive"].toBool(true);
    for (const auto &k : fields.keys()) {
        if (k == "password" || k == "plugin" || k == "baud" || k == "sub" || k == "subQos" ||
            (k == "port" && channel < 0) || !o.contains(k))
            continue;
        if (auto c = qobject_cast<QComboBox *>(fields[k]))
            c->setCurrentText(o[k].toString());
        else
            static_cast<QLineEdit *>(fields[k])->setText(o[k].toString());
    }
    // 串口快捷连接不改变 MQTT 参数和各主题独立的 QoS。
    if (o.contains("mqttSubscriptions") || type() == "mqtt") {
        mqttCleanSession = o["mqttCleanSession"].toBool(true);
        const auto expiry = o["mqttSessionExpiry"].toInteger();
        mqttSessionExpiry = expiry >= 0 && expiry <= maxSessionExpiry ? quint32(expiry) : 0;
        const int timeout = o["mqttConnectTimeout"].toInt();
        mqttConnectTimeout = timeout >= 1 && timeout <= 120 ? timeout : 10;
        mqttAutoReconnect = o["mqttAutoReconnect"].toBool();
        mqttProfiles = {};
        const auto profiles = o["mqttProfiles"].toObject();
        if (profiles.size() <= maxProfiles && QJsonDocument(profiles).toJson(QJsonDocument::Compact).size() <= maxProfileBytes) {
            for (auto it = profiles.constBegin(); it != profiles.constEnd(); ++it) {
                const auto v = it.value().toObject();
                if (profileNameValid(it.key()) && checkMqttConfig(v).isEmpty())
                    mqttProfiles[it.key()] = connectionProfile(v);
            }
        }
        // 只恢复固定身份的订阅参数，不保存密码、遗嘱、报文或连接状态。
        mqttSessionFilters = {};
        const auto sessions = o["mqttSessionFilters"].toObject();
        if (sessions.size() <= maxPendingSessions &&
            QJsonDocument(sessions).toJson(QJsonDocument::Compact).size() <= maxSessionFilterBytes) {
            for (auto it = sessions.constBegin(); it != sessions.constEnd(); ++it) {
                const auto list = it.value().toArray();
                if (!it.key().isEmpty() && it.value().isArray() && checkMqttFilters(list).isEmpty()) {
                    QJsonArray filters;
                    for (const auto &entry : list) {
                        const auto f = entry.toObject();
                        filters.append(QJsonObject{{"topic", f["topic"]}, {"qos", f["qos"]}});
                    }
                    mqttSessionFilters[it.key()] = filters;
                }
            }
        }
        mqttRemovals.clear();
        const auto removals = o["mqttRemovals"].toObject();
        for (auto it = removals.constBegin(); it != removals.constEnd() && mqttRemovals.size() < maxPendingSessions; ++it) {
            const auto pending = it.value().toArray();
            if (pending.size() > maxPendingFilters || it.key().size() > 65536)
                continue;
            for (const auto entry : pending) {
                const auto topic = entry.toString();
                if (checkMqttTopic(topic, 0, true).isEmpty() && !mqttRemovals[it.key()].contains(topic))
                    mqttRemovals[it.key()].append(topic);
            }
        }
        const auto filters = o["mqttSubscriptions"].toArray();
        const auto error = checkMqttFilters(filters);
        setMqttFilters(error.isEmpty() ? filters : QJsonArray{});
        if (!error.isEmpty())
            emit message(error, true);
    }
}
QJsonObject LinkPanel::networkState() const {
    QJsonArray peers;
    for (auto it = tcpPeers.cbegin(); it != tcpPeers.cend(); ++it) {
        const auto *socket = it.value();
        peers.append(QJsonObject{{"id", it.key()}, {"address", socket->peerAddress().toString()},
                                 {"port", int(socket->peerPort())}});
    }
    const QJsonObject tcp{{"host", get("host")}, {"port", int(port("tcp"))}, {"listen", get("listen")},
                          {"serverPort", int(port("server"))}, {"noDelay", noDelay}, {"keepAlive", keepAlive},
                          {"peers", peers}, {"selected", selectedPeer}, {"local", tcpLocal},
                          {"remote", tcpRemote}};
    const QJsonObject udp{{"bind", get("bind")}, {"local", int(port("local"))},
                          {"peer", get("peer")}, {"port", int(port("udp"))}};
    return {{"tcp", tcp}, {"udp", udp}};
}

QString LinkPanel::configureNetwork(const QString &mode, const QJsonObject &config) {
    if (active())
        return "请先断开当前连接";
    const auto set = [this](const QString &key, const QString &text) {
        static_cast<QLineEdit *>(fields[key])->setText(text);
    };
    if (mode == "udp") {
        const auto local = config["bind"].toString().trimmed();
        const auto peer = config["peer"].toString().trimmed();
        if (!validIpv4(local) || !validIpv4(peer) || !validPort(config["local"]) || !validPort(config["port"]))
            return "请填写本地和目标 IPv4 地址，端口为 1 至 65535 的整数";
        set("bind", local);
        set("local", QString::number(config["local"].toInt()));
        set("peer", peer);
        set("udp", QString::number(config["port"].toInt()));
    } else if (mode == "tcp" || mode == "server") {
        const bool server = mode == "server";
        const auto key = server ? "listen" : "host";
        const auto host = config[key].toString().trimmed();
        const auto number = config[server ? "serverPort" : "port"];
        if (!validPort(number) || (server ? QHostAddress(host).isNull() : !validTcpHost(host)))
            return "请检查 TCP 地址，端口为 1 至 65535 的整数";
        for (const auto option : {"noDelay", "keepAlive"})
            if (config.contains(option) && !config[option].isBool())
                return "TCP 选项无效";
        set(key, host);
        set(mode, QString::number(number.toInt()));
        noDelay = config["noDelay"].toBool(noDelay);
        keepAlive = config["keepAlive"].toBool(keepAlive);
    } else {
        return "请选择 TCP 客户端、服务端或 UDP";
    }
    kind->setCurrentIndex(kind->findData(mode));
    emit stateChanged();
    return {};
}

bool LinkPanel::isNetworkSource(const QString &meta) const {
    // UDP 同一端口可收到多个来源的报文。只有已选目标能触发自动应答。
    if (type() == "udp" && !meta.isEmpty())
        return ready() && meta == txMeta;
    return type() != "server" || (ready() && meta == tcpRemote);
}

QString LinkPanel::targetPeer(const QJsonObject &request) {
    if (!active())
        return "请先连接数据源";
    if (type() == "server") {
        const auto id = request["id"].toString();
        const auto *peer = tcpPeers.value(id);
        if (!peer || peer->state() != QAbstractSocket::ConnectedState)
            return "该客户端已断开，请重新选择";
        if (selectedPeer != id)
            updateServerTarget(id);
    } else if (type() == "udp" && ready()) {
        const auto peer = request["peer"].toString().trimmed();
        if (!validIpv4(peer) || !validPort(request["port"]))
            return "请填写目标 IPv4 地址与有效端口";
        const auto number = request["port"].toInt();
        if (peer != get("peer") || number != port("udp")) {
            emit routingChanged();
            static_cast<QLineEdit *>(fields["peer"])->setText(peer);
            static_cast<QLineEdit *>(fields["udp"])->setText(QString::number(number));
            txMeta = endpoint(QHostAddress(peer), quint16(number));
            emit stateChanged();
        }
    } else {
        return "当前连接不支持切换目标";
    }
    return {};
}

QString LinkPanel::disconnectPeer(const QString &id) {
    if (!active() || type() != "server" || !tcpPeers.contains(id))
        return "该客户端已断开";
    removePeer(id);
    return {};
}

void LinkPanel::updateServerTarget(const QString &id) {
    // 更换目标时终止与原端点绑定的自动发送和流式解码，避免误发或跨客户端拼帧。
    emit routingChanged();
    selectedPeer = id;
    const auto *peer = tcpPeers.value(id);
    online = peer != nullptr;
    txMeta = tcpRemote = peer ? endpoint(peer->peerAddress(), peer->peerPort()) : QString{};
    label = online ? "TCP · " + tcpRemote : "监听 " + tcpLocal;
    emit stateChanged();
}

void LinkPanel::removePeer(const QString &id) {
    auto *peer = tcpPeers.take(id);
    if (!peer)
        return;
    const auto name = endpoint(peer->peerAddress(), peer->peerPort());
    QObject::disconnect(peer, nullptr, context, nullptr);
    peer->abort();
    peer->deleteLater();
    if (selectedPeer == id)
        updateServerTarget({});
    else
        emit stateChanged();
    emit message("客户端已断开  " + name, false);
}

bool LinkPanel::openTcp(bool server) {
    const auto configure = [this](QTcpSocket *socket) {
        socket->setSocketOption(QAbstractSocket::LowDelayOption, int(noDelay));
        socket->setSocketOption(QAbstractSocket::KeepAliveOption, int(keepAlive));
    };
    const auto sendBytes = [](QTcpSocket *socket, const QByteArray &data) {
        return socket && socket->state() == QAbstractSocket::ConnectedState &&
               socket->bytesToWrite() + data.size() <= 2 * 1024 * 1024 && socket->write(data) == data.size();
    };
    if (!server) {
        const auto host = get("host").trimmed();
        if (!port("tcp") || !validTcpHost(host)) {
            failure("请检查 TCP 主机和端口");
            return false;
        }
        auto *socket = new QTcpSocket(context);
        connect(socket, &QTcpSocket::connected, context, [this, socket, configure] {
            configure(socket);
            tcpLocal = endpoint(socket->localAddress(), socket->localPort());
            txMeta = tcpRemote = endpoint(socket->peerAddress(), socket->peerPort());
            connected("TCP · " + tcpRemote);
        });
        connect(socket, &QTcpSocket::readyRead, context, [this, socket] {
            const auto data = socket->readAll();
            if (!data.isEmpty())
                emit received(data, tcpRemote);
        });
        connect(socket, &QTcpSocket::errorOccurred, context, [this, socket] { failure(socket->errorString()); });
        connect(socket, &QTcpSocket::disconnected, context, [this] { failure("TCP 连接已断开"); });
        QTimer::singleShot(10000, context, [this, owner = context] {
            if (context == owner && !ready())
                failure("TCP 连接超时，请检查主机和端口");
        });
        write = [socket, sendBytes](const QByteArray &data) { return sendBytes(socket, data); };
        cleanup = [socket] { socket->abort(); };
        socket->connectToHost(host, port("tcp"));
        return active();
    }

    auto *listener = new QTcpServer(context);
    const QHostAddress address(get("listen").trimmed());
    if (!port("server") || address.isNull()) {
        failure("请检查 TCP 监听地址和端口");
        return false;
    }
    if (!listener->listen(address, port("server"))) {
        failure("监听失败 " + listener->errorString());
        return false;
    }
    tcpLocal = endpoint(listener->serverAddress(), listener->serverPort());
    label = "监听 " + tcpLocal;
    write = [this, sendBytes](const QByteArray &data) { return sendBytes(tcpPeers.value(selectedPeer), data); };
    cleanup = [this, listener] {
        listener->close();
        for (auto *peer : std::as_const(tcpPeers))
            peer->abort();
    };
    connect(listener, &QTcpServer::newConnection, context,
            [this, listener, configure, owner = context, firstId = peerSequence + 1] {
        while (context == owner && listener->hasPendingConnections()) {
            auto *peer = listener->nextPendingConnection();
            if (!peer)
                break;
            if (tcpPeers.size() >= maxTcpPeers) {
                peer->abort();
                peer->deleteLater();
                emit message(QString("已达到 %1 个客户端上限").arg(maxTcpPeers), true);
                continue;
            }
            configure(peer);
            const auto id = QString::number(++peerSequence);
            const auto name = endpoint(peer->peerAddress(), peer->peerPort());
            const auto read = [this, peer, name] {
                const auto data = peer->readAll();
                if (!data.isEmpty())
                    emit received(data, name);
            };
            tcpPeers.insert(id, peer);
            connect(peer, &QTcpSocket::readyRead, context, read);
            connect(peer, &QTcpSocket::disconnected, context, [this, id] { removePeer(id); });
            connect(peer, &QTcpSocket::errorOccurred, context, [this, id](QAbstractSocket::SocketError error) {
                if (error != QAbstractSocket::RemoteHostClosedError)
                    removePeer(id);
            });
            // 每次监听仅首次接入时自动选中，防止上一连接的发送请求落到重连的设备上。
            if (peerSequence == firstId)
                updateServerTarget(id);
            else
                emit stateChanged();
            emit message("客户端已连接  " + name, false);
            if (tcpPeers.contains(id) && peer->bytesAvailable())
                read();
            if (peer->state() == QAbstractSocket::UnconnectedState)
                removePeer(id);
        }
    });
    emit stateChanged();
    return active();
}

// 连接设置页仍可修改首条订阅。其余主题与它一起保存，不持久化本次会话的确认状态。
QJsonArray LinkPanel::mqttFilters() const {
    auto result = mqttExtra;
    const auto first = get("sub");
    if (!first.isEmpty())
        result.prepend(QJsonObject{{"topic", first}, {"qos", get("subQos").toInt()}});
    return result;
}

void LinkPanel::setMqttFilters(const QJsonArray &filters) {
    const auto first = filters.isEmpty() ? QJsonObject{} : filters.first().toObject();
    static_cast<QLineEdit *>(fields["sub"])->setText(first["topic"].toString());
    static_cast<QComboBox *>(fields["subQos"])->setCurrentIndex(first["qos"].toInt());
    mqttExtra = {};
    for (int i = 1; i < filters.size(); ++i) {
        const auto item = filters.at(i).toObject();
        mqttExtra.append(QJsonObject{{"topic", item["topic"]}, {"qos", item["qos"]}});
    }
}

QJsonObject LinkPanel::mqttState() const {
    QJsonArray subscriptions;
    for (const auto &entry : mqttFilters()) {
        auto item = entry.toObject();
        item["state"] = mqttStatus.value(item["topic"].toString(), "idle");
        subscriptions.append(item);
    }
    bool ok;
    const auto keepAlive = get("mqttKeepAlive").toInt(&ok);
    return {{"broker", get("broker")},
            {"port", int(port("mqtt"))},
            {"tls", get("tls") == "TLS"},
            {"username", get("user")},
            {"clientId", get("mqttClientId")},
            {"effectiveClientId", mqttEffectiveId},
            {"keepAlive", ok ? keepAlive : -1},
            {"version", get("mqttVersion")},
            {"cleanSession", mqttCleanSession},
            {"sessionExpiry", qint64(mqttSessionExpiry)},
            {"connectTimeout", mqttConnectTimeout},
            {"autoReconnect", mqttAutoReconnect},
            {"reconnecting", mqttReconnecting},
            {"retryIn", mqttRetryIn},
            {"will", QJsonObject{{"enabled", !mqttWillTopic.isEmpty()}, {"topic", mqttWillTopic},
                                 {"qos", mqttWillQos}, {"retain", mqttWillRetain},
                                 {"format", mqttWillFormat},
                                 {"hasPayload", !mqttWillPayload.isEmpty()}}},
            {"subscriptions", subscriptions},
            {"profiles", mqttProfiles},
            {"pendingUnsubscribes", QJsonArray::fromStringList(mqttRemovals.value(mqttSessionKey()))},
            {"topic", get("pub")},
            {"qos", get("qos").toInt()}};
}

QString LinkPanel::saveMqttProfile(const QString &name, const QJsonObject &options) {
    if (active())
        return "请先断开当前连接";
    if (!profileNameValid(name))
        return "请填写 1 至 48 个字符的配置名称";
    auto config = mqttState();
    for (auto it = options.constBegin(); it != options.constEnd(); ++it)
        config[it.key()] = it.value();
    const auto error = checkMqttConfig(config);
    if (!error.isEmpty())
        return error;
    auto next = mqttProfiles;
    next[name] = connectionProfile(config);
    if (next.size() > maxProfiles || QJsonDocument(next).toJson(QJsonDocument::Compact).size() > maxProfileBytes)
        return "服务器配置最多 12 组，总大小不超过 96 KiB";
    mqttProfiles = next;
    emit stateChanged();
    emit message("已保存 MQTT 配置，不含密码和遗嘱", false);
    return {};
}

QString LinkPanel::removeMqttProfile(const QString &name) {
    if (active())
        return "请先断开当前连接";
    if (!mqttProfiles.contains(name))
        return "请选择已保存的 MQTT 配置";
    mqttProfiles.remove(name);
    emit stateChanged();
    emit message("已移除 MQTT 配置", false);
    return {};
}

QString LinkPanel::clearRetainedMqtt(const QString &topic) {
    if (!ready() || !mqttClient || mqttClient->state() != QMqttClient::Connected)
        return "请先连接 MQTT";
    const auto error = checkMqttTopic(topic, 1, false);
    if (!error.isEmpty())
        return error;
    // 清除 Retain 是唯一允许发送空载荷的显式操作，不改变常规消息的默认主题、QoS 或保留选项。
    if (mqttClient->publish(QMqttTopicName(topic), QByteArray(), 1, true) < 0)
        return "未能提交清除保留消息的请求";
    emit transmitted({}, topic);
    emit message("已提交清除保留消息的请求", false);
    return {};
}

bool LinkPanel::mqttPersistent() const {
    return persistent(get("mqttVersion"), mqttCleanSession, mqttSessionExpiry);
}

QString LinkPanel::mqttSessionKey() const {
    return sessionKey(get("broker"), port("mqtt"), get("tls") == "TLS", get("mqttClientId"), get("user"));
}

bool LinkPanel::trackRemoval(const QString &key, const QString &topic) {
    if (mqttRemovals.value(key).contains(topic))
        return true;
    if (key.isEmpty() || (!mqttRemovals.contains(key) && mqttRemovals.size() >= maxPendingSessions))
        return false;
    // 多服务器累计待退订记录有大小上限，避免把工程撑到超过读取限制。
    qsizetype bytes = key.size() + topic.size();
    for (auto it = mqttRemovals.cbegin(); it != mqttRemovals.cend(); ++it) {
        bytes += it.key().size();
        for (const auto &item : it.value())
            bytes += item.size();
    }
    if (bytes > 512 * 1024)
        return false;
    auto &list = mqttRemovals[key];
    if (!list.contains(topic)) {
        if (list.size() >= maxPendingFilters)
            return false;
        list.append(topic);
    }
    return true;
}

void LinkPanel::forgetRemoval(const QString &topic) {
    if (mqttRemovals.isEmpty())
        return;
    auto it = mqttRemovals.find(mqttSessionKey());
    if (it != mqttRemovals.end()) {
        it->removeAll(topic);
        if (it->isEmpty())
            mqttRemovals.erase(it);
    }
}

void LinkPanel::restoreRemovals() {
    if (mqttRemovals.isEmpty())
        return;
    const auto key = mqttSessionKey();
    // MQTT 3.1 无 Session Present 标志。新会话不带旧订阅，无需重新订阅。
    if (mqttCleanSession || (!mqttRestored && get("mqttVersion") != "3.1")) {
        mqttRemovals.remove(key);
        return;
    }
    const auto pending = mqttRemovals.value(key);
    for (const auto &topic : pending) {
        // Qt 对新客户端没有订阅对象的主题不会发 UNSUBSCRIBE。先绑定本地对象，
        // 服务器确认后立即退订；此期间丢弃仅命中已删除过滤器的在途消息。
        auto *client = mqttClient;
        auto *sub = client->subscribe(QMqttTopicFilter(topic), 0);
        if (!sub) {
            emit message("恢复待退订主题失败，请检查服务器权限后重连", true);
            continue;
        }
        auto update = [this, client, topic](QMqttSubscription::SubscriptionState state) {
            if (client != mqttClient)
                return;
            if (state == QMqttSubscription::Subscribed) {
                client->unsubscribe(QMqttTopicFilter(topic));
            } else if (state == QMqttSubscription::Unsubscribed) {
                forgetRemoval(topic);
                emit stateChanged();
            } else if (state == QMqttSubscription::Error) {
                emit message("服务器未确认退订，将保留待退订记录", true);
            }
        };
        connect(sub, &QMqttSubscription::stateChanged, context, update);
        update(sub->state());
    }
}

QString LinkPanel::setMqttVersion(const QString &version) {
    if (active())
        return "请先断开当前连接";
    auto *versions = static_cast<QComboBox *>(fields["mqttVersion"]);
    const int index = versions->findText(version);
    if (index < 0)
        return mqttVersionError;
    // 只更新协议版本，不切换当前数据源。本机快捷连接和 CLI 均复用这项设置。
    if (versions->currentIndex() != index) {
        versions->setCurrentIndex(index);
        emit stateChanged();
    }
    return {};
}

QString LinkPanel::configureMqtt(const QJsonObject &options) {
    if (active())
        return "请先断开当前连接";
    auto config = mqttState();
    for (const auto &key : config.keys())
        if (options.contains(key))
            config[key] = options[key];
    const auto error = checkMqttConfig(config);
    if (!error.isEmpty())
        return error;
    if (options.contains("password") &&
        (!options["password"].isString() || !validMqttString(options["password"].toString())))
        return "MQTT 密码格式错误";
    QByteArray payload;
    const auto willError = decodeMqttWill(options["will"], payload);
    if (!willError.isEmpty())
        return willError;
    // 订阅归属于持久会话。切换身份后，使用目标身份的列表核对删除项，
    // 不把上一台服务器的列表当作当前服务器的实际订阅。
    const auto currentKey = mqttSessionKey();
    const auto nextKey = sessionKey(config["broker"].toString(), config["port"].toInt(),
                                    config["tls"].toBool(), config["clientId"].toString(),
                                    config["username"].toString());
    if (!nextKey.isEmpty() && !config["cleanSession"].toBool()) {
        const auto previous = nextKey == currentKey && mqttPersistent() ? mqttFilters()
                                                                       : mqttSessionFilters.value(nextKey).toArray();
        // 快捷连接省略列表时沿用该身份原有的订阅，只有显式列表才表示替换。
        if (!options.contains("subscriptions") && mqttSessionFilters.contains(nextKey))
            config["subscriptions"] = previous;
        const auto original = mqttRemovals;
        QSet<QString> next;
        for (const auto entry : config["subscriptions"].toArray())
            next.insert(entry.toObject()["topic"].toString());
        for (const auto entry : previous) {
            const auto topic = entry.toObject()["topic"].toString();
            if (!next.contains(topic) && !trackRemoval(nextKey, topic)) {
                mqttRemovals = original;
                return "待退订列表已满，请先恢复原会话并完成退订";
            }
        }
    }
    if (!config["cleanSession"].toBool())
        mqttSessionFilters.remove(nextKey);
    if (!currentKey.isEmpty() && mqttPersistent() && (currentKey != nextKey || config["cleanSession"].toBool())) {
        auto saved = mqttSessionFilters;
        saved[currentKey] = mqttFilters();
        if (saved.size() <= maxPendingSessions &&
            QJsonDocument(saved).toJson(QJsonDocument::Compact).size() <= maxSessionFilterBytes)
            mqttSessionFilters = saved;
        else
            emit message("持久会话记录已满，切回原身份后请核对服务器订阅", true);
    }
    // 遗嘱与密码只属于本次连接，快捷连接到另一台服务器时禁止沿用。
    const auto will = payload.isEmpty() ? QJsonObject{} : options["will"].toObject();
    mqttWillTopic = will["topic"].toString();
    mqttWillFormat = will["format"].toString("text");
    mqttWillQos = will["qos"].toInt();
    mqttWillRetain = will["retain"].toBool();
    mqttWillPayload = payload;
    mqttCleanSession = config["cleanSession"].toBool();
    mqttSessionExpiry = quint32(config["sessionExpiry"].toInteger());
    mqttConnectTimeout = config["connectTimeout"].toInt();
    mqttAutoReconnect = config["autoReconnect"].toBool();
    auto set = [this](const QString &key, const QString &value) {
        static_cast<QLineEdit *>(fields[key])->setText(value);
    };
    set("broker", config["broker"].toString().trimmed());
    set("mqtt", QString::number(config["port"].toInt()));
    set("mqttClientId", config["clientId"].toString());
    set("mqttKeepAlive", QString::number(config["keepAlive"].toInt()));
    set("user", config["username"].toString());
    set("password", options["password"].toString());
    static_cast<QComboBox *>(fields["tls"])->setCurrentIndex(config["tls"].toBool() ? 1 : 0);
    static_cast<QComboBox *>(fields["mqttVersion"])->setCurrentText(config["version"].toString());
    setMqttFilters(config["subscriptions"].toArray());
    set("pub", config["topic"].toString());
    static_cast<QComboBox *>(fields["qos"])->setCurrentIndex(config["qos"].toInt());
    kind->setCurrentIndex(kind->findData("mqtt"));
    emit stateChanged();
    return {};
}

void LinkPanel::removeMqttFilter(const QString &topic) {
    auto filters = mqttFilters();
    for (int i = 0; i < filters.size(); ++i) {
        if (filters.at(i).toObject()["topic"] == topic) {
            filters.removeAt(i);
            setMqttFilters(filters);
            break;
        }
    }
    mqttStatus.remove(topic);
}

void LinkPanel::clearMqttWill() {
    mqttWillTopic.clear();
    mqttWillFormat = "text";
    mqttWillPayload.clear();
    mqttWillQos = 0;
    mqttWillRetain = false;
}

void LinkPanel::resetMqttSubscriptions() {
    for (const auto &topic : mqttStatus.keys("unsubscribing"))
        removeMqttFilter(topic);
    mqttStatus.clear();
}

void LinkPanel::startMqttSubscription(const QString &topic, int qos) {
    auto *sub = mqttClient->subscribe(QMqttTopicFilter(topic), quint8(qos));
    if (!sub) {
        mqttStatus[topic] = "error";
        emit message("MQTT 订阅请求失败", true);
        return;
    }
    // 仅收到成功的 SUBACK 后才显示已订阅。单条拒绝不应断开其他主题。
    auto update = [this, topic, client = mqttClient](QMqttSubscription::SubscriptionState state) {
        if (client != mqttClient)
            return;
        switch (state) {
        case QMqttSubscription::SubscriptionPending:
            mqttStatus[topic] = "pending";
            break;
        case QMqttSubscription::Subscribed:
            mqttStatus[topic] = "subscribed";
            break;
        case QMqttSubscription::UnsubscriptionPending:
            mqttStatus[topic] = "unsubscribing";
            break;
        case QMqttSubscription::Unsubscribed:
            if (mqttStatus.value(topic) == "unsubscribing") {
                forgetRemoval(topic);
                removeMqttFilter(topic);
            }
            break;
        case QMqttSubscription::Error:
            mqttStatus[topic] = "error";
            emit message("MQTT 服务器未确认订阅操作", true);
            break;
        }
        emit stateChanged();
    };
    connect(sub, &QMqttSubscription::stateChanged, context, update);
    update(sub->state());
}

QString LinkPanel::subscribeMqtt(const QString &topic, int qos) {
    if (active() && (!mqttClient || !ready()))
        return "请等待 MQTT 连接就绪";
    auto filters = mqttFilters();
    filters.append(QJsonObject{{"topic", topic}, {"qos", qos}});
    const auto error = checkMqttFilters(filters);
    if (!error.isEmpty())
        return error;
    if (mqttClient && mqttRemovals.value(mqttSessionKey()).contains(topic))
        return "请等待服务器确认退订或重连后再试";
    forgetRemoval(topic);
    setMqttFilters(filters);
    if (mqttClient)
        startMqttSubscription(topic, qos);
    emit stateChanged();
    return {};
}

QString LinkPanel::unsubscribeMqtt(const QString &topic) {
    if (active() && (!mqttClient || !ready()))
        return "请等待 MQTT 连接就绪";
    bool found = false;
    for (const auto &item : mqttFilters())
        if (item.toObject()["topic"] == topic)
            found = true;
    if (!found)
        return "订阅主题不存在";
    const auto status = mqttStatus.value(topic);
    if (status == "pending" || status == "unsubscribing")
        return "请等待上次订阅操作完成";
    if (mqttPersistent() && !trackRemoval(mqttSessionKey(), topic))
        return "待退订列表已满，请先重连完成退订";
    if (mqttClient && status == "subscribed") {
        mqttStatus[topic] = "unsubscribing";
        mqttClient->unsubscribe(QMqttTopicFilter(topic));
    } else {
        removeMqttFilter(topic);
    }
    emit stateChanged();
    return {};
}

QString LinkPanel::setMqttPublish(const QString &topic, int qos, bool retain) {
    clearMqttPublish();
    if (!mqttClient || !ready())
        return "请先连接 MQTT";
    const auto error = checkMqttTopic(topic, qos, false);
    if (!error.isEmpty())
        return error;
    // 独立编辑器只覆盖当前这一次发布，终端和自动化始终使用连接时配置的默认主题。
    mqttTopic = topic;
    mqttQos = qos;
    mqttRetain = retain;
    QTimer::singleShot(0, context, [this] { clearMqttPublish(); });
    return {};
}

void LinkPanel::mqttRetryTick() {
    if (!context || !mqttReconnecting || mqttClient)
        return;
    if (!mqttRetryIn) {
        label = "MQTT 正在重连…";
        startMqttClient();
    } else {
        label = QString("MQTT 将在 %1 秒后重连").arg(mqttRetryIn);
        QTimer::singleShot(1000, context, [this, session = context] {
            if (session == context && mqttRetryIn > 0) {
                --mqttRetryIn;
                mqttRetryTick();
            }
        });
    }
    emit stateChanged();
}

void LinkPanel::mqttFailure(QMqttClient *client, const QString &reason, bool transient) {
    // 一次失败可能同时触发 errorChanged、disconnected 及超时，只接收当前连接的首次通知。
    if (!context || mqttClient != client)
        return;
    if (!transient || !mqttAutoReconnect || (!online && !mqttReconnecting))
        return failure(reason);
    const bool lost = online;
    mqttClient = nullptr;
    write = {};
    cleanup = {};
    online = false;
    clearMqttPublish();
    resetMqttSubscriptions();
    QObject::disconnect(client, nullptr, context, nullptr);
    client->disconnectFromHost();
    client->deleteLater();
    mqttReconnecting = true;
    mqttRetryIn = mqttBackoff;
    mqttBackoff = qMin(30, mqttBackoff * 2);
    if (lost) {
        emit routingChanged();
        emit message(reason + "，将自动重连", false);
    }
    mqttRetryTick();
}

void LinkPanel::startMqttClient() {
    auto *c = new QMqttClient(context);
    mqttClient = c;
    mqttRestored = false;
    connect(c, &QMqttClient::brokerSessionRestored, context, [this, c] {
        if (mqttClient == c)
            mqttRestored = true;
    });
    c->setHostname(get("broker").trimmed());
    c->setPort(port("mqtt"));
    c->setProtocolVersion(mqttVersions.value(get("mqttVersion")));
    c->setClientId(mqttEffectiveId);
    const auto keepAlive = get("mqttKeepAlive").toUShort();
    c->setKeepAlive(keepAlive);
    c->setAutoKeepAlive(keepAlive > 0);
    c->setUsername(get("user"));
    c->setPassword(get("password"));
    c->setCleanSession(mqttCleanSession);
    if (c->protocolVersion() == QMqttClient::MQTT_5_0) {
        QMqttConnectionProperties properties;
        properties.setSessionExpiryInterval(mqttSessionExpiry);
        c->setConnectionProperties(properties);
    }
    if (!mqttWillTopic.isEmpty()) {
        c->setWillTopic(mqttWillTopic);
        c->setWillQoS(quint8(mqttWillQos));
        c->setWillRetain(mqttWillRetain);
        c->setWillMessage(mqttWillPayload);
    }
    auto *deadline = new QTimer(c);
    deadline->setSingleShot(true);
    connect(deadline, &QTimer::timeout, context, [this, c] {
        mqttFailure(c, "MQTT 连接超时，请检查地址、端口及传输方式", true);
    });
    connect(c, &QMqttClient::connected, context, [this, c, deadline] {
        if (mqttClient != c || online)
            return;
        deadline->stop();
        mqttReconnecting = false;
        // 反复被同一 Client ID 顶下线时也要保留退避，稳定一分钟才复位。
        QTimer::singleShot(60000, c, [this, c] {
            if (mqttClient == c)
                mqttBackoff = 1;
        });
        mqttSessionFilters.remove(mqttSessionKey());
        for (const auto entry : mqttFilters())
            forgetRemoval(entry.toObject()["topic"].toString());
        restoreRemovals();
        for (const auto &entry : mqttFilters()) {
            if (mqttClient != c)
                return;
            const auto item = entry.toObject();
            startMqttSubscription(item["topic"].toString(), item["qos"].toInt());
        }
        if (mqttClient == c)
            connected("MQTT · " + get("broker"));
    });
    connect(c, &QMqttClient::messageReceived, context, [this, c](const QByteArray &b, const QMqttTopicName &t) {
        if (mqttClient != c)
            return;
        if (!mqttRemovals.isEmpty()) {
            const auto pending = mqttRemovals.value(mqttSessionKey());
            if (std::any_of(pending.cbegin(), pending.cend(), [&t](const auto &f) {
                    return QMqttTopicFilter(f).match(t);
                })) {
                const auto filters = mqttFilters();
                if (std::none_of(filters.constBegin(), filters.constEnd(), [&t](const auto &f) {
                        return QMqttTopicFilter(f.toObject()["topic"].toString()).match(t);
                    }))
                    return;
            }
        }
        emit received(b, t.name());
    });
    // 等待本轮错误码到齐，认证、协议和客户端标识错误不应持续重试。
    auto closed = [this, c, session = context] {
        if (session != context || mqttClient != c)
            return;
        switch (c->error()) {
        case QMqttClient::InvalidProtocolVersion:
            return mqttFailure(c, "服务器不支持此 MQTT 版本", false);
        case QMqttClient::IdRejected:
            return mqttFailure(c, "MQTT 服务器拒绝了此 Client ID", false);
        case QMqttClient::BadUsernameOrPassword:
        case QMqttClient::NotAuthorized:
            return mqttFailure(c, "MQTT 认证失败，请检查用户名、密码与访问权限", false);
        case QMqttClient::ProtocolViolation:
        case QMqttClient::Mqtt5SpecificError:
            return mqttFailure(c, "MQTT 协议错误，请检查服务器设置", false);
        default:
            return mqttFailure(c, online ? "MQTT 连接中断" : "无法连接 MQTT 服务器", true);
        }
    };
    connect(c, &QMqttClient::disconnected, context, closed, Qt::QueuedConnection);
    connect(c, &QMqttClient::errorChanged, context, [closed](auto error) {
        if (error != QMqttClient::NoError)
            closed();
    }, Qt::QueuedConnection);
    write = [this, c](const auto &b) {
        const auto topic = QMqttTopicName(mqttTopic.isEmpty() ? get("pub") : mqttTopic);
        const int qos = mqttTopic.isEmpty() ? get("qos").toInt() : mqttQos;
        const bool retain = mqttRetain;
        clearMqttPublish();
        return c->state() == QMqttClient::Connected && topic.isValid() && c->publish(topic, b, qos, retain) >= 0;
    };
    cleanup = [c] { c->disconnectFromHost(); };
    deadline->start(mqttConnectTimeout * 1000);
    if (get("tls") == "TLS")
        c->connectToHostEncrypted(QSslConfiguration::defaultConfiguration());
    else
        c->connectToHost();
}

void LinkPanel::scan() {
    if (type() == "serial") {
        auto old = serials->currentText();
        serials->clear();
        for (const auto &s : QSerialPortInfo::availablePorts()) {
            serials->addItem(s.portName());
            serials->setItemData(serials->count() - 1, s.description(), Qt::ToolTipRole);
        }
        // 设备被拔出或尚未选择时保持空白，不能自动切换到列表中的其他串口。
        serials->setCurrentIndex(serials->findText(old));
    } else if (type() == "hid") {
        devices->clear();
        auto list = hid_enumerate(0, 0);
        for (auto d = list; d; d = d->next) {
            auto text = QString("%1:%2 %3")
                            .arg(d->vendor_id, 4, 16, QChar('0'))
                            .arg(d->product_id, 4, 16, QChar('0'))
                            .arg(d->product_string ? QString::fromWCharArray(d->product_string) : "");
            devices->addItem(text, QByteArray(d->path));
            devices->setItemData(devices->count() - 1, QString::fromLocal8Bit(d->path), Qt::ToolTipRole);
        }
        hid_free_enumeration(list);
        emit message(QString("找到 %1 个 HID 接口").arg(devices->count()), false);
    } else if (type() == "can") {
        auto c = static_cast<QComboBox *>(fields["interface"]);
        c->clear();
        QString error;
        for (auto dev : QCanBus::instance()->availableDevices(get("plugin"), &error))
            c->addItem(dev.name());
        if (!error.isEmpty())
            emit message(error, true);
    } else if (type() == "ble") {
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
        const auto error = refreshBluetooth();
        if (!error.isEmpty())
            emit message(error, true);
#else
        if (scanner && scanner->isActive())
            return;
        bleList.clear();
        ble->clear();
        if (!scanner) {
            scanner = new QBluetoothDeviceDiscoveryAgent(this);
            connect(
                scanner, &QBluetoothDeviceDiscoveryAgent::deviceDiscovered, this,
                [this](const QBluetoothDeviceInfo &info) {
                    if (!info.coreConfigurations().testFlag(QBluetoothDeviceInfo::LowEnergyCoreConfiguration))
                        return;
                    bleList.append(info);
                    ble->addItem(info.name() + " " + info.address().toString());
                    ble->setItemData(ble->count() - 1, QUuid::createUuid().toString(QUuid::WithoutBraces),
                                     Qt::UserRole + 1);
                });
            connect(scanner, &QBluetoothDeviceDiscoveryAgent::errorOccurred, this,
                    [this] { emit message(scanner->errorString(), true); });
            connect(scanner, &QBluetoothDeviceDiscoveryAgent::finished, this,
                    [this] { emit message(QString("找到 %1 个 BLE 设备").arg(ble->count()), false); });
        }
        scanner->start(QBluetoothDeviceDiscoveryAgent::LowEnergyMethod);
#endif
    }
}
void LinkPanel::connected(const QString &name) {
    label = name;
    online = true;
    emit stateChanged();
    emit message("已连接  " + label, false);
}
void LinkPanel::failure(const QString &reason) {
    if (!context)
        return;
    stop();
    emit message(reason.isEmpty() ? "连接失败" : reason, true);
}
void LinkPanel::stop() {
    if (!context)
        return;
    // 先让旧的会话失效，避免关闭设备触发的信号再次进入 stop()。
    QObject *old = context;
    context = nullptr;
    for (auto obj : old->findChildren<QObject *>())
        QObject::disconnect(obj, nullptr, old, nullptr);
    mqttClient = nullptr;
    mqttEffectiveId.clear();
    mqttReconnecting = false;
    mqttRetryIn = 0;
    mqttBackoff = 1;
    static_cast<QLineEdit *>(fields["password"])->clear();
    clearMqttWill();
    clearMqttPublish();
    resetMqttSubscriptions();
    write = {};
    if (cleanup)
        cleanup();
    cleanup = {};
    tcpPeers.clear();
    selectedPeer.clear();
    tcpLocal.clear();
    tcpRemote.clear();
    old->deleteLater();
    online = false;
    bleWriteLimit = 512;
    label.clear();
    txMeta.clear();
    setEnabled(true);
    emit stateChanged();
}
bool LinkPanel::send(const QByteArray &data) {
    if (data.isEmpty() || data.size() > 32768 || !ready() || !write) {
        clearMqttPublish();
        emit message("请先连接设备，单次限 1–32768 字节", true);
        return false;
    }
    auto sendCopy = write;
    if (type() == "can" && get("id").trimmed().isEmpty()) {
        emit message("请在 CAN 设置里填写发送 ID 后重新连接", true);
        return false;
    }
    const auto destination = mqttTopic.isEmpty() ? txMeta : mqttTopic;
    if (!sendCopy(data)) {
        emit message("发送未完成，请检查连接、目标和长度", true);
        return false;
    }
    emit transmitted(data, destination);
    return true;
}
bool LinkPanel::open() {
    stop();
    context = new QObject(this);
    setEnabled(false);
    label = "正在连接…";
    emit stateChanged();
    auto k = type();
    auto fail = [this](QString s) {
        failure(s);
        return false;
    };
    if (k == "serial") {
        const int rate = SerialBaud::parse(get("baud"));
        if (!rate)
            return fail(SerialBaud::requirement());
        if (get("port").isEmpty())
            return fail("请选择串口");
        auto s = new QSerialPort(context);
        s->setPortName(get("port"));
        if (!s->setBaudRate(rate))
            return fail(QString("无法设置波特率 %1，%2").arg(rate).arg(s->errorString()));
        s->setDataBits(QSerialPort::DataBits(get("bits").toInt()));
        s->setParity(QMap<QString, QSerialPort::Parity>{{"N", QSerialPort::NoParity},
                                                        {"O", QSerialPort::OddParity},
                                                        {"E", QSerialPort::EvenParity},
                                                        {"M", QSerialPort::MarkParity},
                                                        {"S", QSerialPort::SpaceParity}}
                         .value(get("parity")));
        s->setStopBits(get("stop") == "1"   ? QSerialPort::OneStop
                       : get("stop") == "2" ? QSerialPort::TwoStop
                                            : QSerialPort::OneAndHalfStop);
        s->setFlowControl(get("flow") == "XON/XOFF"  ? QSerialPort::SoftwareControl
                          : get("flow") == "RTS/CTS" ? QSerialPort::HardwareControl
                                                     : QSerialPort::NoFlowControl);
        // Qt 在 open 时才将参数应用到设备。配置失败也要立即释放已打开的句柄。
        if (!s->open(QIODevice::ReadWrite))
            return fail(QString("无法以 %1 bps 打开 %2，%3").arg(rate).arg(s->portName(), s->errorString()));
        cleanup = [s] { s->close(); };
        if (s->baudRate() != rate)
            return fail(QString("串口未采用请求的波特率 %1").arg(rate));
        if (get("flow") == "DSR/DTR") {
#ifdef Q_OS_WIN
            DCB cfg{};
            cfg.DCBlength = sizeof(cfg);
            if (!GetCommState(s->handle(), &cfg))
                return fail("无法读取串口流控参数");
            cfg.fOutxDsrFlow = TRUE;
            cfg.fDtrControl = DTR_CONTROL_HANDSHAKE;
            if (!SetCommState(s->handle(), &cfg))
                return fail("设备不支持 DSR/DTR");
#else
            return fail("当前系统不支持 DSR/DTR");
#endif
        }
#ifdef Q_OS_WIN
        // 某些 USB 转串口驱动可能接受请求却采用其他配置，核对驱动最终报告的速率。
        DCB applied{};
        applied.DCBlength = sizeof(applied);
        if (!GetCommState(s->handle(), &applied))
            return fail("无法读取串口的实际波特率");
        if (applied.BaudRate != static_cast<DWORD>(rate))
            return fail(QString("请求 %1 bps，驱动报告 %2 bps，已断开串口").arg(rate).arg(applied.BaudRate));
#endif
        connect(s, &QSerialPort::readyRead, context, [this, s] { emit received(s->readAll(), {}); });
        connect(s, &QSerialPort::errorOccurred, context, [this, s](auto e) {
            if (e != QSerialPort::NoError && e != QSerialPort::TimeoutError)
                failure(s->errorString());
        });
        write = [s](const auto &b) { return s->bytesToWrite() < 524288 && s->write(b) == b.size(); };
        connected(get("port") + " · " + QString::number(rate));
    } else if (k == "tcp" || k == "server") {
        return openTcp(k == "server");
    } else if (k == "udp") {
        auto s = new QUdpSocket(context);
        if (!port("local") || !port(k) || QHostAddress(get("peer")).isNull())
            return fail("请检查 UDP 地址和端口");
        QHostAddress bind(get("bind"));
        if (bind.protocol() != QAbstractSocket::IPv4Protocol ||
            QHostAddress(get("peer")).protocol() != QAbstractSocket::IPv4Protocol)
            return fail("请指定本地和目标 IPv4 地址");
        if (!s->bind(bind, port("local")))
            return fail(s->errorString());
        connect(s, &QUdpSocket::readyRead, context, [this, s, owner = context] {
            while (context == owner && s->hasPendingDatagrams()) {
                auto d = s->receiveDatagram();
                if (!d.isValid())
                    break;
                emit received(d.data(), endpoint(d.senderAddress(), quint16(d.senderPort())));
            }
        });
        txMeta = endpoint(QHostAddress(get("peer")), port("udp"));
        write = [this, s](const auto &b) {
            return s->writeDatagram(b, QHostAddress(get("peer")), port("udp")) == b.size();
        };
        cleanup = [s] { s->close(); };
        connected("UDP · " + get("local"));
    } else if (k == "mqtt") {
        const auto error = checkMqttConfig(mqttState());
        if (!error.isEmpty())
            return fail(error);
        const auto id = get("mqttClientId");
        mqttEffectiveId = id.isEmpty() ? "WT" + QUuid::createUuid().toString(QUuid::Id128).left(20) : id;
        txMeta = get("pub");
        startMqttClient();
    } else if (k == "can") {
        QString why;
        auto c = QCanBus::instance()->createDevice(get("plugin"), get("interface"), &why);
        if (!c)
            return fail(why);
        c->setParent(context);
        bool ok;
        const auto sendId = get("id").trimmed();
        const uint id = sendId.toUInt(&ok, 16);
        if (!sendId.isEmpty() && (!ok || id > 0x1fffffff))
            return fail("CAN ID 无效");
        const bool fd = get("fd") == "CAN FD";
        c->setConfigurationParameter(QCanBusDevice::BitRateKey, get("bitrate").toInt());
        if (fd) {
            c->setConfigurationParameter(QCanBusDevice::CanFdKey, true);
            c->setConfigurationParameter(QCanBusDevice::DataBitRateKey, get("datarate").toInt());
        }
        if (!c->connectDevice())
            return fail(c->errorString());
        connect(c, &QCanBusDevice::framesReceived, context, [this, c] {
            for (auto f : c->readAllFrames()) {
                if (!get("filter").isEmpty() && f.frameId() != get("filter").toUInt(nullptr, 16))
                    continue;
                emit received(f.payload(), canFrameNote(f));
            }
        });
        connect(c, &QCanBusDevice::errorOccurred, context, [this, c](auto e) {
            if (e != QCanBusDevice::NoError)
                emit message(c->errorString(), true);
        });
        write = [id, fd, c, sendId](const auto &b) {
            if (sendId.isEmpty() || b.size() > (fd ? 64 : 8))
                return false;
            QCanBusFrame f(id, b);
            f.setExtendedFrameFormat(id > 0x7ff);
            f.setFlexibleDataRateFormat(fd);
            f.setBitrateSwitch(fd);
            return f.isValid() && c->writeFrame(f);
        };
        txMeta = "CAN " + sendId;
        cleanup = [c] { c->disconnectDevice(); };
        connected("CAN · " + get("interface"));
    } else if (k == "hid") {
        if (devices->currentIndex() < 0)
            return fail("请先枚举并选择 HID 接口");
        int size = get("size").toInt(), report = get("report").toInt();
        if (size < 1 || size > 4096 || report < 0 || report > 255)
            return fail("HID 报告参数无效");
        auto dev = hid_open_path(devices->currentData().toByteArray().constData());
        if (!dev)
            return fail("HID 接口打开失败");
        auto t = new QTimer(context);
        connect(t, &QTimer::timeout, context, [this, dev, size] {
            QByteArray b(size + 1, 0);
            int n = hid_read_timeout(dev, reinterpret_cast<unsigned char *>(b.data()), b.size(), 0);
            if (n < 0)
                failure("HID 读取失败");
            else if (n)
                emit received(b.left(n), "HID");
        });
        t->start(5);
        write = [dev, size, report](const QByteArray &b) {
            if (b.size() > size)
                return false;
            auto out = QByteArray(1, char(report)) + b.leftJustified(size, 0);
            return hid_write(dev, reinterpret_cast<const unsigned char *>(out.constData()), out.size()) ==
                   out.size();
        };
        cleanup = [dev] { hid_close(dev); };
        connected("USB HID");
    } else if (k == "ble") {
        if (bleBusy)
            return fail("请等待蓝牙设备扫描完成");
        return openBle();
    } else
        return fail("不支持的连接类型");
    return active();
}
bool LinkPanel::openBle() {
#ifdef Q_OS_WIN
    auto device = std::make_shared<WinBle::Client>();
    QString error;
    if (!device->open(
            ble->currentData().toString(), get("service"), get("notify"), get("writable"), context,
            [this, owner = context](QByteArray b) {
                if (owner == context)
                    emit received(b, "BLE · " + get("notify"));
            },
            &error)) {
        failure(error);
        return false;
    }
    txMeta = "BLE · " + get("writable");
    write = [device](const QByteArray &b) { return device->send(b); };
    connected("BLE · " + ble->currentText());
    return true;
#else
    if (scanner)
        scanner->stop();
    if (ble->currentIndex() < 0 || ble->currentIndex() >= bleList.size()) {
        failure("请先扫描 BLE 设备");
        return false;
    }
    auto c = QLowEnergyController::createCentral(bleList.at(ble->currentIndex()), context);
    if (!c) {
        failure("无法创建蓝牙连接");
        return false;
    }
    auto uuid = [this](QString k) {
        auto s = get(k);
        return s.size() == 4 ? QBluetoothUuid(s.toUShort(nullptr, 16)) : QBluetoothUuid(QUuid(s));
    };
    const auto service = uuid("service"), rx = uuid("notify"), tx = uuid("writable");
    const auto setLimit = [this](int mtu) {
        // No automatic splitting: the device protocol may require one atomic write.
        bleWriteLimit = qBound(20, mtu - 3, 512);
        emit stateChanged();
    };
    connect(c, &QLowEnergyController::mtuChanged, context, setLimit);
    QTimer::singleShot(30000, context, [this, owner = context] {
        if (context == owner && !ready())
            failure("BLE 连接或订阅通知超时，请检查设备和特征权限");
    });
    connect(c, &QLowEnergyController::errorOccurred, context, [this, c] { failure(c->errorString()); });
    connect(c, &QLowEnergyController::disconnected, context, [this] { failure("BLE 已断开"); });
    connect(c, &QLowEnergyController::connected, context, [c] { c->discoverServices(); });
    connect(c, &QLowEnergyController::discoveryFinished, context, [this, c, service, rx, tx, setLimit] {
        auto s = c->createServiceObject(service, context);
        if (!s) {
            failure("没有找到 BLE 服务");
            return;
        }
        connect(s, &QLowEnergyService::errorOccurred, context, [this](auto error) {
            if (!ready())
                failure("无法启用 BLE 服务，请检查配对状态和特征权限");
            else
                emit message(QString("BLE 服务错误 %1").arg(int(error)), true);
        });
        const auto subscribe = [this, s, rx, tx, c, setLimit] {
            auto in = s->characteristic(rx), out = s->characteristic(tx);
            if (!in.isValid() || !out.isValid()) {
                failure("请核对 BLE 特征 UUID");
                return;
            }
            using C = QLowEnergyCharacteristic;
            const bool notify = in.properties().testFlag(C::Notify);
            const bool response = out.properties().testFlag(C::Write);
            if (!response && !out.properties().testFlag(C::WriteNoResponse)) {
                failure("所选 BLE 特征不支持写入");
                return;
            }
            auto d = in.clientCharacteristicConfiguration();
            if (!d.isValid() || (!notify && !in.properties().testFlag(C::Indicate))) {
                failure("该特征不支持通知");
                return;
            }
            const auto enable = notify ? C::CCCDEnableNotification : C::CCCDEnableIndication;
            connect(s, &QLowEnergyService::descriptorWritten, context,
                    [this, s, c, d, out, response, setLimit](const QLowEnergyDescriptor &descriptor,
                                                           const QByteArray &value) {
                if (descriptor != d || ready())
                    return;
                if (value != C::CCCDEnableNotification && value != C::CCCDEnableIndication) {
                    failure("BLE 设备未启用通知");
                    return;
                }
                setLimit(c->mtu());
                txMeta = "BLE · " + get("writable");
                write = [this, s, out, response](const QByteArray &b) {
                    if (b.size() > bleWriteLimit || !out.isValid())
                        return false;
                    s->writeCharacteristic(out, b, response ? QLowEnergyService::WriteWithResponse
                                                           : QLowEnergyService::WriteWithoutResponse);
                    return true;
                };
                connected("BLE · " + ble->currentText());
            });
            s->writeDescriptor(d, enable);
        };
        connect(s, &QLowEnergyService::characteristicChanged, context, [this, rx](auto ch, QByteArray b) {
            if (ch.uuid() == rx)
                emit received(b, "BLE · " + get("notify"));
        });
        if (s->state() == QLowEnergyService::RemoteServiceDiscovered)
            return subscribe();
        connect(s, &QLowEnergyService::stateChanged, context, [this, subscribe](auto state) {
            if (state == QLowEnergyService::RemoteServiceDiscovered)
                subscribe();
            else if (state == QLowEnergyService::InvalidService)
                failure("BLE 服务已失效");
        });
        s->discoverDetails(QLowEnergyService::SkipValueDiscovery);
    });
    cleanup = [c] { c->disconnectFromDevice(); };
    c->connectToDevice();
    return active();
#endif
}
