#include "rate_meter.h"
#include <QJsonArray>
#include <algorithm>
#include <cmath>
#include <utility>

void RateMeter::start(QString channel, double bytesPerSecond, int deadline, QString field, int bits) {
    *this = RateMeter{};
    source = channel;
    capacity = bytesPerSecond;
    timeout = deadline;
    sequenceField = field;
    sequenceBits = bits;
    running = true;
    clock.start();
}

void RateMeter::advance(double now) {
    duration = now;
    if (pending >= 0 && (now - pending) * 1000 >= timeout) {
        ++timeouts;
        pending = -1;
    }
    const auto slot = qint64(now * 100);
    while (!buckets.isEmpty() && buckets.head().slot <= slot - 100) {
        auto b = buckets.dequeue();
        windowRx -= b.rx;
        windowTx -= b.tx;
    }
}

void RateMeter::stop(const QString &reason) {
    if (!running) return;
    advance(seconds());
    unfinished = pending >= 0;
    pending = -1;
    stopped = reason;
    running = false;
}

void RateMeter::bytes(bool incoming, qsizetype size) {
    if (!running || size <= 0) return;
    const auto now = seconds();
    advance(now);
    const auto slot = qint64(now * 100);
    if (buckets.isEmpty() || buckets.back().slot != slot)
        buckets.enqueue({slot, 0, 0});
    if (incoming) {
        rx += size;
        buckets.back().rx += size;
        windowRx += size;
        peakRx = std::max(peakRx, double(windowRx));
        if (pending >= 0) {
            const double ms = (now - pending) * 1000;
            pending = -1;
            if (latencies.size() < 2048) latencies.append(ms);
            else latencies[replies % 2048] = ms;
            ++replies;
            latencySum += ms;
            worst = std::max(worst, ms);
        }
    } else {
        tx += size;
        buckets.back().tx += size;
        windowTx += size;
        peakTx = std::max(peakTx, double(windowTx));
        if (pending >= 0) ++overlaps;
        ++requests;
        pending = now;
    }
}

void RateMeter::frame(const QString &error, const QMap<QString,double> &values, const QString &peer) {
    if (!running) return;
    if (error.isEmpty()) ++frames;
    else {
        ++errors;
        if (error.contains("CRC", Qt::CaseInsensitive)) ++crc;
        return;
    }
    if (sequenceField.isEmpty()) return;
    const auto value = values.value(sequenceField,-1);
    const qint64 modulo = qint64(1) << sequenceBits;
    const auto key = source == "mqtt" ? peer : QString();
    if (!std::isfinite(value) || value < 0 || value >= modulo || value != std::floor(value) ||
        (sequences.size() >= 256 && !sequences.contains(key))) {
        ++ignored;
        return;
    }
    const auto seq = qint64(value);
    auto &window = sequences[key];
    if (!window.span) {
        window.span = 1;
    } else {
        const qint64 delta = (seq - window.high + modulo) % modulo;
        if (!delta) { ++duplicates; return; }
        if (delta >= modulo / 2) {
            // A late frame can fill an existing hole, but must never move the high-water mark.
            const auto back = modulo - delta;
            if (back >= window.span) { ++backwards; return; }
            if (window.seen.test(back)) { ++duplicates; return; }
            window.seen.set(back);
            ++backwards;
            ++recovered;
            ++sequenced;
            --gaps;
            return;
        }
        gaps += delta - 1;
        window.seen <<= delta;
        window.span = int(std::min<qint64>(window.seen.size(), window.span + delta));
    }
    window.high = seq;
    window.seen.set(0);
    ++sequenced;
}

QJsonObject RateMeter::status() {
    if (running) advance(seconds());
    auto sorted = latencies;
    std::sort(sorted.begin(), sorted.end());
    const auto quantile = [&](double p) -> QJsonValue {
        if (sorted.isEmpty()) return QJsonValue::Null;
        return sorted[int(std::ceil(p * sorted.size())) - 1];
    };
    const double elapsed = std::max(.001, duration);
    const double rxMean = rx / elapsed, txMean = tx / elapsed;
    qint64 tentative = 0;
    if (running)
        for (const auto &w : std::as_const(sequences))
            tentative += w.span - int(w.seen.count());
    return {{"ok",true},{"running",running},{"source",source},{"reason",stopped},
            {"seconds",duration},{"rx",rx},{"tx",tx},{"rxBps",windowRx},{"txBps",windowTx},
            {"avgRxBps",rxMean},{"avgTxBps",txMean},{"peakRxBps",peakRx},{"peakTxBps",peakTx},
            {"capacity",capacity},{"utilization",capacity > 0 ? QJsonValue(100*(rxMean+txMean)/capacity) : QJsonValue::Null},
            {"frames",frames},{"errors",errors},{"crcErrors",crc},{"frameRate",frames / elapsed},
            {"sequenceField",sequenceField},{"sequenceBits",sequenceBits},{"sequenced",sequenced},
            {"gaps",gaps},{"duplicates",duplicates},{"backwards",backwards},{"ignored",ignored},
            {"recovered",recovered},{"tentativeGaps",tentative},{"unfinished",unfinished},
            {"gapPercent",sequenced > sequences.size() ? QJsonValue(100.*gaps/(sequenced+gaps)) : QJsonValue::Null},
            {"requests",requests},{"replies",replies},{"overlaps",overlaps},{"timeouts",timeouts},
            {"pending",pending>=0},{"timeoutMs",timeout},{"p50Ms",quantile(.5)},{"p95Ms",quantile(.95)},
            {"meanMs", replies ? QJsonValue(latencySum / replies) : QJsonValue::Null},
            {"maxMs", replies ? QJsonValue(worst) : QJsonValue::Null}};
}
