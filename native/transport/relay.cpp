#include "relay.h"
#include "link.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QHostAddress>
#include <QMqttTopicName>
#include <QMqttTopicFilter>
#include <QRegularExpression>
#include <QUrl>

namespace {
const QStringList conversions{"raw", "hex", "unhex", "base64", "unbase64", "url", "unurl", "json"};
bool convert(QByteArray &data, const QString &mode) {
    if (mode == "raw") return true;
    if (mode == "hex") data = data.toHex(' ').toUpper();
    else if (mode == "unhex") {
        data = data.simplified().replace(" ", "");
        if (data.size() % 2 || data.isEmpty()) return false;
        for (char c : data) if (!QByteArrayView("0123456789abcdefABCDEF").contains(c)) return false;
        data = QByteArray::fromHex(data);
    } else if (mode == "base64") data = data.toBase64();
    else if (mode == "unbase64") {
        auto decoded = QByteArray::fromBase64Encoding(data.trimmed(), QByteArray::AbortOnBase64DecodingErrors);
        if (!decoded) return false;
        data = decoded.decoded;
    } else if (mode == "url") data = data.toPercentEncoding();
    else if (mode == "unurl") {
        static const QRegularExpression bad("%(?![0-9a-fA-F]{2})");
        if (bad.match(QString::fromLatin1(data)).hasMatch()) return false;
        data = QByteArray::fromPercentEncoding(data);
    } else if (mode == "json") {
        const auto doc = QJsonDocument::fromJson(data);
        if (doc.isNull()) return false;
        data = doc.toJson(QJsonDocument::Compact);
    } else return false;
    return true;
}
}

DataRelay::DataRelay(LinkPanel *link, Sender sender, QObject *parent)
    : QObject(parent), primaryLink(link), send(std::move(sender)) {
    update.setSingleShot(true);
    connect(&update, &QTimer::timeout, this, &DataRelay::changed);
    connect(link, &LinkPanel::received, this, [this](const QByteArray &data, const QString &meta) {
        if (running && direction != "in") input(false, data, meta);
    });
    connect(link, &LinkPanel::stateChanged, this, [this] {
        if (running && !primaryLink->ready()) stop("当前连接已断开，转发已停止");
        if (running && mqttLoop()) stop("订阅范围与转发主题重叠，已停止转发");
        notify();
    });
    connect(link, &LinkPanel::routingChanged, this, [this] {
        if (running) stop("当前连接的目标已更改，请重新启动转发");
    });
}

DataRelay::~DataRelay() {
    if (peer) peer->disconnect(this);
}

void DataRelay::notify() {
    if (!update.isActive()) update.start(160);
}

bool DataRelay::mqttLoop() const {
    if (!primaryLink || primaryLink->type() != "mqtt") return false;
    const auto state = primaryLink->mqttState();
    const auto normalize = [](QString host) {
        host = host.trimmed().toLower();
        return QHostAddress(host).isLoopback() ? QStringLiteral("localhost") : host;
    };
    const bool same = kind == "mqtt" && state["port"] == route["port"] &&
        normalize(state["broker"].toString()) == normalize(route["host"].toString());
    if (same && direction != "out" && QMqttTopicFilter(subscribe).match(QMqttTopicName(topic))) return true;
    const auto filters = state["subscriptions"].toArray();
    for (const auto &entry : filters) {
        const QMqttTopicFilter filter(entry.toObject()["topic"].toString());
        if (direction == "both" && filter.match(QMqttTopicName(topic))) return true;
        if (same && direction != "in" && filter.match(QMqttTopicName(route["topic"].toString()))) return true;
    }
    return false;
}

QString DataRelay::subscriptionState() const {
    if (kind != "mqtt" || direction == "out") return "subscribed";
    const auto list = peer->mqttState()["subscriptions"].toArray();
    return list.isEmpty() ? QStringLiteral("error") : list.first().toObject()["state"].toString();
}

bool DataRelay::peerReady() const {
    return peer && peer->ready() && subscriptionState() == "subscribed";
}

void DataRelay::reset() {
    frames = drops = bytes = back = 0;
    lastError.clear();
}

void DataRelay::stop(const QString &reason) {
    running = false;
    if (peer) {
        peer->disconnect(this);
        peer->stop();
        // May be stopping from a callback on the secondary connection.
        peer.release()->deleteLater();
    }
    partialLines[0].clear();
    partialLines[1].clear();
    bufferedBytes = 0;
    lastError = reason;
    notify();
}

QString DataRelay::start(const QJsonObject &r) {
    if (running) return "请先停止转发";
    if (!primaryLink || !primaryLink->ready()) return "请先在当前窗口连接串口或其他通信通道";
    kind = r["mode"].toString("udp");
    direction = r["direction"].toString("out");
    conversion = r["conversion"].toString("raw");
    framing = r["framing"].toString("packet");
    suffix = r["suffix"].toString("none");
    topic = r["mainTopic"].toString();
    subscribe = r["subscribe"].toString();
    if (!QStringList{"udp","tcp","mqtt"}.contains(kind) ||
        !QStringList{"out","in","both"}.contains(direction) ||
        !conversions.contains(conversion) || !QStringList{"packet","line"}.contains(framing) ||
        !QStringList{"none","lf","crlf"}.contains(suffix)) return "转发配置无效";
    if (primaryLink->type() == "mqtt" && direction != "out" && (topic.isEmpty() || !QMqttTopicName(topic).isValid()))
        return "请填写当前 MQTT 连接的回传主题";
    const auto host = r["host"].toString().trimmed();
    const int port = r["port"].toInt();
    if (host.isEmpty() || host.size() > 253 || port < 1 || port > 65535) return "请检查目标地址和端口";
    route = {{"host",host},{"port",port}};
    if (primaryLink->type() == "mqtt" && direction != "out") route["mainTopic"] = topic;
    auto client = std::make_unique<LinkPanel>();
    QString error;
    if (kind == "mqtt") {
        const auto dest = r["topic"].toString();
        if (direction != "in" && dest.isEmpty()) return "请填写发布主题";
        if (direction != "out" && subscribe.isEmpty()) return "请填写订阅主题";
        if (direction == "both" && QMqttTopicFilter(subscribe).match(QMqttTopicName(dest)))
            return "发布主题与订阅范围重叠，请更换主题以避免循环";
        QJsonArray subscriptions;
        const int qos = r["qos"].toInt(0);
        if ((r.contains("qos") && r["qos"].toInt(-1) < 0) || (r.contains("tls") && !r["tls"].isBool()))
            return "MQTT QoS 或 TLS 选项无效";
        route["topic"] = dest;
        route["subscribe"] = subscribe;
        route["qos"] = qos;
        route["tls"] = r["tls"].toBool();
        route["version"] = r["version"].toString("3.1.1");
        if (direction != "out") subscriptions.append(QJsonObject{{"topic",subscribe},{"qos",qos}});
        error = client->configureMqtt({{"broker",host},{"port",port},{"tls",r["tls"].toBool()},
            {"topic",dest},{"subscriptions",subscriptions},{"qos",qos},{"username",r["username"].toString()},
            {"password",r["password"].toString()},{"clientId",""},{"version",r["version"].toString("3.1.1")}});
    } else {
        const auto bind = r["bind"].toString("127.0.0.1");
        const int local = r["local"].toInt();
        if (kind == "udp") {
            if (local == port && (host == bind || bind == "0.0.0.0")) return "本地和目标不能是同一 UDP 端点";
            if (primaryLink->type() == "udp") {
                const auto src = primaryLink->networkState()["udp"].toObject();
                if (src["local"].toInt() == port && (src["bind"] == host || src["bind"] == "0.0.0.0") &&
                    src["port"].toInt() == local && (src["peer"] == bind || bind == "0.0.0.0"))
                    return "两端 UDP 地址互指，请更换端口以避免循环";
            }
            route["local"] = local;
            route["bind"] = bind;
        }
        error = client->configureNetwork(kind, {{"host",host},{"peer",host},{"port",port},{"local",local},{"bind",bind}});
    }
    if (!error.isEmpty()) return error;
    if (mqttLoop()) return "订阅范围与转发主题重叠，请更换主题以避免循环";
    reset();
    burst = 0;
    rate.start();
    peer = std::move(client);
    connect(peer.get(), &LinkPanel::received, this, [this](const QByteArray &data, const QString &meta) {
        if (running && direction != "out") input(true, data, meta);
    });
    connect(peer.get(), &LinkPanel::message, this, [this](const QString &text, bool failure) {
        if (failure) { lastError = text.left(160); notify(); }
    });
    connect(peer.get(), &LinkPanel::stateChanged, this, [this] {
        if (running && (!peer->active() || (peer->ready() && subscriptionState() == "error"))) {
            QTimer::singleShot(0, this, [this, connection = QPointer<LinkPanel>(peer.get())] {
                if (connection && peer.get() == connection.data() && (!connection->active() || subscriptionState() == "error"))
                    stop(lastError.isEmpty() ? QStringLiteral("转发连接已断开") : lastError);
            });
        }
        notify();
    });
    if (!peer->open()) {
        stop(lastError.isEmpty() ? QStringLiteral("无法打开转发连接") : lastError);
        return lastError;
    }
    running = true;
    return {};
}

void DataRelay::input(bool reverse, const QByteArray &data, const QString &meta) {
    if (!peer || data.isEmpty()) return;
    if ((reverse && kind == "udp" && !peer->isNetworkSource(meta)) ||
        (!reverse && primaryLink->type() == "udp" && !primaryLink->isNetworkSource(meta))) {
        ++drops;
        lastError = "已忽略非目标端点的 UDP 数据";
        return notify();
    }
    if (!reverse && primaryLink->type() == "server" && !primaryLink->isNetworkSource(meta)) return;
    notify();
    if (framing == "packet") return forward(reverse, data);
    auto &lines = partialLines[reverse];
    const bool mqtt = reverse ? kind == "mqtt" : primaryLink->type() == "mqtt";
    const QString key = mqtt ? meta : QString();
    auto partial = lines.take(key);
    const auto keyBytes = key.size() * qsizetype(sizeof(QChar));
    if (!partial.isEmpty()) bufferedBytes -= partial.size() + keyBytes;
    constexpr qsizetype maxBuffer = 1024 * 1024;
    if (data.size() > maxBuffer - partial.size())
        return stop("行缓存过大，转发已停止");
    partial += data;
    qsizetype start = 0;
    while (running) {
        const auto end = partial.indexOf('\n', start);
        if (end < 0) break;
        auto line = partial.mid(start, end - start);
        if (line.endsWith('\r')) line.chop(1);
        start = end + 1;
        forward(reverse, line);
    }
    if (!running) return;
    const auto remaining = partial.size() - start;
    if (remaining == 0) return;
    if (remaining > 32768) return stop("单行超过 32 KiB，转发已停止");
    if (lines.size() >= 256 || bufferedBytes + remaining + keyBytes > maxBuffer)
        return stop("未完成行的主题数或缓存大小超限，转发已停止");
    // 只保存未结束的尾部，避免小片段长时间占用整批报文的内存。
    lines.insert(key, QByteArray(partial.constData() + start, remaining));
    bufferedBytes += remaining + keyBytes;
}

void DataRelay::forward(bool reverse, const QByteArray &data) {
    if (rate.elapsed() >= 1000) { burst = 0; rate.restart(); }
    if (++burst > 500) return stop("每秒超过 500 帧，已停止。请检查转发环路");
    if (!peerReady() || !primaryLink->ready()) { ++drops; lastError = "连接尚未就绪"; return; }
    QByteArray result = data;
    if (data.size() > 32768 || !convert(result, conversion)) {
        ++drops;
        lastError = "输入格式错误或超过 32 KiB";
        return;
    }
    if (suffix == "lf") result += '\n';
    if (suffix == "crlf") result += "\r\n";
    if (result.isEmpty() || result.size() > 32768) {
        ++drops;
        lastError = "输出为空或超过 32 KiB";
        return;
    }
    if (reverse && primaryLink->type() == "mqtt") {
        const auto error = primaryLink->setMqttPublish(topic, 0, false);
        if (!error.isEmpty()) { lastError = error; ++drops; return; }
    }
    if (!(reverse ? send(result) : peer->send(result))) {
        if (reverse && primaryLink->type() == "mqtt") primaryLink->clearMqttPublish();
        lastError = "目标未接受数据，请检查连接、发送权限和长度";
        ++drops;
        return;
    }
    if (reverse) ++back;
    else ++frames;
    bytes += result.size();
}

QJsonObject DataRelay::status() const {
    return {{"ok",true},{"running",running},{"ready",running && peerReady()},
        {"route",running ? route : QJsonObject{}},
        {"source",primaryLink ? primaryLink->type() : QString()},{"connected",primaryLink && primaryLink->ready()},
        {"mode",kind},{"direction",direction},{"conversion",conversion},{"suffix",suffix},{"framing",framing},
        {"forwarded",frames},{"returned",back},{"bytes",bytes},{"dropped",drops},{"lastError",lastError}};
}

QJsonObject DataRelay::handle(const QJsonObject &request) {
    const auto action = request["action"].toString();
    QString error;
    if (action == "start") error = start(request);
    else if (action == "stop") stop();
    else if (action == "clear") reset();
    else if (action != "status") error = "未知的转发操作";
    auto result = status();
    if (!error.isEmpty()) { result["ok"] = false; result["error"] = error; }
    return result;
}
