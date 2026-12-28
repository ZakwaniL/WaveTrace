#pragma once

#include <QJsonObject>
#include <QSet>
#include <QtWebSockets/QWebSocketServer>

class QWebSocket;
struct Event;
struct DecodedFrame;

// Each workbench owns a read-only, loopback-only publisher. Addresses are
// capabilities scoped to one feed and one run, never saved in the project.
class DataShare final : public QObject {
public:
    DataShare();
    ~DataShare() override;
    QString start(int port, const QString &mode);
    void stop();
    QJsonObject status(bool includeUrls) const;
    bool wantsRaw() const { return !raw.clients.isEmpty(); }
    bool wantsParsed() const { return !parsed.clients.isEmpty(); }
    void publishRaw(const QString &source, const Event &event);
    void publishParsed(const QString &source, const Event &event, quint64 id, const QString &mode,
                       const DecodedFrame &frame);

private:
    struct Feed {
        QString path;
        QSet<QWebSocket *> clients;
        qint64 count = 0;
    };
    void accept();
    void send(Feed &feed, const QJsonObject &message);
    QWebSocketServer server;
    Feed raw, parsed;
    int port = 8765;
    QString mode = "raw";
    qint64 dropped = 0;
};
