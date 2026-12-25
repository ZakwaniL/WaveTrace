#pragma once

#include <QFile>
#include <QJsonObject>
#include <QObject>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <memory>

class QNetworkAccessManager;
class QNetworkReply;

namespace WaveUpdate {
class Updater final : public QObject {
    Q_OBJECT
public:
    explicit Updater(QObject *parent = nullptr);
    ~Updater() override;
    QJsonObject state() const;
    void check(bool automatic = false);
    void download(const QString &parentDir);
    void cancel();
    QString setupPath() const { return executable; }
    void launchSetup();

signals:
    void changed();

private:
    friend bool updaterSelfTest(QString &error);
    struct Release {
        QString version;
        QUrl url;
        QByteArray sha256;
        qint64 size = 0;
    };
    static QString parseRelease(const QJsonObject &json, Release &release);
    static bool allowedRedirect(const QUrl &url);
    static bool verified(QFile &file, const Release &release);
    void setPhase(const QString &name, const QString &text);
    void request(const QUrl &url);
    void read(QNetworkReply *reply);
    void finish(QNetworkReply *reply);
    void stopTransfer();
    void fail(const QString &reason);
    void saveDownload();
    void markReady();

    QNetworkAccessManager *network = nullptr;
    QNetworkReply *active = nullptr;
    QTimer deadline;
    Release release;
    QString phase = "idle", message, destination, executable;
    bool automatic = false;
    int progress = 0, redirects = 0;
    qint64 received = 0;
    QByteArray metadata;
    std::unique_ptr<QTemporaryDir> staging;
    QFile partial;
};
bool updaterSelfTest(QString &error);
} // namespace WaveUpdate
