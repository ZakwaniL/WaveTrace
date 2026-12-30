#pragma once

#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <functional>

class QLocalServer;

namespace WtCli {
inline constexpr int httpTimeout = 125000;
inline constexpr int playbackTimeout = 120000;
// 两次 WebView 往返各含最多 2 秒的脚本执行时间，另留消息传递余量。
inline constexpr int httpScriptTimeout = httpTimeout + 10000;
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
