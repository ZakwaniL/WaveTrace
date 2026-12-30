#pragma once

#include "analysis_common.h"

#include <QSet>
#include <QJsonArray>
#include <QJsonObject>
#include <optional>

namespace wavetrace::analysis {
// 横坐标在内部始终使用毫秒，只有工具栏和刻度显示秒。
struct Scope : QWidget {
    History *live;
    History frozen;
    bool paused = false, manual = false;
    double seconds = 10, span = 10000, end = 0, yLow = -1, yHigh = 1;
    QSet<QString> hidden{"Seq"};
    QVector<QPointF> comparison;
    QString comparisonName;
    QString metricChannel;
    std::optional<Sample> a, b;
    struct Link {
        quint64 id, batch, anchor;
        qint64 hostMs;
        double ms;
        QString note;
        QByteArray bytes;
        qsizetype size;
        QJsonObject describe(bool payload = false) const;
    };
    struct Capture {
        double start, end;
        Sample trigger;
        bool limited;
        Link link;
    };
    struct Saved {
        Capture info;
        History data;
    };
    std::deque<Saved> captures;
    std::deque<Link> faults;
    qsizetype archivedSamples = 0;
    std::optional<Capture> capture;
    // 定位捕获窗口外的报文时单独冻结浏览副本，保留单次触发原始数据。
    std::optional<History> browsing;
    bool viewingCapture() const { return capture && !browsing; }
    std::function<void()> change;
    std::function<void(quint64)> select;
    std::function<void(quint64)> inspect;
    std::array<Stats, maxChannels> stats;
    explicit Scope(History *h);
    const History &dataSet() const;
    double right() const;
    double left() const;
    void clampEnd();
    void freeze();
    void freezeTrigger(double start, double stop, const Sample &trigger, bool limited, Link link, bool repeat);
    void clearCaptures();
    bool openCapture(quint64 frame);
    QJsonArray historyItems() const;
    QJsonObject details(quint64 frame, bool payload = false) const;
    void resetView();
    void returnToCapture();
    void resume();
    bool locate(quint64 id);
    QByteArray csv() const;
    void updateStats();
    QJsonObject measurement(int channel) const;
    QImage renderImage();
    void renderPlot(QPainter &p, QSize size);
};
} // namespace wavetrace::analysis
