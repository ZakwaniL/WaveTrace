#include "link.h"
#include "baud.h"
#include <QtWidgets>
#include <QtNetwork>
#include <QtSerialPort/QSerialPort>
#include <QtSerialPort/QSerialPortInfo>
#include <QtSerialBus/QCanBus>
#include <QtSerialBus/QCanBusDevice>
#include <QtMqtt/QMqttClient>
#include <QtBluetooth/QBluetoothDeviceDiscoveryAgent>
#include <QtBluetooth/QLowEnergyController>
#include <QtBluetooth/QLowEnergyService>
#include <hidapi/hidapi.h>
#ifdef Q_OS_WIN
#include <windows.h>
#include "winble.h"
#endif

LinkPanel::LinkPanel(QWidget *p) : QWidget(p) {
    auto l = new QVBoxLayout(this);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(8);
    l->addWidget(new QLabel("数据源"));
    l->addWidget(kind = new QComboBox);
    l->addWidget(pages = new QStackedWidget);
    // 通道标识、名称和参数页一起注册。持久化及刷新逻辑只依赖标识，不依赖菜单下标。
    auto page = [&](const QString &id, const QString &caption) {
        kind->addItem(caption, id);
        auto w = new QWidget;
        auto f = new QFormLayout(w);
        f->setContentsMargins(0, 0, 0, 0);
        f->setSpacing(7);
        f->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        f->setRowWrapPolicy(QFormLayout::WrapLongRows);
        pages->addWidget(w);
        return f;
    };
    QFormLayout *f = page("serial", "串口 UART");
    auto choice = [&](QString name, QString key, QStringList items, bool editable = false) {
        auto c = new QComboBox;
        c->addItems(items);
        c->setEditable(editable);
        c->setMinimumContentsLength(5);
        c->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        f->addRow(name, c);
        fields[key] = c;
        return c;
    };
    auto field = [&](QString name, QString key, QString text) {
        auto e = new QLineEdit(text);
        e->setMinimumWidth(50);
        f->addRow(name, e);
        fields[key] = e;
        return e;
    };
    auto refresh = [&](QString label) {
        auto b = new QPushButton(label);
        f->addRow(b);
        connect(b, &QPushButton::clicked, this, &LinkPanel::scan);
    };
    serials = choice("端口", "port", {}, true);
    serials->setProperty("webSerialPort", true);
    serials->lineEdit()->setPlaceholderText("请选择串口");
    refresh("刷新串口");
    QStringList rates;
    for (int rate : SerialBaud::presets)
        rates.append(QString::number(rate));
    auto baud = choice("波特率", "baud", rates, true);
    baud->setProperty("webBaud", true);
    baud->setInsertPolicy(QComboBox::NoInsert);
    baud->setCompleter(nullptr);
    setBaudRate(SerialBaud::defaultRate);
    baud->lineEdit()->setPlaceholderText(SerialBaud::requirement());
    choice("数据位", "bits", {"8", "7", "6", "5"});
    choice("校验", "parity", {"N", "E", "O", "M", "S"});
    choice("停止位", "stop", {"1", "1.5", "2"});
    choice("流控", "flow", {"无", "RTS/CTS", "XON/XOFF", "DSR/DTR"});
    f = page("tcp", "TCP 客户端");
    field("主机", "host", "127.0.0.1");
    field("端口", "tcp", "502");
    f = page("server", "TCP 服务端");
    field("监听地址", "listen", "127.0.0.1");
    field("监听端口", "server", "5000");
    f = page("udp", "UDP 数据报");
    field("本地 IP", "bind", "127.0.0.1");
    field("本地端口", "local", "6000");
    field("目标 IP", "peer", "127.0.0.1");
    field("目标端口", "udp", "6001");
    f = page("mqtt", "MQTT 客户端");
    field("主机", "broker", "127.0.0.1");
    field("端口", "mqtt", "1883");
    choice("加密", "tls", {"无", "TLS"});
    field("用户", "user", "");
    field("密码", "password", "")->setEchoMode(QLineEdit::Password);
    field("订阅", "sub", "board/rx");
    field("发布", "pub", "board/tx");
    choice("QoS", "qos", {"0", "1", "2"});
    f = page("can", "CAN / CAN FD");
    auto plugins = QCanBus::instance()->plugins();
    auto plugin = choice("适配器", "plugin", plugins);
    choice("接口", "interface", {}, true);
    refresh("查找 CAN 接口");
    connect(plugin, &QComboBox::currentTextChanged, this, [this] {
        if (type() == "can")
            scan();
    });
    choice("位速率", "bitrate", {"500000", "250000", "125000", "1000000"}, true);
    choice("帧格式", "fd", {"CAN", "CAN FD"});
    field("数据速率", "datarate", "2000000");
    field("发送 ID", "id", "123")->setToolTip("十六进制，超过 7FF 使用扩展帧");
    field("接收 ID", "filter", "")->setPlaceholderText("HEX，空为全部");
    f = page("hid", "USB HID");
    devices = choice("设备", "hid", {});
    refresh("枚举 HID 设备");
    field("报告 ID", "report", "0");
    field("载荷字节", "size", "64");
    f = page("ble", "蓝牙 BLE");
    ble = choice("设备", "ble", {});
#ifdef Q_OS_WIN
    refresh("刷新已配对 BLE 设备");
#else
    refresh("扫描 BLE 设备");
#endif
    field("服务 UUID", "service", "6e400001-b5a3-f393-e0a9-e50e24dcca9e");
    field("通知 UUID", "notify", "6e400003-b5a3-f393-e0a9-e50e24dcca9e");
    field("写入 UUID", "writable", "6e400002-b5a3-f393-e0a9-e50e24dcca9e");
    l->addStretch();
    connect(kind, &QComboBox::currentIndexChanged, this, [this](int ix) {
        pages->setCurrentIndex(ix);
        for (int i = 0; i < pages->count(); i++)
            pages->widget(i)->setSizePolicy(QSizePolicy::Preferred,
                                            i == ix ? QSizePolicy::Preferred : QSizePolicy::Ignored);
        if (type() == "serial" || type() == "can")
            scan();
        emit stateChanged();
    });
    for (int i = 1; i < pages->count(); i++)
        pages->widget(i)->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Ignored);
    scan();
}
LinkPanel::~LinkPanel() {
    stop();
}
QString LinkPanel::get(const QString &k) const {
    if (auto c = qobject_cast<QComboBox *>(fields.value(k)))
        return c->currentText().trimmed();
    if (auto e = qobject_cast<QLineEdit *>(fields.value(k)))
        return e->text();
    return {};
}
quint16 LinkPanel::port(const QString &k) const {
    return get(k).toUShort();
}
QString LinkPanel::type() const {
    return kind->currentData().toString();
}
QString LinkPanel::caption() const {
    return label.isEmpty() ? kind->currentText() : label;
}
QJsonObject LinkPanel::settings() const {
    QJsonObject o{{"type", type()}};
    for (auto it = fields.cbegin(); it != fields.cend(); ++it)
        if (it.key() != "password" && it.key() != "hid" && it.key() != "ble")
            o[it.key()] = get(it.key());
    return o;
}
bool LinkPanel::setBaudRate(int rate) {
    if (active() || !SerialBaud::valid(rate))
        return false;
    auto *baud = static_cast<QComboBox *>(fields["baud"]);
    const QString text = QString::number(rate);
    // 自定义值不属于任何预设，不能让前端沿用上一次选中项的下标。
    baud->setCurrentIndex(baud->findText(text));
    baud->setEditText(text);
    return true;
}
void LinkPanel::setSettings(const QJsonObject &o) {
    stop();
    static_cast<QLineEdit *>(fields["password"])->clear();
    const int channel = kind->findData(o["type"].toString());
    // 未知通道只恢复通信参数，不使用旧工程或上个工程中残留的端口。
    serials->setCurrentIndex(-1);
    serials->clearEditText();
    kind->setCurrentIndex(channel < 0 ? kind->findData("serial") : channel);
    if (!setBaudRate(SerialBaud::fromSettings(o))) {
        auto *baud = static_cast<QComboBox *>(fields["baud"]);
        baud->setCurrentIndex(-1);
        baud->clearEditText();
        emit message("工程中的波特率无效，请重新填写。" + SerialBaud::requirement(), true);
    }
    // 适配器变化会触发接口扫描，先切换插件再恢复工程记录的 CAN 接口。
    if (o.contains("plugin"))
        static_cast<QComboBox *>(fields["plugin"])->setCurrentText(o["plugin"].toString());
    for (const auto &k : fields.keys()) {
        if (k == "password" || k == "plugin" || k == "baud" || (k == "port" && channel < 0) || !o.contains(k))
            continue;
        if (auto c = qobject_cast<QComboBox *>(fields[k]))
            c->setCurrentText(o[k].toString());
        else
            static_cast<QLineEdit *>(fields[k])->setText(o[k].toString());
    }
}
void LinkPanel::scan() {
    if (QStandardPaths::isTestModeEnabled())
        return;
    if (type() == "serial") {
        auto old = serials->currentText();
        serials->clear();
        for (const auto &s : QSerialPortInfo::availablePorts()) {
            serials->addItem(s.portName());
            serials->setItemData(serials->count() - 1, s.description(), Qt::ToolTipRole);
        }
        // 设备被拔出或尚未选择时保持空白，不能自动切换到列表中的其他串口。
        serials->setCurrentIndex(serials->findText(old));
    } else if (type() == "hid") {
        devices->clear();
        auto list = hid_enumerate(0, 0);
        for (auto d = list; d; d = d->next) {
            auto text = QString("%1:%2 %3")
                            .arg(d->vendor_id, 4, 16, QChar('0'))
                            .arg(d->product_id, 4, 16, QChar('0'))
                            .arg(d->product_string ? QString::fromWCharArray(d->product_string) : "");
            devices->addItem(text, QByteArray(d->path));
            devices->setItemData(devices->count() - 1, QString::fromLocal8Bit(d->path), Qt::ToolTipRole);
        }
        hid_free_enumeration(list);
        emit message(QString("找到 %1 个 HID 接口").arg(devices->count()), false);
    } else if (type() == "can") {
        auto c = static_cast<QComboBox *>(fields["interface"]);
        c->clear();
        QString error;
        for (auto dev : QCanBus::instance()->availableDevices(get("plugin"), &error))
            c->addItem(dev.name());
        if (!error.isEmpty())
            emit message(error, true);
    } else if (type() == "ble") {
#ifdef Q_OS_WIN
        ble->clear();
        QString error;
        for (const auto &d : WinBle::devices(&error)) {
            ble->addItem(d.name, d.path);
            ble->setItemData(ble->count() - 1, d.name, Qt::ToolTipRole);
        }
        if (!error.isEmpty())
            emit message(error, true);
        else
            emit message(QString("找到 %1 个 BLE 接口，请先在 Windows 设置中配对").arg(ble->count()), false);
#else
        if (scanner && scanner->isActive())
            return;
        bleList.clear();
        ble->clear();
        if (!scanner) {
            scanner = new QBluetoothDeviceDiscoveryAgent(this);
            connect(
                scanner, &QBluetoothDeviceDiscoveryAgent::deviceDiscovered, this,
                [this](const QBluetoothDeviceInfo &info) {
                    if (!info.coreConfigurations().testFlag(QBluetoothDeviceInfo::LowEnergyCoreConfiguration))
                        return;
                    bleList.append(info);
                    ble->addItem(info.name() + " " + info.address().toString());
                });
            connect(scanner, &QBluetoothDeviceDiscoveryAgent::errorOccurred, this,
                    [this] { emit message(scanner->errorString(), true); });
            connect(scanner, &QBluetoothDeviceDiscoveryAgent::finished, this,
                    [this] { emit message(QString("找到 %1 个 BLE 设备").arg(ble->count()), false); });
        }
        scanner->start(QBluetoothDeviceDiscoveryAgent::LowEnergyMethod);
#endif
    }
}
void LinkPanel::connected(const QString &name) {
    label = name;
    online = true;
    emit stateChanged();
    emit message("已连接  " + label, false);
}
void LinkPanel::failure(const QString &reason) {
    if (!context)
        return;
    stop();
    emit message(reason.isEmpty() ? "连接失败" : reason, true);
}
void LinkPanel::stop() {
    if (!context)
        return;
    // 先让旧的会话失效，避免关闭设备触发的信号再次进入 stop()。
    QObject *old = context;
    context = nullptr;
    for (auto obj : old->findChildren<QObject *>())
        QObject::disconnect(obj, nullptr, old, nullptr);
    write = {};
    if (cleanup)
        cleanup();
    cleanup = {};
    old->deleteLater();
    online = false;
    label.clear();
    txMeta.clear();
    setEnabled(true);
    emit stateChanged();
}
bool LinkPanel::send(const QByteArray &data) {
    if (data.isEmpty() || data.size() > 32768 || !ready() || !write) {
        emit message("请先连接设备，单次限 1–32768 字节", true);
        return false;
    }
    auto sendCopy = write;
    if (!sendCopy(data)) {
        emit message("发送未完成，请检查连接、目标和长度", true);
        return false;
    }
    emit transmitted(data, txMeta);
    return true;
}
bool LinkPanel::open() {
    stop();
    context = new QObject(this);
    setEnabled(false);
    label = "正在连接…";
    emit stateChanged();
    auto k = type();
    auto fail = [this](QString s) {
        failure(s);
        return false;
    };
    if (k == "serial") {
        const int rate = SerialBaud::parse(get("baud"));
        if (!rate)
            return fail(SerialBaud::requirement());
        if (get("port").isEmpty())
            return fail("请选择串口");
        auto s = new QSerialPort(context);
        s->setPortName(get("port"));
        if (!s->setBaudRate(rate))
            return fail(QString("无法设置波特率 %1，%2").arg(rate).arg(s->errorString()));
        s->setDataBits(QSerialPort::DataBits(get("bits").toInt()));
        s->setParity(QMap<QString, QSerialPort::Parity>{{"N", QSerialPort::NoParity},
                                                        {"O", QSerialPort::OddParity},
                                                        {"E", QSerialPort::EvenParity},
                                                        {"M", QSerialPort::MarkParity},
                                                        {"S", QSerialPort::SpaceParity}}
                         .value(get("parity")));
        s->setStopBits(get("stop") == "1"   ? QSerialPort::OneStop
                       : get("stop") == "2" ? QSerialPort::TwoStop
                                            : QSerialPort::OneAndHalfStop);
        s->setFlowControl(get("flow") == "XON/XOFF"  ? QSerialPort::SoftwareControl
                          : get("flow") == "RTS/CTS" ? QSerialPort::HardwareControl
                                                     : QSerialPort::NoFlowControl);
        // Qt 在 open 时才将参数应用到设备。配置失败也要立即释放已打开的句柄。
        if (!s->open(QIODevice::ReadWrite))
            return fail(QString("无法以 %1 bps 打开 %2，%3").arg(rate).arg(s->portName(), s->errorString()));
        cleanup = [s] { s->close(); };
        if (s->baudRate() != rate)
            return fail(QString("串口未采用请求的波特率 %1").arg(rate));
        if (get("flow") == "DSR/DTR") {
#ifdef Q_OS_WIN
            DCB cfg{};
            cfg.DCBlength = sizeof(cfg);
            if (!GetCommState(s->handle(), &cfg))
                return fail("无法读取串口流控参数");
            cfg.fOutxDsrFlow = TRUE;
            cfg.fDtrControl = DTR_CONTROL_HANDSHAKE;
            if (!SetCommState(s->handle(), &cfg))
                return fail("设备不支持 DSR/DTR");
#else
            return fail("当前系统不支持 DSR/DTR");
#endif
        }
#ifdef Q_OS_WIN
        // 某些 USB 转串口驱动可能接受请求却采用其他配置，核对驱动最终报告的速率。
        DCB applied{};
        applied.DCBlength = sizeof(applied);
        if (!GetCommState(s->handle(), &applied))
            return fail("无法读取串口的实际波特率");
        if (applied.BaudRate != static_cast<DWORD>(rate))
            return fail(QString("请求 %1 bps，驱动报告 %2 bps，已断开串口").arg(rate).arg(applied.BaudRate));
#endif
        connect(s, &QSerialPort::readyRead, context, [this, s] { emit received(s->readAll(), {}); });
        connect(s, &QSerialPort::errorOccurred, context, [this, s](auto e) {
            if (e != QSerialPort::NoError && e != QSerialPort::TimeoutError)
                failure(s->errorString());
        });
        write = [s](const auto &b) { return s->bytesToWrite() < 524288 && s->write(b) == b.size(); };
        connected(get("port") + " · " + QString::number(rate));
    } else if (k == "tcp" || k == "server") {
        auto attach = [this](QTcpSocket *s) {
            s->setParent(context);
            connect(s, &QTcpSocket::readyRead, context, [this, s] { emit received(s->readAll(), {}); });
            connect(s, &QTcpSocket::errorOccurred, context, [this, s] { failure(s->errorString()); });
            connect(s, &QTcpSocket::disconnected, context, [this] { failure("TCP 连接已断开"); });
            write = [s](const auto &b) { return s->bytesToWrite() < 2097152 && s->write(b) == b.size(); };
            cleanup = [s] { s->abort(); };
        };
        if (k == "tcp") {
            if (!port(k))
                return fail("端口无效");
            auto s = new QTcpSocket(context);
            attach(s);
            connect(s, &QTcpSocket::connected, context,
                    [this] { connected(get("host") + ":" + get("tcp")); });
            s->connectToHost(get("host"), port(k));
        } else {
            auto srv = new QTcpServer(context);
            if (!port(k) || QHostAddress(get("listen")).isNull() ||
                !srv->listen(QHostAddress(get("listen")), port(k)))
                return fail("监听失败 " + srv->errorString());
            label = "监听 " + get("listen") + ":" + get(k);
            emit stateChanged();
            cleanup = [srv] { srv->close(); };
            connect(srv, &QTcpServer::newConnection, context, [this, srv, attach] {
                auto s = srv->nextPendingConnection();
                if (!s)
                    return;
                srv->close();
                attach(s);
                connected("TCP · " + s->peerAddress().toString());
                if (s->bytesAvailable())
                    emit received(s->readAll(), {});
            });
        }
    } else if (k == "udp") {
        auto s = new QUdpSocket(context);
        if (!port("local") || !port(k) || QHostAddress(get("peer")).isNull())
            return fail("请检查 UDP 地址和端口");
        QHostAddress bind(get("bind"));
        if (bind.protocol() != QAbstractSocket::IPv4Protocol ||
            QHostAddress(get("peer")).protocol() != QAbstractSocket::IPv4Protocol)
            return fail("请指定本地和目标 IPv4 地址");
        if (!s->bind(bind, port("local")))
            return fail(s->errorString());
        connect(s, &QUdpSocket::readyRead, context, [this, s] {
            while (s->hasPendingDatagrams()) {
                auto d = s->receiveDatagram();
                emit received(d.data(), d.senderAddress().toString() + ":" + QString::number(d.senderPort()));
            }
        });
        write = [this, s](const auto &b) {
            return s->writeDatagram(b, QHostAddress(get("peer")), port("udp")) == b.size();
        };
        cleanup = [s] { s->close(); };
        connected("UDP · " + get("local"));
    } else if (k == "mqtt") {
        if (!port(k) || get("pub").isEmpty())
            return fail("请填写端口及发布主题");
        auto c = new QMqttClient(context);
        c->setHostname(get("broker"));
        c->setPort(port(k));
        c->setUsername(get("user"));
        c->setPassword(get("password"));
        txMeta = get("pub");
        connect(c, &QMqttClient::connected, context, [this, c] {
            if (!get("sub").isEmpty() && !c->subscribe(QMqttTopicFilter(get("sub")), get("qos").toInt())) {
                failure("订阅失败");
                return;
            }
            connected("MQTT · " + get("broker"));
        });
        connect(c, &QMqttClient::messageReceived, context,
                [this](QByteArray b, QMqttTopicName t) { emit received(b, t.name()); });
        connect(c, &QMqttClient::disconnected, context, [this] { failure("MQTT 连接关闭"); });
        connect(c, &QMqttClient::errorChanged, context, [this](auto e) {
            if (e != QMqttClient::NoError)
                failure(QString("MQTT 错误 %1").arg(int(e)));
        });
        write = [this, c](const auto &b) {
            return c->publish(QMqttTopicName(get("pub")), b, get("qos").toInt()) >= 0;
        };
        cleanup = [c] { c->disconnectFromHost(); };
        if (get("tls") == "TLS")
            c->connectToHostEncrypted(QSslConfiguration::defaultConfiguration());
        else
            c->connectToHost();
    } else if (k == "can") {
        QString why;
        auto c = QCanBus::instance()->createDevice(get("plugin"), get("interface"), &why);
        if (!c)
            return fail(why);
        c->setParent(context);
        bool ok;
        uint id = get("id").toUInt(&ok, 16);
        if (!ok || id > 0x1fffffff)
            return fail("CAN ID 无效");
        const bool fd = get("fd") == "CAN FD";
        c->setConfigurationParameter(QCanBusDevice::BitRateKey, get("bitrate").toInt());
        if (fd) {
            c->setConfigurationParameter(QCanBusDevice::CanFdKey, true);
            c->setConfigurationParameter(QCanBusDevice::DataBitRateKey, get("datarate").toInt());
        }
        if (!c->connectDevice())
            return fail(c->errorString());
        connect(c, &QCanBusDevice::framesReceived, context, [this, c] {
            for (auto f : c->readAllFrames()) {
                if (!get("filter").isEmpty() && f.frameId() != get("filter").toUInt(nullptr, 16))
                    continue;
                emit received(f.payload(), QString("CAN %1").arg(f.frameId(), 3, 16, QChar('0')).toUpper());
            }
        });
        connect(c, &QCanBusDevice::errorOccurred, context, [this, c](auto e) {
            if (e != QCanBusDevice::NoError)
                emit message(c->errorString(), true);
        });
        write = [id, fd, c](const auto &b) {
            if (b.size() > (fd ? 64 : 8))
                return false;
            QCanBusFrame f(id, b);
            f.setExtendedFrameFormat(id > 0x7ff);
            f.setFlexibleDataRateFormat(fd);
            f.setBitrateSwitch(fd);
            return f.isValid() && c->writeFrame(f);
        };
        txMeta = "CAN " + get("id");
        cleanup = [c] { c->disconnectDevice(); };
        connected("CAN · " + get("interface"));
    } else if (k == "hid") {
        if (devices->currentIndex() < 0)
            return fail("请先枚举并选择 HID 接口");
        int size = get("size").toInt(), report = get("report").toInt();
        if (size < 1 || size > 4096 || report < 0 || report > 255)
            return fail("HID 报告参数无效");
        auto dev = hid_open_path(devices->currentData().toByteArray().constData());
        if (!dev)
            return fail("HID 接口打开失败");
        auto t = new QTimer(context);
        connect(t, &QTimer::timeout, context, [this, dev, size] {
            QByteArray b(size + 1, 0);
            int n = hid_read_timeout(dev, reinterpret_cast<unsigned char *>(b.data()), b.size(), 0);
            if (n < 0)
                failure("HID 读取失败");
            else if (n)
                emit received(b.left(n), "HID");
        });
        t->start(5);
        write = [dev, size, report](const QByteArray &b) {
            if (b.size() > size)
                return false;
            auto out = QByteArray(1, char(report)) + b.leftJustified(size, 0);
            return hid_write(dev, reinterpret_cast<const unsigned char *>(out.constData()), out.size()) ==
                   out.size();
        };
        cleanup = [dev] { hid_close(dev); };
        connected("USB HID");
    } else if (k == "ble")
        return openBle();
    else
        return fail("不支持的连接类型");
    return active();
}
bool LinkPanel::openBle() {
#ifdef Q_OS_WIN
    auto device = std::make_shared<WinBle::Client>();
    QString error;
    if (!device->open(
            ble->currentData().toString(), get("service"), get("notify"), get("writable"), context,
            [this, owner = context](QByteArray b) {
                if (owner == context)
                    emit received(b, "BLE");
            },
            &error)) {
        failure(error);
        return false;
    }
    write = [device](const QByteArray &b) { return device->send(b); };
    connected("BLE · " + ble->currentText());
    return true;
#else
    if (scanner)
        scanner->stop();
    if (ble->currentIndex() < 0) {
        failure("请先扫描 BLE 设备");
        return false;
    }
    auto c = QLowEnergyController::createCentral(bleList.at(ble->currentIndex()), context);
    auto uuid = [this](QString k) {
        auto s = get(k);
        return s.size() == 4 ? QBluetoothUuid(s.toUShort(nullptr, 16)) : QBluetoothUuid(QUuid(s));
    };
    const auto service = uuid("service"), rx = uuid("notify"), tx = uuid("writable");
    connect(c, &QLowEnergyController::errorOccurred, context, [this, c] { failure(c->errorString()); });
    connect(c, &QLowEnergyController::disconnected, context, [this] { failure("BLE 已断开"); });
    connect(c, &QLowEnergyController::connected, context, [c] { c->discoverServices(); });
    connect(c, &QLowEnergyController::discoveryFinished, context, [this, c, service, rx, tx] {
        auto s = c->createServiceObject(service, context);
        if (!s) {
            failure("没有找到 BLE 服务");
            return;
        }
        connect(s, &QLowEnergyService::errorOccurred, context,
                [this](auto e) { emit message(QString("BLE 服务错误 %1").arg(int(e)), true); });
        connect(s, &QLowEnergyService::stateChanged, context, [this, s, rx, tx, c](auto state) {
            if (state != QLowEnergyService::RemoteServiceDiscovered)
                return;
            auto in = s->characteristic(rx), out = s->characteristic(tx);
            if (!in.isValid() || !out.isValid()) {
                failure("请核对 BLE 特征 UUID");
                return;
            }
            auto d = in.clientCharacteristicConfiguration();
            if (!d.isValid()) {
                failure("该特征不支持通知");
                return;
            }
            s->writeDescriptor(
                d, QByteArray::fromHex(in.properties().testFlag(QLowEnergyCharacteristic::Notify) ? "0100"
                                                                                                  : "0200"));
            write = [s, out, c](const QByteArray &b) {
                if (b.size() > qMax(20, c->mtu() - 3))
                    return false;
                s->writeCharacteristic(out, b,
                                       out.properties().testFlag(QLowEnergyCharacteristic::Write)
                                           ? QLowEnergyService::WriteWithResponse
                                           : QLowEnergyService::WriteWithoutResponse);
                return true;
            };
            connected("BLE · " + c->remoteName());
        });
        connect(s, &QLowEnergyService::characteristicChanged, context, [this, rx](auto ch, QByteArray b) {
            if (ch.uuid() == rx)
                emit received(b, "BLE");
        });
        s->discoverDetails();
    });
    cleanup = [c] { c->disconnectFromDevice(); };
    c->connectToDevice();
    return active();
#endif
}
