#include "dashboard.h"
#include "web/web_dialog.h"
#include "web/canvas_model.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSlider>
#include <algorithm>
#include <cmath>

namespace wavetrace::analysis {
const QStringList kinds{"指针表", "数值", "进度条", "状态灯", "命令按钮", "参数滑块"};

bool TileConfig::exceeded(double v) const {
    if (!std::isfinite(v))
        return false;
    return (alarmMode == 1 && v < threshold) || (alarmMode == 2 && v > threshold);
}

QJsonObject TileConfig::json() const {
    return {{"field", key},           {"title", title}, {"unit", unit}, {"command", command},
            {"kind", kind},           {"low", low},     {"high", high}, {"alarm", alarmMode},
            {"threshold", threshold}, {"hex", hex},     {"crlf", crlf}};
}

void TileConfig::read(const QJsonObject &o) {
    key = o["field"].toString();
    title = o["title"].toString();
    unit = o["unit"].toString();
    command = o["command"].toString().left(4096);
    kind = std::clamp(o["kind"].toInt(), 0, 5);
    low = o["low"].toDouble();
    high = o["high"].toDouble(5);
    if (!(high > low) || !std::isfinite(high - low)) {
        low = 0;
        high = 5;
    }
    alarmMode = std::clamp(o["alarm"].toInt(), 0, 2);
    threshold = o["threshold"].toDouble(3);
    hex = o["hex"].toBool();
    crlf = o["crlf"].toBool(true);
    active = false;
}

QByteArray TileConfig::bytes(double level) const {
    QString text = command;
    text.replace("{value}", number(level, 9));
    if (hex) {
        text.remove(QRegularExpression("\\s+"));
        if (text.size() % 2 || text.contains(QRegularExpression("[^0-9a-fA-F]")))
            return {};
        return QByteArray::fromHex(text.toLatin1());
    }
    if (text.isEmpty())
        return {};
    return text.toUtf8() + (crlf ? "\r\n" : "");
}

struct Meter : QWidget, WebCanvas::Source {
    TileConfig cfg;
    double value = missing;
    QColor tone;
    History *history;
    Meter(const TileConfig &c, int i, History *h) : cfg(c), tone(color(i)), history(h) {
        setProperty("webCanvas", "meter");
        setMinimumSize(150, 98);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
    QJsonObject plotData() const override {
        QJsonArray recent;
        const int channel = history->names.indexOf(cfg.key);
        if (channel >= 0) {
            int scanned = 0;
            for (auto it = history->samples.rbegin();
                 it != history->samples.rend() && recent.size() < 128 && scanned++ < 2048; ++it)
                if (std::isfinite(it->v[channel]))
                    recent.prepend(it->v[channel]);
        }
        return {{"style", cfg.kind},     {"unit", cfg.unit.left(40)},
                {"min", cfg.low},        {"max", cfg.high},
                {"value", value},        {"color", tone.name()},
                {"trend", recent},       {"alert", cfg.exceeded(value)},
                {"alarm", cfg.alarmMode}};
    }
};

Dashboard::Dashboard(History *h) : live(h) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *bar = new QHBoxLayout;
    button(bar, "添加控件", [this] { edit(-1); });
    button(bar, "自动布局", [this] {
        if (!automatic &&
            WebDialog::question(this, "自动布局", "将替换当前控件与报警配置，继续吗？") != WebDialog::Yes)
            return;
        automatic = true;
        configs.clear();
        sync();
    });
    auto *cols = new QComboBox;
    cols->addItems({"两列", "三列", "四列"});
    cols->setCurrentIndex(1);
    connect(cols, &QComboBox::currentIndexChanged, this, [this](int i) {
        columns = i + 2;
        rebuild();
    });
    cols->setObjectName("dashboardColumns");
    bar->addWidget(cols);
    bar->addStretch();
    bar->addWidget(new QLabel("编辑控件可设置阈值、单位和命令"));
    layout->addLayout(bar);
    area = new QScrollArea;
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    layout->addWidget(area, 1);
    rebuild();
}

void Dashboard::edit(int i) {
    if (i < 0 && configs.size() >= 24) {
        WebDialog::information(this, "仪表盘", "最多放置 24 个控件。");
        return;
    }
    auto cfg = i >= 0 ? configs[i] : TileConfig{};
    QDialog box(this);
    box.setWindowTitle(i >= 0 ? "编辑控件" : "新建控件");
    box.setMinimumWidth(350);
    auto *f = new QFormLayout(&box);
    auto *kind = new QComboBox;
    kind->addItems(kinds);
    kind->setCurrentIndex(cfg.kind);
    f->addRow("显示方式", kind);
    auto *key = new QComboBox;
    key->setEditable(true);
    key->addItems(live->names);
    if (!cfg.key.isEmpty())
        key->setEditText(cfg.key);
    f->addRow("遥测字段", key);
    auto *title = new QLineEdit(cfg.title);
    title->setPlaceholderText("默认使用字段名");
    f->addRow("控件名称", title);
    auto *unit = new QLineEdit(cfg.unit);
    f->addRow("单位", unit);
    auto *low = decimal(cfg.low), *high = decimal(cfg.high);
    f->addRow("最小值", low);
    f->addRow("最大值", high);
    auto *mode = new QComboBox;
    mode->addItems({"关闭", "低于阈值报警", "高于阈值报警"});
    mode->setCurrentIndex(cfg.alarmMode);
    f->addRow("越限规则", mode);
    auto *threshold = decimal(cfg.threshold);
    f->addRow("阈值", threshold);
    auto *command = new QLineEdit(cfg.command);
    command->setMaxLength(4096);
    command->setPlaceholderText("例如 SET={value}");
    auto *hex = new QCheckBox("HEX 字节");
    hex->setChecked(cfg.hex);
    auto *crlf = new QCheckBox("文本末尾添加 CRLF");
    crlf->setChecked(cfg.crlf);
    f->addRow("发送内容", command);
    f->addRow(hex);
    f->addRow(crlf);
    auto adjust = [=] {
        int k = kind->currentIndex();
        key->setEnabled(k < 4);
        unit->setEnabled(k < 4);
        low->setEnabled(k == 0 || k == 2 || k == 5);
        high->setEnabled(low->isEnabled());
        mode->setEnabled(k < 4);
        threshold->setEnabled(k < 4);
        command->setEnabled(k >= 4);
        hex->setEnabled(k == 4);
        crlf->setEnabled(k == 5 || (k == 4 && !hex->isChecked()));
    };
    connect(kind, &QComboBox::currentIndexChanged, &box, adjust);
    connect(hex, &QCheckBox::toggled, &box, adjust);
    adjust();
    if (!acceptDialog(box, f))
        return;
    cfg.key = key->currentText().trimmed();
    cfg.kind = kind->currentIndex();
    cfg.title = title->text().trimmed();
    cfg.unit = unit->text();
    cfg.low = low->value();
    cfg.high = high->value();
    cfg.threshold = threshold->value();
    cfg.alarmMode = cfg.kind < 4 ? mode->currentIndex() : 0;
    cfg.active = false;
    cfg.command = command->text();
    cfg.hex = cfg.kind == 4 && hex->isChecked();
    cfg.crlf = crlf->isChecked();
    if ((cfg.kind < 4 && cfg.key.isEmpty()) || cfg.low >= cfg.high ||
        (cfg.kind >= 4 && cfg.bytes(cfg.low).isEmpty()) ||
        (cfg.kind == 5 && !cfg.command.contains("{value}"))) {
        WebDialog::warning(
            this, "配置无效",
            "请选择字段，确认量程有效。命令不能为空，HEX 需完整字节，参数滑块需包含 {value}。");
        return;
    }
    automatic = false;
    if (i < 0)
        configs.push_back(cfg);
    else
        configs[i] = cfg;
    rebuild();
}

void Dashboard::popup(int i, QPushButton *) {
    enum Operation { Edit, Earlier, Later, Remove };
    auto selected = WebDialog::menu(this, "仪表操作", {"编辑", "前移", "后移", "移除"},
                                    {true, i > 0, i + 1 < int(configs.size()), true});
    if (selected < 0 || i >= int(configs.size()))
        return;
    if (selected == Edit) {
        edit(i);
        return;
    }
    automatic = false;
    if (selected == Remove)
        configs.erase(configs.begin() + i);
    else if (selected == Earlier && i > 0)
        std::swap(configs[i - 1], configs[i]);
    else if (selected == Later && i + 1 < int(configs.size()))
        std::swap(configs[i + 1], configs[i]);
    rebuild();
}

void Dashboard::rebuild() {
    auto *content = new QWidget;
    gridLayout = new QGridLayout(content);
    gridLayout->setContentsMargins(0, 0, 0, 0);
    gridLayout->setSpacing(9);
    meters.clear();
    if (configs.empty()) {
        auto *label = new QLabel(automatic ? "等待遥测字段，或手动添加控件" : "点击“添加控件”创建仪表或命令");
        label->setAlignment(Qt::AlignCenter);
        gridLayout->addWidget(label);
    }
    for (int i = 0; i < int(configs.size()); ++i) {
        auto c = configs[i];
        auto *card = new QFrame;
        card->setFrameShape(QFrame::StyledPanel);
        auto *v = new QVBoxLayout(card);
        v->setContentsMargins(6, 5, 6, 6);
        v->setSpacing(4);
        auto *h = new QHBoxLayout;
        QString text = c.title.isEmpty() ? (c.kind >= 4 ? kinds[c.kind] : c.key) : c.title;
        auto *caption = new QLabel(text);
        caption->setTextFormat(Qt::PlainText);
        caption->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        caption->setToolTip(c.kind >= 4 ? c.command : c.key);
        h->addWidget(caption, 1);
        auto *menu = new QPushButton("···");
        menu->setMaximumWidth(44);
        connect(menu, &QPushButton::clicked, this, [this, i, menu] { popup(i, menu); });
        h->addWidget(menu);
        v->addLayout(h);
        if (c.kind < 4) {
            auto *meter = new Meter(c, i, live);
            v->addWidget(meter, 1);
            meters.push_back(meter);
            if (c.alarmMode) {
                auto *rule =
                    new QLabel(QString("%1 %2 %3 报警")
                                   .arg(c.alarmMode == 1 ? "低于" : "高于", number(c.threshold), c.unit));
                rule->setTextFormat(Qt::PlainText);
                v->addWidget(rule);
            }
        } else {
            auto *slider = new QSlider(Qt::Horizontal);
            slider->setRange(0, 1000);
            slider->setVisible(c.kind == 5);
            auto *preview = new QLabel;
            preview->setTextFormat(Qt::PlainText);
            preview->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            preview->setAlignment(Qt::AlignCenter);
            auto bytes = [slider, c] { return c.bytes(c.low + (c.high - c.low) * slider->value() / 1000.); };
            auto show = [preview, c, bytes] {
                const auto b = bytes();
                QString s =
                    c.hex ? QString::fromLatin1(b.toHex(' ').toUpper()) : QString::fromUtf8(b).trimmed();
                preview->setText(s);
                preview->setToolTip(QString::fromLatin1(b.toHex(' ').toUpper()));
            };
            connect(slider, &QSlider::valueChanged, preview, show);
            show();
            v->addStretch();
            v->addWidget(preview);
            v->addWidget(slider);
            button(v, "发送命令", [this, bytes] {
                auto b = bytes();
                if (send && !b.isEmpty())
                    send(b);
            });
            v->addStretch();
        }
        gridLayout->addWidget(card, i / columns, i % columns);
    }
    for (int j = 0; j < std::min(columns, int(configs.size())); ++j)
        gridLayout->setColumnStretch(j, 1);
    if (auto *old = area->takeWidget()) {
        old->hide();
        old->deleteLater();
    }
    area->setWidget(content);
    refresh();
}

void Dashboard::sync() {
    if (automatic) {
        configs.clear();
        for (int i = 0; i < std::min(6, int(live->names.size())); ++i) {
            TileConfig c;
            c.key = live->names[i];
            c.kind = i % 3;
            if (c.key == "Voltage") {
                c.kind = 0;
                c.unit = "V";
            }
            if (c.key == "Undervoltage") {
                c.kind = 3;
                c.title = "欠压标志";
            }
            if (c.key == "Seq") {
                c.kind = 1;
                c.title = "序号";
            }
            double v = live->latest[i];
            if (std::isfinite(v) && (v < 0 || v > 5)) {
                c.high = std::max(1., std::abs(v) * 1.5);
                c.low = -c.high;
            }
            configs.push_back(c);
        }
    }
    rebuild();
}

void Dashboard::refresh() {
    for (auto *m : meters) {
        auto i = live->names.indexOf(m->cfg.key);
        m->value = i < 0 ? missing : live->latest[i];
    }
}

// 只在进入越限区间时发出报警，连续越限的后续帧不重复通知。
void Dashboard::check(quint64 id, const QMap<QString, double> &values) {
    QStringList result;
    for (auto &c : configs)
        if (c.alarmMode && c.kind < 4 && values.contains(c.key)) {
            auto x = values.value(c.key);
            bool active = c.exceeded(x);
            if (active && !c.active)
                result << QString("%1 %2 %3 %4 %5")
                              .arg(c.key, number(x), c.alarmMode == 1 ? "低于" : "高于", number(c.threshold),
                                   c.unit);
            c.active = active;
        }
    if (notify && !result.isEmpty())
        notify(id, result.join(" · "));
}

} // namespace wavetrace::analysis
