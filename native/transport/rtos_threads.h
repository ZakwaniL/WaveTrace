#pragma once

#include <QObject>
#include <QTcpSocket>
#include <QTimer>

// RSP 只实现线程枚举，不接受透传命令。
class RtosThreads final : public QObject {
    Q_OBJECT
public:
    RtosThreads();
    bool query(quint16 port);
    QString text() const { return output; }
signals:
    void changed();
private:
    QTcpSocket socket;
    QTimer timer;
    QByteArray input;
    QList<QByteArray> ids;
    QString output;
    int index = -1;
    bool busy = false;
    void send(const QByteArray &payload);
    void read();
    void response(const QByteArray &data);
    void finish(const QString &message);
};
