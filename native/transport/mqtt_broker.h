#pragma once

#include <QJsonObject>
#include <QObject>
#include <memory>

class MqttBroker final : public QObject {
    Q_OBJECT
public:
    explicit MqttBroker(QObject *parent = nullptr);
    ~MqttBroker() override;
#ifdef Q_OS_MACOS
    static int runWorker();
#endif
    void handle(const QJsonObject &request);
    QJsonObject state() const;
    // Internal use only. Never forward this object to the web view or settings.
    QJsonObject clientConfig() const;

signals:
    void changed();

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
