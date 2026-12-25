#pragma once

#include "form_model.h"
#include <QDialog>
#include <QByteArray>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QTimer>
#include <deque>

class Workbench;
struct Event;
namespace WaveUpdate {
class Updater;
}

// 运行在工作台线程。前端只能提交约定的动作，不能取得控件或文件系统的访问权。
class SessionBridge final : public QObject {
    Q_OBJECT

public:
    explicit SessionBridge(Workbench *owner);
    void setActive(bool active);
    void handle(const QJsonObject &request);
    void report(const QString &text, bool error);
    void showPage(int group, int tab = 0);
    void focusFrame(quint64 id);
    void appendEvent(const Event &event);
    void sample(qint64 time, quint64 id, const QMap<QString, double> &values);
    void clear();
    static bool selfTest(QString *error);

signals:
    void message(const QJsonObject &object);

private:
    void initialize();
    void publish();
    void publishState();
    void publishPorts();
    void initializeUpdates();
    void publishUpdate();
    void updateAction(const QJsonObject &request);
    WaveUpdate::Updater *updater = nullptr;
    void openSerial(const QJsonObject &request);
    void send(const QJsonObject &request);
    void checksum(const QString &hex);
    void notice(const QString &text, bool error = true);

    void publishPage();
    void formAction(const QJsonObject &action);
    void options(const QJsonObject &request);
    void frame(const QJsonObject &request);
    void annotate(quint64 id = 0, int traceIndex = 0);

    FormModel forms;
    QJsonObject lastPage;
    QPointer<QDialog> activeDialog;
    int page = -1, section = 0, epoch = 0;
    bool modal = false;

    Workbench *const owner;
    QTimer timer;
    bool active = false, ready = false, handling = false, needsReset = true;
    int requests = 0;
    QJsonObject lastState;
    // 先按原始类型缓存，等到页面需要刷新时才格式化文本、HEX 和 JSON。
    struct Sample {
        qint64 time;
        quint64 id;
        QMap<QString, double> values;
    };
    struct Preview {
        qint64 time;
        quint64 id;
        QString direction, note;
        QByteArray data;
        qsizetype size;
    };
    std::deque<Sample> samples;
    std::deque<Preview> events;
    std::deque<Preview> mqttMessages;
    qsizetype mqttBytes = 0;
    qint64 mqttDropped = 0;
    void mqttAction(const QJsonObject &request);
    qint64 droppedSamples = 0, droppedEvents = 0;
};
