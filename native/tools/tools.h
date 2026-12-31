#pragma once

#include <QWidget>
#include <functional>

class QStackedWidget;

class ToolsPanel final : public QWidget {
    Q_OBJECT
public:
    explicit ToolsPanel(QWidget *parent = nullptr);
    // 页号与 WorkbenchUi::sections 及侧栏固定项保持一致。
    void setPage(int page);
    bool selectSubpage(int page, int tab);
    quint16 tracePort() const { return connectedTracePort; }
    void inspectBytes(const QByteArray &data);

signals:
    // 只请求填入待发送区，实际发送始终由主工作台决定。
    void prepareSend(const QByteArray &data);
    void traceData(quint16 port, const QByteArray &data);

private:
    quint16 connectedTracePort = 0;
    QStackedWidget *pages;
    std::function<void(const QByteArray &)> updateBytes;
};
