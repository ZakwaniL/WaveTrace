#include "session.h"
#include "release.h"

namespace {
constexpr auto csvHeader = "unix_ms,direction,bytes,hex";
// One record can fill the entire write queue. QIODevice reserves one extra byte.
constexpr int maxLineBytes = 16 * 1024 * 1024 + 2;

CaptureFormat captureFormat(const QString &path) {
    if (path.endsWith(".bin", Qt::CaseInsensitive))
        return CaptureFormat::Binary;
    if (path.endsWith(".csv", Qt::CaseInsensitive))
        return CaptureFormat::Csv;
    return CaptureFormat::Trace;
}
} // namespace

bool atomicWrite(const QString &path, const QByteArray &data, QString &error) {
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
        error = f.errorString();
        return false;
    }
    return true;
}
QByteArray traceEventLine(const Event &e) {
    QJsonObject obj{{"t",e.time}, {"dir",e.dir}, {"data",QString::fromLatin1(e.data.toBase64())},
                    {"selected",e.selected},{"route",e.route},{"note",e.note}};
    if (!e.protocol.isEmpty())
        obj["protocol"] = e.protocol;
    return QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n';
}

QString Recorder::start(const QString &path, const QJsonObject &snapshot, TraceSplit limits, bool exclusive) {
    finish();
    format = captureFormat(path);
    split = format == CaptureFormat::Trace ? limits : TraceSplit{};
    if (QFileInfo(path).isSymLink() || (format == CaptureFormat::Trace &&
        (QFileInfo::exists(path + ".idx") || QFileInfo(path + ".idx").isSymLink())))
        return "目标为链接或已有录制索引，请更换文件名";
    error.clear();
    done = ready = false;
    pending = 0;
    volume = 0;
    failed = false;
    queue.clear();
    first = true;
    exporting = false;
    current = {};
    const auto seed = snapshot.value("resume").toObject();
    resume = !seed.isEmpty();
    current.peer = seed["peer"].toString();
    current.route = seed["route"].toInteger(-1);
    current.protocol = snapshot.value("protocol").toObject();
    previousProtocol = current.protocol;
    worker = std::thread(&Recorder::run, this, path, snapshot, exclusive || split.enabled());
    std::unique_lock lock(mutex);
    wake.wait(lock, [this] { return ready; });
    const auto result = error;
    lock.unlock();
    if (!result.isEmpty())
        finish();
    return result;
}

bool Recorder::append(const Event &e, const QByteArray &prefix, quint64 frame) {
    if (!active())
        return false;
    Item item;
    item.time = e.time;
    if (format == CaptureFormat::Trace) {
        Event row = e;
        if (previousProtocol != current.protocol) {
            previousProtocol = current.protocol;
            row.protocol = current.protocol;
        }
        item.raw = traceEventLine(row);
        if (split.enabled()) {
            if (first) {
                initialId = frame;
                if (!resume) {
                    current.peer = e.note;
                    current.route = e.route;
                }
                first = false;
            }
            current.frame = frame >= initialId ? qint64(frame - initialId) : 0;
            item.before = current;
            item.before.pending = prefix;
            if (e.dir == "MARK" || e.dir == "GAP")
                item.mark = e.note.left(256);
            if (e.dir == "TX") current.tx += e.data.size();
            if (e.dir == "RX") {
                current.rx += e.data.size();
                if (e.selected) {
                    current.peer = e.note;
                    current.route = e.route;
                }
            }
        }
    } else if (format == CaptureFormat::Csv && (e.dir == "RX" || e.dir == "TX")) {
        item.raw = QByteArray::number(e.time) + "," + e.dir.toLatin1() + "," + QByteArray::number(e.data.size()) +
                   "," + e.data.toHex(' ').toUpper() + "\r\n";
    } else if (format == CaptureFormat::Binary && e.dir == "RX") {
        item.raw = e.data;
    }
    std::unique_lock lock(mutex);
    const qint64 cost = item.raw.size() + item.before.pending.size() + qint64(sizeof(Item));
    constexpr int ceiling = 16 * 1024 * 1024;
    if (exporting && cost <= ceiling)
        wake.wait(lock, [&] { return pending + cost <= ceiling || !error.isEmpty(); });
    if (!error.isEmpty())
        return false;
    if (item.raw.isEmpty())
        return true;
    if (pending + cost > ceiling) {
        error = "写入队列已满，录制已中断，后续记录缺失";
        if (format == CaptureFormat::Trace) {
            item.raw = traceEventLine({e.time, "GAP", {}, error});
            item.mark = error;
            queue.push_back(std::move(item));
        }
        return false;
    }
    pending += cost;
    queue.push_back(std::move(item));
    wake.notify_one();
    return true;
}
QString Recorder::finish(const QByteArray &tail, quint64 frame) {
    if (active()) {
        {
            std::lock_guard lock(mutex);
            current.pending = tail;
            if (frame >= initialId && !first)
                current.frame = qint64(frame - initialId);
            done = true;
        }
        wake.notify_one();
        worker.join();
    }
    return error;
}
// WTR 与收发 CSV 保留文件顺序，不依赖时间戳唯一。BIN 仅能按指定速率生成相对时序。
bool loadCapture(QIODevice &f, CaptureFormat format, QVector<Event> &events, QJsonObject &config,
                 QString &error, int rate) {
    events.clear();
    config = {};
    error.clear();
    if (!f.isReadable()) {
        error = f.errorString();
        return false;
    }
    if (f.size() > 256 * 1024 * 1024) {
        error = "单次载入上限 256 MiB，请先拆分录制";
        return false;
    }
    int number = 0;
    auto bad = [&] {
        error = QString("第 %1 行无效。请使用原始收发 CSV、接收 BIN 或 WaveTrace 录制").arg(number);
        return false;
    };
    // 文件头独立处理，首行为空、直接以事件开头或伪装成 CSV 均不得跳过版本校验。
    if (format != CaptureFormat::Binary) {
        ++number;
        auto header = f.readLine(maxLineBytes).trimmed();
        if (header.startsWith("\xef\xbb\xbf"))
            header = header.mid(3).trimmed();
        if (format == CaptureFormat::Csv) {
            if (header != csvHeader)
                return bad();
        } else {
            const auto obj = QJsonDocument::fromJson(header).object();
            if (obj["format"] != WaveTraceRelease::recordingFormat) {
                error = QString("WTR 文件头缺少有效的格式标识或版本不受支持。仅支持 %1。")
                            .arg(WaveTraceRelease::recordingFormat);
                return false;
            }
            config = obj["config"].toObject();
        }
    }
    while (!f.atEnd()) {
        ++number;
        Event e;
        if (events.size() >= 1500000) {
            error = "超过 150 万条事件，请分段载入";
            return false;
        }
        if (format == CaptureFormat::Binary) {
            e.time = 1000 * f.pos() / qMax(rate, 1);
            e.data = f.read(qBound(1, rate / 50, 4096));
            e.dir = "RX";
            e.note = "模拟时序";
            if (e.data.isEmpty())
                return bad();
        } else {
            const auto raw = f.readLine(maxLineBytes).trimmed();
            if (raw.isEmpty())
                continue;
            if (format == CaptureFormat::Csv) {
                auto cols = raw.split(',');
                bool ok;
                if (cols.size() != 4)
                    return bad();
                e.time = cols[0].toLongLong(&ok);
                e.dir = QString::fromLatin1(cols[1]);
                if (!ok || (e.dir != "RX" && e.dir != "TX") ||
                    (!cols[3].isEmpty() && !parseBytes(cols[3], "HEX", "", e.data)))
                    return bad();
                if (cols[2].toLongLong(&ok) != e.data.size() || !ok)
                    return bad();
            } else {
                auto o = QJsonDocument::fromJson(raw).object();
                e.dir = o["dir"].toString();
                // 空载荷可合法表示零字节报文或标记，缺少字段、错误类型不能静默转成空包。
                if (!o["data"].isString() || (e.dir != "RX" && e.dir != "TX" && e.dir != "MARK" &&
                                              e.dir != "GAP" && e.dir != "ERR"))
                    return bad();
                e.time = o["t"].toInteger(-1);
                e.note = o["note"].toString();
                e.selected = o["selected"].toBool(true);
                e.route = o["route"].toInteger();
                e.protocol = o["protocol"].toObject();
                auto b = QByteArray::fromBase64Encoding(o["data"].toString().toLatin1(),
                                                        QByteArray::AbortOnBase64DecodingErrors);
                if (!b)
                    return bad();
                e.data = b.decoded;
            }
        }
        if (e.time < 0 || e.time > 253402300799999LL)
            return bad();
        events.push_back(std::move(e));
    }
    if (events.isEmpty()) {
        error = "录制文件中没有数据";
        return false;
    }
    return true;
}

bool loadCapture(const QString &path, QVector<Event> &events, QJsonObject &config, QString &error, int rate) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        events.clear();
        config = {};
        error = f.errorString();
        return false;
    }
    return loadCapture(f, captureFormat(path), events, config, error, rate);
}
