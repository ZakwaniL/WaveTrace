#pragma once

#include <QJsonArray>
#include <QJsonObject>

class QWidget;

namespace WebCanvas {
// 私有控件通过此接口暴露绘图数据。命令仅接收坐标与控件专属操作，不转发原生事件。
struct Source {
    virtual ~Source() = default;
    virtual QJsonObject plotData() const = 0;
    virtual bool plotAction(const QJsonObject &) { return false; }
};

QJsonObject describe(QWidget *widget);
bool apply(QWidget *widget, const QJsonObject &action);
QJsonArray trend(const QVector<double> &values);
} // namespace WebCanvas
