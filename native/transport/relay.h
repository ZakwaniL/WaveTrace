#pragma once
#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <functional>
#include <memory>

class LinkPanel;

class DataRelay final : public QObject {
    Q_OBJECT
public:
    using Sender = std::function<bool(const QByteArray &)>;
    DataRelay(LinkPanel *link, Sender sender, QObject *parent);
    ~DataRelay() override;
    QJsonObject handle(const QJsonObject &request);
    QJsonObject status() const;

signals:
    void changed();

private:
    QString start(const QJsonObject &request);
    void stop(const QString &reason = {});
    void reset();
    void notify();
    bool mqttLoop() const;
    bool peerReady() const;
    QString subscriptionState() const;
    QJsonObject route;
    void input(bool reverse, const QByteArray &data, const QString &meta);
    void forward(bool reverse, const QByteArray &data);
    QPointer<LinkPanel> primaryLink;
    Sender send;
    std::unique_ptr<LinkPanel> peer;
    QTimer update;
    QElapsedTimer rate;
    QString direction, kind, conversion, framing, suffix, topic, lastError, subscribe;
    // 两个方向都可能收到通配订阅。只有相同实际主题的片段才能拼成一行。
    QHash<QString, QByteArray> partialLines[2];
    qsizetype bufferedBytes = 0;
    qint64 frames = 0, drops = 0, bytes = 0, back = 0;
    int burst = 0;
    bool running = false;
};
