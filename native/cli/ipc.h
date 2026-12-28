#pragma once

#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <functional>

class QLocalServer;

namespace WtCli {
using Reply = std::function<void(QJsonObject)>;
using Handler = std::function<void(const QJsonObject &, Reply)>;

class Server final : public QObject {
  public:
    explicit Server(QObject *parent);
    // Invoke reply on the server's thread, synchronously or later.
    bool start(Handler handler);
    QString id() const;

  private:
    QLocalServer *listener;
    QString window;
};

QStringList windows();
QJsonObject call(const QString &id, const QJsonObject &request, int timeoutMs = 3000);
} // namespace WtCli
