#include "spectrum.h"

#include <QVariant>
#include <algorithm>
#include <cmath>
#include <complex>
#include <numeric>

namespace wavetrace::analysis {
// 基 2 FFT。单边幅值用窗函数的相干增益修正，直流和奈奎斯特频点不翻倍。
std::vector<double> spectrum(const std::vector<double> &input, bool hann, bool removeDc) {
    const int n = int(input.size());
    if (n < 4 || (n & (n - 1)))
        return {};
    const double mean = removeDc ? std::accumulate(input.begin(), input.end(), 0.) / n : 0.;
    std::vector<std::complex<double>> bins(n);
    double gain = 0;
    for (int i = 0; i < n; ++i) {
        double w = hann ? (.5 - .5 * std::cos(2 * pi * i / (n - 1))) : 1;
        gain += w;
        bins[i] = (input[i] - mean) * w;
    }
    for (int i = 1, j = 0; i < n; ++i) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
            std::swap(bins[i], bins[j]);
    }
    for (int len = 2; len <= n; len *= 2) {
        const auto step = std::polar(1., -2 * pi / len);
        for (int first = 0; first < n; first += len) {
            std::complex<double> w = 1.;
            for (int j = first; j < first + len / 2; ++j) {
                const auto t = bins[j + len / 2] * w;
                bins[j + len / 2] = bins[j] - t;
                bins[j] += t;
                w *= step;
            }
        }
    }
    std::vector<double> result(n / 2 + 1);
    for (int k = 0; k <= n / 2; ++k)
        result[k] = std::abs(bins[k]) * (k == 0 || k == n / 2 ? 1. : 2.) / gain;
    return result;
}

SpectrumView::SpectrumView() {
    setProperty("webCanvas", "fft");
    setMinimumSize(260, 170);
}

void SpectrumView::compute(const History &h, int channel, int n, double hz, bool hann, bool removeDc) {
    bins = {};
    title.clear();
    rate = 0;
    hint = "请选择有数据的通道";
    if (channel < 0 || channel >= h.names.size())
        return;
    std::vector<double> in;
    std::vector<double> times;
    in.reserve(n);
    times.reserve(n);
    for (auto it = h.samples.rbegin(); it != h.samples.rend() && int(in.size()) < n; ++it)
        if (std::isfinite(it->v[channel])) {
            in.push_back(it->v[channel]);
            times.push_back(it->ms);
        }
    if (int(in.size()) < n) {
        hint = QString("等待完整采样窗口    %1 / %2").arg(int(in.size())).arg(n);
        return;
    }
    std::reverse(in.begin(), in.end());
    rate = hz;
    // 用户输入的是设备采样率（Hz）。只有时间间隔足够均匀时才根据毫秒时间估算。
    if (rate <= 0) {
        const double dt = (double(times.front()) - times.back()) / (n - 1);
        if (dt <= 0) {
            hint = "时间信息不足，请填入设备实际采样率";
            return;
        }
        for (int i = 1; i < n; ++i) {
            double gap = double(times[i - 1]) - times[i];
            if (gap <= 0 || std::abs(gap - dt) > std::max(h.clockLabel.isEmpty() ? 1.1 : 0., .25 * dt)) {
                hint = "采样间隔不均匀，请指定设备的等间隔采样率";
                return;
            }
        }
        rate = 1000. / dt;
    }
    // 工具页、终端和 CSV 共用同一批频点，避免每轮界面刷新重新转换整个数组。
    for (const auto value : spectrum(in, hann, removeDc)) {
        if (!std::isfinite(value)) {
            bins = {};
            hint = "采样幅值超出计算范围";
            return;
        }
        bins.append(value);
    }
    title = h.names[channel] + QString("    ·    %1 %2 Hz    ·    分辨率 %3 Hz")
                                   .arg(hz > 0 ? "采样率" : "估计采样率", number(rate), number(rate / n));
    hint = "频率 / Hz    ·    线性幅值";
}

QJsonObject SpectrumView::snapshot() const {
    return {{"bins", bins}, {"rate", rate}, {"title", title.left(256)}, {"hint", hint}};
}

double SpectrumView::freq(int k) const {
    return k * rate / (2 * (bins.size() - 1));
}

QByteArray SpectrumView::csv() const {
    QByteArray out("frequency_hz,amplitude\r\n");
    for (int i = 0; i < bins.size(); ++i)
        out += QByteArray::number(freq(i), 'g', 14) + ',' +
               QByteArray::number(bins.at(i).toDouble(), 'g', 14) + "\r\n";
    return out;
}

} // namespace wavetrace::analysis
