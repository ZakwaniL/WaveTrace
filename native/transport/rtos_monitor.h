#pragma once

#include "analysis/rtos.h"
#include "rtos_threads.h"
#include <QElapsedTimer>
#include <QFile>
#include <QVector>

class LinkPanel;
class ToolsPanel;
class QWidget;

class RtosMonitor final : public QObject {
    Q_OBJECT
public:
    RtosMonitor(LinkPanel *link, ToolsPanel *tools, QWidget *window, QObject *parent);
    QJsonObject settings() const;
    QJsonObject status() const;
    QJsonObject handle(const QJsonObject &request, bool fromCli);
signals:
    void changed();
private:
    LinkPanel *link;
    ToolsPanel *tools;
    QWidget *window;
    RtosModel model;
    RtosThreads threads;
    QTcpSocket probe;
    QTimer refresh;
    QString source = "terminal", fileName, warning;
    int port = 19021;
    bool running = false, connected = false, dirty = false;
    qint64 bytes = 0, recordedBytes = 0;
    QJsonObject frozen;
    QFile recording;
    int recordedFrames = 0;
    QElapsedTimer sinceFlush;

    struct Index { int end; qint64 time; };
    QVector<Index> frames;
    QByteArray archive;
    QElapsedTimer elapsed;
    QTimer player;
    qint64 playhead = 0;
    qint64 fileRevision = 0;
    double speed = 1;
    qsizetype next = 0;
    void ingest(const QByteArray &data);
    void stop(const QString &notice = {});
    void finish(const QString &notice = {});
    void reset();
    void save(const QByteArray &frame);
    QString load(const QString &path);
    void seek(qint64 time);
    QString perform(const QJsonObject &request, bool fromCli);
};
