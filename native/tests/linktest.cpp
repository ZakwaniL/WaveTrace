#include "transport/baud.h"
#include "transport/link.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QEventLoop>
#include <QHostAddress>
#include <QJsonArray>
#include <QNetworkDatagram>
#include <QStackedWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUdpSocket>

static const QString localAddress = QStringLiteral("127.0.0.1");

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
    return {};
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
    if (box->count() != index || box->findText("74880") < 0 || box->findText("921600") < 0)
        return "串口波特率预设缺失";

    // 工程可能存储数字或字符串。自定义速率不必属于预设，切换工程后也应精确恢复。
    for (int rate : {50, 74880, 123457, 4000000}) {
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
    const QString number = QString::number(port.serverPort());
    port.close();
    Capture server, client;
    server.panel.setSettings({{"type", "server"}, {"listen", localAddress}, {"server", number}});
    client.panel.setSettings({{"type", "tcp"}, {"host", localAddress}, {"tcp", number}});
    if (!server.panel.open() || server.panel.ready() || !client.panel.open() ||
        !await([&] { return server.panel.ready() && client.panel.ready(); }))
        return "TCP 回环连接失败 " + server.failure + " " + client.failure;
    const QByteArray a = QByteArray::fromHex("005a80ff010200"), b("OK\r\n");
    if (!client.panel.send(a.left(2)) || !client.panel.send(a.mid(2)) ||
        !await([&] { return server.rx == a; }) || client.tx != a || !server.panel.send(b) ||
        !await([&] { return client.rx == b; }) || server.tx != b)
        return "TCP 双向字节序列不一致";
    client.panel.stop();
    if (!await([&] { return !server.panel.active(); }))
        return "TCP 服务端未处理对端断开";
    return {};
}

QString udpTest() {
    QUdpSocket endpoint;
    Capture c;
    if (!prepareTestUdp(c.panel, endpoint))
        return "UDP 回环地址或临时端口分配失败";
    const auto local = c.panel.settings()["local"].toString().toUShort();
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
        c.source != localAddress + ":" + QString::number(endpoint.localPort()))
        return "UDP 接收报文或来源错误";
    c.panel.stop();
    if (c.panel.active() || c.panel.ready() || c.panel.send(one) || c.sentCount != 1)
        return "停止后 UDP 仍可写";
    return {};
}

// In-process MQTT 3.1.1/5 fixture for two test topics and QoS 0 only. No
// service outside the loopback interface is contacted, provisioned or required.
struct Broker {
    QTcpServer server;
    QByteArray buffer, published;
    bool subscribed = false, connected = false, v5 = false, bad = false;
    Broker() {
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
            auto *peer = server.nextPendingConnection();
            if (!peer) {
                bad = true;
                return;
            }
            server.close();
            QObject::connect(peer, &QTcpSocket::readyRead, peer, [this, peer] { read(peer); });
            if (peer->bytesAvailable())
                read(peer);
        });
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
            int kind = quint8(buffer.at(0)) >> 4;
            auto body = buffer.mid(cursor, n);
            buffer.remove(0, cursor + n);
            if (kind == 1) {
                if (body.size() < 10 || body.mid(2, 4) != "MQTT") {
                    bad = true;
                    return;
                }
                v5 = quint8(body.at(6)) == 5;
                connected = true;
                peer->write(QByteArray::fromHex(v5 ? "2003000000" : "20020000"));
            } else if (kind == 8 && connected) {
                if (body.size() < 5 || !body.endsWith(QByteArray::fromHex("0008") + "board/rx" + char(0))) {
                    bad = true;
                    return;
                }
                subscribed = true;
                QByteArray ack = QByteArray::fromHex(v5 ? "9004" : "9003") + body.left(2);
                if (v5)
                    ack += char(0);
                peer->write(ack + char(0));
            } else if (kind == 3 && subscribed) {
                if (!body.startsWith(QByteArray::fromHex("0008") + "board/tx")) {
                    bad = true;
                    return;
                }
                published = body.mid(v5 ? 11 : 10);
                auto response = QByteArray::fromHex("0008") + "board/rx";
                if (v5)
                    response += char(0);
                response += published;
                peer->write(QByteArray(1, char(0x30)) + char(response.size()) + response);
            } else if (kind != 14)
                bad = true;
        }
    }
};

QString mqttTest() {
    Broker broker;
    if (!broker.server.listen(QHostAddress::LocalHost, 0))
        return broker.server.errorString();
    Capture c;
    c.panel.setSettings({{"type", "mqtt"},
                         {"broker", localAddress},
                         {"mqtt", QString::number(broker.server.serverPort())},
                         {"sub", "board/rx"},
                         {"pub", "board/tx"},
                         {"qos", "0"}});
    if (c.panel.settings().contains("password"))
        return "MQTT 密码进入工程配置";
    if (!c.panel.open() || !await([&] { return broker.bad || (c.panel.ready() && broker.subscribed); }) ||
        broker.bad)
        return "MQTT 回环连接或订阅失败 " + c.failure;
    const auto payload = QByteArray::fromHex("0100ff455500");
    if (!c.panel.send(payload) || !await([&] { return broker.bad || c.receivedCount > 0; }) || broker.bad ||
        broker.published != payload || c.rx != payload || c.tx != payload || c.source != "board/rx" ||
        c.destination != "board/tx")
        return "MQTT 发布、订阅或主题错误 " + c.failure;
    c.panel.stop();
    return {};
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
