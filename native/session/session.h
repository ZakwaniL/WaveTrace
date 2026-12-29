#pragma once
#include <QtCore>
#include <thread>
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
// 应用线程负责 start、append、finish。写线程独占文件，finish 等待队列排空后返回错误。
class Recorder {
    std::mutex mutex;
    std::condition_variable wake;
    std::thread worker;
    std::deque<QByteArray> queue;
    qint64 pending = 0;
    bool done = false;
    QString error;
    CaptureFormat format = CaptureFormat::Trace;
    void run(QString path, QByteArray header);

public:
    ~Recorder() { finish(); }
    bool active() const { return worker.joinable(); }
    QString start(const QString &path, const QJsonObject &snapshot);
    bool append(const Event &e);
    QString finish();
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
