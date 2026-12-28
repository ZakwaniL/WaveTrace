#pragma once

#include <QWidget>
#include <functional>

class QStackedWidget;

class ToolsPanel final : public QWidget {
    Q_OBJECT
public:
    explicit ToolsPanel(QWidget *parent = nullptr);
    // 页号由主工作台约定，依次为字节、硬件、点阵、固件、调试与总线。
    void setPage(int page);
    void inspectBytes(const QByteArray &data);

signals:
    // 只请求填入待发送区，实际发送始终由主工作台决定。
    void prepareSend(const QByteArray &data);
    void traceData(quint16 port, const QByteArray &data);

private:
    QStackedWidget *pages;
    std::function<void(const QByteArray &)> updateBytes;
};
