#pragma once

#include "common_p.h"
#include <QMap>

namespace wt::tools_private {
// HEX 按稀疏地址保存，end() 是不含末字节的上界。仅在导出 BIN 时填补地址空洞。
// 烧录页与文件页共享同一套地址冲突、入口记录和长度校验。
struct Firmware {
    QMap<quint32, QByteArray> segments;
    QByteArray start;
    quint64 byteCount = 0;
    quint64 low() const { return segments.isEmpty() ? 0 : segments.firstKey(); }
    quint64 end() const {
        return segments.isEmpty() ? 0 : quint64(segments.lastKey()) + segments.last().size();
    }
    bool insert(quint64 addr, const QByteArray &data, QString &why) {
        if (data.isEmpty())
            return true;
        if (addr + data.size() > 0x100000000ULL) {
            why = "地址超出 32 位范围。";
            return false;
        }
        auto after = segments.lowerBound(quint32(addr));
        if (after != segments.end() && addr + data.size() > after.key()) {
            why = "地址冲突 0x" + hx(after.key(), 8);
            return false;
        }
        if (after != segments.begin()) {
            auto before = std::prev(after);
            quint64 next = quint64(before.key()) + before.value().size();
            if (next > addr) {
                why = "地址冲突 0x" + hx(addr, 8);
                return false;
            }
            if (next == addr) {
                before.value() += data;
                byteCount += data.size();
                return true;
            }
        }
        if (segments.size() > 250000) {
            why = "固件片段过多。";
            return false;
        }
        segments.insert(quint32(addr), data);
        byteCount += data.size();
        return true;
    }
    bool hasByte(quint64 addr, quint8 &value) const {
        if (addr > 0xffffffffULL)
            return false;
        auto it = segments.upperBound(quint32(addr));
        if (it == segments.cbegin())
            return false;
        --it;
        auto j = addr - it.key();
        if (j >= quint64(it.value().size()))
            return false;
        value = quint8(it.value().at(qsizetype(j)));
        return true;
    }
};

extern const QString firmwareFilter;
QByteArray asIntelHex(const Firmware &firmware);
bool loadFirmware(const QString &name, QString base, Firmware &out, QString &why);
QString firmwareSummary(const Firmware &fw);
} // namespace wt::tools_private
