#pragma once

#include <QByteArray>
#include <QMap>
#include <QRegularExpression>
#include <QStringList>
#include <QVector>

// 保留原始字节供回放和错误定位。校验不通过的帧不产生采样值。
struct DecodedFrame {
    QByteArray raw;
    QMap<QString, double> values;
    QString description;
    QString error;
};

namespace WaveProtocol {
using Frames = QVector<DecodedFrame>;
using Bytes = QByteArray;
using Regex = QRegularExpression;

extern const Bytes powerFrame;
extern const QStringList modes;
extern const QStringList mbModes;
extern const QString numberPattern;
extern const QString namePattern;

QString hex(const Bytes &b);
QString hnum(quint64 v, int digits = 2);
Bytes parseHex(QString s);
Bytes packed(quint64 value, int count, bool little = false);
int byte(const Bytes &data, int i);
int word(const Bytes &data, int i);
Bytes crc16(const Bytes &data);

// 字段起点从帧头第一个字节计数。调用 read 前必须验证字段的完整范围。
struct Field {
    QString name;
    int start = 0;
    QString type;
    double scale = 1, bias = 0;
    QString unit;
    int bytes() const;
    double read(const Bytes &raw, bool little) const;
};

// 定长帧直接使用 fixed。变长帧总长为长度字段值加 extra，包含帧头与校验。
struct BinaryFormat {
    Bytes sync = Bytes::fromHex("aa55");
    int fixed = 9, lengthAt = 2, lengthWidth = 1, extra = 5;
    bool little = true;
    int check = 1, checkFrom = 0;
    QVector<Field> fields = {{"Seq", 3, "u8", 1, 0, ""},
                             {"Voltage", 4, "u16", 0.001, 0, "V"},
                             {"Undervoltage", 6, "bit0", 1, 0, ""}};
    int length(const Bytes &data) const;
    DecodedFrame decode(const Bytes &raw, bool power) const;
};

struct TemplateFormat {
    Regex pattern;
    QStringList names;
    bool compile(const QString &line);
};

// 每个连接或回放会话独占一个 Stream。一次传入的数据可能包含半帧或多帧。
// 切换数据源或协议时清空 pending，避免把不同来源的字节拼到同一帧。
struct Stream {
    QString mode = "auto";
    BinaryFormat binary;
    TemplateFormat tmpl;
    Bytes pending;
    QString invalid;
    int mbAddress = 0;
    Frames feed(const Bytes &data, bool messageBoundary = false);
};
} // namespace WaveProtocol
