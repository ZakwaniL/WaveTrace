#pragma once

#include "form_model.h"
#include "operation_events.h"
#include <QDialog>
#include <QByteArray>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <deque>

class Workbench;
class EdaService;
class HttpClient;
class MqttBroker;
class OtaServer;
class NetworkLab;
class DataRelay;
class RtosMonitor;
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
    void sample(double time, quint64 id, quint64 batch, const QMap<QString, double> &values);
    void clear();

signals:
    void message(const QJsonObject &object);

private:
    friend class LocalControl;
    void diagnostics(const QJsonObject &request);
    void publishDiagnostics();
    QJsonObject lastDiagnostics;
    QJsonObject shareRequest(const QJsonObject &request);
    QJsonObject shareStatus(bool includeUrls) const;
    QJsonObject lastShare;
    int statusTicks = 0;
    int meterTicks = 0;
    bool meterWasRunning = false;
    void initialize();
    void publish();
    void publishState();
    void publishPorts();
    void initializeUpdates();
    void publishUpdate();
    void updateAction(const QJsonObject &request);
    WaveUpdate::Updater *updater = nullptr;
    bool updatesDeferred = false;
    void openSerial(const QJsonObject &request);
    void send(const QJsonObject &request);
    void checksum(const QString &hex);
    void notice(const QString &text, bool error = true);

    void publishPage();
    void formAction(const QJsonObject &action);
    void restoreLayout();
    bool showsSpectrum() const;
    QStringList &pinnedTools();
    void options(const QJsonObject &request);
    void frame(const QJsonObject &request);
    void annotate(quint64 id = 0, int traceIndex = 0);

    FormModel forms;
    QJsonObject lastPage;
    QPointer<QDialog> activeDialog;
    int page = -1, section = 0, epoch = 0;
    bool modal = false;

    Workbench *const owner;
    OperationEvents operations;
    bool cliAction = false;
    EdaService *eda = nullptr;
    HttpClient *httpClient = nullptr;
    OtaServer *ota = nullptr;
    NetworkLab *network = nullptr;
    DataRelay *relay = nullptr;
    RtosMonitor *rtos = nullptr;
    bool rtosVisible = false;
    QJsonObject labAction(const QJsonObject &request, bool fromCli);
    QJsonObject labStatus(const QString &tool) const;
    void publishLab(const QString &tool);
    void httpAction(const QJsonObject &request);
    QString terminalLayout = "log";
    bool timestamps = true, spectrumVisible = true;
    bool railCollapsed = false;
    int splitY = 60;
    QStringList temporaryPins;
    QTimer timer;
    bool active = false, ready = false, handling = false, needsReset = true;
    bool needsSamplingReset = false;
    int requests = 0;
    QJsonObject lastState, lastSpectrum;
    // 先按原始类型缓存，等到页面需要刷新时才格式化文本、HEX 和 JSON。
    struct Sample {
        double time;
        quint64 id, batch;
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
    struct Packet {
        qint64 time;
        QString source, direction, peer;
        QByteArray data;
        qsizetype size;
    };
    struct PacketQueue {
        std::deque<Packet> packets;
        qsizetype bytes = 0;
        qint64 dropped = 0;
    };
    PacketQueue mqttMessages, channelMessages;
    void publishPackets(PacketQueue &queue, bool mqtt);
    void mqttAction(const QJsonObject &request);
    void brokerAction(const QJsonObject &request);
    void publishBroker();
    MqttBroker *broker = nullptr;
    void channelAction(const QJsonObject &request);
    void channelSend(const QJsonObject &request);
    qint64 droppedSamples = 0, droppedEvents = 0;
};
