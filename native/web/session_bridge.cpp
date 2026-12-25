#include "session_bridge.h"
#include "app/widgets_p.h"
#include "app/window.h"
#include "protocol/checksum.h"
#include "transport/baud.h"
#include "web_dialog.h"

#include <QJsonArray>
#include <QtSerialPort/QSerialPortInfo>
#include <cmath>

namespace {
constexpr auto maxEvents = 160;
constexpr auto maxSamples = 256;
constexpr auto maxPreview = 256;
constexpr auto maxBytes = 32768;
const QStringList flowControls{"无", "RTS/CTS", "XON/XOFF", "DSR/DTR"};

QStringList availablePorts() {
    if (QStandardPaths::isTestModeEnabled())
        return {};
    QStringList names;
    for (const auto &port : QSerialPortInfo::availablePorts())
        names.append(port.portName());
    return names;
}

// 端口可在连接设置手工填写，不能把设备路径回传给页面。
QString portName(const QString &name) {
    if (name.contains('/') || name.contains('\\') || name.size() > 64)
        return {};
    return name;
}

bool decodeHex(const QString &hex, QByteArray &bytes) {
    return hex.size() <= maxBytes * 5 && parseBytes(hex, "HEX", "UTF-8", bytes) && bytes.size() <= maxBytes;
}
} // namespace

SessionBridge::SessionBridge(Workbench *owner) : QObject(owner), owner(owner) {
    // MQTT 消息须保留原始主题和边界，不能从切帧后的终端说明中反推主题。
    const auto capture = [this](const QString &dir, const QByteArray &bytes, const QString &topic) {
        if (!active || !ready || this->owner->replay || this->owner->link->type() != "mqtt")
            return;
        const auto payload = bytes.left(maxBytes);
        while (!mqttMessages.empty() &&
               (mqttMessages.size() >= maxEvents || mqttBytes + payload.size() > 256 * 1024)) {
            mqttBytes -= mqttMessages.front().data.size();
            mqttMessages.pop_front();
            ++mqttDropped;
        }
        mqttBytes += payload.size();
        mqttMessages.push_back({QDateTime::currentMSecsSinceEpoch(), 0, dir, topic.left(1024),
                                payload, bytes.size()});
    };
    connect(owner->link, &LinkPanel::received, this,
            [capture](const QByteArray &b, const QString &t) { capture("RX", b, t); });
    connect(owner->link, &LinkPanel::transmitted, this,
            [capture](const QByteArray &b, const QString &t) { capture("TX", b, t); });
    timer.setInterval(100);
    connect(&timer, &QTimer::timeout, this, [this] {
        requests = 0;
        publish();
    });
}

void SessionBridge::setActive(bool shown) {
    if (active == shown)
        return;
    active = shown;
    if (!active)
        timer.stop();
    else if (ready) {
        requests = 0;
        initialize();
    }
}

void SessionBridge::initialize() {
    lastState = {};
    lastPage = {};
    timer.start();
    publish();
    publishPorts();
    initializeUpdates();
}

void SessionBridge::notice(const QString &text, bool error) {
    emit message({{"type", "notice"}, {"text", text}, {"error", error}});
}

void SessionBridge::report(const QString &text, bool error) {
    if (active && ready)
        notice(text.simplified().left(450), error);
}

void SessionBridge::publishPorts() {
    emit message({{"type", "ports"}, {"ports", QJsonArray::fromStringList(availablePorts())}});
}

void SessionBridge::publishState() {
    const auto link = owner->link;
    const auto settings = link->settings();
    const auto source = link->type();
    const auto serial = portName(settings["port"].toString());
    QString caption = source.toUpper();
    if (source == "serial")
        caption = serial.isEmpty() ? "串口 UART" : serial;
    if (owner->replay)
        caption = "离线回放";
    QJsonObject state{
        {"type", "state"},
        {"active", link->active()},
        {"ready", link->ready()},
        {"replay", owner->replay},
        {"recording", owner->recorder.active()},
        {"source", source},
        {"mqtt", link->mqttState()},
        {"design", owner->design},
        {"split", owner->split},
        {"sidebar", owner->sidebar},
        {"raw", owner->showRaw->isChecked()},
        {"direction", owner->direction->currentIndex() ? owner->direction->currentText() : QString()},
        {"search", owner->search->text()},
        {"display", owner->viewMode->currentText()},
        {"encoding", owner->encoding->currentText()},
        {"caption", caption},
        {"rx", qint64(owner->rx)},
        {"tx", qint64(owner->tx)},
        {"rate", owner->rate},
        {"mode", owner->protocol->mode()},
        {"project", QFileInfo(QDir::fromNativeSeparators(owner->projectName->text())).fileName().left(128)},
        {"port", serial},
        {"baud", SerialBaud::parse(settings["baud"])},
        {"bits", settings["bits"].toString().toInt()},
        {"parity", settings["parity"].toString()},
        {"stop", settings["stop"].toString().toDouble()},
        {"flow", settings["flow"].toString()},
    };
    if (state != lastState) {
        const bool initial = lastState.isEmpty();
        lastState = state;
        // 预设只在每次握手时发送，不参与运行时状态去重。
        if (initial) {
            QJsonArray rates;
            for (int rate : SerialBaud::presets)
                rates.append(rate);
            state["baudRates"] = rates;
            state["baudMin"] = SerialBaud::minimum;
            state["baudMax"] = SerialBaud::maximum;
        }
        emit message(state);
    }
}

void SessionBridge::clear() {
    mqttMessages.clear();
    mqttBytes = mqttDropped = 0;
    samples.clear();
    events.clear();
    droppedSamples = droppedEvents = 0;
    needsReset = true;
}

// 界面只保留有限预览，防止高波特率或拖动回放时阻塞主线程。原始数据仍由录制线程完整保存。
void SessionBridge::appendEvent(const Event &event) {
    if (events.size() == maxEvents) {
        events.pop_front();
        ++droppedEvents;
    }
    events.push_back({event.time, event.id, event.dir.left(12), event.note.left(160),
                      event.data.left(maxPreview), event.data.size()});
}

void SessionBridge::sample(qint64 time, quint64 id, const QMap<QString, double> &values) {
    if (samples.size() == maxSamples) {
        samples.pop_front();
        ++droppedSamples;
    }
    samples.push_back({time, id, values});
}

void SessionBridge::publish() {
    if (!active || !ready)
        return;
    if (needsReset) {
        needsReset = false;
        emit message({{"type", "reset"}});
    }
    publishState();
    publishPage();
    if (!mqttMessages.empty()) {
        QJsonArray list;
        for (const auto &e : mqttMessages)
            list.append(QJsonObject{{"time", e.time}, {"dir", e.direction}, {"topic", e.note},
                                    {"payload", QString::fromLatin1(e.data.toBase64())}, {"size", e.size}});
        mqttMessages.clear();
        mqttBytes = 0;
        const auto skipped = mqttDropped;
        mqttDropped = 0;
        emit message({{"type", "mqttData"}, {"items", list}, {"skipped", skipped}});
    }
    if (samples.empty() && events.empty())
        return;
    QJsonArray logs, points;
    for (const auto &e : events)
        logs.append(QJsonObject{{"id", qint64(e.id)},
                                {"time", e.time},
                                {"dir", e.direction},
                                {"text", decodeText(e.data, owner->encoding->currentText())},
                                {"hex", hexBytes(e.data)},
                                {"note", e.note},
                                {"size", e.size},
                                {"truncated", e.size > maxPreview}});
    for (const auto &s : samples) {
        QJsonObject fields;
        for (auto it = s.values.cbegin(); it != s.values.cend() && fields.size() < 16; ++it) {
            if (std::isfinite(it.value()) && it.key().size() <= 64 && it.key() != "__proto__")
                fields.insert(it.key(), it.value());
        }
        if (!fields.isEmpty())
            points.append(QJsonObject{{"id", qint64(s.id)}, {"time", s.time}, {"values", fields}});
    }
    const QJsonObject batch{{"type", "data"},
                            {"events", logs},
                            {"samples", points},
                            {"droppedSamples", droppedSamples},
                            {"droppedEvents", droppedEvents}};
    events.clear();
    samples.clear();
    droppedSamples = droppedEvents = 0;
    emit message(batch);
}

void SessionBridge::openSerial(const QJsonObject &request) {
    const auto port = request["port"].toString();
    const auto baud = request["baud"].toInt();
    if (!SerialBaud::valid(baud))
        return notice(SerialBaud::requirement());
    const auto bits = request["bits"].toInt();
    const auto parity = request["parity"].toString();
    const auto stop = request["stop"].toDouble();
    const auto flow = request.contains("flow") ? request["flow"].toString() : QStringLiteral("无");
    if (!flowControls.contains(flow))
        return notice("请选择有效的流控方式");
    if (bits < 5 || bits > 8 || parity.size() != 1 || !QStringLiteral("NEOMS").contains(parity) ||
        (stop != 1 && stop != 1.5 && stop != 2))
        return notice("请检查数据位、校验和停止位");
    if (port.isEmpty() || portName(port).isEmpty() || !availablePorts().contains(port))
        return notice("该串口不可用，请刷新端口列表");
    owner->link->setSettings({{"type", "serial"},
                              {"port", port},
                              {"baud", QString::number(baud)},
                              {"bits", QString::number(bits)},
                              {"parity", parity},
                              {"stop", QString::number(stop)},
                              {"flow", flow}});
    owner->toggleConnection();
}

void SessionBridge::send(const QJsonObject &request) {
    if (!owner->link->ready())
        return notice("请先连接设备");
    const auto text = request["text"].toString();
    const int ending = request["ending"].toInt(-1);
    if (!request["hex"].isBool() || ending < 0 || ending >= WorkbenchUi::tails.size())
        return notice("发送格式或行尾设置无效");
    QByteArray bytes;
    if (request["hex"].toBool()) {
        if (!decodeHex(text, bytes))
            return notice("请输入完整的 HEX 字节，单次不超过 32 KB");
    } else if (request["dec"].toBool()) {
        if (!parseBytes(text, "DEC", "", bytes) || bytes.isEmpty())
            return notice("请输入 0 至 255 的十进制字节");
    } else {
        if (text.isEmpty() || text.size() > maxBytes)
            return notice("发送内容不能为空，单次不超过 32 KB");
        bool ok;
        bytes = encodeText(text, owner->encoding->currentText(), &ok);
        if (!ok)
            return notice("无法用当前编码表示发送内容");
    }
    bytes += WorkbenchUi::tails.at(ending);
    if (bytes.size() > maxBytes)
        return notice("包含行尾的发送内容不能超过 32 KB");
    if (owner->dispatch(bytes))
        WorkbenchUi::storeCombo(owner->history, hexBytes(bytes.left(18)) + (bytes.size() > 18 ? " …" : ""),
                                bytes, 20);
}

void SessionBridge::checksum(const QString &hex) {
    QByteArray bytes;
    if (!decodeHex(hex, bytes))
        return notice("请输入完整的 HEX 字节，最多 32 KB");
    // Modbus 按帧尾顺序输出低字节在前，CRC-32 按常规数值顺序显示。
    for (size_t n = 0; n < wt_crc_count; ++n) {
        if (QLatin1StringView(wt_crc_catalog[n].name) != "CRC-32/ISO-HDLC")
            continue;
        auto crc = wt_crc(bytes.constData(), bytes.size(), wt_crc_catalog + n);
        emit message({{"type", "crc"},
                      {"size", bytes.size()},
                      {"crc16", hexBytes(WaveProtocol::crc16(bytes))},
                      {"crc32", hexBytes(WaveProtocol::packed(crc, 4, false))},
                      {"lrc", WaveProtocol::hnum(wt_lrc(bytes.constData(), bytes.size()))}});
        return;
    }
    notice("未找到 CRC-32/ISO-HDLC");
}

void SessionBridge::mqttAction(const QJsonObject &request) {
    auto *link = owner->link;
    const auto op = request["action"].toString();
    const auto topic = request["topic"].toString();
    const int qos = request["qos"].toInt(-1);
    if (link->active() && link->type() != "mqtt")
        return notice("请先断开当前数据源，或新建独立会话");
    QString error;
    if (op == "connect") {
        if (link->active())
            return notice("请先断开当前连接");
        const auto config = request["config"].toObject();
        if (config["broker"].toString().trimmed().isEmpty() || config["port"].toInt() <= 0 ||
            config["port"].toInt() > 65535 || !config["tls"].isBool())
            return notice("请填写 MQTT 地址、端口及传输方式");
        error = link->configureMqtt(config);
        if (error.isEmpty())
            owner->toggleConnection();
    } else if (op == "subscribe") {
        error = link->subscribeMqtt(topic, qos);
    } else if (op == "unsubscribe") {
        error = link->unsubscribeMqtt(topic);
    } else if (op == "publish") {
        if (!link->ready() || link->type() != "mqtt")
            return notice("请先连接 MQTT 服务器");
        const auto format = request["format"].toString();
        const auto input = request["payload"].toString();
        QByteArray data;
        if (format == "hex") {
            if (!decodeHex(input, data))
                return notice("请输入完整的 HEX 字节");
        } else if (format == "text" || format == "json") {
            data = input.toUtf8();
        } else {
            return notice("不支持此消息格式");
        }
        if (data.isEmpty() || data.size() > maxBytes)
            return notice("单条 MQTT 消息限 1 至 32768 字节");
        if (!request["retain"].isBool())
            return notice("缺少 Retain 选项");
        error = link->setMqttPublish(topic, qos, request["retain"].toBool());
        if (error.isEmpty() && !owner->dispatch(data))
            link->clearMqttPublish();
    } else {
        return notice("未知 MQTT 操作");
    }
    if (!error.isEmpty())
        notice(error);
    publishState();
}

void SessionBridge::handle(const QJsonObject &request) {
    const auto type = request["type"].toString();
    const bool dialog = WebDialog::current(owner);
    const bool form = type == "form" || type == "dismiss";
    // 确认窗口的事件循环允许操作最上层表单，禁止重入连接、录制及工程操作。
    if ((handling && !dialog) || (dialog && !form && type != "ready"))
        return;
    QScopedValueRollback guard(handling, true);
    if (active && ready && ++requests > 64)
        return;
    if (type == "ready") {
        ready = true;
        if (active)
            initialize();
        return;
    }
    if (!active || !ready)
        return;
    if (type == "update")
        return updateAction(request);
    if (type == "ports")
        return publishPorts();
    if (type == "crc")
        return checksum(request["hex"].toString());
    if (form)
        return formAction(request);
    if (type == "page") {
        const int group = request["group"].toInt(-2);
        const int tab = request.contains("tab") ? request["tab"].toInt(-1) : 0;
        if (group == -1) {
            owner->protocol->setProperty("webActive", false);
            if (page == WorkbenchUi::Terminal)
                owner->senderOpen = false;
            page = -1;
            section = 0;
            ++epoch;
            return publishPage();
        }
        if (group < 0 || group >= WorkbenchUi::sections.size() || tab < 0 ||
            tab >= qMax(1, int(WorkbenchUi::sections.at(group).size())))
            return notice("此工具不可用");
        if (group == WorkbenchUi::Terminal)
            owner->senderOpen = true;
        owner->navigate(group, tab);
        return;
    }
    if (type == "newSession" && !owner->temporary) {
        auto *window = new Workbench;
        window->show();
        return;
    }
    if (type == "options")
        return options(request);
    if (type == "frame")
        return frame(request);
    if (type == "mark")
        return annotate();
    if (type == "open")
        return owner->openFile(
            QFileDialog::getOpenFileName(owner, "打开配置或录制", {}, "WaveTrace (*.wtp *.wtr *.bin *.csv)"));
    if (type == "export") {
        owner->flush();
        owner->exportLog();
        return;
    }
    if (owner->replay)
        return notice("当前为只读回放，请先退出回放");
    if (type == "mqtt")
        return mqttAction(request);
    if (type == "baud") {
        if (owner->link->active())
            return notice("请先断开当前连接再修改波特率");
        if (!owner->link->setBaudRate(request["baud"].toInt()))
            return notice(SerialBaud::requirement());
    } else if (type == "openDevice" && page == WorkbenchUi::Devices) {
        if (!owner->link->active() && owner->link->type() == "serial") {
            const auto settings = owner->link->settings();
            if (!SerialBaud::parse(settings["baud"]))
                return notice(SerialBaud::requirement());
            if (!availablePorts().contains(settings["port"].toString()))
                return notice("该串口不可用，请刷新端口列表");
        }
        owner->toggleConnection();
        if (owner->link->active())
            showPage(-1);
    } else if (type == "transmit" && page == WorkbenchUi::Terminal) {
        owner->transmit();
    } else if (type == "connect") {
        if (owner->link->active())
            return notice("请先断开当前连接");
        openSerial(request);
    } else if (type == "disconnect") {
        if (owner->link->active())
            owner->link->stop();
    } else if (type == "mode") {
        const auto mode = request["mode"].toString();
        if (!WorkbenchUi::modes.contains(mode))
            return notice("不支持此解析模式");
        owner->protocol->setMode(mode);
    } else if (type == "send") {
        return send(request);
    } else if (type == "record") {
        if (!owner->link->ready() && !owner->recorder.active())
            return notice("请先连接数据源");
        owner->record();
    } else if (type == "clear") {
        owner->clearSession();
    } else {
        return notice("未知工作台命令");
    }
    publishState();
}
