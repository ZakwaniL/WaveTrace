#pragma once

#include "analysis_common.h"
#include <QJsonObject>
#include <cmath>

namespace wavetrace::analysis {
// 传输、录制和终端始终用主机时间。波形、姿态和频谱共享同一条采样时间轴。
struct SampleClock {
    QString mode = "host", field = "ts", unit = "ms";
    double rate = 1000;
    qint64 count = 0, skipped = 0;
    double origin = 0, last = 0;
    QString reason;

    QJsonObject settings() const {
        return {{"mode", mode}, {"rate", rate}, {"unit", unit}, {"field", field}};
    }
    QString label() const {
        if (mode == "fixed")
            return "固定 " + QString::number(rate, 'g', 9) + " Hz";
        if (mode == "device")
            return "设备 " + field + " · " + unit;
        return {};
    }
    QString configure(const QJsonObject &o) {
        SampleClock next;
        next.mode = o["mode"].toString();
        if (next.mode != "device" && next.mode != "fixed" && next.mode != "host")
            return "时基请选择 host、fixed 或 device";
        next.field = o.value("field").toString("ts").trimmed();
        next.unit = o.value("unit").toString("ms");
        next.rate = o.value("rate").toDouble(1000);
        if (next.field.isEmpty() || next.field.size() > 64 || (o.contains("field") && !o["field"].isString()) ||
            (next.mode == "device" && !o.contains("field")))
            return "请指定 1 至 64 个字符的设备时间戳字段";
        if ((o.contains("unit") && !o["unit"].isString()) ||
            !QStringList{"s", "ms", "us", "ns"}.contains(next.unit))
            return "时间戳单位请选择 s、ms、us 或 ns";
        if ((o.contains("rate") && !o["rate"].isDouble()) || (next.mode == "fixed" && !o.contains("rate")) ||
            !(next.rate >= .001 && next.rate <= 1e8))
            return "固定采样率范围为 0.001 至 100000000 Hz";
        *this = next;
        return {};
    }
    void reset() {
        count = skipped = 0;
        origin = last = 0;
        reason.clear();
    }
    double next(qint64 hostMs, const QMap<QString, double> &values) {
        double ms = double(hostMs);
        if (mode == "fixed") {
            // 从序号直接计算，不累加舍入后的小数间隔。
            ms = 1000. * count / rate;
        } else if (mode == "device") {
            auto reject = [&](const QString &why) {
                ++skipped;
                reason = why;
                return missing;
            };
            const double value = values.value(field, missing);
            if (!std::isfinite(value))
                return reject("缺少有效时间戳");
            if (std::abs(value) > 9007199254740991.)
                return reject("时间戳超出精确范围，请使用相对计时");
            if (count && value <= last)
                return reject("时间戳重复或倒退，设备重启后请清空采样");
            if (!count)
                origin = value;
            const double scale = unit == "s" ? 1000. : unit == "us" ? .001 : unit == "ns" ? .000001 : 1.;
            ms = (value - origin) * scale;
            if (ms > 9007199254740991.)
                return reject("设备计时跨度异常");
            last = value;
        }
        ++count;
        return ms;
    }
};
} // namespace wavetrace::analysis
