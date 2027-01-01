#include "session_bridge.h"
#include "app/widgets_p.h"
#include "app/window.h"
#include "eda/service.h"
#include "protocol/checksum.h"
#include "transport/baud.h"
#include "transport/mqtt_broker.h"
#include "web_dialog.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QGuiApplication>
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

bool isChannel(const QString &source) {
    return source == "tcp" || source == "server" || source == "udp" || source == "ble";
}
} // namespace

SessionBridge::SessionBridge(Workbench *owner) : QObject(owner), owner(owner), operations(owner->temporary) {
    restoreLayout();
    connect(owner->analysis, &AnalysisPanel::samplesCleared, this, [this] {
        // 一次跳转可能多次切换协议，甚至切回原模式。丢弃旧波形，保留终端事件。
        samples.clear();
        droppedSamples = 0;
        lastSpectrum = {};
        needsSamplingReset = true;
    });
    connect(owner->link, &LinkPanel::stateChanged, this, [this, owner] {
        const auto *link = owner->link;
        operations.connection(link->type(), link->active(), link->ready());
    });
    connect(owner->link, &LinkPanel::message, this, [this](const QString &, bool error) {
        if (error) operations.failure(true);
    });
    // 按原始收发批次保留来源、对端或主题。终端切帧后无法还原这些信息。
    const auto capture = [this](const QString &dir, const QByteArray &bytes, const QString &peer,
                                const QString &explicitSource = QString()) {
        if (!active || !ready || this->owner->replay)
            return;
        const auto source = explicitSource.isEmpty() ? this->owner->link->type() : explicitSource;
        if (source != "mqtt" && !isChannel(source))
            return;
        auto &queue = source == "mqtt" ? mqttMessages : channelMessages;
        const auto payload = bytes.left(maxBytes);
        while (!queue.packets.empty() &&
               (queue.packets.size() >= maxEvents || queue.bytes + payload.size() > 256 * 1024)) {
            queue.bytes -= queue.packets.front().data.size();
            queue.packets.pop_front();
            ++queue.dropped;
        }
        queue.bytes += payload.size();
        queue.packets.push_back({QDateTime::currentMSecsSinceEpoch(), source, dir, peer.left(1024),
                                 payload, bytes.size()});
    };
    connect(owner->link, &LinkPanel::received, this,
            [capture](const QByteArray &b, const QString &t) { capture("RX", b, t); });
    connect(owner->link, &LinkPanel::transmitted, this,
            [capture](const QByteArray &b, const QString &t) { capture("TX", b, t); });
    // 单次读取只显示在蓝牙页，不把独立 GATT 值注入工作台的连续字节流。
    connect(owner->link, &LinkPanel::bluetoothValue, this,
            [owner, capture](const QString &id, const QString &service, const QString &characteristic,
                             const QByteArray &bytes) {
                const auto state = owner->link->bluetoothState();
                if (state["serviceDevice"] != id)
                    return;
                for (const auto &device : state["devices"].toArray()) {
                    if (device.toObject()["id"] == id) {
                        const auto name = device.toObject()["name"].toString().left(96);
                        capture("RX", bytes, "读取 · " + name + " · " + characteristic + " / " + service, "ble");
                        break;
                    }
                }
            });
    timer.setInterval(100);
    connect(&timer, &QTimer::timeout, this, [this] {
        requests = 0;
        publish();
        if (++statusTicks % 5 == 0 && this->owner->dataShare.status(false) != lastShare)
            shareRequest({{"action", "status"}});
        if (statusTicks >= 10) {
            statusTicks = 0;
            publishDiagnostics();
        }
    });
}

void SessionBridge::setActive(bool shown) {
    if (active == shown)
        return;
    active = shown;
    if (!active && eda)
        eda->deactivate();
    if (!active)
        timer.stop();
    else if (ready) {
        requests = 0;
        initialize();
    }
}

void SessionBridge::initialize() {
    lastState = {};
    lastSpectrum = {};
    lastPage = {};
    timer.start();
    publish();
    publishPorts();
    publishBroker();
    shareRequest({{"action", "status"}});
    diagnostics({{"action", "status"}});
    initializeUpdates();
}

QJsonObject SessionBridge::shareStatus(bool includeUrls) const {
    return owner->dataShare.status(includeUrls);
}

QJsonObject SessionBridge::shareRequest(const QJsonObject &request) {
    const auto op = request["action"].toString();
    QString error;
    if (op == "start") {
        const auto port = request.value("port").toInt(-1);
        error = owner->dataShare.start(port, request["mode"].toString());
    } else if (op == "stop") {
        owner->dataShare.stop();
        owner->traceStream = {};
    } else if (op != "status") {
        error = "未知共享操作";
    }
    lastShare = shareStatus(false);
    auto result = shareStatus(true);
    result["type"] = "share";
    result["ok"] = error.isEmpty();
    result["error"] = error;
    if (active && ready)
        emit message(result);
    return result;
}

void SessionBridge::notice(const QString &text, bool error) {
    if (error && !cliAction) operations.failure(false);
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
    // CLI 可以在下一次定时刷新前发布状态。重置必须先于新频谱和新样本。
    if (active && ready && (needsReset || needsSamplingReset)) {
        const bool full = needsReset;
        needsReset = needsSamplingReset = false;
        emit message({{"type", full ? "reset" : "samplingReset"}});
    }
    const auto link = owner->link;
    const auto settings = link->settings();
    const auto source = link->type();
    const auto serial = portName(settings["port"].toString());
    QString caption = source == "server" ? QStringLiteral("TCP 服务端") : source.toUpper();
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
        {"network", link->networkState()},
        {"bluetooth", link->bluetoothState()},
        {"orientation", owner->analysis->orientationSettings()},
        {"scopeTrigger", owner->analysis->scopeTriggerState()},
        {"timebase", owner->analysis->clockState()},
        {"design", owner->design},
        {"layout", terminalLayout},
        {"timestamps", timestamps},
        {"splitY", splitY},
        {"pins", QJsonArray::fromStringList(pinnedTools())},
        {"railCollapsed", railCollapsed},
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
    // 频谱可能有 4097 个频点。普通计数、搜索或状态变化不应让同一数组反复过桥。
    bool sendSpectrum = false;
    if (showsSpectrum()) {
        const auto spectrum = owner->analysis->spectrumState();
        if (spectrum != lastSpectrum || lastState.value("mode") != state.value("mode")) {
            lastSpectrum = spectrum;
            sendSpectrum = true;
        }
    } else {
        lastSpectrum = {};
    }
    if (state != lastState || sendSpectrum) {
        const bool initial = lastState.isEmpty();
        operations.state(lastState, state);
        lastState = state;
        if (sendSpectrum)
            state["spectrum"] = lastSpectrum;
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
    lastSpectrum = {};
    mqttMessages = {};
    channelMessages = {};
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

void SessionBridge::sample(double time, quint64 id, quint64 batch, const QMap<QString, double> &values) {
    if (samples.size() == maxSamples) {
        samples.pop_front();
        ++droppedSamples;
    }
    samples.push_back({time, id, batch, values});
}

void SessionBridge::publishPackets(PacketQueue &queue, bool mqtt) {
    if (queue.packets.empty())
        return;
    QJsonArray list;
    for (const auto &packet : queue.packets) {
        QJsonObject item{{"time", packet.time},
                         {"dir", packet.direction},
                         {"payload", QString::fromLatin1(packet.data.toBase64())},
                         {"size", packet.size}};
        if (mqtt) {
            item["topic"] = packet.peer;
        } else {
            item["source"] = packet.source;
            item["peer"] = packet.peer;
        }
        list.append(item);
    }
    const auto skipped = queue.dropped;
    queue = {};
    emit message({{"type", mqtt ? "mqttData" : "channelData"}, {"items", list}, {"skipped", skipped}});
}

void SessionBridge::publish() {
    if (!active || !ready)
        return;
    publishState();
    if ((owner->meter.active() && (++meterTicks % 3 == 0)) ||
        (meterWasRunning && !owner->meter.active()))
        publishLab("speed");
    meterWasRunning = owner->meter.active();
    publishPage();
    publishPackets(mqttMessages, true);
    publishPackets(channelMessages, false);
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
    const auto timebase = owner->analysis->clockState();
    const auto timeField = timebase["mode"] == "device" ? timebase["field"].toString() : QString();
    for (const auto &s : samples) {
        QJsonObject fields;
        for (auto it = s.values.cbegin(); it != s.values.cend() && fields.size() < 16; ++it) {
            if (std::isfinite(it.value()) && it.key().size() <= 64 && it.key() != "__proto__" && it.key() != timeField)
                fields.insert(it.key(), it.value());
        }
        if (!fields.isEmpty())
            points.append(QJsonObject{{"id", qint64(s.id)}, {"batch", qint64(s.batch)},
                                      {"time", s.time}, {"values", fields}});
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

void SessionBridge::channelAction(const QJsonObject &request) {
    auto *link = owner->link;
    const auto source = request["source"].toString();
    const auto action = request["action"].toString();
    const auto id = request["id"].toString();
    if (!isChannel(source))
        return notice("不支持此连接类型");
    if (link->active() && link->type() != source)
        return notice("请先断开当前数据源，或新建独立会话");

    QString error;
    if (action == "connect") {
        if (link->active())
            return notice("请先断开当前连接");
        if (!request["config"].isObject())
            return notice("请填写连接参数");
        const auto config = request["config"].toObject();
        error = source == "ble" ? link->configureBluetooth(config) : link->configureNetwork(source, config);
        if (error.isEmpty())
            owner->toggleConnection();
    } else if (source == "ble" && (action == "refresh" || action == "discover" || action == "read")) {
        if (link->active())
            return notice("请先断开连接，再刷新蓝牙设备或服务");
        if (action != "refresh" && id.isEmpty())
            return notice("请先选择已配对的蓝牙设备");
        if (action == "read")
            error = link->readBluetooth(id, request["service"].toString(), request["characteristic"].toString());
        else
            error = action == "refresh" ? link->refreshBluetooth() : link->discoverBluetooth(id);
    } else if (!link->active()) {
        return notice("此数据源尚未连接");
    } else if (action == "disconnect") {
        owner->toggleConnection();
    } else if (action == "send") {
        return channelSend(request);
    } else if (action == "target" && (source == "server" || source == "udp")) {
        error = link->targetPeer(request);
    } else if (action == "kick" && source == "server" && !id.isEmpty()) {
        error = link->disconnectPeer(id);
    } else {
        return notice("此数据源不支持该操作");
    }
    if (!error.isEmpty())
        notice(error);
    publishState();
}

void SessionBridge::channelSend(const QJsonObject &request) {
    const auto *link = owner->link;
    if (!link->ready())
        return notice("连接尚未就绪，请先选择可用的对端");
    // 发送排队期间对端可能已变化。不要把前一客户端的命令发给新连接。
    if (link->type() == "server") {
        const auto selected = link->networkState()["tcp"].toObject()["selected"].toString();
        if (selected.isEmpty() || request["id"] != selected)
            return notice("TCP 客户端已变化，请重新选择发送目标");
    } else if (link->type() == "udp") {
        const auto udp = link->networkState()["udp"].toObject();
        if (request["peer"] != udp["peer"] || request["port"] != udp["port"])
            return notice("UDP 目标已变化，请核对地址和端口");
    }

    const auto format = request["format"].toString();
    const auto text = request["payload"].toString();
    const auto encoding = request.contains("encoding") ? request["encoding"].toString() : QString("UTF-8");
    const int ending = request.contains("ending") ? request["ending"].toInt(-1) : 0;
    if (ending < 0 || ending >= WorkbenchUi::tails.size())
        return notice("请选择有效的行尾");
    if (text.isEmpty() || text.size() > maxBytes * 5)
        return notice("请填写发送内容，单次不超过 32 KB");
    QByteArray bytes;
    if (format == "hex") {
        if (!decodeHex(text, bytes))
            return notice("请输入完整的 HEX 字节，单次不超过 32 KB");
    } else if (format == "dec") {
        if (!parseBytes(text, "DEC", "", bytes))
            return notice("请输入 0 至 255 的十进制字节");
    } else if (format == "text" || format == "json") {
        if (text.size() > maxBytes)
            return notice("单次发送不能超过 32 KB");
        if (encoding != "UTF-8" && encoding != "GBK" && encoding != "GB18030" && encoding != "ASCII")
            return notice("不支持此字符编码");
        // 用单元素数组校验顶层标量，也允许正常的 JSON 对象和数组。
        if (format == "json" && QJsonDocument::fromJson("[" + text.toUtf8() + "]").array().size() != 1)
            return notice("请输入有效的 JSON");
        bool ok;
        bytes = encodeText(text, encoding, &ok);
        if (!ok)
            return notice("无法用当前编码表示发送内容");
    } else {
        return notice("不支持此发送格式");
    }
    bytes += WorkbenchUi::tails.at(ending);
    const int limit = link->type() == "ble" ? link->bluetoothState()["maxWrite"].toInt(512) : maxBytes;
    if (bytes.isEmpty() || bytes.size() > limit)
        return notice(QString("包含行尾的发送内容须为 1 至 %1 字节").arg(limit));
    owner->dispatch(bytes);
}

void SessionBridge::publishBroker() {
    if (!broker || !active || !ready) return;
    auto data = broker->state();
    operations.broker(data["status"].toString());
    data["type"] = "mqttBroker";
    emit message(data);
}

void SessionBridge::brokerAction(const QJsonObject &request) {
    // 服务器独立于调试数据源，切页和客户端断开均不影响监听。
    const auto action = request["action"].toString();
    if ((action == "start" || action == "connect") && (owner->replay || owner->temporary))
        return notice("请在非回放的本机窗口启动或连接服务器");
    if (!broker) {
        broker = new MqttBroker(this);
        connect(broker, &MqttBroker::changed, this, &SessionBridge::publishBroker);
    }
    if (action == "connect" || action == "copy") {
        const auto config = broker->clientConfig();
        if (config.isEmpty()) return notice("请先启动本机服务器");
        if (action == "copy") {
            const auto uri = QString("mqtt://%1:%2").arg(config["broker"].toString()).arg(config["port"].toInt());
            QGuiApplication::clipboard()->setText(uri);
            return notice("已复制服务器地址", false);
        }
        // 连接参数直接交给本机客户端，密码不经过页面状态消息。
        return mqttAction({{"action", "connect"}, {"config", config}});
    }
    if (action != "start" && action != "stop" && action != "clear" && action != "refresh")
        return notice("未知本机服务器操作");
    // 主动停止服务时，先断开本窗口连接到该服务的客户端，避免误报网络故障。
    auto *link = owner->link;
    if (action == "stop" && link->active() && link->type() == "mqtt") {
        const auto local = broker->clientConfig();
        const auto client = link->mqttState();
        const auto host = client["broker"].toString();
        const bool loopback = local["broker"] == "127.0.0.1" &&
                              host.compare("localhost", Qt::CaseInsensitive) == 0;
        if (!local.isEmpty() && !client["tls"].toBool() && local["port"] == client["port"] &&
            (host == local["broker"].toString() || loopback))
            link->stop();
    }
    broker->handle(request);
}

void SessionBridge::mqttAction(const QJsonObject &request) {
    auto *link = owner->link;
    const auto op = request["action"].toString();
    const auto topic = request["topic"].toString();
    const int qos = request["qos"].toInt(-1);
    if (link->active() && link->type() != "mqtt")
        return notice("请先断开当前数据源，或新建独立会话");
    QString error;
    if (op == "version") {
        error = link->setMqttVersion(request["version"].toString());
    } else if (op == "connect") {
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
    } else if (op == "clearRetained") {
        if (topic.isEmpty() || request["confirmTopic"].toString() != topic)
            return notice("请明确确认要清除的保留主题");
        error = link->clearRetainedMqtt(topic);
    } else if (op == "saveProfile") {
        error = link->saveMqttProfile(request["name"].toString().trimmed(), request["config"].toObject());
    } else if (op == "removeProfile") {
        error = link->removeMqttProfile(request["name"].toString().trimmed());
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
    if (type == "diagnostics")
        return diagnostics(request);
    if (type == "aboutGithub") {
        if (!QDesktopServices::openUrl(QUrl(QStringLiteral("https://github.com/ZakwaniL/WaveTrace"))))
            notice("无法打开浏览器，请访问 github.com/ZakwaniL/WaveTrace");
        return;
    }
    if (type == "toolVisit")
        return operations.webTool(request["tool"].toString());
    if (!cliAction)
        operations.request(request);
    if (type == "update")
        return updateAction(request);
    if (type == "share") {
        shareRequest(request);
        return;
    }
    if (type == "mqttBroker")
        return brokerAction(request);
    if (type == "http" && !cliAction)
        return httpAction(request);
    if (!cliAction && (type == "ota" || type == "bandwidth" || type == "netdiag" || type == "relay" || type == "rtos" || type == "speed")) {
        labAction(request, false);
        return;
    }
    if (type == "eda") {
        const auto op = request["action"].toString();
        if (page != -1 && op != "save" && op != "stopMetadata" &&
            !(op == "watch" && !request["enabled"].toBool()))
            return;
        if (!eda) {
            eda = new EdaService(owner, owner->temporary, this);
            connect(eda, &EdaService::message, this, [this](const QJsonObject &result) {
                operations.eda(result["action"].toString(), result["ok"].toBool(), result["canceled"].toBool());
            });
            connect(eda, &EdaService::message, this, &SessionBridge::message);
        }
        return eda->handle(request);
    }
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
            publishPage();
            return publishState();
        }
        if (group < 0 || group >= WorkbenchUi::sections.size() || tab < 0 ||
            tab >= qMax(1, int(WorkbenchUi::sections.at(group).size())))
            return notice("此工具不可用");
        // 首次返回表单就显示目标页签，避免等待前端模拟第二次点击。
        if (request.contains("subtab")) {
            const int subtab = request["subtab"].toInt(-1);
            const bool ok = (group == WorkbenchUi::Protocol && tab == 2 && owner->protocol->selectModbusTab(subtab)) ||
                            (group == WorkbenchUi::Toolbox && owner->tools->selectSubpage(tab, subtab));
            if (!ok)
                return notice("此工具页签不可用");
        }
        if (group == WorkbenchUi::Devices) {
            if (owner->replay)
                return notice("当前为只读回放，请先退出回放");
            const auto error = owner->link->selectDeviceSource(request["source"].toString());
            if (!error.isEmpty())
                return notice(error);
            publishState();
        }
        if (group == WorkbenchUi::Terminal)
            owner->senderOpen = true;
        if (eda)
            eda->deactivate();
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
    if (type == "channel")
        return channelAction(request);
    if (type == "mqtt")
        return mqttAction(request);
    if (type == "baud") {
        if (owner->link->active())
            return notice("请先断开当前连接再修改波特率");
        if (!owner->link->setBaudRate(request["baud"].toInt()))
            return notice(SerialBaud::requirement());
    } else if (type == "openDevice" && page == WorkbenchUi::Devices) {
        if (request["epoch"].toInt(-1) != epoch || !owner->link->deviceForm() ||
            request["source"] != owner->link->type())
            return notice("当前设备已变化，请确认后重新操作");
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
