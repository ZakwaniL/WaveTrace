#include "analysis_common.h"
#include "web/web_dialog.h"

#include <QBoxLayout>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QPainter>
#include <QPushButton>
#include <QSaveFile>
#include <algorithm>
#include <cmath>
#include <utility>

namespace wavetrace::analysis {
const QColor colors[] = {QColor("#56dfc2"), QColor("#70adff"), QColor("#ffc574"), QColor("#e696fd"),
                         QColor("#ff8b98"), QColor("#a1df72"), QColor("#63d7ff"), QColor("#c3afff"),
                         QColor("#ffd7ea"), QColor("#fed75e"), QColor("#80f4f4"), QColor("#ffa688"),
                         QColor("#dadbff"), QColor("#b5f6b2"), QColor("#e3ed7c"), QColor("#fafafa")};
QColor color(int index) {
    return colors[index % 16];
}
QString number(double v, int digits) {
    return std::isfinite(v) ? QString::number(v, 'g', digits) : QStringLiteral("—");
}
QString shorten(const QPainter &p, const QString &s, int width) {
    return p.fontMetrics().elidedText(s, Qt::ElideMiddle, qMax(1, width));
}
QDoubleSpinBox *decimal(double value, double lo, double hi, int digits) {
    auto *s = new QDoubleSpinBox;
    s->setDecimals(digits);
    s->setRange(lo, hi);
    s->setValue(value);
    s->setKeyboardTracking(false);
    return s;
}
bool acceptDialog(QDialog &box, QFormLayout *form) {
    form->addRow(WebDialog::actions(box));
    return WebDialog::exec(box) == QDialog::Accepted;
}
QPushButton *button(QBoxLayout *layout, const QString &text, std::function<void()> fn) {
    auto *b = new QPushButton(text);
    layout->addWidget(b);
    QObject::connect(b, &QPushButton::clicked, b, [fn = std::move(fn)] { fn(); });
    return b;
}
void saveCsv(QWidget *parent, const QString &name, const QByteArray &data) {
    const auto path = QFileDialog::getSaveFileName(parent->window(), "导出数据", name, "CSV (*.csv)");
    if (path.isEmpty())
        return;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
        WebDialog::warning(parent, "导出失败", file.errorString());
}
QByteArray csvName(QString text) {
    if (text.startsWith('=') || text.startsWith('+') || text.startsWith('-') || text.startsWith('@'))
        text.prepend('\'');
    return '"' + text.replace("\"", "\"\"").toUtf8() + '"';
}

History::History() {
    latest.fill(missing);
}

bool History::append(qint64 ms, quint64 id, const QMap<QString, double> &input) {
    Sample s{ms, id, {}};
    s.v.fill(missing);
    bool any = false;
    for (auto it = input.cbegin(); it != input.cend(); ++it) {
        if (!std::isfinite(it.value()) || it.key().isEmpty())
            continue;
        int i = names.indexOf(it.key());
        if (i < 0) {
            if (names.size() >= maxChannels)
                continue;
            i = names.size();
            names.append(it.key());
        }
        s.v[i] = it.value();
        any = true;
    }
    if (!any)
        return false;
    if (samples.empty() || samples.back().ms <= ms) {
        samples.push_back(s);
        for (int i = 0; i < names.size(); ++i)
            if (std::isfinite(s.v[i]))
                latest[i] = s.v[i];
    } else {
        // 迟到的帧插在已有同毫秒样本之后，保留接收顺序。
        auto pos = std::upper_bound(samples.begin(), samples.end(), ms,
                                    [](qint64 t, const Sample &a) { return t < a.ms; });
        samples.insert(pos, s);
    }
    // 同时限制样本数量和缓存时长，避免高采样率或重复时间戳占用过多内存。
    while (samples.size() > 120000 || double(samples.back().ms) - samples.front().ms > 120000.)
        samples.pop_front();
    return true;
}

Samples::const_iterator History::beginAt(double start) const {
    return std::lower_bound(samples.begin(), samples.end(), start,
                            [](const Sample &s, double t) { return s.ms < t; });
}

void Stats::add(double x) {
    if (!std::isfinite(x))
        return;
    lo = n ? std::min(lo, x) : x;
    hi = n ? std::max(hi, x) : x;
    mean += (x - mean) / ++n;
    last = x;
}

} // namespace wavetrace::analysis
