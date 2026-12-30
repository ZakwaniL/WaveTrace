#pragma once

#include "modbus.h"

#include <QElapsedTimer>
#include <QJsonObject>
#include <functional>
#include <map>
#include <memory>

class QTcpSocket;
class QTimer;

namespace WaveProtocol {

struct ModbusLine {
    int baud = 0;
    double bits = 0;
    double gapMs() const;
    double cycleMs(int bytes) const;
};

// 每种封装、角色、站号各自计时，避免轮询不同站点时互相覆盖。
struct StationStats {
    qint64 requests = 0, replies = 0, exceptions = 0, crc = 0, timeouts = 0, skipped = 0;
    double cycle = -1, latency = -1, theoretical = -1;
    QElapsedTimer previous;
    void request();
    void reply(double ms, bool exception, double minimum);
    QJsonObject json(int transport, int unit, bool slave) const;
};

class ModbusSlave {
public:
    ModbusSlave();
    ~ModbusSlave();
    QString start(int transport, int unit, const QString &bind, int port, const ModbusLine &line);
    void stop();
    bool running() const { return bool(session); }
    bool serial() const { return running() && link == RTU; }
    void feed(const Bytes &data);
    void clearStats();
    void clearValues();
    void setDropInterval(int n) { dropEvery = n; sinceDrop = 0; }

    // 线圈、离散输入、保持寄存器、输入寄存器。按零基地址索引，独立于主站上一次应答。
    QVector<quint16> banks[4];
    QMap<int, StationStats> stats;
    std::function<bool(const Bytes &)> serialWrite;
    int delayMs = 0, dropEvery = 0, clients = 0, pending = 0;
    QString last;
    bool dirty = false;

private:
    std::unique_ptr<QObject> session;
    QTimer *silence = nullptr;
    QTimer *dispatch = nullptr;
    QElapsedTimer clock;
    qint64 serialReady = 0;
    std::multimap<qint64, std::function<void()>> scheduled;
    ModbusLine line;
    int link = TCP, station = 1, sinceDrop = 0;
    quint64 generation = 0;
    Bytes buffer;
    void attach(QTcpSocket *socket);
    void request(const Bytes &adu, QTcpSocket *socket);
    Bytes execute(const Bytes &pdu);
};
} // namespace WaveProtocol
