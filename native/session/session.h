#pragma once
#include <QtCore>
#include <thread>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <deque>

// 传输批次和解码结果共用此结构。id 在当前会话内分配，不能用设备序号替代。
struct Event {
    qint64 time = 0;
    QString dir;
    QByteArray data;
    QString note;
    quint64 id = 0;
    int traceIndex = 0; // 回放时的原始记录序号，从 1 开始，仅用于界面定位。
    bool selected = true;
    qint64 route = 0;
    QJsonObject protocol{}; // 只在录制过程中变更解析规则的首条记录携带。
};
QByteArray encodeText(const QString &s, const QString &encoding, bool *ok = nullptr);
QString decodeText(const QByteArray &b, const QString &encoding);
QString hexBytes(const QByteArray &b);
bool parseBytes(const QString &text, const QString &mode, const QString &encoding, QByteArray &result);
bool atomicWrite(const QString &file, const QByteArray &data, QString &error);
enum class CaptureFormat { Trace, Csv, Binary };
// 输入流须已打开并定位在文件头。回放和 DBC 工具共享同一套 WTR 文件头及事件校验。
bool loadCapture(QIODevice &source, CaptureFormat format, QVector<Event> &events, QJsonObject &config,
                 QString &error, int binRate = 11520);
bool loadCapture(const QString &path, QVector<Event> &events, QJsonObject &config, QString &error,
                 int binRate = 11520);
struct TraceSplit {
    qint64 bytes = 0, milliseconds = 0;
    bool enabled() const { return bytes > 0 || milliseconds > 0; }
};
// 索引保存进入块之前的状态。半帧单独存放，不能作为新收到的数据再次计数。
struct TraceSeed {
    QByteArray pending;
    QString peer;
    qint64 route = -1, rx = 0, tx = 0, frame = 0;
    QJsonObject protocol;
};
struct TraceMark {
    int position;
    qint64 time;
    QString text;
};
struct TraceBlock {
    int volume = 0, base = 0, count = 0;
    qint64 offset = 0, bytes = 0, first = 0, last = 0, high = 0;
    TraceSeed seed;
    QByteArray digest;
};
class TraceArchive {
    QString root, series;
    QVector<TraceBlock> blocks;
    QVector<Event> page;
    QVector<qint64> lengths;
    int cached = -1, total = 0;
    QString failure;
    int blockFor(int index) const;
    bool loadPage(int number);

public:
    QJsonObject config;
    QVector<TraceMark> marks;
    TraceSeed initial, tail;
    bool interrupted = false;
    int firstPosition = 1;
    qint64 firstTime = 0, lastTime = 0;
    bool open(const QString &path, QString &error, int binRate = 11520);
    int size() const { return total; }
    bool indexed() const { return !blocks.isEmpty(); }
    int volumes() const { return indexed() ? int(lengths.size()) : int(total > 0); }
    int volumeAt(int index) const;
    int volumeStart(int number) const;
    int checkpoint(int position, TraceSeed &seed) const;
    const Event *at(int index);
    int findTime(qint64 time);
    QString error() const { return failure; }
};
QByteArray traceEventLine(const Event &event);
QJsonObject traceSeedJson(const TraceSeed &seed);
// 应用线程负责 start、append、finish。写线程独占文件，finish 等待队列排空后返回错误。
class Recorder {
    struct Item {
        QByteArray raw;
        qint64 time = 0;
        TraceSeed before;
        QString mark;
    };
    std::mutex mutex;
    std::condition_variable wake;
    std::thread worker;
    std::deque<Item> queue;
    qint64 pending = 0;
    bool done = false, ready = false;
    QString error;
    CaptureFormat format = CaptureFormat::Trace;
    TraceSplit split;
    TraceSeed current;
    QJsonObject previousProtocol;
    quint64 initialId = 0;
    bool first = true, exporting = false;
    bool resume = false;
    std::atomic<int> volume{0};
    std::atomic<bool> failed{false};
    void run(QString path, QJsonObject config, bool exclusive);

public:
    ~Recorder() { finish(); }
    bool active() const { return worker.joinable(); }
    int volumeNumber() const { return active() ? volume.load() : 0; }
    bool writeFailed() const { return failed.load(); }
    QString start(const QString &path, const QJsonObject &snapshot, TraceSplit limits = {}, bool exclusive = false);
    bool append(const Event &e, const QByteArray &prefix = {}, quint64 frame = 0);
    void beginExport(const TraceSeed &state) {
        exporting = resume = true;
        current.route = state.route;
        current.peer = state.peer;
    }
    void protocolChanged(const QJsonObject &settings) { current.protocol = settings; }
    QString finish(const QByteArray &tail = {}, quint64 frame = 0);
};
class EventModel : public QAbstractTableModel {
public:
    explicit EventModel(QObject *parent = nullptr) : QAbstractTableModel(parent) {}
    int rowCount(const QModelIndex &parent = {}) const override {
        return parent.isValid() ? 0 : int(list.size());
    }
    int columnCount(const QModelIndex &parent = {}) const override { return parent.isValid() ? 0 : 4; }
    QVariant data(const QModelIndex &idx, int role) const override;
    QVariant headerData(int n, Qt::Orientation orientation, int role) const override;
    void append(const QVector<Event> &batch);
    void reset(const QVector<Event> &events = {});
    void resetData() {
        beginResetModel();
        endResetModel();
    }
    const Event &at(int i) const { return list.at(i); }
    QString mode = "HEX", encoding = "UTF-8";
    QString display(const Event &e) const;

private:
    QVector<Event> list;
};
