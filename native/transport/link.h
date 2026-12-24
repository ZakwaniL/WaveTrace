#pragma once
#include <QWidget>
#include <QJsonObject>
#include <QTimer>
#include <QMap>
#include <QPointer>
#include <functional>

class QComboBox;
class QStackedWidget;
class QLineEdit;
class QFormLayout;
class QBluetoothDeviceDiscoveryAgent;
class QBluetoothDeviceInfo;
// 一个面板只管理一条连接。监听或握手时 active() 为真，ready() 仍为假。
class LinkPanel : public QWidget {
    Q_OBJECT
public:
    explicit LinkPanel(QWidget *parent = nullptr);
    ~LinkPanel() override;
    QJsonObject settings() const;
    void setSettings(const QJsonObject &obj);
    bool setBaudRate(int rate);
    QString type() const;
    QString caption() const;
    bool active() const { return context; }
    bool ready() const { return context && online; }
    bool open();
    void stop();
    bool send(const QByteArray &data);
signals:
    void received(const QByteArray &data, const QString &meta);
    void transmitted(const QByteArray &data, const QString &meta);
    void stateChanged();
    void message(const QString &text, bool error);

private:
    void connected(const QString &text);
    void failure(const QString &text);
    void scan();
    bool openBle();
    QString get(const QString &key) const;
    quint16 port(const QString &key) const;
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
