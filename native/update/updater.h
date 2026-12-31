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
    // 通知共享此更新服务的所有窗口重新读取偏好。
    void refreshPreferences() { emit changed(); }

signals:
    void changed();

private:
    struct Release {
        QString version;
        QUrl url;
        QByteArray sha256;
        qint64 size = 0;
        QString notes;
    };
    enum class Source { Manifest, Page, Api, Package };
    static QString parseManifest(const QJsonObject &json, const QString &expectedTag, Release &release);
    static QString parseRelease(const QJsonObject &json, Release &release);
    static bool allowedRedirect(const QUrl &url);
    static bool verified(QFile &file, const Release &release);
    void setPhase(const QString &name, const QString &text);
    void checkSource(Source next);
    QString retryKey() const;
    void checkFailed(const QString &reason);
    void checked(bool cached);
    void finishCheck(QNetworkReply *reply, int status);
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
    Source source = Source::Manifest;
    QString manifestTag;
    Release cachedRelease;
    qint64 cachedAt = 0;
    QString phase = "idle", message, destination, executable;
    bool automatic = false;
    int progress = 0, redirects = 0;
    qint64 received = 0;
    QByteArray metadata;
    std::unique_ptr<QTemporaryDir> staging;
    QFile partial;
};
} // namespace WaveUpdate
