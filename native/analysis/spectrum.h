#pragma once

#include "analysis_common.h"

#include <QJsonArray>
#include <QJsonObject>
#include <vector>

namespace wavetrace::analysis {
std::vector<double> spectrum(const std::vector<double> &input, bool hann, bool removeDc);

struct SpectrumView : QWidget {
    QJsonArray bins;
    double rate = 0;
    QString title, hint;
    SpectrumView();
    void compute(const History &h, int channel, int n, double hz, bool hann, bool removeDc);
    QJsonObject snapshot() const;
    double freq(int k) const;
    QByteArray csv() const;
};
} // namespace wavetrace::analysis
