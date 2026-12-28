#pragma once

#include <QElapsedTimer>
#include <QJsonObject>
#include <functional>

class QWidget;

// 只接受已知操作；写盘字段在本类内从固定枚举和布尔状态构造。
class OperationEvents final {
public:
    explicit OperationEvents(bool temporary);
    ~OperationEvents();
    Q_DISABLE_COPY(OperationEvents)

    void webTool(const QString &tool);
    void nativeTool(int group, int tab, const QString &device);
    void request(const QJsonObject &request);
    void form(QWidget *widget, const QString &operation, bool dialog);
    void state(const QJsonObject &before, const QJsonObject &after);
    void connection(const QString &source, bool active, bool ready);
    void broker(const QString &status);
    void eda(const QString &operation, bool ok, bool canceled);
    void failure(bool communication);
    void access(const QString &mode, bool ok);
    std::function<void(bool)> cli(const QJsonObject &input);

private:
    void visit(const QString &tool);
    void record(const QString &event, QJsonObject fields = {}) const;

    QString window, current = "terminal", brokerStatus = "stopped";
    bool connected = false, ready = false;
    QElapsedTimer sends, failures, linkFailures;
};
