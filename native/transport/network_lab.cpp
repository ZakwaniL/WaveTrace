#include "network_lab.h"

#include <QElapsedTimer>
#include <QHostInfo>
#include <QJsonArray>
#include <QNetworkInterface>
#include <QNetworkProxy>
#include <QProcess>
#include <QRegularExpression>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUuid>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace {

bool isLocalV4(const QHostAddress &a)
{
    return a.protocol() == QAbstractSocket::IPv4Protocol
           && (a.isLoopback() || a.isLinkLocal() || a.isInSubnet(QHostAddress(0x0a000000), 8)
               || a.isInSubnet(QHostAddress(0xac100000), 12) || a.isInSubnet(QHostAddress(0xc0a80000), 16));
}

bool isUnicast(const QHostAddress &ip)
{
    bool v4 = false;
    const auto raw = ip.toIPv4Address(&v4);
    if (v4 && ((raw >> 24) == 0 || (raw >> 24) >= 224)) return false;
    return !ip.isNull() && !ip.isMulticast() && ip != QHostAddress::Broadcast && ip != QHostAddress::Any
           && ip != QHostAddress::AnyIPv4 && ip != QHostAddress::AnyIPv6;
}

QJsonArray adapters()
{
    QJsonArray cards;
    for (const auto &nic : QNetworkInterface::allInterfaces()) {
        if (!nic.flags().testFlag(QNetworkInterface::IsUp)) continue;
        QJsonArray entries;
        for (const auto &entry : nic.addressEntries()) {
            const auto ip = entry.ip();
            if (!isUnicast(ip)) continue;
            entries.append(QJsonObject{{"ip", ip.toString()}, {"mask", entry.netmask().toString()},
                                      {"prefix", entry.prefixLength()}, {"broadcast", entry.broadcast().toString()},
                                      {"localV4", isLocalV4(ip)}});
        }
        if (!entries.isEmpty())
            cards.append(QJsonObject{{"name", nic.humanReadableName()}, {"index", nic.index()},
                                     {"mac", nic.hardwareAddress()}, {"mtu", nic.maximumTransmissionUnit()},
                                     {"loopback", nic.flags().testFlag(QNetworkInterface::IsLoopBack)},
                                     {"addresses", entries}});
    }
    return cards;
}

int number(const QJsonObject &q, const QString &name, int fallback)
{
    return q.contains(name) ? q.value(name).toInt(-1) : fallback;
}

// 一个监听端只接纳一条测试连接。双方相互回送随机数，握手完成前绝不发送负载。
// WTBN/1 (方向、秒数、16 字节随机数) -> WTOK/1 (回显、随机数) -> WTGO/1 (回显)
// D 后跟固定 64 KiB，客户端 E 结束请求、服务端 E 结束响应、客户端 A 确认尾帧。
class Bandwidth final : public QObject {
    static constexpr int payload = 65536;
    static constexpr int queueLimit = 16 * (payload + 1);
    const QStringList directions{"upload", "download", "both"};
    const QByteArray frame = QByteArray("D") + QByteArray(payload, '\x5a');
    struct Peer {
        QTcpSocket *socket = nullptr;
        enum Phase { Hello, Ready, Data, End, Ack } phase = Hello;
        QByteArray nonce;
        int remaining = 0;
    } client, server;
    NetworkLab &lab;
    QTcpServer listener;
    QTimer deadline, tick, update;
    QElapsedTimer clock;
    QString mode, direction, host, peer, state, error;
    int port = 0, seconds = 0, elapsed = 0;
    qint64 up = 0, down = 0, lastUp = 0, lastDown = 0;
    double upRate = 0, downRate = 0, peakUp = 0, peakDown = 0;
    QJsonArray samples;
    bool running = false;

    void notify() { emit lab.changed("bandwidth"); }

    void sample()
    {
        if (!clock.isValid()) return;
        const int now = int(clock.elapsed()), delta = now - elapsed;
        if (delta <= 0) return;
        if (delta >= 50 || samples.isEmpty()) {
            upRate = (up - lastUp) * 0.008 / delta;
            downRate = (down - lastDown) * 0.008 / delta;
            peakUp = qMax(peakUp, upRate);
            peakDown = qMax(peakDown, downRate);
            samples.append(QJsonArray{now, upRate, downRate});
        }
        elapsed = now;
        lastUp = up;
        lastDown = down;
    }

    void shutdown()
    {
        deadline.stop();
        tick.stop();
        update.stop();
        clock.invalidate();
        listener.close();
        for (Peer *p : {&client, &server}) {
            if (p->socket) {
                p->socket->disconnect(this);
                p->socket->abort();
                p->socket->deleteLater();
            }
            *p = {};
        }
        running = false;
    }

    void finish(const QString &reason = {}, bool stopped = false)
    {
        if (!running) return;
        sample();
        shutdown();
        error = reason;
        state = stopped ? "stopped" : error.isEmpty() ? "done" : "error";
        notify();
    }

    void reset()
    {
        state = "idle";
        error.clear();
        peer.clear();
        samples = {};
        elapsed = 0;
        up = down = lastUp = lastDown = 0;
        upRate = downRate = peakUp = peakDown = 0;
    }

    void beginData()
    {
        if (clock.isValid()) return;
        state = "running";
        clock.start();
        deadline.start(seconds * 1000 + 5000);
        tick.start();
        update.start();
        notify();
    }

    bool write(Peer &p, const QByteArray &data)
    {
        if (p.socket->write(data) == data.size()) return true;
        finish("无法写入测试数据");
        return false;
    }

    void pump()
    {
        if (!running || !clock.isValid()) return;
        if (clock.elapsed() >= seconds * 1000) {
            tick.stop();
            if (client.phase == Peer::Data) {
                client.phase = Peer::End;
                write(client, "E");
            }
            return;
        }
        for (Peer *p : {&client, &server}) {
            const bool upload = p == &client;
            if (p->phase != Peer::Data || direction == (upload ? "download" : "upload")) continue;
            const auto count = (queueLimit - p->socket->bytesToWrite()) / frame.size();
            for (int i = 0; i < count; ++i) {
                if (!write(*p, frame)) return;
                if (mode != "self") (upload ? up : down) += payload;
            }
        }
    }

    void read(Peer &p)
    {
        const bool receiver = &p == &server;
        auto *s = p.socket;
        while (running && s->bytesAvailable() > 0) {
            if (p.phase == Peer::Hello) {
                if (s->bytesAvailable() < (receiver ? 23 : 37)) return;
                if (receiver) {
                    const auto hello = s->read(23);
                    const int dir = quint8(hello[5]), duration = quint8(hello[6]);
                    if (!hello.startsWith("WTBN\1") || dir >= directions.size() || duration < 1 || duration > 30)
                        return finish("对端不是有效的 WaveTrace 测试客户端");
                    direction = directions.at(dir);
                    seconds = duration;
                    p.nonce = QUuid::createUuid().toRfc4122();
                    if (!write(p, QByteArray("WTOK\1") + hello.mid(7) + p.nonce)) return;
                    p.phase = Peer::Ready;
                } else {
                    const auto response = s->read(37);
                    if (!response.startsWith(QByteArray("WTOK\1") + p.nonce))
                        return finish("对端未通过 WaveTrace 测试握手");
                    if (!write(p, QByteArray("WTGO\1") + response.mid(21))) return;
                    p.phase = Peer::Data;
                    beginData();
                }
                continue;
            }
            if (p.phase == Peer::Ready) {
                if (s->bytesAvailable() < 21) return;
                if (s->read(21) != QByteArray("WTGO\1") + p.nonce)
                    return finish("对端未确认 WaveTrace 测试握手");
                p.phase = Peer::Data;
                beginData();
                continue;
            }
            if (p.remaining) {
                const qint64 n = s->skip(qMin<qint64>(p.remaining, s->bytesAvailable()));
                if (n <= 0) return finish("测试数据读取失败");
                p.remaining -= int(n);
                (receiver ? up : down) += n;
                continue;
            }
            char tag = 0;
            if (!s->getChar(&tag)) return finish("测试帧读取失败");
            if (tag == 'D' && (p.phase == Peer::Data || (!receiver && p.phase == Peer::End))
                && direction != (receiver ? "download" : "upload")) {
                p.remaining = payload;
            } else if (tag == 'E' && receiver && p.phase == Peer::Data) {
                p.phase = Peer::End;
                tick.stop();
                if (!write(p, "E")) return;
            } else if (tag == 'E' && !receiver && p.phase == Peer::End) {
                p.phase = Peer::Ack;
                if (!write(p, "A")) return;
            } else if (tag == 'A' && receiver && p.phase == Peer::End) {
                return finish();
            } else return finish("收到无效测试帧");
        }
    }

    void attach(Peer &p, QTcpSocket *socket)
    {
        p.socket = socket;
        socket->setReadBufferSize(queueLimit);
        // Refill when the transport drains instead of imposing a 4 ms ceiling on fast links.
        // Queue the callback to avoid re-entering a write. The timer still owns end-of-test checks.
        connect(socket, &QTcpSocket::bytesWritten, this, [this, socket, &p](qint64) {
            if (p.socket == socket && p.phase == Peer::Data && tick.isActive() &&
                socket->bytesToWrite() < queueLimit / 2) pump();
        }, Qt::QueuedConnection);
        connect(socket, &QTcpSocket::readyRead, this, [this, &p] { read(p); });
        connect(socket, &QTcpSocket::errorOccurred, this, [this, socket](auto code) {
            if (code != QAbstractSocket::RemoteHostClosedError)
                finish("测试连接失败 · " + socket->errorString());
        });
        connect(socket, &QTcpSocket::disconnected, this, [this, &p] {
            if (&p == &client && p.phase == Peer::Ack) finish();
            else finish("对端提前断开了连接");
        });
    }

    void accept()
    {
        auto *socket = listener.nextPendingConnection();
        if (!socket) return;
        if (!running || server.socket || !isLocalV4(socket->peerAddress())) {
            socket->abort();
            socket->deleteLater();
            return;
        }
        listener.close();
        attach(server, socket);
        state = "connecting";
        peer = socket->peerAddress().toString();
        deadline.start(5000);
        notify();
    }

public:
    explicit Bandwidth(NetworkLab &owner) : lab(owner)
    {
        listener.setProxy(QNetworkProxy::NoProxy);
        listener.setMaxPendingConnections(1);
        connect(&listener, &QTcpServer::newConnection, this, [this] { accept(); });
        deadline.setSingleShot(true);
        connect(&deadline, &QTimer::timeout, this, [this] {
            finish(state == "listening" ? "两分钟内没有测试端连接，已停止监听"
                   : state == "connecting" ? "握手超时，请确认对端已开启 WaveTrace 测试监听"
                   : "测试收尾超时，结果不完整");
        });
        tick.setTimerType(Qt::PreciseTimer);
        tick.setInterval(4);
        connect(&tick, &QTimer::timeout, this, [this] { pump(); });
        update.setInterval(250);
        connect(&update, &QTimer::timeout, this, [this] { sample(); notify(); });
        mode = "self";
        host = "127.0.0.1";
        direction = "both";
        port = 47631;
        seconds = 5;
        reset();
    }

    ~Bandwidth() override { shutdown(); }

    QString handle(const QString &action, const QJsonObject &q)
    {
        if (action == "stop") { finish({}, true); return {}; }
        if (running) return "已有测试在进行中，请先停止";
        if (action == "clear") { reset(); return {}; }
        if (action != "start") return "未知带宽测试操作";
        for (const auto *key : {"mode", "direction", "host"})
            if (q.contains(key) && !q.value(key).isString()) return "模式、方向和地址必须为单个字符串";
        const auto role = q.value("mode").toString("self");
        const auto dir = q.value("direction").toString("both");
        const int duration = number(q, "seconds", 5), targetPort = number(q, "port", 47631);
        const QString address = role == "self" ? "127.0.0.1" : q.value("host").toString("127.0.0.1").trimmed();
        const QHostAddress ip(address);
        if (role != "self" && role != "listen" && role != "client") return "请选择自测、发起或监听";
        if (!directions.contains(dir) || duration < 1 || duration > 30) return "请检查测试方向及时间（1–30 秒）";
        if (targetPort < 1 || targetPort > 65535) return "端口应为 1–65535";
        if (ip.toString() != address || !isLocalV4(ip)) return "请使用本机或局域网的 IPv4 地址";
        if (role == "listen" && !QNetworkInterface::allAddresses().contains(ip)) return "请选择本机已有的 IPv4 地址";
        reset();
        running = true;
        mode = role;
        host = address;
        direction = dir;
        seconds = duration;
        port = role == "self" ? 0 : targetPort;
        if (role != "client") {
            if (!listener.listen(ip, quint16(port))) {
                finish("监听失败 · " + listener.errorString());
                return error;
            }
            port = listener.serverPort();
            if (role == "listen") {
                state = "listening";
                deadline.start(120000);
                return {};
            }
        }
        state = "connecting";
        peer = host;
        deadline.start(5000);
        auto *socket = new QTcpSocket(this);
        socket->setProxy(QNetworkProxy::NoProxy);
        attach(client, socket);
        connect(socket, &QTcpSocket::connected, this, [this] {
            client.nonce = QUuid::createUuid().toRfc4122();
            write(client, QByteArray("WTBN\1").append(char(directions.indexOf(direction))).append(char(seconds))
                          + client.nonce);
        });
        socket->connectToHost(ip, quint16(port));
        return error;
    }

    QJsonObject status() const
    {
        return {{"state", state}, {"running", running}, {"mode", mode}, {"host", host}, {"peer", peer},
                {"port", port}, {"direction", direction}, {"seconds", seconds}, {"error", error},
                {"elapsedMs", elapsed}, {"upBytes", up}, {"downBytes", down},
                {"upMbps", upRate}, {"downMbps", downRate}, {"peakUp", peakUp}, {"peakDown", peakDown},
                {"avgUp", elapsed ? up * 0.008 / elapsed : 0}, {"avgDown", elapsed ? down * 0.008 / elapsed : 0},
                {"samples", samples}};
    }
};

// 仅接受单个主机名或规范的单播地址。系统 ping 的参数只使用已解析的 IPv4。
bool validTarget(const QString &host)
{
    if (host.isEmpty() || host.size() > 253) return false;
    const QHostAddress ip(host);
    if (!ip.isNull()) {
        if (!isUnicast(ip) || !ip.scopeId().isEmpty()) return false;
        return ip.protocol() == QAbstractSocket::IPv6Protocol || ip.toString() == host;
    }
    static const QRegularExpression dns(
        R"(^(?=.*[A-Za-z])[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?(?:\.[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?)*\.?$)");
    return dns.match(host).hasMatch();
}

class Diagnostics final : public QObject {
    NetworkLab &lab;
    QTimer deadline, next;
    QElapsedTimer clock, stage;
    QTcpSocket *socket = nullptr;
    QProcess *ping = nullptr;
    int lookup = -1, serial = 0, port = 1883;
    QString state = "idle", test = "dns", host = "localhost", target, error;
    QJsonArray addresses, pings;
    double dnsMs = -1, tcpMs = -1;
    bool running = false;
    qint64 elapsed = 0;

    void notify() { emit lab.changed("netdiag"); }

    void closePing()
    {
        if (!ping) return;
        ping->disconnect(this);
        if (ping->state() != QProcess::NotRunning) ping->kill();
        ping->deleteLater();
        ping = nullptr;
    }

    void shutdown()
    {
        ++serial;
        if (lookup >= 0) QHostInfo::abortHostLookup(lookup);
        lookup = -1;
        deadline.stop();
        next.stop();
        closePing();
        if (socket) {
            socket->disconnect(this);
            socket->abort();
            socket->deleteLater();
            socket = nullptr;
        }
        running = false;
        if (clock.isValid()) elapsed = clock.elapsed();
        clock.invalidate();
    }

    void finish(const QString &reason = {}, bool stopped = false)
    {
        if (!running) return;
        shutdown();
        error = reason;
        state = stopped ? "stopped" : reason.isEmpty() ? "done" : "error";
        notify();
    }

    void reset()
    {
        state = "idle";
        error.clear();
        addresses = {};
        pings = {};
        target.clear();
        elapsed = 0;
        dnsMs = tcpMs = -1;
    }

    void pingResult(bool success)
    {
        if (!ping) return;
        deadline.stop();
        const auto text = QString::fromLocal8Bit(ping->readAllStandardOutput());
        closePing();
        // Windows 返回“目标不可达”时退出码也可能为 0，要求出现 TTL 和有效耗时。
        static const QRegularExpression delay(R"(([=<])\s*(\d+(?:[.,]\d+)?)\s*(?:ms|毫秒))",
                                              QRegularExpression::CaseInsensitiveOption);
        const auto match = delay.match(text);
        const bool ok = success && text.contains("ttl=", Qt::CaseInsensitive) && match.hasMatch();
        pings.append(QJsonObject{{"ok", ok}, {"less", ok && match.captured(1) == "<"},
                                 {"ms", ok ? match.captured(2).replace(',', '.').toDouble() : -1}});
        if (pings.size() == 4) {
            for (const auto &result : pings)
                if (result.toObject().value("ok").toBool()) return finish();
            return finish("未收到 ICMP 回应，请检查网络或防火墙");
        }
        notify();
        next.start(500);
    }

    void sendPing()
    {
        QString program;
        QStringList args;
#ifdef Q_OS_WIN
        wchar_t path[MAX_PATH + 1];
        const auto n = GetSystemDirectoryW(path, MAX_PATH + 1);
        if (!n || n > MAX_PATH) return finish("找不到系统 ping");
        program = QString::fromWCharArray(path, int(n)) + "/PING.EXE";
        args = {"-4", "-n", "1", "-w", "1000", target};
#elif defined(Q_OS_MACOS)
        program = "/sbin/ping";
        args = {"-n", "-c", "1", "-W", "1000", target};
#else
        program = "/bin/ping";
        args = {"-n", "-c", "1", "-W", "1", target};
#endif
        ping = new QProcess(this);
        connect(ping, &QProcess::errorOccurred, this, [this](auto code) {
            if (code == QProcess::FailedToStart) finish("无法启动系统 ping，请检查系统权限");
        });
        connect(ping, &QProcess::finished, this, [this](int code, auto status) {
            pingResult(code == 0 && status == QProcess::NormalExit);
        });
        deadline.start(2000);
        ping->start(program, args, QIODevice::ReadOnly);
    }

    void resolved(const QList<QHostAddress> &ips)
    {
        deadline.stop();
        QHostAddress selected;
        for (const auto &ip : ips) {
            if (!isUnicast(ip) || addresses.contains(ip.toString())) continue;
            addresses.append(ip.toString());
            if (selected.isNull() || (selected.protocol() != QAbstractSocket::IPv4Protocol
                                      && ip.protocol() == QAbstractSocket::IPv4Protocol)) selected = ip;
            if (addresses.size() >= 64) break;
        }
        if (selected.isNull()) return finish("没有可用的单播地址");
        target = selected.toString();
        if (test == "dns") return finish();
        if (test == "ping") {
            if (selected.protocol() != QAbstractSocket::IPv4Protocol) return finish("Ping 需要 IPv4 地址");
            state = "ping";
            return sendPing();
        }
        state = "connecting";
        socket = new QTcpSocket(this);
        socket->setProxy(QNetworkProxy::NoProxy);
        connect(socket, &QTcpSocket::connected, this, [this] {
            tcpMs = stage.nsecsElapsed() / 1e6;
            finish();
        });
        connect(socket, &QTcpSocket::errorOccurred, this, [this](auto) {
            tcpMs = stage.nsecsElapsed() / 1e6;
            finish("连接失败 · " + socket->errorString());
        });
        deadline.start(5000);
        stage.start();
        socket->connectToHost(selected, quint16(port));
    }

public:
    explicit Diagnostics(NetworkLab &owner) : lab(owner)
    {
        deadline.setSingleShot(true);
        next.setSingleShot(true);
        connect(&next, &QTimer::timeout, this, [this] { sendPing(); });
        connect(&deadline, &QTimer::timeout, this, [this] {
            if (ping) return pingResult(false);
            finish(socket ? "TCP 连接超时" : "主机名解析超时");
        });
    }
    ~Diagnostics() override { shutdown(); }

    QString handle(const QString &action, const QJsonObject &q)
    {
        if (action == "stop") { finish({}, true); return {}; }
        if (running) return "已有诊断在进行中，请先停止";
        if (action == "clear") { reset(); return {}; }
        if (action != "start") return "未知诊断操作";
        if ((q.contains("test") && !q.value("test").isString()) || (q.contains("host") && !q.value("host").isString()))
            return "诊断项目和主机必须为单个字符串";
        const QString method = q.value("test").toString("dns");
        const QString name = q.value("host").toString("localhost").trimmed();
        const int p = number(q, "port", 1883);
        if (method != "dns" && method != "ping" && method != "tcp") return "请选择 DNS、Ping 或 TCP";
        if (!validTarget(name)) return "请填写单个主机名或有效 IP，不含协议、端口或路径";
        if (p < 1 || p > 65535) return "端口应为 1–65535";
        reset();
        host = name;
        test = method;
        if (test == "tcp") port = p;
        running = true;
        state = "resolving";
        clock.start();
        const QHostAddress ip(host);
        if (!ip.isNull()) resolved({ip});
        else {
            deadline.start(5000);
            lookup = QHostInfo::lookupHost(host, this, [this, id = ++serial](const QHostInfo &result) {
                if (id != serial || !running) return;
                lookup = -1;
                dnsMs = clock.nsecsElapsed() / 1e6;
                if (result.error() != QHostInfo::NoError) return finish("解析失败 · " + result.errorString());
                resolved(result.addresses());
                if (running) notify();
            });
        }
        return error;
    }

    QJsonObject status() const
    {
        return {{"running", running}, {"state", state}, {"test", test}, {"host", host}, {"port", port},
                {"target", target}, {"addresses", addresses}, {"pings", pings}, {"error", error},
                {"dnsMs", dnsMs}, {"tcpMs", tcpMs}, {"elapsedMs", clock.isValid() ? clock.elapsed() : elapsed}};
    }
};

} // namespace

struct NetworkLab::Impl {
    Bandwidth bandwidth;
    Diagnostics diagnostics;
    QJsonArray interfaces;
    explicit Impl(NetworkLab &owner) : bandwidth(owner), diagnostics(owner) {}
};

NetworkLab::NetworkLab(QObject *parent) : QObject(parent), d(std::make_unique<Impl>(*this)) {}
NetworkLab::~NetworkLab() = default;

QJsonObject NetworkLab::handle(const QJsonObject &request, bool fromCli)
{
    Q_UNUSED(fromCli)
    const auto tool = request.value("type").toString();
    const auto action = request.value("action").toString("status");
    if (tool != "bandwidth" && tool != "netdiag") return {{"ok", false}, {"error", "未知网络工具"}};
    if (action == "refresh" || d->interfaces.isEmpty()) d->interfaces = adapters();
    QString error;
    if (action != "status" && action != "refresh")
        error = tool == "bandwidth" ? d->bandwidth.handle(action, request) : d->diagnostics.handle(action, request);
    auto result = status(tool);
    if (!error.isEmpty()) {
        result.insert("ok", false);
        result.insert("error", error);
    }
    return result;
}

QJsonObject NetworkLab::status(const QString &tool) const
{
    if (tool != "bandwidth" && tool != "netdiag") return {{"ok", false}, {"error", "未知网络工具"}};
    auto result = tool == "bandwidth" ? d->bandwidth.status() : d->diagnostics.status();
    result.insert("ok", true);
    result.insert("interfaces", d->interfaces);
    return result;
}
