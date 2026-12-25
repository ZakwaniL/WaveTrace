#include "session_bridge.h"
#include "app/window.h"
#include "app/widgets_p.h"
#include "web_dialog.h"

#include <QNetworkDatagram>
#include <QUdpSocket>

bool prepareTestUdp(LinkPanel &panel, QUdpSocket &peer);

namespace {
// 从网页收到的结构中取控件 ID，避免依赖 C++ 指针、创建次序和具体的排版层数。
int controlId(const QJsonObject &node, const QString &kind, const QString &text = {}) {
    if (node["kind"] == kind && (text.isEmpty() || node["text"] == text))
        return node["id"].toInt(-1);
    for (const auto child : node["children"].toArray()) {
        const auto id = controlId(child.toObject(), kind, text);
        if (id > 0)
            return id;
    }
    return -1;
}

QJsonObject form(int epoch, int id, const QString &op, const QJsonValue &value = {}) {
    return {{"type", "form"}, {"epoch", epoch}, {"id", id}, {"op", op}, {"value", value}};
}
} // namespace

bool SessionBridge::selfTest(QString *error) {
    auto fail = [error](QString reason) {
        if (error)
            *error = "Web session: " + reason;
        return false;
    };
    // 临时工作台只使用本机 UDP 回环，不读写用户配置或打开物理端口。
    Workbench window(true);
    auto bridge = new SessionBridge(&window);
    window.webSession = bridge;
    QMap<QString, QJsonObject> replies;
    QObject guard;
    connect(bridge, &SessionBridge::message, &guard,
            [&](const QJsonObject &obj) { replies.insert(obj["type"].toString(), obj); });

    const QJsonObject devices{{"type", "page"}, {"group", WorkbenchUi::Devices}};
    const QJsonObject openDevice{{"type", "openDevice"}};
    const QJsonObject send{{"type", "send"}, {"text", "AA 01"}, {"hex", true}, {"ending", 3}};
    bridge->setActive(true);
    bridge->handle(devices);
    if (bridge->page != -1 || !replies.isEmpty() || window.link->active())
        return fail("request before handshake");
    bridge->handle({{"type", "ready"}});
    bridge->handle({{"type", "update"}, {"action", "check"}});
    if (bridge->updater || replies.contains("update"))
        return fail("temporary sessions must not check for updates");
    const auto initial = replies["state"];
    if (!replies.contains("ports") || !replies.contains("reset") || initial["active"].toBool(true) ||
        initial.contains("password") || initial.contains("broker") || initial.contains("fileName"))
        return fail("initial state");
    const auto rates = initial["baudRates"].toArray();
    if (initial["baud"] != 115200 || initial["baudMin"] != 50 || initial["baudMax"] != 4000000 ||
        rates != QJsonArray{2400, 4800, 9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600})
        return fail("baud presets");
    const auto setRate = [&](QJsonValue rate) { bridge->handle({{"type", "baud"}, {"baud", rate}}); };
    setRate(112345);
    setRate(49);
    setRate(4000001);
    setRate(115200.5);
    setRate("9600");
    if (window.link->active() || window.link->settings()["baud"] != "112345" ||
        replies["state"]["baud"] != 112345)
        return fail("custom baud or out-of-range edit");
    setRate(115200);
    bridge->handle({{"type", "connect"},
                    {"port", "../invalid"},
                    {"baud", 115200},
                    {"bits", 8},
                    {"parity", "N"},
                    {"stop", 1}});
    if (window.link->active() || !replies["notice"]["error"].toBool())
        return fail("port validation");
    bridge->handle({{"type", "crc"}, {"hex", "31 32 33 34 35 36 37 38 39"}});
    const auto crc = replies.take("crc");
    if (crc["crc16"] != "37 4B" || crc["crc32"] != "CB F4 39 26" || crc["lrc"] != "23" ||
        crc["size"].toInt() != 9)
        return fail("checksum byte order");
    bridge->handle({{"type", "crc"}, {"hex", "A B C"}});
    bridge->handle({{"type", "page"}, {"group", -2}, {"tab", 0}});
    bridge->handle({{"type", "page"}, {"group", 5}, {"tab", 255}});
    bridge->handle({{"type", "mode"}, {"mode", "unknown"}});
    if (replies.contains("crc") || bridge->page != -1 || window.link->active())
        return fail("invalid command");
    bridge->handle({{"type", "page"}, {"group", 5}, {"tab", 2}});
    if (bridge->page != WorkbenchUi::Toolbox || bridge->section != 2 ||
        replies["panel"]["body"].toObject().isEmpty())
        return fail("navigation");

    bridge->handle({{"type", "options"}, {"design", "night"}});
    bridge->handle({{"type", "options"}, {"design", "unsupported"}});
    if (window.design != "night" || replies["state"]["design"] != "night" ||
        bridge->page != WorkbenchUi::Toolbox)
        return fail("switching design changed the active tool");
    bridge->handle({{"type", "options"}, {"design", "mist"}});
    if (WorkbenchUi::designs.size() != 2 || window.design != "mist" || replies["state"]["design"] != "mist")
        return fail("restoring default design");
    const QJsonObject projects{{"type", "page"}, {"group", WorkbenchUi::Projects}};
    bridge->handle(projects);
    const auto projectPanel = replies["panel"];
    const int name = controlId(projectPanel["body"].toObject(), "input");
    const int firstEpoch = projectPanel["epoch"].toInt();
    if (name <= 0 || bridge->forms.lookup(name) != window.projectName)
        return fail("project name not exposed");
    bridge->handle(form(firstEpoch, name, "set", "测试工程"));
    if (window.projectName->text() != "测试工程" || replies["state"]["project"] != "测试工程")
        return fail("project name edit");
    bridge->handle({{"type", "page"}, {"group", -1}});
    if (bridge->forms.lookup(name))
        return fail("hidden field still exposed");
    bridge->handle(projects);
    bridge->handle(form(firstEpoch, name, "set", "过期输入"));
    if (bridge->epoch == firstEpoch || window.projectName->text() != "测试工程")
        return fail("stale field action");

    QUdpSocket peer;
    if (!prepareTestUdp(*window.link, peer))
        return fail("UDP loopback setup");
    bridge->handle(devices);
    if (bridge->page != WorkbenchUi::Devices || window.link->active())
        return fail("connection settings");

    // 真实表单动作会在同一线程嵌套等待。超时直接拒绝所有测试表单，防止自检挂住。
    QTimer timeout;
    timeout.setSingleShot(true);
    bool timedOut = false, nested = false, isolated = false;
    connect(&timeout, &QTimer::timeout, &guard, [&] {
        timedOut = true;
        WebDialog::shutdown(&window);
    });
    timeout.start(3000);
    QDialog outer(&window);
    outer.setWindowTitle("外层表单");
    auto *confirm = new QPushButton("请求确认");
    (new QVBoxLayout(&outer))->addWidget(confirm);
    connect(confirm, &QPushButton::clicked, &outer, [&] {
        const int outerEpoch = bridge->epoch;
        QTimer::singleShot(0, &outer, [&, outerEpoch] {
            bridge->publishPage();
            const auto panel = replies["panel"];
            const auto epoch = panel["epoch"].toInt();
            bridge->handle({{"type", "dismiss"}, {"epoch", outerEpoch}});
            bridge->handle(openDevice);
            isolated = panel["modal"].toBool() && panel["title"] == "内层确认" && !window.link->active() &&
                       epoch != outerEpoch && WebDialog::current(&window) != &outer;
            const int yes = controlId(panel["body"].toObject(), "button", "确认");
            bridge->handle(form(epoch, yes, "click"));
        });
        nested = WebDialog::question(&outer, "内层确认", "确认本次测试？") == WebDialog::Yes;
    });
    QTimer::singleShot(0, &outer, [&] {
        bridge->publishPage();
        const auto panel = replies["panel"];
        const int id = controlId(panel["body"].toObject(), "button", "请求确认");
        bridge->handle(form(panel["epoch"].toInt(), id, "click"));
        bridge->publishPage();
        bridge->handle({{"type", "dismiss"}, {"epoch", bridge->epoch}});
    });
    const int result = WebDialog::exec(outer);
    timeout.stop();
    bridge->publishPage();
    if (timedOut || !nested || !isolated || result != QDialog::Rejected || WebDialog::current(&window) ||
        replies["panel"]["modal"].toBool() || bridge->page != WorkbenchUi::Devices)
        return fail("nested web confirmation");

    bridge->handle(openDevice);
    if (!window.link->ready() || !replies["state"]["ready"].toBool() || replies["state"]["source"] != "udp")
        return fail("UDP connection from web settings");
    const auto beforeEdit = window.link->settings();
    setRate(230400);
    if (!window.link->ready() || window.link->settings() != beforeEdit)
        return fail("baud edit on active link");
    const auto local = window.link->settings()["local"].toString().toUShort();
    auto received = [&](const QByteArray &expected) {
        if (!peer.hasPendingDatagrams() && !peer.waitForReadyRead(2500))
            return false;
        const auto datagram = peer.receiveDatagram();
        return datagram.senderAddress() == QHostAddress(QHostAddress::LocalHost) &&
               datagram.senderPort() == local && datagram.data() == expected;
    };
    bridge->handle({{"type", "send"}, {"hex", false}, {"text", QString(32768, 'x')}, {"ending", 2}});
    bridge->handle({{"type", "send"}, {"hex", true}, {"text", "0"}, {"ending", 0}});
    bridge->setActive(false);
    bridge->handle(send);
    bridge->setActive(true);
    // 即使物理链路仍在线，也不能绕过回放隔离。
    window.replay = true;
    bridge->handle(send);
    window.replay = false;
    if (window.tx || peer.hasPendingDatagrams())
        return fail("blocked write");
    bridge->handle(send);
    if (!received(QByteArray::fromHex("AA010D0A")))
        return fail("hex bytes on UDP loopback");
    window.ingest({1000, "RX", "CH1=2.5,CH2=1.25\n", {}});
    bridge->publish();
    const auto batch = replies.take("data");
    const auto frames = batch["events"].toArray();
    const auto points = batch["samples"].toArray();
    if (window.tx != 4 || frames.size() != 2 || frames[0].toObject()["hex"] != "AA 01 0D 0A" ||
        points.size() != 1 || points[0].toObject()["values"].toObject()["CH1"].toDouble() != 2.5 ||
        points[0].toObject()["id"] != frames[1].toObject()["id"])
        return fail("send and receive");
    bridge->publish();
    if (replies.contains("data"))
        return fail("duplicate batch");

    bridge->handle({{"type", "send"}, {"hex", false}, {"dec", true}, {"text", "0 256"}, {"ending", 0}});
    if (window.tx != 4)
        return fail("decimal byte bounds");
    bridge->handle({{"type", "send"}, {"hex", false}, {"dec", true}, {"text", "0,127 255"}, {"ending", 2}});
    if (!received(QByteArray::fromHex("007FFF0A")))
        return fail("decimal bytes on UDP loopback");
    bridge->publish();
    const auto decimal = replies.take("data")["events"].toArray();
    if (window.tx != 8 || decimal.size() != 1 || decimal.first().toObject()["hex"] != "00 7F FF 0A")
        return fail("decimal send and line ending");
    bridge->handle({{"type", "options"},
                    {"raw", true},
                    {"encoding", "ASCII"},
                    {"display", "DEC"},
                    {"search", "0 127 255 10"},
                    {"direction", "TX"}});
    const auto updated = replies["state"];
    if (!replies.contains("logReset") || !updated["raw"].toBool() || updated["display"] != "DEC" ||
        updated["encoding"] != "ASCII" || updated["direction"] != "TX" ||
        updated["search"] != "0 127 255 10" || window.filter->rowCount() != 1)
        return fail("terminal options and filtered model");
    bridge->handle({{"type", "send"}, {"hex", false}, {"text", "中文"}, {"ending", 0}});
    if (window.tx != 8)
        return fail("lossy encoding must not transmit");
    replies.remove("data");
    replies.remove("logReset");
    window.ingest({1001, "RX", "CH1=1\nCH1=2\n", {}});
    bridge->publish();
    const auto raw = replies.take("data")["events"].toArray();
    if (raw.size() != 1 || raw.first().toObject()["text"] != "CH1=1\nCH1=2\n")
        return fail("raw receive batches");
    bridge->handle({{"type", "options"},
                    {"raw", false},
                    {"encoding", "UTF-8"},
                    {"display", "文本"},
                    {"search", ""},
                    {"direction", ""}});
    if (!replies.contains("logReset") || window.showRaw->isChecked() || window.model->mode != "文本" ||
        window.model->encoding != "UTF-8" || window.direction->currentIndex() ||
        !window.search->text().isEmpty())
        return fail("restore parsed terminal");
    bridge->handle({{"type", "disconnect"}});
    bridge->handle(send);
    if (window.link->active() || replies["state"]["active"].toBool(true) ||
        replies["state"]["ready"].toBool(true) || window.tx != 8 || peer.hasPendingDatagrams())
        return fail("UDP writes after disconnect");

    for (int i = 0; i < 600; ++i)
        bridge->appendEvent({i, "RX", QByteArray(5000, 'x'), {}, quint64(i)});
    bridge->publish();
    const auto latest = replies.take("data");
    const auto logs = latest["events"].toArray();
    if (logs.isEmpty() || logs.size() >= 600 || latest["droppedEvents"].toInt() + logs.size() != 600 ||
        logs.last().toObject()["id"].toInt() != 599 || !logs.last().toObject()["truncated"].toBool())
        return fail("bounded preview");
    replies.clear();
    bridge->handle({{"type", "clear"}});
    bridge->publish();
    if (!replies.contains("reset") || replies.contains("data") || window.tx || window.rx)
        return fail("clear");

    // 第 2 帧来自第 1 条记录，游标停在第 3 条。同毫秒的记录不能靠时间定位。
    QTemporaryDir tmp;
    const auto path = tmp.filePath("markers.wtr");
    Recorder writer;
    if (!tmp.isValid() || !writer.start(path, {}).isEmpty() ||
        !writer.append({1000, "RX", "CH1=1\nCH1=2\n", {}}) ||
        !writer.append({1000, "MARK", {}, "原始标记"}) || !writer.append({1000, "TX", "CMD", {}}) ||
        !writer.finish().isEmpty())
        return fail("marker recording");
    window.loadTrace(path);
    window.seek(3);
    bridge->publish();
    const auto replayLog = replies.take("data")["events"].toArray();
    if (!window.replay || replayLog.size() != 4 || window.marks->count() != 1)
        return fail("marker playback");
    timeout.start(3000);
    QTimer::singleShot(0, &guard, [&] {
        bridge->publishPage();
        const auto panel = replies["panel"];
        const int yes = controlId(panel["body"].toObject(), "button", "确认");
        bridge->handle(form(panel["epoch"].toInt(), yes, "click"));
    });
    const auto id = replayLog[1].toObject()["id"].toInteger();
    bridge->handle({{"type", "frame"}, {"id", id}, {"action", "mark"}});
    timeout.stop();
    if (timedOut || window.cursor != 3 || window.marks->count() != 2 ||
        window.marks->item(0)->data(Qt::UserRole + 2).toBool() ||
        window.marks->item(1)->data(Qt::UserRole).toInt() != 1 ||
        !window.marks->item(1)->data(Qt::UserRole + 2).toBool())
        return fail("replay marker position or export flag");
    window.exitReplay();
    bridge->handle({{"type", "mqtt"}, {"action", "connect"}});
    if (window.link->active() || !replies["notice"]["error"].toBool())
        return fail("incomplete MQTT request");
    const QJsonObject subscribe{{"type", "mqtt"}, {"action", "subscribe"}, {"topic", "line/+/temp"}, {"qos", 2}};
    bridge->handle(subscribe);
    const auto filters = replies["state"]["mqtt"].toObject()["subscriptions"].toArray();
    if (filters.isEmpty() || filters.last().toObject()["topic"] != "line/+/temp" ||
        filters.last().toObject()["qos"] != 2 || replies["state"]["mqtt"].toObject().contains("password"))
        return fail("MQTT bridge subscription or credentials");
    bridge->handle({{"type", "mqtt"}, {"action", "unsubscribe"}, {"topic", "line/+/temp"}});
    if (replies["state"]["mqtt"].toObject()["subscriptions"].toArray().size() + 1 != filters.size())
        return fail("MQTT bridge unsubscribe");
    return true;
}
