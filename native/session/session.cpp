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
static QByteArray line(const QJsonObject &o) {
    return QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n';
}
QString Recorder::start(const QString &path, const QJsonObject &snapshot) {
    finish();
    format = captureFormat(path);
    QByteArray header;
    if (format == CaptureFormat::Trace)
        header = line({{"format", WaveTraceRelease::recordingFormat}, {"config", snapshot}});
    if (format == CaptureFormat::Csv)
        header = QByteArray(csvHeader) + "\r\n";
    QFile test(path);
    if (!test.open(QIODevice::WriteOnly))
        return test.errorString();
    test.close();
    error.clear();
    done = false;
    pending = 0;
    queue.clear();
    worker = std::thread(&Recorder::run, this, path, header);
    return {};
}
bool Recorder::append(const Event &e) {
    if (!active())
        return false;
    QByteArray b;
    if (format == CaptureFormat::Trace)
        b = line({{"t", e.time},
                  {"dir", e.dir},
                  {"data", QString::fromLatin1(e.data.toBase64())},
                  {"selected",e.selected},{"route",e.route},{"note", e.note}});
    else if (format == CaptureFormat::Csv && (e.dir == "RX" || e.dir == "TX"))
        b = QByteArray::number(e.time) + "," + e.dir.toLatin1() + "," + QByteArray::number(e.data.size()) +
            "," + e.data.toHex(' ').toUpper() + "\r\n";
    else if (format == CaptureFormat::Binary && e.dir == "RX")
        b = e.data;
    std::lock_guard lock(mutex);
    if (!error.isEmpty())
        return false;
    if (b.isEmpty())
        return true;
    if (pending + b.size() > 16 * 1024 * 1024) {
        error = "写入队列已满，录制已中断，后续记录缺失";
        if (format == CaptureFormat::Trace)
            queue.push_back(line({{"t", e.time}, {"dir", "GAP"}, {"note", error}}));
        return false;
    }
    pending += b.size();
    queue.push_back(std::move(b));
    wake.notify_one();
    return true;
}
void Recorder::run(QString path, QByteArray header) {
    QFile f(path);
    auto fail = [&] {
        std::lock_guard lock(mutex);
        error = f.errorString();
    };
    if (!f.open(QIODevice::WriteOnly) || f.write(header) != header.size()) {
        fail();
        return;
    }
    QElapsedTimer clock;
    clock.start();
    for (;;) {
        std::unique_lock lock(mutex);
        wake.wait_for(lock, std::chrono::milliseconds(400), [this] { return done || !queue.empty(); });
        if (done && queue.empty())
            break;
        std::deque<QByteArray> local;
        // 在锁内交换队列，然后释放锁再访问磁盘，避免阻塞生产者。
        queue.swap(local);
        pending = 0;
        lock.unlock();
        for (const auto &b : local)
            if (f.write(b) != b.size()) {
                fail();
                return;
            }
        if (clock.elapsed() > 350) {
            if (!f.flush()) {
                fail();
                return;
            }
            clock.restart();
        }
    }
    if (!f.flush())
        fail();
}
QString Recorder::finish() {
    if (active()) {
        {
            std::lock_guard lock(mutex);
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
                if (!o["t"].isDouble())
                    return bad();
                e.dir = o["dir"].toString();
                e.time = o["t"].toInteger();
                e.note = o["note"].toString();
                e.selected = o["selected"].toBool(true);
                e.route = o["route"].toInteger();
                auto b = QByteArray::fromBase64Encoding(o["data"].toString().toLatin1(),
                                                        QByteArray::AbortOnBase64DecodingErrors);
                if (!b || e.dir.isEmpty())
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
