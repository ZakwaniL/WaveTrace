#pragma once

#include <QJsonObject>
#include <QObject>
#include <memory>

class NetworkLab final : public QObject {
    Q_OBJECT
public:
    explicit NetworkLab(QObject *parent = nullptr);
    ~NetworkLab() override;
    QJsonObject handle(const QJsonObject &request, bool fromCli);
    QJsonObject status(const QString &tool) const;

signals:
    void changed(const QString &tool);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
