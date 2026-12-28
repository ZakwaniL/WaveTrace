#include "data_share.h"
#include "session/session.h"
#include "protocol/streamdecoder.h"
#include <QJsonDocument>
#include <QNetworkProxy>
#include <QUuid>
#include <QtWebSockets/QWebSocket>

namespace {
constexpr int maxClients = 16;
constexpr qint64 maxPendingBytes = 4 * 1024 * 1024;

QJsonObject header(const QString &type, const QString &source, const Event &event, quint64 id, qsizetype size) {
    return {{"type", type}, {"source", source}, {"direction", event.dir}, {"peer", event.note},
            {"id", qint64(id)}, {"time", event.time}, {"bytes", qint64(size)}};
}
} // namespace

DataShare::DataShare() : server(QStringLiteral("WaveTrace"), QWebSocketServer::NonSecureMode) {
    server.setProxy(QNetworkProxy::NoProxy);
    server.setMaxPendingConnections(maxClients);
    server.setHandshakeTimeout(3000);
    connect(&server, &QWebSocketServer::newConnection, this, &DataShare::accept);
}

DataShare::~DataShare() {
    stop();
}

QString DataShare::start(int requestedPort, const QString &requestedMode) {
    if (server.isListening())
        return QStringLiteral("共享已启动，请先停止再修改设置");
    if (requestedPort < 1 || requestedPort > 65535)
        return QStringLiteral("端口范围为 1 到 65535");
    if (requestedMode != "raw" && requestedMode != "parsed" && requestedMode != "both")
        return QStringLiteral("请选择有效的共享内容");
    port = requestedPort;
    mode = requestedMode;
    if (!server.listen(QHostAddress::LocalHost, quint16(port)))
        return QStringLiteral("无法监听本机端口 %1，请确认端口可用或更换端口").arg(port);
    raw.count = parsed.count = dropped = 0;
    if (mode != "parsed")
        raw.path = "/raw/" + QUuid::createUuid().toString(QUuid::Id128);
    if (mode != "raw")
        parsed.path = "/parsed/" + QUuid::createUuid().toString(QUuid::Id128);
    return {};
}

void DataShare::stop() {
    server.close();
    for (auto *feed : {&raw, &parsed}) {
        feed->path.clear();
        const auto clients = feed->clients;
        feed->clients.clear();
        // A normal close lets receiving programs finish a read loop without
        // reporting an unexpected transport failure when the user clicks Stop.
        for (auto *socket : clients) {
            socket->close(QWebSocketProtocol::CloseCodeNormal, QStringLiteral("Sharing stopped"));
            socket->flush();
        }
    }
}

void DataShare::accept() {
    while (auto *socket = server.nextPendingConnection()) {
        socket->setParent(this);
        const auto url = socket->requestUrl();
        const auto path = url.path(QUrl::FullyEncoded);
        auto *feed = path == raw.path ? &raw : path == parsed.path ? &parsed : nullptr;
        if (!server.isListening() || !socket->peerAddress().isLoopback() || !feed || feed->path.isEmpty() ||
            url.hasQuery() || url.hasFragment() || raw.clients.size() + parsed.clients.size() >= maxClients) {
            socket->close(QWebSocketProtocol::CloseCodePolicyViolated, QStringLiteral("Invalid or unavailable feed"));
            socket->deleteLater();
            continue;
        }
        feed->clients.insert(socket);
        connect(socket, &QWebSocket::disconnected, this, [feed, socket] {
            feed->clients.remove(socket);
            socket->deleteLater();
        });
        // Data flows in one direction only. The client never controls devices.
        socket->setMaxAllowedIncomingFrameSize(1024);
        socket->setMaxAllowedIncomingMessageSize(1024);
        const auto reject = [socket] { socket->abort(); };
        connect(socket, &QWebSocket::textMessageReceived, socket, reject);
        connect(socket, &QWebSocket::binaryMessageReceived, socket, reject);
    }
}

QJsonObject DataShare::status(bool includeUrls) const {
    QJsonObject result{{"running", server.isListening()}, {"port", port}, {"mode", mode},
                       {"rawClients", raw.clients.size()}, {"parsedClients", parsed.clients.size()},
                       {"rawCount", raw.count}, {"parsedCount", parsed.count}, {"dropped", dropped}};
    if (includeUrls) {
        const auto root = QString("ws://127.0.0.1:%1").arg(port);
        result["rawUrl"] = raw.path.isEmpty() ? QString() : root + raw.path;
        result["parsedUrl"] = parsed.path.isEmpty() ? QString() : root + parsed.path;
    }
    return result;
}

void DataShare::send(Feed &feed, const QJsonObject &message) {
    const auto bytes = QJsonDocument(message).toJson(QJsonDocument::Compact);
    const auto text = QString::fromUtf8(bytes);
    bool sent = false;
    // Sending or aborting can synchronously emit disconnected, so iterate a snapshot.
    const auto clients = feed.clients;
    for (auto *socket : clients) {
        if (socket->bytesToWrite() + bytes.size() > maxPendingBytes || socket->sendTextMessage(text) < 0) {
            ++dropped;
            socket->abort();
        } else {
            sent = true;
        }
    }
    if (sent)
        ++feed.count;
}

void DataShare::publishRaw(const QString &source, const Event &event) {
    if (!wantsRaw())
        return;
    auto out = header("raw", source, event, event.id, event.data.size());
    out["hex"] = QString::fromLatin1(event.data.toHex());
    if (event.data.isValidUtf8())
        out["text"] = QString::fromUtf8(event.data);
    send(raw, out);
}

void DataShare::publishParsed(const QString &source, const Event &event, quint64 id, const QString &mode,
                              const DecodedFrame &frame) {
    if (!wantsParsed())
        return;
    auto out = header("parsed", source, event, id, frame.raw.size());
    out["batchId"] = qint64(event.id);
    out["mode"] = mode;
    out["description"] = frame.description;
    out["error"] = frame.error;
    QJsonObject values;
    if (frame.error.isEmpty())
        for (auto it = frame.values.cbegin(); it != frame.values.cend(); ++it)
            values.insert(it.key(), it.value());
    out["values"] = values;
    send(parsed, out);
}
