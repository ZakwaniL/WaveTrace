#pragma once
#include <QWidget>
#include <QJsonObject>
#include <QMap>
#include <memory>

// 测试步骤只能请求发送。设备连接、回放隔离和最终写入由工作台统一控制。
class AutomationPanel : public QWidget {
    Q_OBJECT
public:
    explicit AutomationPanel(QWidget *parent = nullptr);
    ~AutomationPanel() override;
    // 字节流允许跨读取匹配，消息传输则每条独立匹配。
    void feed(const QByteArray &raw, bool messageBoundary = false);
    void sample(const QMap<QString, double> &fields);
    void stop();
    QJsonObject settings() const;
    void setSettings(const QJsonObject &settings);

signals:
    void sendRequested(const QByteArray &data);
    void message(const QString &text, bool error);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
