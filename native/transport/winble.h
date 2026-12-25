#pragma once

#include <QByteArray>
#include <QJsonArray>
#include <QList>
#include <QString>
#include <functional>
#include <memory>

class QObject;

namespace WinBle {
struct Device {
    QString name, path;
};

QList<Device> devices(QString *error);
QJsonArray services(const QString &path, QString *error);
QByteArray readValue(const QString &path, const QString &service, const QString &characteristic,
                     QString *error);

class Client {
public:
    Client();
    ~Client();
    Client(const Client &) = delete;
    Client &operator=(const Client &) = delete;
    bool open(const QString &path, const QString &service, const QString &notify, const QString &write,
              QObject *context, std::function<void(QByteArray)> receive, QString *error);
    bool send(const QByteArray &data);

private:
    struct Session;
    std::unique_ptr<Session> session;
};
} // namespace WinBle
