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
    const QJsonObject canPage{{"type", "page"}, {"group", WorkbenchUi::Devices}, {"source", "can"}};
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
    if (initial["layout"] != "log" || !initial["timestamps"].toBool() || initial.contains("spectrum") ||
        initial["splitX"] != 58 || initial["splitY"] != 60 ||
        !initial["pins"].isArray() || !initial["pins"].toArray().isEmpty())
        return fail("temporary terminal preferences");
    if (initial["orientation"].toObject() != window.analysis->orientationSettings())
        return fail("terminal orientation settings");
    const auto network = initial["network"].toObject();
    const auto bluetooth = initial["bluetooth"].toObject();
    if (!network["tcp"].isObject() || !network["udp"].isObject() || !bluetooth["devices"].isArray() ||
        bluetooth.contains("path") || !bluetooth["services"].isArray())
        return fail("missing or unsafe connection state");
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
    if (bridge->page == WorkbenchUi::Devices || window.link->active() || window.link->deviceForm())
        return fail("generic device settings still reachable");
    const QJsonObject startLoopback{{"type", "channel"}, {"action", "connect"}, {"source", "udp"},
                                    {"config", window.link->networkState()["udp"].toObject()}};
    bridge->handle(canPage);
    if (bridge->page != WorkbenchUi::Devices || replies["panel"]["deviceSource"] != "can" ||
        controlId(replies["panel"]["body"].toObject(), "label", "数据源") > 0 ||
        controlId(replies["panel"]["body"].toObject(), "label", "适配器") <= 0)
        return fail("dedicated CAN settings");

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
            bridge->handle(startLoopback);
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

    bridge->showPage(-1);
    bridge->handle(startLoopback);
    if (!window.link->ready() || !replies["state"]["ready"].toBool() || replies["state"]["source"] != "udp" ||
        replies["home"]["view"] != "terminal")
        return fail("UDP connection from UDP page");
    const auto beforeEdit = window.link->settings();
    replies.remove("notice");
    bridge->handle(canPage);
    if (bridge->page != -1 || !replies["notice"]["error"].toBool() || !window.link->ready() ||
        window.link->settings() != beforeEdit)
        return fail("changing source on an active link");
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
    const int replayPage = bridge->page;
    const auto replaySource = window.link->type();
    replies.remove("notice");
    bridge->handle(canPage);
    if (bridge->page != replayPage || window.link->type() != replaySource ||
        !replies["notice"]["error"].toBool())
        return fail("device shortcut during replay");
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

    // 使用刚才已释放的本地端口，经独立调试页重新建立 UDP 回环。手动刷新避免定时器拆分断言批次。
    bridge->setActive(false);
    bridge->setActive(true);
    bridge->timer.stop();
    replies.clear();
    const auto target = int(peer.localPort());
    const QJsonObject config{{"bind", "127.0.0.1"}, {"local", int(local)}, {"peer", "127.0.0.1"},
                             {"port", target}};
    const QJsonObject openUdp{{"type", "channel"}, {"source", "udp"}, {"action", "connect"},
                              {"config", config}};
    const QJsonObject closeUdp{{"type", "channel"}, {"source", "udp"}, {"action", "disconnect"}};
    const QJsonObject sendUdp{{"type", "channel"}, {"source", "udp"}, {"action", "send"},
                              {"peer", "127.0.0.1"}, {"port", target}, {"format", "hex"},
                              {"payload", "FF 00 01"}, {"ending", 3}};
    bridge->handle(sendUdp);
    bridge->handle({{"type", "channel"}, {"source", "ble"}, {"action", "discover"}});
    bridge->handle({{"type", "channel"}, {"source", "tcp"}, {"action", "connect"}});
    window.replay = true;
    bridge->handle(openUdp);
    window.replay = false;
    if (window.link->active() || peer.hasPendingDatagrams())
        return fail("offline or replay channel action");
    bridge->handle(openUdp);
    if (!window.link->ready() || replies["state"]["source"] != "udp" ||
        replies["state"]["network"].toObject()["udp"].toObject()["port"].toInt() != target)
        return fail("channel connect");
    bridge->handle({{"type", "channel"}, {"source", "tcp"}, {"action", "disconnect"}});
    bridge->handle({{"type", "channel"}, {"source", "ble"}, {"action", "refresh"}});
    window.replay = true;
    bridge->handle(sendUdp);
    bridge->handle(closeUdp);
    window.replay = false;
    auto checkSend = [&](const QString &format, const QString &text, const QString &encoding = "UTF-8") {
        auto request = sendUdp;
        request["format"] = format;
        request["payload"] = text;
        request["encoding"] = encoding;
        bridge->handle(request);
    };
    checkSend("dec", "-1 256");
    checkSend("hex", "0");
    checkSend("json", "{");
    checkSend("text", "中文", "ASCII");
    checkSend("text", QString(32767, 'a'));
    auto wrong = sendUdp;
    wrong["source"] = "tcp";
    bridge->handle(wrong);
    wrong = sendUdp;
    wrong["peer"] = "127.0.0.2";
    bridge->handle(wrong);
    if (!window.link->ready() || window.tx || peer.hasPendingDatagrams())
        return fail("invalid, stale or cross-channel write");
    bridge->handle(sendUdp);
    if (!received(QByteArray::fromHex("FF00010D0A")))
        return fail("channel raw TX");
    QEventLoop wait;
    QTimer::singleShot(2500, &wait, &QEventLoop::quit);
    connect(window.link, &LinkPanel::received, &wait, &QEventLoop::quit);
    const auto reply = QByteArray::fromHex("A000BB");
    if (peer.writeDatagram(reply, QHostAddress::LocalHost, local) != reply.size())
        return fail("channel raw RX setup");
    if (!window.rx)
        wait.exec(QEventLoop::ExcludeUserInputEvents);
    bridge->publish();
    const auto packets = replies.take("channelData")["items"].toArray();
    if (packets.size() != 2 || packets.first().toObject()["dir"] != "TX" ||
        packets.first().toObject()["payload"] != "/wABDQo=" || packets.last().toObject()["dir"] != "RX" ||
        packets.last().toObject()["source"] != "udp" || packets.last().toObject()["size"].toInt() != 3 ||
        packets.last().toObject()["peer"] != "127.0.0.1:" + QString::number(target) ||
        packets.last().toObject()["payload"] != QString::fromLatin1(reply.toBase64()) ||
        replies.contains("mqttData") || !replies.contains("data"))
        return fail("raw channel preview or isolation");
    bridge->publish();
    if (replies.contains("channelData"))
        return fail("duplicate channel preview");
    checkSend("dec", "0,127,255");
    if (!received(QByteArray::fromHex("007fff0d0a")))
        return fail("channel decimal TX");
    checkSend("json", "{\"ok\":true}");
    if (!received("{\"ok\":true}\r\n"))
        return fail("channel JSON TX");
    checkSend("text", "中文", "GBK");
    if (!received(encodeText("中文", "GBK") + "\r\n"))
        return fail("channel text TX");
    QUdpSocket replacement;
    if (!replacement.bind(QHostAddress::LocalHost, 0))
        return fail("channel alternate UDP destination");
    bridge->handle({{"type", "channel"}, {"source", "udp"}, {"action", "target"}, {"peer", "127.0.0.1"},
                    {"port", int(replacement.localPort())}});
    const auto previousTx = window.tx;
    bridge->handle(sendUdp);
    if (window.tx != previousTx || replies["state"]["network"].toObject()["udp"].toObject()["port"].toInt() !=
                                       replacement.localPort())
        return fail("channel stale target protection");
    bridge->handle(closeUdp);
    bridge->handle(sendUdp);
    bridge->clear();
    bridge->publish();
    if (window.link->active() || window.tx != previousTx || replies.contains("channelData"))
        return fail("disconnect and clear channel preview");

    // 侧栏按首次出现的顺序去重，所有可固定的工具都能同时保留。
    const QJsonArray allPins{"7-hid", "mqtt", "tcp", "udp", "ble", "serialRate", "2-1", "2-2", "4-0",
                             "5-0", "5-1", "5-2", "5-3", "5-4", "5-5", "6-0", "7-can"};
    QJsonArray mixedPins{"7-hid", "terminal", "2-0", "4-1", "7-0", "3-0", "3-1", "3-2", "3-3",
                         "5-6", "7-ble", 21, true};
    for (const auto pin : allPins)
        mixedPins.append(pin);
    bridge->handle({{"type", "options"}, {"pins", mixedPins}, {"layout", "scope"},
                    {"splitX", 10}, {"splitY", 90}, {"timestamps", false}});
    if (replies["state"]["pins"].toArray() != allPins || replies["state"]["layout"] != "scope" ||
        replies["state"]["splitX"] != 10 || replies["state"]["splitY"] != 90 ||
        replies["state"]["timestamps"].toBool(true))
        return fail("ordered tool whitelist or terminal split limits");
    bridge->handle({{"type", "options"}, {"pins", "2-1"}, {"layout", "unknown"},
                    {"splitX", 91}, {"splitY", 9}, {"timestamps", "true"}});
    bridge->handle({{"type", "options"}, {"splitX", "65"}, {"splitY", 65.5}});
    bridge->setActive(false);
    bridge->setActive(true);
    if (replies["state"]["pins"].toArray() != allPins || replies["state"]["layout"] != "scope" ||
        replies["state"]["splitX"] != 10 || replies["state"]["splitY"] != 90 ||
        replies["state"]["timestamps"].toBool(true))
        return fail("invalid or lost preferences after reactivation");
    {
        Workbench other(true);
        SessionBridge otherBridge(&other);
        if (!otherBridge.pinnedTools().isEmpty() || otherBridge.terminalLayout != "log" || !otherBridge.timestamps ||
            otherBridge.splitX != 58 || otherBridge.splitY != 60)
            return fail("temporary session preferences leaked");
    }
    const QJsonArray pins{"mqtt", "7-can", "2-1"};
    bridge->handle({{"type", "options"}, {"pins", pins}, {"splitX", 66}});
    if (replies["state"]["splitX"] != 66 || replies["state"]["splitY"] != 90)
        return fail("horizontal resizing changed vertical split");
    bridge->handle({{"type", "options"}, {"splitY", 37}});
    for (const auto layout : {"axis", "log", "charts", "plot", "triad", "fft", "fftLog", "scopeFft",
                              "axisFft", "scopeFftLog", "axisFftLog", "allCharts", "all", "split"}) {
        bridge->handle({{"type", "options"}, {"layout", layout}});
        if (replies["state"]["pins"].toArray() != pins || replies["state"]["layout"] != layout ||
            replies["state"]["splitX"] != 66 || replies["state"]["splitY"] != 37)
            return fail("independent terminal preferences");
    }
    bridge->handle({{"type", "options"}, {"pins", QJsonArray{}}});
    if (!replies["state"]["pins"].isArray() || !replies["state"]["pins"].toArray().isEmpty())
        return fail("unpin all tools");

    // 等间隔采样的正负交替信号在奈奎斯特频点应为 2.5，终端与频谱工具必须共用同一批采样。
    bridge->setActive(false);
    bridge->setActive(true);
    bridge->timer.stop();
    bridge->handle({{"type", "page"}, {"group", -1}});
    window.analysis->setSettings({{"fftSize", 32}, {"fftRate", 320.}, {"hann", false}});
    for (int i = 0; i < 32; ++i)
        window.analysis->addSample(5000 + i * 3, i + 1, {{"A", 0.}, {"B", (i % 2) ? -2.5 : 2.5}});
    bridge->handle({{"type", "options"}, {"layout", "fftLog"}, {"spectrumChannel", "B"}});
    const auto fft = replies.take("state")["spectrum"].toObject();
    const auto bins = fft["bins"].toArray();
    if (fft["channels"].toArray() != QJsonArray{"A", "B"} || fft["channel"] != "B" ||
        fft["rate"] != 320 || fft["paused"].toBool(true) || bins.size() != 17 ||
        qAbs(bins.at(16).toDouble() - 2.5) > .001)
        return fail("terminal FFT input, channel or sampling rate");
    bridge->handle({{"type", "options"}, {"timestamps", true}});
    const auto changed = replies.take("state");
    if (!changed["timestamps"].toBool() || changed.contains("spectrum"))
        return fail("unrelated settings resent unchanged FFT bins");
    bridge->handle({{"type", "options"}, {"spectrumPaused", true}});
    const auto paused = replies.take("state")["spectrum"].toObject();
    if (!paused["paused"].toBool() || paused["bins"].toArray() != bins)
        return fail("terminal FFT pause");
    for (int i = 0; i < 32; ++i)
        window.analysis->addSample(6000 + i * 3, i + 33, {{"A", 0.}, {"B", 0.}});
    bridge->handle({{"type", "options"}, {"spectrumChannel", "A"}, {"spectrumPaused", "false"}});
    if (replies.contains("state") || window.analysis->settings()["fftField"] != "B")
        return fail("paused FFT accepted channel or invalid option");
    bridge->handle({{"type", "options"}, {"spectrumPaused", false}});
    const auto resumed = replies.take("state")["spectrum"].toObject();
    if (resumed["paused"].toBool(true) || resumed["bins"].toArray().size() != 17 ||
        resumed["bins"].toArray().at(16).toDouble() != 0.)
        return fail("terminal FFT failed to catch up after pause");
    bridge->handle({{"type", "options"}, {"spectrumVisible", false}});
    window.analysis->addSample(6100, 65, {{"B", 16.}});
    bridge->publishState();
    if (replies.contains("state"))
        return fail("hidden FFT published data");
    bridge->handle({{"type", "options"}, {"spectrumVisible", true}});
    const auto shown = replies.take("state")["spectrum"].toObject();
    if (shown["bins"].toArray().size() != 17 || shown["bins"].toArray().at(16).toDouble() <= 0.)
        return fail("restoring FFT missed hidden samples");
    bridge->handle({{"type", "page"}, {"group", WorkbenchUi::Analysis}, {"tab", 2}});
    const auto fftPage = replies["panel"];
    const auto pauseId = controlId(fftPage["body"].toObject(), "button", "暂停");
    if (pauseId <= 0 || fftPage["tab"] != 2 || fftPage["tabs"].toArray().size() != 3 ||
        controlId(fftPage["body"].toObject(), "canvas") <= 0)
        return fail("FFT tool navigation");
    bridge->handle(form(bridge->epoch, pauseId, "click"));
    bridge->handle({{"type", "page"}, {"group", -1}});
    const auto fromTool = replies.take("state")["spectrum"].toObject();
    if (!fromTool["paused"].toBool() || fromTool["channel"] != "B" ||
        fromTool["bins"].toArray() != shown["bins"].toArray())
        return fail("FFT controls not shared between tool and terminal");
    bridge->handle({{"type", "mode"}, {"mode", window.protocol->mode() == "power" ? "auto" : "power"}});
    const auto reset = replies.take("state")["spectrum"].toObject();
    if (reset["paused"].toBool(true) || !reset["bins"].toArray().isEmpty() ||
        !reset["channels"].toArray().isEmpty() || !reset["title"].toString().isEmpty())
        return fail("protocol change left stale spectrum");
    bridge->handle({{"type", "options"}, {"layout", "log"}});

    // 设备捷径只选中参数页，不打开设备，也不重置串口草稿。
    window.link->setSettings({{"type", "serial"}, {"port", "COM74"}, {"baud", "112345"}, {"bits", "7"}});
    const QJsonObject advanced{{"type", "page"}, {"group", WorkbenchUi::Terminal}};
    bridge->handle(advanced);
    const auto advancedEpoch = bridge->epoch;
    if (!window.senderOpen || bridge->page != WorkbenchUi::Terminal)
        return fail("advanced sender navigation");
    bridge->handle({{"type", "page"}, {"group", -1}});
    if (window.senderOpen || bridge->page != -1 || bridge->epoch == advancedEpoch)
        return fail("return to terminal");
    replies.remove("notice");
    bridge->handle({{"type", "page"}, {"group", WorkbenchUi::Devices}, {"source", "tcp"}});
    if (bridge->page != -1 || window.link->type() != "serial" || !replies["notice"]["error"].toBool())
        return fail("unexpected device shortcut");
    bridge->handle(advanced);
    bridge->handle(canPage);
    if (window.senderOpen || bridge->page != WorkbenchUi::Devices ||
        replies["panel"]["deviceSource"] != "can" || replies["state"]["source"] != "can" ||
        window.link->active())
        return fail("CAN shortcut from advanced sender");
    bridge->handle({{"type", "page"}, {"group", WorkbenchUi::Devices}, {"source", "hid"}});
    const auto deviceState = replies["state"];
    if (replies["panel"]["deviceSource"] != "hid" || deviceState["source"] != "hid" || window.link->active() ||
        controlId(replies["panel"]["body"].toObject(), "label", "报告 ID") <= 0 ||
        deviceState["port"] != "COM74" || deviceState["baud"] != 112345 || deviceState["bits"] != 7)
        return fail("HID shortcut changed serial settings");
    replies.remove("notice");
    bridge->handle({{"type", "openDevice"}, {"source", "can"}, {"epoch", bridge->epoch}});
    if (!replies["notice"]["error"].toBool() || window.link->active())
        return fail("stale device action");
    return true;
}
