#pragma once

#include <QJsonObject>
#include <QString>

// 串口页和主窗口共用这组推荐值。驱动实际支持的速率在打开端口时确认。
namespace SerialBaud {
inline constexpr int minimum = 50;
inline constexpr int maximum = 4000000;
inline constexpr int defaultRate = 115200;
inline constexpr int presets[]{
    minimum, 75,          110,     134,     150,     200,     300,     600,    1200,   1800,   2400,
    4800,    7200,        9600,    14400,   19200,   28800,   31250,   38400,  56000,  57600,  74880,
    76800,   defaultRate, 128000,  153600,  230400,  250000,  256000,  460800, 500000, 576000, 921600,
    1000000, 1152000,     1500000, 2000000, 2500000, 3000000, 3500000, maximum};

inline constexpr bool valid(int rate) {
    return rate >= minimum && rate <= maximum;
}

// 非法值返回 0，不能通过四舍五入、截断或替换默认值改变实际通信速率。
inline int parse(const QJsonValue &input) {
    int rate = input.toInt();
    if (input.isString()) {
        const auto text = input.toString().trimmed();
        for (QChar ch : text)
            if (ch < '0' || ch > '9')
                return 0;
        rate = text.toInt();
    }
    return valid(rate) ? rate : 0;
}

// 仅在工程未指定波特率时使用默认值，显式提供的空值或非法值必须报错。
inline int fromSettings(const QJsonObject &settings) {
    const auto value = settings.value("baud");
    return value.isUndefined() ? defaultRate : parse(value);
}

inline QString requirement() {
    return QStringLiteral("波特率须为 %1 至 %2 之间的整数").arg(minimum).arg(maximum);
}
} // namespace SerialBaud
