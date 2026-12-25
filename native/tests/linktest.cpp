#include "transport/baud.h"
#include "transport/link.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QEventLoop>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkDatagram>
#include <QStackedWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUdpSocket>

static const QString localAddress = QStringLiteral("127.0.0.1");
QString bluetoothSettingsTest();

// 三组自检都只在 IPv4 回环接口上分配临时端口。连接动作留给各自的被测入口。
bool prepareTestUdp(LinkPanel &panel, QUdpSocket &peer) {
    QUdpSocket reserved;
    if (!peer.bind(QHostAddress::LocalHost, 0) || !reserved.bind(QHostAddress::LocalHost, 0))
        return false;
    panel.setSettings({{"type", "udp"},
                       {"bind", localAddress},
                       {"peer", localAddress},
                       {"local", QString::number(reserved.localPort())},
                       {"udp", QString::number(peer.localPort())}});
    const auto configured = panel.settings();
    return panel.type() == "udp" && configured["bind"] == localAddress &&
           configured["peer"] == localAddress &&
           configured["local"].toString().toUShort() == reserved.localPort() &&
           configured["udp"].toString().toUShort() == peer.localPort() && !panel.active();
}

namespace {
template <typename Predicate> bool await(Predicate condition, int timeoutMs = 2500) {
    if (condition())
        return true;
    QEventLoop loop;
    QTimer timeout, poll;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
        if (condition())
            loop.quit();
    });
    timeout.start(timeoutMs);
    poll.start(5);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    return condition();
}

struct Capture {
    QByteArray rx, tx;
    QString source, destination, failure;
    int receivedCount = 0, sentCount = 0;
    LinkPanel panel;
    Capture() {
        QObject::connect(&panel, &LinkPanel::received, &panel,
                         [this](const QByteArray &data, const QString &meta) {
                             rx += data;
                             source = meta;
                             ++receivedCount;
                         });
        QObject::connect(&panel, &LinkPanel::transmitted, &panel,
                         [this](const QByteArray &data, const QString &meta) {
                             tx += data;
                             destination = meta;
                             ++sentCount;
                         });
        QObject::connect(&panel, &LinkPanel::message, &panel, [this](const QString &text, bool error) {
            if (error)
                failure = text;
        });
    }
};

QString settingsTest() {
    LinkPanel panel;
    auto *kind = panel.findChild<QComboBox *>(Qt::FindDirectChildrenOnly);
    auto *pages = panel.findChild<QStackedWidget *>(Qt::FindDirectChildrenOnly);
    const QStringList types{"serial", "tcp", "server", "udp", "mqtt", "can", "hid", "ble"};
    if (!kind || !pages || kind->count() != types.size() || pages->count() != types.size())
        return "连接类型和配置页数量不一致";
    for (const auto &type : types) {
        panel.setSettings({{"type", type}});
        if (kind->currentData() != type || kind->currentText().isEmpty() ||
            pages->currentIndex() != kind->currentIndex() || panel.type() != type ||
            panel.settings()["type"] != type || panel.active())
            return "恢复连接配置时类型或页面不匹配 " + type;
    }
    // 空端口或未知通道不能沿用上一个工程的串口。这里只检查配置，不打开设备。
    for (const auto &type : {QStringLiteral("serial"), QStringLiteral("unknown")}) {
        panel.setSettings({{"type", "udp"}, {"port", "COM7"}});
        if (panel.settings()["port"] != "COM7")
            return "串口设置未恢复";
        panel.setSettings({{"type", type}, {"port", type == "serial" ? "" : "COM8"}});
        if (panel.active() || panel.ready() || panel.type() != "serial" ||
            pages->currentIndex() != kind->findData("serial") ||
            !panel.settings()["port"].toString().isEmpty())
            return "空端口或未知连接类型保留了旧的串口";
    }
    return bluetoothSettingsTest();
}

QString baudTest() {
    Capture c;
    auto &panel = c.panel;
    QComboBox *box = nullptr;
    for (auto *candidate : panel.findChildren<QComboBox *>())
        if (candidate->property("webBaud").toBool())
            box = candidate;
    if (!box || !box->isEditable() || box->currentText() != "115200")
        return "波特率默认值或自定义输入不可用";
    int previous = 0, index = 0;
    for (int rate : SerialBaud::presets) {
        if (rate <= previous || !SerialBaud::valid(rate) || box->itemText(index++) != QString::number(rate))
            return "串口波特率预设重复、越界或顺序不一致";
        previous = rate;
    }
    if (box->count() != index || index != 10 || box->itemText(0) != "2400" || box->itemText(9) != "921600")
        return "串口波特率预设缺失";

    // 工程可能存储数字或字符串。自定义速率不必属于预设，切换工程后也应精确恢复。
    for (int rate : {50, 74880, 123457, 1000000, 4000000}) {
        panel.setSettings({{"type", "serial"}, {"baud", rate}});
        const auto saved = panel.settings();
        panel.setSettings({{"type", "serial"}});
        if (box->currentText() != "115200" || saved["baud"] != QString::number(rate))
            return "工程的波特率或缺省值未正确恢复";
        panel.setSettings(saved);
        if (box->currentText() != QString::number(rate) ||
            box->currentIndex() != box->findText(box->currentText()))
            return "自定义波特率未能往返保存";
    }
    panel.setSettings({{"type", "udp"}, {"port", "COM7"}, {"peer", "127.0.0.2"}});
    auto expected = panel.settings();
    expected["baud"] = "345678";
    if (!panel.setBaudRate(345678) || panel.setBaudRate(49) || panel.setBaudRate(4000001) || panel.active() ||
        panel.settings() != expected)
        return "快捷设置波特率影响了其他连接参数";

    const QJsonArray invalid{
        49,   4000001,          115200.5,      "",          "  ", "115200.0", "1e5", "9600x", "999999999999",
        true, QJsonValue::Null, QJsonObject{}, QJsonArray{}};
    for (const auto value : invalid) {
        c.failure.clear();
        panel.setSettings({{"type", "serial"}, {"baud", value}});
        if (!box->currentText().isEmpty() || c.failure.isEmpty() || panel.active())
            return "无效工程波特率被静默替换";
    }
    return {};
}

QString tcpTest() {
    QTcpServer port;
    if (!port.listen(QHostAddress::LocalHost, 0))
        return port.errorString();
    const int number = port.serverPort();
    port.close();
    Capture server, client;
    const QJsonObject listener{{"listen", localAddress}, {"serverPort", number}};
    const QJsonObject connectTo{{"host", localAddress}, {"port", number},
                                {"noDelay", false}, {"keepAlive", true}};
    const auto before = client.panel.settings();
    if (client.panel.configureNetwork("tcp", {{"host", localAddress}, {"port", 0}}).isEmpty() ||
        client.panel.configureNetwork("tcp", {{"host", ""}, {"port", number}}).isEmpty() ||
        client.panel.configureNetwork("server", {{"listen", "invalid"}, {"serverPort", number}}).isEmpty() ||
        client.panel.settings() != before)
        return "TCP 无效设置改变了配置";
    if (!server.panel.configureNetwork("server", listener).isEmpty() ||
        !client.panel.configureNetwork("tcp", connectTo).isEmpty())
        return "TCP 参数设置失败";
    const auto serverState = [&] { return server.panel.networkState()["tcp"].toObject(); };
    const auto clientState = [&] { return client.panel.networkState()["tcp"].toObject(); };
    const auto count = [&] { return serverState()["peers"].toArray().size(); };
    const auto selected = [&] { return serverState()["selected"].toString(); };
    const auto choose = [&](const QString &id) { return server.panel.targetPeer({{"id", id}}).isEmpty(); };
    if (clientState()["noDelay"].toBool() || !clientState()["keepAlive"].toBool() ||
        clientState()["port"] != number || serverState()["serverPort"] != number)
        return "TCP 设置未正确回显";
    if (!server.panel.open() || server.panel.ready() || !client.panel.open() ||
        !await([&] { return server.panel.ready() && client.panel.ready(); }))
        return "TCP 回环连接失败 " + server.failure + " " + client.failure;
    const auto first = selected();
    const auto remote = localAddress + ":" + QString::number(number);
    const auto firstAddress = clientState()["local"].toString();
    if (first.isEmpty() || count() != 1 || firstAddress.isEmpty() || clientState()["remote"] != remote ||
        serverState()["local"] != remote || serverState()["remote"] != firstAddress ||
        !server.panel.isNetworkSource(firstAddress) || server.panel.configureNetwork("tcp", connectTo).isEmpty())
        return "TCP 端点信息或在线保护错误";
    const QByteArray a = QByteArray::fromHex("005a80ff010200"), b("OK\r\n");
    if (!client.panel.send(a.left(2)) || !client.panel.send(a.mid(2)) ||
        !await([&] { return server.rx == a; }) || client.tx != a || !server.panel.send(b) ||
        !await([&] { return client.rx == b; }) || server.tx != b || server.source != firstAddress ||
        server.destination != firstAddress || client.source != remote || client.destination != remote)
        return "TCP 双向字节序列不一致";

    Capture second;
    if (!second.panel.configureNetwork("tcp", connectTo).isEmpty() || !second.panel.open() ||
        !await([&] { return second.panel.ready() && count() == 2; }) || selected() != first)
        return "TCP 第二个客户端接入或默认目标改变";
    const auto address = second.panel.networkState()["tcp"].toObject()["local"].toString();
    const auto id = serverState()["peers"].toArray().last().toObject()["id"].toString();
    if (id.isEmpty() || id == first || !second.panel.send("other") ||
        !await([&] { return server.rx == a + "other"; }) || server.source != address ||
        server.panel.isNetworkSource(address) || choose("missing") || selected() != first)
        return "TCP 未选中客户端的接收端点隔离失败";
    if (!choose(id) || !server.panel.isNetworkSource(address) || !server.panel.send(a) ||
        !await([&] { return second.rx == a; }) || server.destination != address || client.rx != b)
        return "TCP 定向发送失败";
    if (!server.panel.disconnectPeer(id).isEmpty() ||
        !await([&] { return count() == 1 && !second.panel.active(); }) || !server.panel.active() ||
        server.panel.ready() || !selected().isEmpty() || server.panel.send(a) || choose(id) || !choose(first))
        return "TCP 主动断开后发生误路由";
    client.panel.stop();
    if (!await([&] { return count() == 0; }) || !server.panel.active() || server.panel.ready() ||
        !client.panel.open() || !await([&] { return count() == 1 && client.panel.ready(); }) ||
        server.panel.ready() || !selected().isEmpty() || choose(first) || server.panel.send(b) ||
        !choose(serverState()["peers"].toArray().first().toObject()["id"].toString()) ||
        !server.panel.send(b) ||
        !await([&] { return client.rx == b + b; }))
        return "TCP 客户端重连或过期目标保护失败";
    server.panel.stop();
    if (server.panel.active() || server.panel.ready() || count() || !selected().isEmpty() ||
        !await([&] { return !client.panel.active(); }))
        return "TCP 停止监听后端点未清理";
    return {};
}

QString udpTest() {
    QUdpSocket endpoint;
    Capture c;
    if (!prepareTestUdp(c.panel, endpoint))
        return "UDP 回环地址或临时端口分配失败";
    const auto local = c.panel.settings()["local"].toString().toUShort();
    const auto previous = c.panel.networkState()["udp"].toObject();
    auto invalid = previous;
    invalid["local"] = 1.5;
    if (c.panel.configureNetwork("udp", invalid).isEmpty() ||
        !c.panel.configureNetwork("udp", previous).isEmpty() ||
        c.panel.networkState()["udp"].toObject() != previous)
        return "UDP 端口校验或配置失败";
    if (!c.panel.open() || !c.panel.ready())
        return "UDP 绑定失败 " + c.failure;
    if (c.panel.setBaudRate(74880))
        return "连接期间不应允许更改波特率";
    const QByteArray one = QByteArray::fromHex("00ff0a00555a"), two("packet2");
    if (!c.panel.send(one) || !await([&] { return endpoint.hasPendingDatagrams(); }))
        return "UDP 发送失败";
    auto request = endpoint.receiveDatagram();
    if (request.senderPort() != local || request.data() != one || c.tx != one || c.sentCount != 1 ||
        request.senderAddress() != QHostAddress(QHostAddress::LocalHost))
        return "UDP 发送内容或来源错误";
    if (c.panel.send({}) || c.panel.send(QByteArray(32769, 0)) || c.sentCount != 1)
        return "UDP 未拒绝无效的发送长度";
    for (const auto &data : {one, two})
        if (endpoint.writeDatagram(data, QHostAddress::LocalHost, local) != data.size())
            return "UDP 应答写入失败";
    if (!await([&] { return c.receivedCount == 2; }) || c.rx != one + two ||
        c.source != localAddress + ":" + QString::number(endpoint.localPort()) || c.destination != c.source)
        return "UDP 接收报文或来源错误";
    QUdpSocket other;
    if (!other.bind(QHostAddress::LocalHost, 0) ||
        other.writeDatagram(two, QHostAddress::LocalHost, local) != two.size() ||
        !await([&] { return c.receivedCount == 3; }) ||
        c.source != localAddress + ":" + QString::number(other.localPort()) ||
        c.panel.isNetworkSource(c.source) || !c.panel.isNetworkSource(c.destination))
        return "UDP 未正确记录或隔离其他来源的报文";
    const QJsonObject target{{"peer", localAddress}, {"port", int(other.localPort())}};
    if (c.panel.targetPeer({{"peer", "::1"}, {"port", 42}}).isEmpty() ||
        c.panel.targetPeer({{"peer", localAddress}, {"port", 65536}}).isEmpty() ||
        c.panel.networkState()["udp"].toObject() != previous || !c.panel.targetPeer(target).isEmpty() ||
        !c.panel.isNetworkSource(c.source) || c.panel.isNetworkSource(c.destination) ||
        !c.panel.send(two) || !await([&] { return other.hasPendingDatagrams(); }))
        return "UDP 在线切换目标失败";
    const auto reply = other.receiveDatagram();
    if (reply.senderPort() != local || reply.data() != two || endpoint.hasPendingDatagrams() ||
        c.destination != c.source)
        return "UDP 回发改变了绑定或发往错误目标";
    c.panel.stop();
    if (c.panel.active() || c.panel.ready() || c.panel.send(one) || c.sentCount != 2 ||
        c.panel.targetPeer(target).isEmpty())
        return "停止后 UDP 仍可写";
    return {};
}

// 仅监听本机临时端口。按实际报文校验连接参数、订阅确认、发布标志和 QoS 握手。
struct Broker {
    QTcpServer server;
    QTcpSocket *socket = nullptr;
    QByteArray buffer, published, destination, clientId, pendingAck, qos2Id;
    QMap<QByteArray, int> subscriptions;
    int keepAlive = -1, qos = -1, publishes = 0;
    bool connected = false, v5 = false, bad = false, retained = false, authenticated = false;
    bool completed = false;
    Broker() {
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            auto *peer = server.nextPendingConnection();
            if (!peer) {
                bad = true;
                return;
            }
            server.close();
            socket = peer;
            QObject::connect(peer, &QTcpSocket::readyRead, peer, [this, peer] { read(peer); });
            if (peer->bytesAvailable())
                read(peer);
        });
    }
    // 此测试中所有 MQTT 5 属性块均小于 128 字节。
    bool skipProperties(const QByteArray &body, int &pos) const {
        if (!v5)
            return true;
        if (pos >= body.size() || quint8(body.at(pos)) >= 128)
            return false;
        pos += 1 + quint8(body.at(pos));
        return pos <= body.size();
    }
    static bool field(const QByteArray &body, int &pos, QByteArray &result) {
        if (pos + 2 > body.size())
            return false;
        const int n = 256 * quint8(body.at(pos)) + quint8(body.at(pos + 1));
        pos += 2;
        if (pos + n > body.size())
            return false;
        result = body.mid(pos, n);
        pos += n;
        return true;
    }
    void read(QTcpSocket *peer) {
        buffer += peer->readAll();
        while (!bad && buffer.size() >= 2) {
            int n = 0, shift = 0, cursor = 1;
            for (;;) {
                if (cursor >= buffer.size())
                    return;
                if (shift > 21) {
                    bad = true;
                    return;
                }
                quint8 digit = quint8(buffer.at(cursor++));
                n |= (digit & 127) << shift;
                shift += 7;
                if (!(digit & 128))
                    break;
            }
            if (n > 4096) {
                bad = true;
                return;
            }
            if (buffer.size() < cursor + n)
                return;
            const auto header = quint8(buffer.at(0));
            int kind = header >> 4;
            auto body = buffer.mid(cursor, n);
            buffer.remove(0, cursor + n);
            if (kind == 1) {
                if (body.size() < 10 || body.mid(2, 4) != "MQTT") {
                    bad = true;
                    return;
                }
                v5 = quint8(body.at(6)) == 5;
                keepAlive = 256 * quint8(body.at(8)) + quint8(body.at(9));
                int pos = 10;
                QByteArray user, secret;
                if ((!v5 && body.at(6) != 4) || !skipProperties(body, pos) || !field(body, pos, clientId)) {
                    bad = true;
                    return;
                }
                authenticated = (quint8(body.at(7)) & 0xc0) == 0xc0 && field(body, pos, user) &&
                                field(body, pos, secret) && user == "lab" && secret == "loopback-only";
                connected = true;
                peer->write(QByteArray::fromHex(v5 ? "2003000000" : "20020000"));
            } else if ((kind == 8 || kind == 10) && connected) {
                int pos = 2;
                QByteArray topic;
                if (!skipProperties(body, pos) || !field(body, pos, topic) || topic.isEmpty() ||
                    pos + (kind == 8 ? 1 : 0) != body.size()) {
                    bad = true;
                    return;
                }
                if (kind == 10) {
                    subscriptions.remove(topic);
                    peer->write(QByteArray::fromHex(v5 ? "b004" : "b002") + body.left(2) +
                                (v5 ? QByteArray(2, 0) : QByteArray()));
                    continue;
                }
                const int requested = quint8(body.at(pos)) & 3;
                if (topic != "denied")
                    subscriptions[topic] = requested;
                QByteArray ack = QByteArray::fromHex(v5 ? "9004" : "9003") + body.left(2);
                if (v5)
                    ack += char(0);
                ack += char(topic == "denied" ? 0x80 : requested);
                if (topic == "live/#")
                    pendingAck = ack;
                else
                    peer->write(ack);
            } else if (kind == 3 && subscriptions.contains("board/rx")) {
                int pos = 0;
                retained = header & 1;
                qos = (header >> 1) & 3;
                if (!field(body, pos, destination) || qos == 3 || (qos && pos + 2 > body.size())) {
                    bad = true;
                    return;
                }
                if (qos) {
                    auto id = body.mid(pos, 2);
                    pos += 2;
                    if (qos == 2)
                        qos2Id = id;
                    peer->write(QByteArray::fromHex(qos == 2 ? "5002" : "4002") + id);
                }
                if (!skipProperties(body, pos)) {
                    bad = true;
                    return;
                }
                published = body.mid(pos);
                ++publishes;
                auto response = QByteArray::fromHex("0008") + "board/rx";
                if (v5)
                    response += char(0);
                response += published;
                peer->write(QByteArray(1, char(0x30)) + char(response.size()) + response);
            } else if (kind == 6 && !qos2Id.isEmpty() && body.startsWith(qos2Id)) {
                peer->write(QByteArray::fromHex("7002") + qos2Id);
                completed = true;
            } else if (kind != 14)
                bad = true;
        }
    }
};

QString subscriptionState(const LinkPanel &panel, const QString &topic) {
    for (const auto &entry : panel.mqttState()["subscriptions"].toArray()) {
        const auto item = entry.toObject();
        if (item["topic"] == topic)
            return item["state"].toString();
    }
    return {};
}

QString mqttRoundTrip(bool v5) {
    Broker broker;
    if (!broker.server.listen(QHostAddress::LocalHost, 0))
        return broker.server.errorString();
    Capture c;
    auto &panel = c.panel;
    const QJsonArray filters{QJsonObject{{"topic", "board/rx"}, {"qos", 0}}};
    panel.setSettings({{"type", "mqtt"}, {"mqttSubscriptions", filters}, {"pub", "board/tx"}, {"qos", "0"}});
    if (subscriptionState(panel, "board/rx") != "idle" ||
        !panel.subscribeMqtt("board/+/status", 1).isEmpty() ||
        panel.subscribeMqtt("board/rx", 2).isEmpty() || panel.subscribeMqtt("bad/#/x", 0).isEmpty() ||
        panel.subscribeMqtt("bad", 3).isEmpty())
        return "MQTT 订阅列表恢复或校验失败";
    const auto config = QJsonObject{{"broker", localAddress},
                                    {"port", int(broker.server.serverPort())},
                                    {"tls", false},
                                    {"clientId", v5 ? "WTTest" : ""},
                                    {"username", "lab"},
                                    {"password", "loopback-only"},
                                    {"version", v5 ? "5.0" : "3.1.1"},
                                    {"keepAlive", v5 ? 23 : 0}};
    if (!panel.configureMqtt(config).isEmpty() || panel.configureMqtt({{"port", 0}}).isEmpty() ||
        panel.configureMqtt({{"keepAlive", -1}}).isEmpty() || panel.mqttState()["port"] != config["port"])
        return "MQTT 参数校验或配置更新失败";
    const auto saved = panel.settings();
    if (saved.contains("sub") || saved.contains("subQos") || saved["mqttSubscriptions"].toArray().size() != 2)
        return "MQTT 订阅列表格式错误";
    if (saved.contains("password") || panel.mqttState().contains("password") ||
        QJsonDocument(saved).toJson().contains("loopback-only") ||
        QJsonDocument(panel.mqttState()).toJson().contains("loopback-only"))
        return "MQTT 密码进入工程配置";
    LinkPanel restored;
    restored.setSettings(saved);
    if (restored.mqttState() != panel.mqttState())
        return "MQTT 配置或多主题保存失败";
    auto state = [&](const QString &topic) { return subscriptionState(panel, topic); };
    if (!panel.open() || !await([&] {
            return broker.bad || (panel.ready() && state("board/rx") == "subscribed" &&
                                  state("board/+/status") == "subscribed");
        }) || broker.bad)
        return "MQTT 回环连接或订阅失败 " + c.failure;
    if (broker.v5 != v5 || broker.keepAlive != config["keepAlive"].toInt() || broker.clientId.isEmpty() ||
        (v5 && broker.clientId != "WTTest") || !broker.authenticated ||
        broker.subscriptions.value("board/rx", -1) != 0 || broker.subscriptions.value("board/+/status") != 1 ||
        panel.configureMqtt(config).isEmpty())
        return "MQTT 握手、独立订阅 QoS 或连接期间配置错误";
    if (!panel.subscribeMqtt("live/#", 2).isEmpty() || !await([&] { return !broker.pendingAck.isEmpty(); }) ||
        state("live/#") != "pending" || broker.subscriptions.value("live/#") != 2)
        return "MQTT 提前确认或未提交订阅";
    broker.socket->write(broker.pendingAck);
    if (!await([&] { return state("live/#") == "subscribed"; }) ||
        !panel.unsubscribeMqtt("live/#").isEmpty() || !await([&] { return state("live/#").isEmpty(); }) ||
        broker.subscriptions.contains("live/#"))
        return "MQTT 动态订阅或退订失败";
    if (!panel.subscribeMqtt("denied", 0).isEmpty() || !await([&] { return state("denied") == "error"; }) ||
        !panel.ready() || !panel.unsubscribeMqtt("denied").isEmpty())
        return "MQTT 未隔离单条订阅失败";
    const auto payload = QByteArray::fromHex("0100ff455500");
    if (!c.panel.send(payload) || !await([&] { return broker.bad || c.receivedCount > 0; }) || broker.bad ||
        broker.published != payload || c.rx != payload || c.tx != payload || c.source != "board/rx" ||
        c.destination != "board/tx" || broker.destination != "board/tx" || broker.qos || broker.retained)
        return "MQTT 发布、订阅或主题错误 " + c.failure;
    if (panel.setMqttPublish("invalid/+", 0, false).isEmpty() ||
        !panel.setMqttPublish("board/set", 1, true).isEmpty() || !panel.send("one") ||
        !await([&] { return broker.publishes == 2; }) || !broker.retained || broker.qos != 1 ||
        broker.destination != "board/set" || c.destination != "board/set")
        return "MQTT Retain 或发布主题切换失败";
    if (!panel.send("two") || !await([&] { return broker.publishes == 3; }) || broker.retained ||
        broker.published != "two" || broker.destination != "board/tx" || broker.qos != 0)
        return "MQTT 临时发布参数影响了后续普通发送";
    if (!panel.setMqttPublish("board/ack", 2, true).isEmpty() || panel.send({}) ||
        !panel.setMqttPublish("board/ack", 2, false).isEmpty() || !panel.send("three") ||
        !await([&] { return broker.completed; }) || broker.retained || broker.qos != 2 || broker.bad ||
        broker.destination != "board/ack" || c.sentCount != 4)
        return "MQTT QoS 2 握手或失败后 Retain 清理错误";
    c.panel.stop();
    if (state("board/rx") != "idle" || state("board/+/status") != "idle" ||
        panel.mqttState()["subscriptions"].toArray().size() != 2)
        return "MQTT 断开后订阅列表或状态错误";
    return {};
}

QString mqttTest() {
    const auto error = mqttRoundTrip(false);
    return error.isEmpty() ? mqttRoundTrip(true) : error;
}
} // namespace

bool linkSelfTest(QString *error) {
    for (auto run : {settingsTest, baudTest, tcpTest, udpTest, mqttTest}) {
        const auto message = run();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        if (!message.isEmpty()) {
            if (error)
                *error = message;
            return false;
        }
    }
    return true;
}
