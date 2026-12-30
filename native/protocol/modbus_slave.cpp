#include "modbus_slave.h"

#include <QHostAddress>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <cmath>

namespace WaveProtocol {
double ModbusLine::gapMs() const {
    return baud > 19200 ? 1.75 : baud > 0 ? bits * 3500 / baud : 0;
}
double ModbusLine::cycleMs(int bytes) const {
    return baud > 0 && bits > 0 ? bytes * bits * 1000 / baud + 2 * gapMs() : -1;
}

void StationStats::request() {
    cycle = previous.isValid() ? previous.nsecsElapsed() / 1e6 : -1;
    previous.start();
    ++requests;
}
void StationStats::reply(double ms, bool exception, double minimum) {
    ++replies;
    if (exception) ++exceptions;
    latency = ms;
    theoretical = minimum;
}
QJsonObject StationStats::json(int transport, int unit, bool slave) const {
    auto ms = [](double n) { return n < 0 ? QJsonValue(QJsonValue::Null) : QJsonValue(n); };
    return {{"role", slave ? "slave" : "master"}, {"transport", mbModes[transport].mid(7)},
            {"unit", unit}, {"requests", requests}, {"replies", replies}, {"exceptions", exceptions},
            {"crcErrors", crc}, {"timeouts", timeouts}, {"skipped", skipped},
            {"cycleMs", ms(cycle)}, {"responseMs", ms(latency)}, {"minimumCycleMs", ms(theoretical)}};
}

ModbusSlave::ModbusSlave() = default;
ModbusSlave::~ModbusSlave() = default;

void ModbusSlave::clearValues() {
    for (auto &bank : banks) bank.clear();
    dirty = true;
}
void ModbusSlave::clearStats() {
    stats.clear();
    ++generation;
    dirty = true;
}
void ModbusSlave::stop() {
    session.reset(); // 销毁所有连接和依附在本次会话的延时任务。
    scheduled.clear();
    serialReady = 0;
    dispatch = nullptr;
    ++generation;
    buffer.clear();
    pending = clients = sinceDrop = 0;
    silence = nullptr;
    dirty = true;
}

QString ModbusSlave::start(int transport, int unit, const QString &bind, int port, const ModbusLine &config) {
    if (running()) return "从站正在运行";
    if ((transport != TCP && transport != RTU) || unit < (transport == RTU ? 1 : 0) ||
        unit > (transport == RTU ? 247 : 255))
        return "从站封装或站号无效";
    auto context = std::make_unique<QObject>();
    if (transport == TCP) {
        auto *listener = new QTcpServer(context.get());
        if (port < 1 || port > 65535 || (bind != "127.0.0.1" && bind != "0.0.0.0"))
            return "监听地址或端口无效";
        if (!listener->listen(QHostAddress(bind), quint16(port)))
            return "监听失败 · " + listener->errorString();
        QObject::connect(listener, &QTcpServer::newConnection, context.get(), [this, listener] {
            while (auto *peer = listener->nextPendingConnection()) {
                if (clients >= 16) {
                    peer->abort();
                    peer->deleteLater();
                } else {
                    attach(peer);
                }
            }
        });
    } else {
        if (!serialWrite || config.baud <= 0 || config.bits <= 0)
            return "请先在终端连接串口";
        silence = new QTimer(context.get());
        silence->setSingleShot(true);
        silence->setTimerType(Qt::PreciseTimer);
        silence->setInterval(qMax(3, int(std::ceil(config.gapMs()))));
        QObject::connect(silence, &QTimer::timeout, context.get(), [this] {
            // 非标准功能码和不完整报文在静默间隔后统一收尾，绝不拼到下一条报文。
            if (buffer.size() >= 4 && buffer.size() <= 256) request(buffer, nullptr);
            buffer.clear();
        });
    }
    session = std::move(context);
    clock.start();
    // 同时到期的独立 Qt 定时器没有先后保证。用有序队列保持同一到期时刻的入队顺序。
    dispatch = new QTimer(session.get());
    dispatch->setSingleShot(true);
    dispatch->setTimerType(Qt::PreciseTimer);
    QObject::connect(dispatch, &QTimer::timeout, session.get(), [this] {
        while (!scheduled.empty()) {
            auto first = scheduled.begin();
            const qint64 left = qMax(first->first, serialReady) - clock.elapsed();
            if (left > 0) {
                dispatch->start(int(left));
                break;
            }
            auto callback = std::move(first->second);
            scheduled.erase(first);
            callback();
        }
    });
    link = transport;
    station = unit;
    line = config;
    stats[link * 256 + station].previous.invalidate();
    last = "等待主站请求";
    dirty = true;
    return {};
}

void ModbusSlave::attach(QTcpSocket *socket) {
    ++clients;
    dirty = true;
    socket->setReadBufferSize(32768);
    socket->setSocketOption(QAbstractSocket::LowDelayOption, 1);
    QObject::connect(socket, &QTcpSocket::disconnected, session.get(), [this, socket] {
        --clients;
        dirty = true;
        socket->deleteLater();
    });
    auto receive = [this, socket] {
        // MBAP 的长度包括站号和 PDU。只从当前客户端取一条完整请求，保留粘包余量。
        while (socket->bytesAvailable() >= 6) {
            const auto head = socket->peek(6);
            if (head.size() < 6) return;
            const int bytes = word(head, 4);
            if (word(head, 2) || bytes < 2 || bytes > 254 || pending >= 128) {
                socket->abort();
                return;
            }
            if (socket->bytesAvailable() < bytes + 6) return;
            request(socket->read(bytes + 6), socket);
        }
    };
    QObject::connect(socket, &QTcpSocket::readyRead, session.get(), receive);
    receive();
}

void ModbusSlave::feed(const Bytes &data) {
    if (!serial() || data.isEmpty()) return;
    silence->stop();
    // 从站只解析请求。以请求长度为准，不能把写多个寄存器前 8 字节当作应答。
    for (char ch : data) {
        buffer.append(ch);
        if (buffer.size() < 4) continue;
        const int fc = byte(buffer, 1);
        int n = 0;
        if (fc >= 1 && fc <= 6) n = 8;
        else if (fc == 7 || fc == 11 || fc == 12 || fc == 17) n = 4;
        else if ((fc == 15 || fc == 16) && buffer.size() >= 7) n = 9 + byte(buffer, 6);
        else if (fc == 22) n = 10;
        else if (fc == 23 && buffer.size() >= 11) n = 13 + byte(buffer, 10);
        if (buffer.size() == n || buffer.size() >= 256) {
            request(buffer, nullptr);
            buffer.clear();
        }
    }
    if (!buffer.isEmpty()) silence->start();
}

void ModbusSlave::request(const Bytes &adu, QTcpSocket *socket) {
    const int unit = byte(adu, socket ? 6 : 0);
    const bool broadcast = !socket && unit == 0;
    if (!broadcast && unit != station) return;
    auto &count = stats[link * 256 + station];
    dirty = true;
    if (!socket && adu.right(2) != crc16(adu.chopped(2))) {
        ++count.crc;
        last = "CRC 错误 · 已忽略请求";
        return;
    }
    const auto pdu = socket ? adu.mid(7) : adu.mid(1, adu.size() - 3);
    const int fc = byte(pdu, 0);
    if (!fc || fc >= 128) return;
    if (broadcast && fc != 5 && fc != 6 && fc != 15 && fc != 16 && fc != 22) return;
    count.request();
    const QString prefix = "功能 " + hnum(fc) + " · ";
    if (pending >= 128 || (!broadcast && dropEvery && ++sinceDrop >= dropEvery)) {
        sinceDrop = 0;
        ++count.skipped;
        last = prefix + "未执行，已丢弃";
        return;
    }
    auto result = execute(pdu);
    const bool exception = byte(result, 0) >= 128;
    if (broadcast) {
        last = prefix + (exception ? "广播请求无效" : "广播写入成功，无应答");
        return;
    }
    const auto response = wrap(result, link, unit, socket ? word(adu, 0) : 0);
    const double minimum = socket ? -1 : line.cycleMs(int(adu.size() + response.size()));
    QElapsedTimer timer;
    timer.start();
    ++pending;
    const auto epoch = generation;
    const QPointer<QTcpSocket> peer(socket);
    auto send = [this, peer, response, timer, exception, minimum, prefix, epoch] {
        --pending;
        const bool ok = link == TCP
            ? peer && peer->state() == QAbstractSocket::ConnectedState && peer->bytesToWrite() < 65536 &&
                  peer->write(response) == response.size()
            : serialWrite(response);
        // 清空统计不取消已排队的响应，也不能跳过上一帧的发送时间和静默间隔。
        if (ok && serial())
            serialReady = clock.elapsed() + qint64(std::ceil(response.size() * line.bits * 1000 / line.baud + line.gapMs()));
        if (epoch != generation) return;
        dirty = true;
        auto &row = stats[link * 256 + station];
        if (ok) {
            row.reply(timer.nsecsElapsed() / 1e6, exception, minimum);
            last = prefix + (exception ? "异常应答" : "已应答") + QString(" · %1 ms").arg(row.latency, 0, 'f', 2);
        } else {
            ++row.skipped;
            last = prefix + "应答未发送";
        }
    };
    // RTU 至少等待一个帧间隔。接收回调中不直接写串口，防止同步触发嵌套发送。
    const int pause = socket ? delayMs : qMax(delayMs, int(std::ceil(line.gapMs())));
    auto due = clock.elapsed() + pause;
    if (!socket && !scheduled.empty()) due = qMax(due, scheduled.rbegin()->first);
    auto it = scheduled.emplace(due, std::move(send));
    if (it == scheduled.begin()) dispatch->start(pause);
}

// 执行前校验全部地址与数量。0x17 先写再读，重叠区域返回写入后的值。
Bytes ModbusSlave::execute(const Bytes &p) {
    const int fc = byte(p, 0);
    auto exception = [fc](int code) { return Bytes(1, char(fc | 0x80)) + char(code); };
    const bool read = fc >= 1 && fc <= 4;
    const bool single = fc == 5 || fc == 6;
    const bool multi = fc == 15 || fc == 16 || fc == 23;
    if (!read && !single && !multi && fc != 22) return exception(1);
    if (multi ? p.size() < (fc == 23 ? 11 : 7) : p.size() != (fc == 22 ? 7 : 5)) return exception(3);
    auto store = [this](int bank, int address, int value) {
        if (banks[bank].size() <= address) banks[bank].resize(65536);
        banks[bank][address] = quint16(value);
    };
    const int first = word(p, 1);
    const int qty = word(p, 3);
    if (read || fc == 23) {
        if (qty < 1 || qty > (fc <= 2 ? 2000 : 125)) return exception(3);
        if (first + qty > 65536) return exception(2);
    }
    if (single) {
        if (fc == 5 && qty != 0 && qty != 0xff00) return exception(3);
        store(fc == 5 ? 0 : 2, first, fc == 5 ? int(qty != 0) : qty);
        return p;
    }
    if (fc == 22) {
        const int old = banks[2].value(first);
        store(2, first, (old & qty) | (word(p, 5) & ~qty));
        return p;
    }
    if (multi) {
        const int from = fc == 23 ? 10 : 6;
        const int address = word(p, from - 5), count = word(p, from - 3);
        const int size = fc == 15 ? (count + 7) / 8 : count * 2;
        if (count < 1 || count > (fc == 15 ? 1968 : fc == 16 ? 123 : 121) ||
            byte(p, from - 1) != size || from + size != p.size())
            return exception(3);
        if (address + count > 65536) return exception(2);
        for (int i = 0; i < count; ++i) {
            const int value = fc == 15 ? ((byte(p, from + i / 8) >> (i % 8)) & 1) : word(p, from + 2 * i);
            store(fc == 15 ? 0 : 2, address + i, value);
        }
        if (fc != 23) return p.left(5);
    }
    const auto &bank = banks[fc == 23 ? 2 : fc - 1];
    const int size = fc <= 2 ? (qty + 7) / 8 : qty * 2;
    Bytes result(2 + size, 0);
    result[0] = char(fc);
    result[1] = char(size);
    for (int i = 0; i < qty; ++i) {
        const int value = bank.value(first + i);
        if (fc <= 2) {
            const int pos = 2 + i / 8;
            result[pos] = char(byte(result, pos) | (value << (i % 8)));
        } else {
            result[2 + 2 * i] = char(value >> 8);
            result[3 + 2 * i] = char(value & 255);
        }
    }
    return result;
}
} // namespace WaveProtocol
