#pragma once

#include "streamdecoder.h"

namespace WaveProtocol {
// 顺序与协议下拉框和工程文件中保存的索引保持一致。
enum MbLink { RTU, ASCII, TCP };

struct ModbusFunction {
    int code;
    QString title;
    QStringList labels;
    QStringList defaults;
};
extern const QVector<ModbusFunction> functions;

struct ModbusPacket {
    int unit = -1, transaction = -1, code = -1;
    bool response = false, exception = false;
    Bytes pdu;
    QVector<int> registers;
    DecodedFrame frame;
};

// 构造请求时按 base 转为零基地址，参数越界时抛出供界面展示的 QString。
Bytes buildPdu(const ModbusFunction &op, const QStringList &args, int base);
Bytes wrap(const Bytes &pdu, int link, int unit, int tid);

// direction 为 0 自动判断、1 请求、2 响应。异常帧和解析失败均保留原始报文。
ModbusPacket decodeModbus(const Bytes &raw, int link, int firstAddress = 0, int direction = 0);

// 正值为候选帧长，0 表示继续等待，负值表示无法分帧，需要重新同步。
int rtuLength(const Bytes &b);
} // namespace WaveProtocol
