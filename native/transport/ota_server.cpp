#include "ota_server.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonDocument>
#include <QNetworkInterface>
#include <QNetworkProxy>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QTcpSocket>

namespace {
constexpr int maxHeader = 8192;
constexpr int maxClients = 16;
constexpr qint64 maxFirmware = 4LL * 1024 * 1024 * 1024;
const QStringList firmwareTypes{"bin", "hex", "img", "uf2", "ota", "dfu", "s19", "srec"};

bool localIPv4(const QHostAddress &ip) {
    return ip.protocol() == QAbstractSocket::IPv4Protocol &&
           (ip.isLoopback() || ip.isLinkLocal() || ip.isInSubnet(QHostAddress(0x0a000000), 8) ||
            ip.isInSubnet(QHostAddress(0xac100000), 12) || ip.isInSubnet(QHostAddress(0xc0a80000), 16));
}

QStringList addresses() {
    QStringList list{"127.0.0.1"};
    for (const auto &net : QNetworkInterface::allInterfaces()) {
        if (!(net.flags() & QNetworkInterface::IsUp) || !(net.flags() & QNetworkInterface::IsRunning)) continue;
        for (const auto &entry : net.addressEntries()) {
            const auto ip = entry.ip();
            if (localIPv4(ip) && !list.contains(ip.toString())) list.append(ip.toString());
        }
    }
    return list;
}

bool validFile(const QString &path) {
    if (!QDir::isAbsolutePath(path) || path.startsWith(':') || path.contains(QChar::Null)) return false;
#ifdef Q_OS_WIN
    // Reject UNC, device paths, and alternate streams before any disk access.
    const auto local = QDir::fromNativeSeparators(path);
    if (local.size() < 4 || local.mid(1, 2) != ":/" || local.indexOf(':', 2) >= 0) return false;
#endif
    const QFileInfo info(path);
    return info.isFile() && !info.isSymLink() && info.size() > 0 && info.size() <= maxFirmware;
}

bool validLabel(const QString &text) {
    if (text.isEmpty() || text.size() > 64) return false;
    for (QChar ch : text)
        if (!ch.isPrint()) return false;
    return true;
}

// Single byte ranges only. The response's last byte is inclusive.
bool parseRange(const QByteArray &value, qint64 size, qint64 &first, qint64 &last) {
    static const QRegularExpression re("^bytes=([0-9]*)-([0-9]*)$", QRegularExpression::CaseInsensitiveOption);
    const auto match = re.match(QString::fromLatin1(value));
    if (!match.hasMatch()) return false;
    bool ok = false;
    if (match.capturedLength(1) == 0) {
        const auto suffix = match.captured(2).toLongLong(&ok);
        if (!ok || suffix <= 0) return false;
        first = size - qMin(size, suffix);
    } else {
        first = match.captured(1).toLongLong(&ok);
        if (!ok || first >= size) return false;
        if (match.capturedLength(2)) {
            last = qMin(match.captured(2).toLongLong(&ok), last);
            if (!ok || last < first) return false;
        }
    }
    return true;
}
} // namespace

OtaServer::OtaServer(QObject *parent) : QObject(parent) {
    server.setProxy(QNetworkProxy::NoProxy);
    server.setMaxPendingConnections(maxClients);
    connect(&server, &QTcpServer::newConnection, this, &OtaServer::accept);
    progressTimer.setSingleShot(true);
    connect(&progressTimer, &QTimer::timeout, this, &OtaServer::changed);
    connect(&prepareTimer, &QTimer::timeout, this, &OtaServer::prepare);
}

OtaServer::~OtaServer() { stop(); }

void OtaServer::notify() {
    if (!progressTimer.isActive()) progressTimer.start(180);
}

void OtaServer::record(QJsonObject entry) {
    entry["time"] = QTime::currentTime().toString("HH:mm:ss");
    log.prepend(entry);
    if (log.size() > 100) log.removeLast();
    ++logRevision;
}

void OtaServer::finishTransfer(Transfer &transfer, const QString &reason) {
    if (!transfer.requestId) return;
    // An HTTP 200/206 is sent before the body. Record the actual outcome separately.
    for (qsizetype i = 0; i < log.size(); ++i) {
        auto entry = log.at(i).toObject();
        if (entry.value("id").toInteger() != transfer.requestId) continue;
        entry["pending"] = false;
        if (!reason.isEmpty()) {
            entry["interrupted"] = true;
            entry["reason"] = reason;
            entry["length"] = entry.value("length").toInteger() - transfer.unsent;
        }
        log.replace(i, entry);
        ++logRevision;
        break;
    }
    transfer.requestId = 0;
}

QJsonObject OtaServer::status() const {
    const bool running = server.isListening();
    const auto base = QString("http://%1:%2").arg(host).arg(port);
    int active = 0;
    for (const auto &client : clients)
        if (client.unsent) ++active;
    return {{"ok", error.isEmpty()}, {"error", error}, {"running", running}, {"preparing", source.isOpen()},
            {"preparedBytes", source.isOpen() ? source.pos() : running ? size : 0},
            {"fileName", QFileInfo(selected).fileName()}, {"host", host}, {"port", port},
            {"version", version}, {"model", model}, {"size", size}, {"sha256", sha256},
            {"limitKbps", limitKbps}, {"simulate503", simulate503},
            {"manifestUrl", running ? base + "/manifest.json" : QString()},
            {"firmwareUrl", running ? base + "/firmware.bin" : QString()},
            {"active", active}, {"requests", requests}, {"downloads", downloads},
            {"bytesSent", bytesSent}, {"logRevision", logRevision}, {"log", log}};
}

QJsonObject OtaServer::handle(const QJsonObject &request, bool fromCli) {
    const auto action = request.value("action").toString("status");
    QString failure;
    if (action == "status") {
        // No mutation.
    } else if (selecting) {
        failure = "请先完成固件选择";
    } else if (action == "stop") {
        stop();
        error.clear();
    } else if (action == "clear") {
        log = {};
        ++logRevision;
    } else if (source.isOpen() || server.isListening()) {
        failure = "请先停止 OTA 服务器";
    } else if (action == "choose" && !fromCli) {
        QScopedValueRollback<bool> guard(selecting, true);
        const auto filter = "固件 (*." + firmwareTypes.join(" *.") + ");;所有文件 (*)";
        const auto file = QFileDialog::getOpenFileName(QApplication::activeWindow(), "选择固件", {}, filter);
        if (!file.isEmpty()) {
            if (!validFile(file)) failure = "请选择非空的本地固件文件，最大 4 GiB";
            else {
                selected = file;
                size = QFileInfo(file).size();
                error.clear();
            }
        }
    } else if (action == "start") {
        failure = start(request, fromCli);
    } else {
        failure = "不支持的 OTA 操作";
    }
    auto state = status();
    if (fromCli) {
        state.remove("fileName");
        state.remove("log");
    } else if (action == "status") {
        state["addresses"] = QJsonArray::fromStringList(addresses());
    }
    if (!failure.isEmpty()) {
        state["ok"] = false;
        state["error"] = failure;
    }
    return state;
}

QString OtaServer::start(const QJsonObject &request, bool fromCli) {
    const auto ip = request.value("host").toString("127.0.0.1");
    const int tcp = request.contains("port") ? request.value("port").toInt(-1) : 8088;
    const int rate = request.contains("limitKbps") ? request.value("limitKbps").toInt(-1) : 0;
    const auto device = request.value("model").toString().trimmed();
    const auto release = request.value("version").toString().trimmed();
    const auto file = fromCli ? request.value("file").toString() : selected;
    if ((request.contains("host") && !request.value("host").isString()) || !addresses().contains(ip))
        return "仅可监听本机回环、私有或链路本地 IPv4 地址";
    if (tcp < 0 || tcp > 65535) return "端口应为 0 至 65535 的整数";
    if (rate < 0 || rate > 1048576) return "下载限速应为 0 至 1048576 KiB/s 的整数";
    if (!validLabel(device) || !validLabel(release)) return "请填写设备型号和固件版本，每项最多 64 个可见字符";
    if (fromCli && !firmwareTypes.contains(QFileInfo(file).suffix().toLower()))
        return "命令行仅可分发以下格式的本地固件文件：" + firmwareTypes.join(" / ");
    if (!validFile(file)) return "请选择非空的本地固件文件，最大 4 GiB";
    source.setFileName(file);
    if (!source.open(QIODevice::ReadOnly)) {
        record({{"peer", "本机"}, {"method", "读取固件"}, {"interrupted", true}, {"reason", "无法读取固件文件"}});
        return "无法读取固件文件";
    }
    snapshot = std::make_unique<QTemporaryFile>();
    if (!snapshot->open()) {
        stop();
        record({{"peer", "本机"}, {"method", "启动服务器"}, {"interrupted", true}, {"reason", "无法创建固件临时副本"}});
        return "无法创建固件临时副本";
    }
    selected = file;
    host = ip;
    port = tcp;
    model = device;
    version = release;
    limitKbps = rate;
    simulate503 = request.value("simulate503").toBool();
    size = source.size();
    hash.reset();
    error.clear();
    log = {};
    ++logRevision;
    bytesSent = downloads = requests = 0;
    prepareTimer.start(1);
    return {};
}

// Hash only the bytes that enter the temporary snapshot. Requests never open a user-supplied path.
void OtaServer::prepare() {
    const auto block = source.read(1024 * 1024);
    if (block.isEmpty() || source.pos() > size || snapshot->write(block) != block.size()) {
        error = "固件读取或写入失败，请检查源文件和临时目录的可用空间";
    } else {
        hash.addData(block);
        if (source.pos() < size) {
            notify();
            return;
        }
        prepareTimer.stop();
        source.close();
        if (!snapshot->flush()) error = "无法保存临时固件，请检查剩余磁盘空间";
        else if (!server.listen(QHostAddress(host), quint16(port))) error = "OTA 监听失败，" + server.errorString();
        else {
            sha256 = QString::fromLatin1(hash.result().toHex());
            port = server.serverPort();
        }
    }
    if (!error.isEmpty()) {
        record({{"peer", "本机"}, {"method", "启动服务器"}, {"interrupted", true}, {"reason", error}});
        stop();
    }
    notify();
}

void OtaServer::stop() {
    prepareTimer.stop();
    progressTimer.stop();
    server.close();
    for (auto *socket : clients.keys()) {
        finishTransfer(clients[socket], "服务器已停止");
        socket->disconnect(this);
        socket->abort();
        socket->deleteLater();
    }
    clients.clear();
    source.close();
    snapshot.reset();
    sha256.clear();
}

void OtaServer::accept() {
    while (auto *socket = server.nextPendingConnection()) {
        if (clients.size() >= maxClients || !localIPv4(socket->peerAddress())) {
            socket->abort();
            socket->deleteLater();
            continue;
        }
        socket->setReadBufferSize(2 * maxHeader);
        auto &client = clients[socket];
        client.timeout = new QTimer(socket);
        client.timeout->setSingleShot(true);
        client.timeout->start(10000);
        connect(client.timeout, &QTimer::timeout, this, [this, socket] {
            auto it = clients.find(socket);
            if (it == clients.end()) return;
            if (!it->responded)
                record({{"peer", socket->peerAddress().toString()}, {"method", "接收请求"},
                        {"interrupted", true}, {"reason", "请求头超时"}});
            else finishTransfer(*it, "传输超时");
            socket->abort();
        });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
            auto transfer = clients.take(socket);
            finishTransfer(transfer, "连接提前断开");
            socket->deleteLater();
            notify();
        });
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] { respond(socket); });
        connect(socket, &QTcpSocket::bytesWritten, this, [this, socket](qint64 count) {
            auto it = clients.find(socket);
            if (it == clients.end() || !it->unsent) return;
            it->timeout->start(30000);
            const auto header = qMin(count, it->headerBytes);
            it->headerBytes -= header;
            bytesSent += count - header;
            it->unsent -= count - header;
            if (!it->unsent) {
                ++downloads;
                finishTransfer(*it);
                socket->disconnectFromHost();
            } else if (!it->scheduled && socket->bytesToWrite() == 0) {
                pump(socket);
            }
            notify();
        });
        if (socket->bytesAvailable()) respond(socket);
    }
}

void OtaServer::respond(QTcpSocket *socket) {
    auto client = clients.find(socket);
    if (client == clients.end() || client->responded) return;
    const auto header = socket->peek(maxHeader);
    const auto end = header.indexOf("\r\n\r\n");
    if (end < 0 && header.size() < maxHeader) return;
    socket->readAll(); // One response per connection; never interpret a body or a pipelined request.
    client->responded = true;
    ++requests;
    const auto lines = header.left(end).split('\n');
    const auto request = lines.first().trimmed().split(' ');
    const auto method = request.value(0);
    const auto path = request.value(1).split('?').first();
    const bool manifest = path == "/manifest.json", firmware = path == "/firmware.bin";
    const bool get = method == "GET", head = method == "HEAD";
    QByteArray range, ifRange;
    int rangeCount = 0;
    for (const auto &line : lines) {
        const auto colon = line.indexOf(':');
        if (colon <= 0) continue;
        const auto name = line.left(colon).trimmed().toLower();
        if (name == "range") {
            ++rangeCount;
            range = line.mid(colon + 1).trimmed();
        }
        if (name == "if-range") ifRange = line.mid(colon + 1).trimmed();
    }

    const auto etag = '"' + sha256.toLatin1() + '"';
    QByteArray code = "200 OK", extra, payload, contentType = "text/plain";
    qint64 first = 0, last = size - 1;
    bool binary = false;
    if (end < 0) code = "431 Request Header Fields Too Large";
    else if (request.size() != 3 || (request.last() != "HTTP/1.1" && request.last() != "HTTP/1.0"))
        code = "400 Bad Request";
    else if (!head && !get) {
        code = "405 Method Not Allowed";
        extra = "Allow: GET, HEAD\r\n";
    } else if (manifest) {
        contentType = "application/json; charset=utf-8";
        const auto url = QString("http://%1:%2/firmware.bin").arg(host).arg(port);
        payload = QJsonDocument(QJsonObject{{"model", model}, {"version", version}, {"size", size},
                                            {"sha256", sha256}, {"url", url}}).toJson(QJsonDocument::Compact);
    } else if (!firmware) {
        code = "404 Not Found";
    } else if (simulate503) {
        code = "503 Service Unavailable";
        extra = "Retry-After: 5\r\n";
    } else {
        extra = "Accept-Ranges: bytes\r\nETag: " + etag + "\r\n";
        if (rangeCount && (ifRange.isEmpty() || ifRange == etag)) {
            if (rangeCount > 1 || !parseRange(range, size, first, last)) {
                code = "416 Range Not Satisfiable";
                extra += "Content-Range: bytes */" + QByteArray::number(size) + "\r\n";
            } else {
                code = "206 Partial Content";
                extra += "Content-Range: bytes " + QByteArray::number(first) + '-' + QByteArray::number(last)
                      + '/' + QByteArray::number(size) + "\r\n";
            }
        }
        binary = code.startsWith('2');
        if (binary) contentType = "application/octet-stream";
    }

    const qint64 length = binary ? last - first + 1 : payload.size();
    // Never log a raw request target or user agent; query parameters can contain secrets.
    client->requestId = requests;
    record({{"id", requests}, {"peer", socket->peerAddress().toString()},
            {"method", get ? "GET" : head ? "HEAD" : "OTHER"},
            {"path", firmware ? "/firmware.bin" : manifest ? "/manifest.json" : "—"},
            {"code", code.left(3).toInt()}, {"length", head ? 0 : length},
            {"offset", binary ? first : 0}, {"pending", get && binary}});
    notify();
    const auto reply = "HTTP/1.1 " + code + "\r\nConnection: close\r\nCache-Control: no-store\r\n"
                       "X-Content-Type-Options: nosniff\r\nContent-Type: " + contentType
                     + "\r\nContent-Length: " + QByteArray::number(length) + "\r\n" + extra + "\r\n";
    client->unsent = head ? 0 : length;
    if (socket->write(reply) != reply.size()) {
        finishTransfer(*client, "响应头写入失败");
        socket->abort();
        return;
    }
    if (get && binary) {
        client->offset = first;
        client->headerBytes = reply.size();
        client->remaining = length;
        client->timeout->start(30000);
        pump(socket);
    } else {
        if (!head && !payload.isEmpty() && socket->write(payload) != payload.size())
            finishTransfer(*client, "清单写入失败");
        client->unsent = client->requestId = 0;
        socket->disconnectFromHost();
    }
}

// At most one block per socket is queued. All reads are serialized on the Qt event loop.
void OtaServer::pump(QTcpSocket *socket) {
    auto it = clients.find(socket);
    if (it == clients.end() || it->scheduled || !it->remaining) return;
    const auto rate = qint64(limitKbps) * 1024;
    const qint64 block = rate ? qMin<qint64>(65536, rate / 20) : 65536;
    const qint64 n = qMin(block, it->remaining);
    const auto data = snapshot->seek(it->offset) ? snapshot->read(n) : QByteArray();
    if (data.size() != n || socket->write(data) != n) {
        finishTransfer(*it, data.size() != n ? "读取固件副本失败" : "网络写入失败");
        socket->abort();
        return;
    }
    it->offset += n;
    it->remaining -= n;
    if (rate && it->remaining) {
        it->scheduled = true;
        QTimer::singleShot(int((n * 1000 + rate - 1) / rate), socket, [this, socket] {
            auto current = clients.find(socket);
            if (current == clients.end()) return;
            current->scheduled = false;
            if (socket->bytesToWrite() == 0) pump(socket);
        });
    }
}
