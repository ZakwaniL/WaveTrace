#pragma once
#include <QStringView>
#include <QByteArray>

// Validate each token independently. A nibble must never borrow its pair from another byte.
inline QByteArray parseHexInput(QStringView value, bool semicolon = false) {
    QByteArray bytes;
    bytes.reserve(value.size() / 2);
    bool fresh = true;
    int high = -1;
    for (qsizetype i = 0; i < value.size(); ++i) {
        const auto c = value[i];
        if (c.isSpace() || c == ',' || c.unicode() == 0xff0c || (semicolon && c == ';')) {
            if (high != -1) return {};
            fresh = true;
            continue;
        }
        if (fresh && c == '0' && i + 1 < value.size() && value[i+1].toLower() == 'x') {
            ++i;
            if (++i >= value.size()) return {};
        }
        fresh = false;
        const ushort u = value[i].unicode();
        const int d = u >= '0' && u <= '9' ? u-'0' : u >= 'A' && u <= 'F' ? u-'A'+10 :
                      u >= 'a' && u <= 'f' ? u-'a'+10 : -1;
        if (d < 0) return {};
        if (high < 0) high = d;
        else {
            bytes.append(char((high << 4) | d));
            high = -1;
        }
    }
    return high < 0 ? bytes : QByteArray{};
}
