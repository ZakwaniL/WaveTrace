#pragma once
#include <QElapsedTimer>
#include <QJsonObject>
#include <QQueue>
#include <QVector>
#include <QMap>
#include <QHash>
#include <bitset>

// Only counters and monotonic host times are kept. The meter never writes to a device.
class RateMeter {
public:
    bool active() const { return running; }
    void start(QString channel, double capacity, int deadline, QString field = {}, int bits = 16);
    void stop(const QString &reason = {});
    void bytes(bool incoming, qsizetype size);
    void frame(const QString &error, const QMap<QString,double> &values, const QString &peer);
    QJsonObject status();
private:
    void advance(double now);
    double seconds() const { return clock.nsecsElapsed() * 1e-9; }
    QString source, stopped;
    QElapsedTimer clock;
    bool running = false;
    int timeout = 1000, sequenceBits = 16;
    QString sequenceField;
    struct SequenceWindow {
        qint64 high = 0;
        // Bit 0 is the newest sequence. A zero bit within span is a recoverable gap.
        std::bitset<128> seen;
        int span = 0;
    };
    QHash<QString,SequenceWindow> sequences;
    qint64 recovered = 0;
    bool unfinished = false;
    qint64 sequenced = 0, gaps = 0, duplicates = 0, backwards = 0, ignored = 0;
    qint64 rx = 0, tx = 0, frames = 0, errors = 0, crc = 0;
    qint64 timeouts = 0, requests = 0, overlaps = 0, replies = 0;
    double capacity = 0, duration = 0, pending = -1, latencySum = 0, worst = 0;
    double peakRx = 0, peakTx = 0;
    struct Bucket { qint64 slot, rx, tx; };
    QQueue<Bucket> buckets;
    qint64 windowRx = 0, windowTx = 0;
    QVector<double> latencies;
};
