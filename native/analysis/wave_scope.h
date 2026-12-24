#pragma once

#include "analysis_common.h"

#include <QSet>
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
    std::optional<Sample> a, b;
    std::function<void()> change;
    std::function<void(quint64)> select;
    std::array<Stats, maxChannels> stats;
    explicit Scope(History *h);
    const History &dataSet() const;
    double right() const;
    double left() const;
    void clampEnd();
    void freeze();
    void resetView();
    void resume();
    void locate(quint64 id);
    QByteArray csv() const;
    void updateStats();
    QImage renderImage();
    void renderPlot(QPainter &p, QSize size);
};
} // namespace wavetrace::analysis
