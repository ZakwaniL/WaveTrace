#include "analysis.h"
#include "attitude.h"
#include "spectrum.h"
#include "wave_scope.h"
#include "web/canvas_model.h"

#include <QApplication>
#include <cmath>

using namespace wavetrace::analysis;

bool analysisSelfTest(QString *error) {
    auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return false;
    };
    auto equal = [](double a, double b) { return std::abs(a - b) < .001; };
    Orientation att;
    if (!att.feed(0, {{"Q_W", 3}, {"Q_X", 0}, {"Q_Y", 0}, {"Q_Z", 3}}) || !equal(angles(att.raw).z(), 90))
        return fail("四元数解算失败");
    att.feed(10, {{"roll", 90}, {"pitch", 0}, {"yaw", 0}});
    att.reference = att.raw;
    att.relative = true;
    att.feed(20, {{"roll", 90}, {"pitch", 0}, {"yaw", 28}});
    if (!equal(angles(att.shown()).y(), 28))
        return fail("相对归零失败");
    att.clear();
    QMap<QString, double> imu{{"ax", 0}, {"ay", 0}, {"az", 1}, {"gx", 0}, {"gy", 0}, {"gz", 50}};
    att.feed(1000, imu);
    att.feed(1100, imu);
    if (!equal(angles(att.raw).z(), 5))
        return fail("IMU 积分失败");
    std::vector<double> x;
    for (int i = 0; i < 256; ++i)
        x.push_back(1.5 + 2.5 * std::sin(2 * pi * 17 * i / 256));
    auto bins = spectrum(x, true, true);
    if (bins.size() != 129 || !equal(bins[17], 2.5) || bins[0] > .01)
        return fail("FFT 幅值不正确");
    History h;
    h.append(1000, 1, {{"A", 1}});
    h.append(1000, 2, {{"B", 2}});
    h.append(1500, 3, {{"A", 4}});
    if (h.samples.size() != 3 || std::isfinite(h.samples[1].v[0]))
        return fail("稀疏通道失败");
    if (qobject_cast<QApplication *>(QCoreApplication::instance())) {
        Scope test(&h);
        test.freeze();
        h.append(130000, 4, {{"A", 0}});
        auto csv = test.csv();
        if (!csv.contains(",1000,1,1,\r\n") || !csv.contains(",1000,2,,2\r\n") || csv.contains(",130000,"))
            return fail("冻结快照或同毫秒数据丢失");
        const auto chart = WebCanvas::describe(&test);
        const auto plots = chart["channels"].toArray();
        if (chart["instrument"] != "scope" || plots.size() != 2 ||
            plots.at(0).toObject()["count"].toInt() != 2 || plots.at(1).toObject()["last"].toInt() != 2)
            return fail("网页波形快照错误");
        if (!WebCanvas::apply(&test, {{"op", "cursor"}, {"ms", 1000}}) ||
            !WebCanvas::apply(&test, {{"op", "cursor"}, {"ms", 1500}, {"secondary", true}}) || !test.a ||
            !test.b || test.a->id != 1 || test.b->id != 3 ||
            !WebCanvas::apply(&test, {{"op", "zoom"}, {"anchor", 1}, {"steps", 1}}) || test.span != 8000 ||
            test.right() != 1500 || test.renderImage().isNull())
            return fail("网页双游标定位、缩放或波形导出错误");
        if (WebCanvas::apply(&test, {{"op", "channel"}, {"index", -1}}) ||
            WebCanvas::apply(&test, {{"op", "cursor"}, {"ms", 130000}}))
            return fail("无效波形指令未被拒绝");
        QVector<double> dense(12000, 0.);
        dense[1] = 8.;
        dense[2] = -6.;
        const auto compressed = WebCanvas::trend(dense);
        if (compressed.size() >= dense.size() * 2 || compressed.at(3) != 8 || compressed.at(5) != -6)
            return fail("缩放后丢失尖峰或顺序错误");
        AxisView axis(&att);
        if (!WebCanvas::describe(&axis)["valid"].toBool() ||
            WebCanvas::describe(&axis)["quaternion"].toArray().size() != 4)
            return fail("网页姿态数据缺失");
        AnalysisPanel panel;
        int alarms = 0;
        QObject::connect(&panel, &AnalysisPanel::alarm, [&alarms] { ++alarms; });
        panel.setSettings({{"trigger", 1}, {"triggerField", "A"}, {"level", 3.}, {"window", 30},
                           {"fftSize", 256}, {"fftField", "B"}});
        for (int i = 0; i < 256; ++i)
            panel.addSample(1000 + 10 * i, i, {{"A", i < 10 ? 2. : 4.}, {"B", x[i]}});
        if (alarms != 1 || panel.settings()["window"].toInt() != 30)
            return fail("阈值触发或工程恢复失败");
        panel.selectFrame(55);
        for (int page = 0; page < 3; ++page)
            panel.setPage(page);
        const auto initial = panel.spectrumState();
        const auto initialBins = initial["bins"].toArray();
        if (initial["channel"] != "B" || initial["rate"] != 100 || initialBins.size() != 129 ||
            !equal(initialBins.at(17).toDouble(), 2.5))
            return fail("频谱通道、采样率估计或幅值错误");
        panel.setSpectrumPaused(true);
        panel.addSample(3560, 256, {{"A", 3.}, {"B", 1000.}});
        panel.setSpectrumChannel("A");
        const auto held = panel.spectrumState();
        if (!held["paused"].toBool() || held["channel"] != "B" || held["bins"].toArray() != initialBins)
            return fail("暂停频谱期间样本或通道改变");
        panel.setPage(0);
        panel.setSpectrumPaused(false);
        panel.setSpectrumChannel("A");
        panel.setSpectrumChannel("unknown");
        const auto resumed = panel.spectrumState();
        if (resumed["paused"].toBool(true) || resumed["channel"] != "A" || panel.settings()["fftField"] != "A" ||
            resumed["bins"].toArray() == initialBins)
            return fail("切出频谱页后无法恢复或更换通道");
        panel.setSpectrumPaused(true);
        panel.clearData();
        const auto cleared = panel.spectrumState();
        if (cleared["paused"].toBool(true) || !cleared["channels"].toArray().isEmpty() ||
            !cleared["bins"].toArray().isEmpty() || !cleared["title"].toString().isEmpty() ||
            cleared["rate"] != 0 || cleared["hint"].toString().isEmpty())
            return fail("重置后频谱未清空");
        const QJsonObject orientation{{"mapping", QJsonArray{"x", "y", "z", "wx", "wy", "wz"}},
                                      {"mps", true},
                                      {"radians", true},
                                      {"blend", .25}};
        panel.setSettings(orientation);
        if (panel.orientationSettings() != orientation)
            return fail("终端姿态参数与六轴配置不一致");
        const auto saved = panel.settings();
        for (auto it = orientation.cbegin(); it != orientation.cend(); ++it)
            if (saved[it.key()] != it.value())
                return fail("工程中的姿态参数未保留");
    }
    return true;
}
