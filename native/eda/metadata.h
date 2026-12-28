#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QQueue>
#include <QSet>
#include <QTimer>

class QProcess;

// Metadata lookups never acquire the foreground import/export job.
class EdaMetadata final : public QObject {
    Q_OBJECT
public:
    explicit EdaMetadata(QObject *parent);
    ~EdaMetadata() override;
    void enqueue(const QJsonArray &ids);
    void stop();
    QString productId(const QString &id) const { return productIds.value(id); }
    void rememberProduct(const QString &id, const QString &key);

signals:
    void message(const QJsonObject &event);

private:
    void startBatch();
    void readOutput();
    void finishBatch(bool healthy);
    void releaseWorker();
    void report(const QJsonArray &items, const QJsonArray &failed);

    QProcess *worker = nullptr;
    QHash<QString, QString> productIds;
    QTimer timeout;
    QQueue<QString> queue;
    QSet<QString> pending, active;
    QByteArray buffer;
    bool complete = false;
};
