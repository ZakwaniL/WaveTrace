#pragma once

#include <QCryptographicHash>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QTcpServer>
#include <QTemporaryFile>
#include <QTimer>
#include <memory>

class OtaServer final : public QObject {
    Q_OBJECT
public:
    explicit OtaServer(QObject *parent = nullptr);
    ~OtaServer() override;
    QJsonObject handle(const QJsonObject &request, bool fromCli);
    QJsonObject status() const;

signals:
    void changed();

private:
    struct Transfer {
        QTimer *timeout = nullptr;
        bool responded = false;
        bool scheduled = false;
        qint64 requestId = 0;
        qint64 offset = 0, remaining = 0;
        qint64 headerBytes = 0, unsent = 0;
    };

    QString start(const QJsonObject &request, bool fromCli);
    void prepare();
    void stop();
    void accept();
    void respond(QTcpSocket *socket);
    void pump(QTcpSocket *socket);
    void record(QJsonObject entry);
    void finishTransfer(Transfer &transfer, const QString &reason = {});
    void notify();

    QTcpServer server;
    QHash<QTcpSocket *, Transfer> clients;
    QTimer progressTimer, prepareTimer;
    QFile source;
    std::unique_ptr<QTemporaryFile> snapshot;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    QString selected, host = "127.0.0.1", model, version, sha256, error;
    int port = 8088, limitKbps = 0;
    bool simulate503 = false, selecting = false;
    qint64 size = 0, requests = 0, downloads = 0, bytesSent = 0, logRevision = 0;
    QJsonArray log;
};
