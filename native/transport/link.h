#pragma once
#include <QWidget>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>
#include <QMap>
#include <QStringList>
#include <QPointer>
#include <functional>

class QComboBox;
class QStackedWidget;
class QLineEdit;
class QFormLayout;
class QBluetoothDeviceDiscoveryAgent;
class QBluetoothDeviceInfo;
class QMqttClient;
class QTcpSocket;
// 一个面板只管理一条连接。监听或握手时 active() 为真，ready() 仍为假。
class LinkPanel : public QWidget {
    Q_OBJECT
public:
    explicit LinkPanel(QWidget *parent = nullptr);
    ~LinkPanel() override;
    QJsonObject settings() const;
    void setSettings(const QJsonObject &obj);
    QString selectDeviceSource(const QString &source);
    QWidget *deviceForm() const;
    bool setBaudRate(int rate);
    QJsonObject networkState() const;
    QString configureNetwork(const QString &mode, const QJsonObject &config);
    QString targetPeer(const QJsonObject &request);
    QString disconnectPeer(const QString &id);
    bool isNetworkSource(const QString &meta) const;
    QJsonObject bluetoothState() const;
    QString configureBluetooth(const QJsonObject &config);
    QString refreshBluetooth();
    QString discoverBluetooth(const QString &id);
    QString readBluetooth(const QString &id, const QString &service, const QString &characteristic);
    QJsonObject mqttState() const;
    QString setMqttVersion(const QString &version);
    QString configureMqtt(const QJsonObject &options);
    QString subscribeMqtt(const QString &topic, int qos);
    QString unsubscribeMqtt(const QString &topic);
    QString clearRetainedMqtt(const QString &topic);
    QString saveMqttProfile(const QString &name, const QJsonObject &options);
    QString removeMqttProfile(const QString &name);
    QString setMqttPublish(const QString &topic, int qos, bool retain);
    void clearMqttPublish() {
        mqttTopic.clear();
        mqttRetain = false;
    }
    QString type() const;
    QString caption() const;
    bool active() const { return context; }
    bool ready() const { return context && online; }
    bool open();
    void stop();
    bool send(const QByteArray &data);
signals:
    void received(const QByteArray &data, const QString &meta);
    void bluetoothValue(const QString &id, const QString &service, const QString &characteristic,
                        const QByteArray &bytes);
    void transmitted(const QByteArray &data, const QString &meta);
    void stateChanged();
    void routingChanged();
    void message(const QString &text, bool error);

private:
    void connected(const QString &text);
    void failure(const QString &text);
    void scan();
    bool openBle();
    bool bleBusy = false;
    int bleWriteLimit = 512;
    QJsonArray bleServices;
    QString bleServiceDevice;
    bool openTcp(bool server);
    void updateServerTarget(const QString &id);
    void removePeer(const QString &id);
    QMap<QString, QTcpSocket *> tcpPeers;
    QString selectedPeer, tcpLocal, tcpRemote;
    quint64 peerSequence = 0;
    bool noDelay = true, keepAlive = true;
    QString get(const QString &key) const;
    quint16 port(const QString &key) const;
    QJsonArray mqttFilters() const;
    void setMqttFilters(const QJsonArray &filters);
    void startMqttSubscription(const QString &topic, int qos);
    void removeMqttFilter(const QString &topic);
    void resetMqttSubscriptions();
    bool mqttPersistent() const;
    QString mqttSessionKey() const;
    bool trackRemoval(const QString &key, const QString &topic);
    void forgetRemoval(const QString &topic);
    void restoreRemovals();
    QMap<QString, QStringList> mqttRemovals;
    QJsonObject mqttSessionFilters;
    QJsonObject mqttProfiles;
    bool mqttRestored = false;
    void clearMqttWill();
    void startMqttClient();
    void mqttFailure(QMqttClient *client, const QString &reason, bool transient);
    void mqttRetryTick();
    QMqttClient *mqttClient = nullptr;
    QString mqttEffectiveId;
    bool mqttCleanSession = true, mqttAutoReconnect = false, mqttReconnecting = false;
    quint32 mqttSessionExpiry = 0;
    int mqttConnectTimeout = 10, mqttRetryIn = 0, mqttBackoff = 1;
    QString mqttWillTopic, mqttWillFormat = "text";
    QByteArray mqttWillPayload;
    int mqttWillQos = 0;
    bool mqttWillRetain = false;
    QJsonArray mqttExtra;
    QMap<QString, QString> mqttStatus;
    bool mqttRetain = false;
    QString mqttTopic;
    int mqttQos = 0;
    QMap<QString, QWidget *> fields;
    QComboBox *kind, *serials, *devices, *ble;
    QStackedWidget *pages;
    // 每次连接单独持有定时器、通信对象和信号接收上下文。
    QObject *context = nullptr;
    QPointer<QBluetoothDeviceDiscoveryAgent> scanner;
    QList<QBluetoothDeviceInfo> bleList;
    bool online = false;
    QString label, txMeta;
    std::function<bool(const QByteArray &)> write;
    std::function<void()> cleanup;
};
