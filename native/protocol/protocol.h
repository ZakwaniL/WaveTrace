#pragma once

#include "streamdecoder.h"

#include <QJsonObject>
#include <QWidget>
#include <functional>
#include <memory>

// 协议工作台。仅在 Qt 主线程调用，字节收发由外层会话负责。
class ProtocolPanel : public QWidget {
    Q_OBJECT
public:
    explicit ProtocolPanel(QWidget *parent = nullptr);
    ~ProtocolPanel() override;
    void setPage(int page); // 0 协议编辑器，1 CRC/LRC，2 Modbus。
    bool selectModbusTab(int tab);
    // 按接收顺序传入字节块。保留尚未完成的帧，返回本次解出的全部帧。
    QVector<DecodedFrame> feed(const QByteArray &data, bool messageBoundary = false);
    WaveProtocol::Stream independentStream() const;
    const QByteArray &pendingBytes() const;
    void restorePending(const QByteArray &bytes);
    void resetStream();
    void setMode(const QString &mode);
    QString mode() const;
    void inspectBytes(const QByteArray &data); // 仅用于离线预览，不修改接收流。
    QJsonObject settings() const;
    void setSettings(const QJsonObject &object);
    // 回放只应用录制的协议参数，保留本窗口的 Modbus 从站寄存器。
    void setPlaybackSettings(const QJsonObject &object);
    void stopPolling(); // 断开、切换连接或进入回放前调用，取消挂起的事务。
    void bindModbus(std::function<QJsonObject()> state, std::function<bool(const QByteArray &)> send);
    void feedModbusSerial(const QByteArray &bytes);
    void stopModbus(bool serialOnly = false);
    QJsonObject modbusStatus(bool values = true) const;
    QJsonObject modbusCommand(const QJsonObject &input);

signals:
    // 填入发送区和实际发送是两个独立动作，前者不触发设备写入。
    void prepareSend(const QByteArray &data);
    void modeChanged(const QString &mode);
    void modbusAddressChanged();

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
