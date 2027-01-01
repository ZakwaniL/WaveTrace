#include "analysis.h"
#include "attitude.h"
#include "sampling.h"
#include "spectrum.h"
#include "wave_scope.h"
#include "web/web_dialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableWidget>
#include <QRegularExpression>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

using namespace wavetrace::analysis;

// 各视图共享一个采样历史，界面按 40 ms 周期合并刷新。解算、触发和报警仍逐帧执行。
struct AnalysisPanel::Impl {
    AnalysisPanel *q;
    QStackedWidget *pages;
    History live;
    SampleClock clock;
    Orientation orientation;
    Scope *scope;
    AxisView *axisView;
    SpectrumView *fft;
    QPushButton *pause, *range, *zero, *fftPause, *compare;
    QCheckBox *axes, *removeDc;
    QComboBox *period, *fftChannel, *fftSize, *fftWindow;
    QDoubleSpinBox *rate;
    QString preferredChannel;
    bool dirty = true, namesDirty = true, spectrumDirty = true;
    QString mathLeft, mathRight, mathName;
    int mathOp = 0;
    QString triggerName;
    int triggerMode = 0, pre = 1000, post = 0;
    double level = 0, hysteresis = 0;
    bool hold = false;
    bool repeat = false;
    int holdoff = 100;
    double rearmAt = missing;
    TriggerDetector detector;
    // 实时采集用单次计时器处理静默，回放仅按录制时间推进。
    std::optional<Sample> pendingTrigger;
    Scope::Link pendingLink{};
    bool replayMode = false;
    QTimer captureDeadline;

    explicit Impl(AnalysisPanel *parent) : q(parent) {
        auto *root = new QVBoxLayout(parent);
        root->setContentsMargins(0, 0, 0, 0);
        pages = new QStackedWidget;
        root->addWidget(pages);
        scope = new Scope(&live);
        axisView = new AxisView(&orientation);
        fft = new SpectrumView;
        setupScope();
        setupOrientation();
        setupSpectrum();
        captureDeadline.setSingleShot(true);
        captureDeadline.setTimerType(Qt::PreciseTimer);
        QObject::connect(&captureDeadline, &QTimer::timeout, parent, [this] {
            completeCapture(clock.mode != "host");
        });
        auto *timer = new QTimer(parent);
        QObject::connect(timer, &QTimer::timeout, parent, [this] {
            // 控件状态可合并刷新，FFT 只在有可见视图请求时计算。
            if (dirty)
                refresh();
        });
        timer->start(40);
    }
    QHBoxLayout *makePage(QWidget *body) {
        auto *page = new QWidget;
        auto *layout = new QVBoxLayout(page);
        layout->setContentsMargins(0, 0, 0, 0);
        auto *bar = new QHBoxLayout;
        bar->setSpacing(6);
        layout->addLayout(bar);
        layout->addWidget(body, 1);
        pages->addWidget(page);
        return bar;
    }
    void setupScope() {
        auto *bar = makePage(scope);
        pause = button(bar, "暂停", [this] {
            if (scope->browsing) {
                scope->returnToCapture();
            } else if (scope->paused) {
                scope->resume();
            } else
                scope->freeze();
        });
        scope->change = [this] {
            resetPending();
            period->setEnabled(!scope->capture);
            pause->setText(scope->browsing ? "返回捕获" : scope->capture ? "重新布防" : scope->paused ? "继续" : "暂停");
        };
        scope->select = [this](quint64 id) { emit q->frameSelected(id); };
        scope->inspect = [this](quint64 id) { inspectDialog(id); };
        period = new QComboBox;
        for (int seconds : {1, 5, 10, 30, 60, 120})
            period->addItem(QString("%1 s").arg(seconds), seconds);
        period->setCurrentIndex(2);
        QObject::connect(period, &QComboBox::currentIndexChanged, q, [this] {
            scope->seconds = period->currentData().toInt();
            scope->resetView();
        });
        bar->addWidget(period);
        button(bar, "时基", [this] { clockDialog(); })->setToolTip("主机时间、设备时间戳或固定采样率");
        range = button(bar, "自动量程", [this] {
            QDialog box(q);
            box.setWindowTitle("波形纵轴量程");
            auto *form = new QFormLayout(&box);
            auto *fixed = new QCheckBox("固定纵轴");
            fixed->setChecked(scope->manual);
            auto *lo = decimal(scope->yLow), *hi = decimal(scope->yHigh);
            form->addRow(fixed);
            form->addRow("下限", lo);
            form->addRow("上限", hi);
            auto *choices = new QHBoxLayout;
            for (int v : {1, 5, 12, 24})
                button(choices, "0–" + QString::number(v), [=] {
                    lo->setValue(0);
                    hi->setValue(v);
                    fixed->setChecked(true);
                });
            form->addRow("预设", choices);
            if (!acceptDialog(box, form))
                return;
            if (lo->value() >= hi->value()) {
                WebDialog::warning(q, "量程无效", "下限必须小于上限。");
                return;
            }
            scope->manual = fixed->isChecked();
            scope->yLow = lo->value();
            scope->yHigh = hi->value();
            range->setText(scope->manual ? "固定量程" : "自动量程");
        });
        button(bar, "统计", [this] { statsDialog(); });
        button(bar, "运算", [this] { mathDialog(); });
        button(bar, "触发", [this] { triggerDialog(); });
        button(bar, "定位", [this] { inspectDialog(0); })->setToolTip("查看触发快照、解码异常和关联报文");
        compare = button(bar, "对比", [this] { compareDialog(); });
        bar->addStretch();
        button(bar, "CSV", [this] {
            if (scope->dataSet().samples.empty())
                return;
            saveCsv(q, "wave.csv", scope->csv());
        })->setToolTip("导出可见窗口的原始采样");
        button(bar, "PNG", [this] {
            auto pixmap = scope->renderImage();
            auto path = QFileDialog::getSaveFileName(q->window(), "保存波形", "wave.png", "PNG (*.png)");
            if (!path.isEmpty() && !pixmap.save(path, "PNG"))
                WebDialog::warning(q, "导出失败", "无法保存图片。");
        });
    }
    void clockDialog() {
        QDialog box(q);
        box.setWindowTitle("采样时基");
        auto *form = new QFormLayout(&box);
        auto *mode = new QComboBox;
        mode->addItem("主机接收时间", "host");
        mode->addItem("设备时间戳", "device");
        mode->addItem("固定采样率", "fixed");
        mode->setCurrentIndex(mode->findData(clock.mode));
        auto *name = field(clock.field);
        name->lineEdit()->setMaxLength(64);
        auto *unit = new QComboBox;
        unit->addItems({"s", "ms", "us", "ns"});
        unit->setCurrentText(clock.unit);
        auto *hz = decimal(clock.rate, .001, 1e8, 3);
        hz->setSuffix(" Hz");
        auto *hint = new QLabel;
        form->addRow("时间来源", mode);
        form->addRow("时间字段", name);
        form->addRow("字段单位", unit);
        form->addRow("采样率", hz);
        form->addRow(hint);
        form->addRow(new QLabel("更换时基会重置采样和快照。终端与录制仍使用主机时间。"));
        auto sync = [=] {
            const auto current = mode->currentData().toString();
            name->setEnabled(current == "device");
            unit->setEnabled(current == "device");
            hz->setEnabled(current == "fixed");
            hint->setText(current == "host" ? "同一接收批次的多帧可能共用时间。"
                          : current == "fixed" ? "按每帧一个采样点、固定间隔计算。丢帧会影响测量结果。"
                          : "字段需严格递增。缺失、重复或倒退的帧仅保留在终端。");
        };
        QObject::connect(mode, &QComboBox::currentIndexChanged, &box, sync);
        sync();
        if (!acceptDialog(box, form))
            return;
        const bool device = mode->currentData() == "device";
        const auto result = q->scopeCommand({{"action", "timebase"}, {"mode", mode->currentData().toString()},
                                             {"field", device ? name->currentText().trimmed() : clock.field},
                                             {"unit", unit->currentText()}, {"rate", hz->value()}});
        if (!result["ok"].toBool())
            WebDialog::warning(q, "时基无效", result["error"].toString());
    }
    void inspectDialog(quint64 selected) {
        QDialog box(q);
        box.setWindowTitle("快照与解码异常");
        auto *form = new QFormLayout(&box);
        auto *list = new QComboBox(&box);
        auto *detail = new QPlainTextEdit(&box);
        detail->setReadOnly(true);
        // 冻结选项和帧号，避免连续捕获淘汰旧项后，相同位置指向了另一帧。
        for (auto it = scope->captures.crbegin(); it != scope->captures.crend(); ++it)
            list->addItem(QString("触发 #%1 · %2 点%3").arg(it->info.trigger.id).arg(it->data.samples.size())
                              .arg(it->info.limited ? " · 样本受限" : ""), qint64(it->info.trigger.id));
        for (auto it = scope->faults.crbegin(); it != scope->faults.crend(); ++it)
            list->addItem(QString("异常 #%1 · %2").arg(it->id).arg(it->note.left(48)), qint64(it->id));
        if (!list->count()) {
            WebDialog::information(q, "快照与解码异常", "暂无捕获和解码异常。在「触发」中勾选保存快照后即可回看。");
            return;
        }
        const int pos = list->findData(qint64(selected));
        if (pos >= 0)
            list->setCurrentIndex(pos);
        form->addRow("选择事件", list);
        form->addRow(detail);
        auto *actions = new QHBoxLayout;
        auto *go = button(actions, "定位到波形", [&box] { box.accept(); });
        button(actions, "清除快照", [this, &box] {
            if (WebDialog::question(&box, "清除快照", "清除当前会话的触发快照？原始收发记录将保留。") == WebDialog::Yes) {
                clearCaptures();
                box.reject();
            }
        })->setEnabled(!scope->captures.empty());
        button(actions, "关闭", [&box] { box.reject(); });
        form->addRow(actions);
        auto show = [=, this] {
            const auto item = scope->details(list->currentData().toLongLong(), true);
            go->setEnabled(!item.isEmpty() && item["anchor"].toInteger() > 0);
            if (item.isEmpty()) {
                detail->setPlainText("该事件已离开缓存，请重新打开定位。");
                return;
            }
            QString info = QString("主机时间 %1　接收批次 #%2　解码帧 #%3\n")
                               .arg(QDateTime::fromMSecsSinceEpoch(item["hostMs"].toInteger()).toString("HH:mm:ss.zzz"))
                               .arg(item["batch"].toInteger()).arg(item["frame"].toInteger());
            if (item["kind"] == "error")
                info += item["anchor"].toInteger() > 0 ? QString("关联相邻采样 #%1\n").arg(item["anchor"].toInteger())
                                                     : "尚无相邻采样\n";
            info += item["note"].toString() + QString("\n解码原文 HEX · %1 B%2\n%3")
                .arg(item["size"].toInteger()).arg(item["truncated"].toBool() ? " · 仅预览前 4096 B" : "")
                .arg(item["hex"].toString());
            detail->setPlainText(info);
        };
        QObject::connect(list, &QComboBox::currentIndexChanged, &box, show);
        show();
        if (WebDialog::exec(box) == QDialog::Accepted) {
            const auto id = list->currentData().toLongLong();
            const bool capture = scope->details(id)["kind"] == "capture";
            const auto result = q->scopeCommand({{"action", capture ? "capture" : "locate"}, {"frame", id}});
            if (!result["ok"].toBool())
                WebDialog::warning(q, "无法定位", result["error"].toString());
        }
    }
    void statsDialog() {
        scope->updateStats();
        QDialog box(q);
        box.setWindowTitle("可见区间统计");
        auto *layout = new QVBoxLayout(&box);
        const auto &names = scope->dataSet().names;
        auto *table = new QTableWidget(names.size(), 11);
        table->setHorizontalHeaderLabels({"通道", "样本", "峰峰值", "频率 Hz", "周期 ms", "占空比 %", "测量状态",
                                          "最小值", "最大值", "均值", "末值"});
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->verticalHeader()->hide();
        for (int j = 0; j < names.size(); ++j) {
            auto s = scope->stats[j];
            const auto m = measurePulse(scope->dataSet(), j, scope->left(), scope->right(), s);
            QStringList row{names[j], QString::number(s.n), number(s.hi - s.lo), number(m.frequencyHz),
                            number(m.periodMs), number(m.dutyPercent), m.hint, number(s.lo), number(s.hi),
                            number(s.n ? s.mean : missing), number(s.last)};
            for (int k = 0; k < row.size(); ++k)
                table->setItem(j, k, new QTableWidgetItem(row[k]));
        }
        table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        layout->addWidget(new QLabel("按当前时基估算。高电平取幅值中点以上，至少需要两个完整周期。"));
        layout->addWidget(table);
        box.resize(980, 360);
        WebDialog::exec(box);
    }
    QComboBox *field(const QString &chosen) {
        auto *c = new QComboBox;
        c->setEditable(true);
        c->addItems(live.names);
        if (!chosen.isEmpty())
            c->setEditText(chosen);
        return c;
    }
    void mathDialog() {
        QDialog box(q);
        box.setWindowTitle("实时通道运算");
        auto *form = new QFormLayout(&box);
        auto *a = field(mathLeft), *b = field(mathRight);
        auto *op = new QComboBox;
        op->addItems({"关闭", "加法 A + B", "减法 A − B", "乘法 A × B", "除法 A ÷ B"});
        op->setCurrentIndex(mathOp);
        auto *name = new QLineEdit(mathName.isEmpty() ? QString("MATH") : mathName);
        form->addRow("运算", op);
        form->addRow("字段 A", a);
        form->addRow("字段 B", b);
        form->addRow("新通道", name);
        form->addRow(new QLabel("从下一帧开始运算，仅处理同一帧出现的字段。"));
        if (!acceptDialog(box, form))
            return;
        auto key = name->text().trimmed();
        if (op->currentIndex() && (key.isEmpty() || (key != mathName && live.names.contains(key)) ||
                                   a->currentText().isEmpty() || b->currentText().isEmpty())) {
            WebDialog::warning(q, "运算无效", "请输入有效字段和未占用的新通道名。");
            return;
        }
        mathOp = op->currentIndex();
        mathLeft = a->currentText();
        mathRight = b->currentText();
        mathName = key;
    }
    void triggerDialog() {
        QDialog box(q);
        box.setWindowTitle("波形触发");
        auto *form = new QFormLayout(&box);
        auto *fieldName = field(triggerName);
        auto *mode = new QComboBox;
        mode->addItems({"关闭", "低于阈值", "高于阈值", "上升沿", "下降沿", "双边沿"});
        mode->setCurrentIndex(triggerMode);
        auto *threshold = decimal(level);
        auto *band = decimal(hysteresis, 0, 1e12);
        auto *stop = new QCheckBox("触发时保存快照");
        stop->setChecked(hold);
        auto *continuous = new QCheckBox("连续捕获，保留最近 8 次，合计最多 24 万点");
        continuous->setChecked(repeat);
        auto *interval = new QSpinBox;
        interval->setRange(10, 60000);
        interval->setValue(holdoff);
        interval->setSuffix(" ms");
        auto duration = [](int ms) {
            auto *spin = new QSpinBox;
            spin->setRange(0, 60000);
            spin->setSuffix(" ms");
            spin->setValue(ms);
            return spin;
        };
        auto *before = duration(pre);
        auto *after = duration(post);
        form->addRow("通道", fieldName);
        form->addRow("条件", mode);
        form->addRow("阈值", threshold);
        form->addRow("迟滞半宽 ±", band);
        form->addRow(new QLabel("上升沿从下限到上限，下降沿相反。迟滞填 0 时按阈值判断。"));
        form->addRow(stop);
        form->addRow("触发前", before);
        form->addRow("触发后", after);
        form->addRow(continuous);
        form->addRow("最短间隔", interval);
        form->addRow(new QLabel("单次捕获会冻结视图，连续捕获可在「定位」中回看。"));
        auto sync = [=] {
            before->setEnabled(stop->isChecked());
            after->setEnabled(stop->isChecked());
            continuous->setEnabled(stop->isChecked());
            interval->setEnabled(stop->isChecked() && continuous->isChecked());
        };
        QObject::connect(stop, &QCheckBox::toggled, &box, sync);
        QObject::connect(continuous, &QCheckBox::toggled, &box, sync);
        sync();
        if (!acceptDialog(box, form))
            return;
        if (mode->currentIndex() && fieldName->currentText().trimmed().isEmpty()) {
            WebDialog::warning(q, "触发条件无效", "请先输入或选择触发通道。");
            return;
        }
        if (mode->currentIndex() && stop->isChecked() && !before->value() && !after->value()) {
            WebDialog::warning(q, "触发时长无效", "触发前和触发后时长不能同时为 0。");
            return;
        }
        triggerName = fieldName->currentText().trimmed();
        level = threshold->value();
        hysteresis = band->value();
        triggerMode = mode->currentIndex();
        hold = stop->isChecked();
        repeat = hold && continuous->isChecked();
        holdoff = interval->value();
        rearmAt = missing;
        pre = before->value();
        post = after->value();
        detector = {};
        resetPending();
        if (scope->capture || (triggerMode && hold))
            scope->resume();
    }
    void compareDialog() {
        if (!scope->comparison.isEmpty()) {
            scope->comparison.clear();
            compare->setText("对比");
            return;
        }
        auto path =
            QFileDialog::getOpenFileName(q->window(), "叠加 WaveTrace 波形 CSV", {}, "波形 CSV (*.csv)");
        if (path.isEmpty())
            return;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            WebDialog::warning(q, "无法打开", file.errorString());
            return;
        }
        auto split = [](const QString &line) {
            QStringList fields;
            QString item;
            bool quoted = false;
            for (int i = 0; i < line.size(); ++i) {
                if (line[i] == '"') {
                    if (quoted && i + 1 < line.size() && line[i + 1] == '"') {
                        item += '"';
                        ++i;
                    } else
                        quoted = !quoted;
                } else if (line[i] == ',' && !quoted) {
                    fields << item;
                    item.clear();
                } else
                    item += line[i];
            }
            fields << item;
            return fields;
        };
        auto headers = split(QString::fromUtf8(file.readLine(65536)).trimmed());
        int timeIndex = headers.indexOf("unix_ms");
        int first = headers.value(2) == "frame_id" ? 3 : 2;
        if (timeIndex != 1 || headers.size() <= first || headers.contains("direction")) {
            WebDialog::warning(q, "不支持的格式", "请选择从波形页导出的带 unix_ms 列的 CSV。");
            return;
        }
        bool ok = false;
        if (headers.value(3) == "sample_ms" && first == 3 && headers.size() > 4) {
            timeIndex = 3;
            first = 4;
        }
        auto name =
            WebDialog::getItem(q, "叠加对比", "选择参考通道，按末帧对齐", headers.mid(first), 0, false, &ok);
        if (!ok)
            return;
        auto valueIndex = headers.indexOf(name, first);
        QVector<QPointF> points;
        if (file.size() > 64 * 1024 * 1024) {
            WebDialog::warning(q, "文件过大", "请先导出 64 MB 以内的片段。");
            return;
        }
        while (!file.atEnd()) {
            auto row = split(QString::fromUtf8(file.readLine(65536)).trimmed());
            double t = row.value(timeIndex).toDouble(&ok);
            if (!ok || !std::isfinite(t))
                continue;
            double v = row.value(valueIndex).toDouble(&ok);
            if (ok && std::isfinite(v))
                points << QPointF(t, v);
            if (points.size() > 120000)
                break;
        }
        if (points.isEmpty() || points.size() > 120000) {
            WebDialog::warning(q, "数据无效", "请选择含 1 至 120000 个有效采样的片段。");
            return;
        }
        scope->comparison = points;
        scope->comparisonName = name;
        compare->setText("移除对比");
    }
    void setupOrientation() {
        auto *bar = makePage(axisView);
        zero = button(bar, "相对归零", [this] {
            if (orientation.mode == Orientation::Idle)
                return;
            orientation.relative = !orientation.relative;
            if (orientation.relative)
                orientation.reference = orientation.raw;
            zero->setText(orientation.relative ? "取消归零" : "相对归零");
        });
        zero->setEnabled(false);
        button(bar, "六轴配置", [this] {
            QDialog box(q);
            box.setWindowTitle("六轴姿态解算");
            box.setMinimumWidth(310);
            auto *form = new QFormLayout(&box);
            QStringList labels{"加速度 X", "加速度 Y", "加速度 Z", "角速度 X", "角速度 Y", "角速度 Z"};
            std::array<QComboBox *, 6> fields;
            for (int j = 0; j < 6; ++j) {
                fields[j] = field(orientation.mapping[j]);
                fields[j]->setEditText(orientation.mapping[j]);
                fields[j]->lineEdit()->setPlaceholderText("自动识别");
                form->addRow(labels[j], fields[j]);
            }
            auto *units = new QComboBox;
            units->addItems({"g", "m/s²"});
            units->setCurrentIndex(orientation.mps);
            auto *gyro = new QComboBox;
            gyro->addItems({"°/s", "rad/s"});
            gyro->setCurrentIndex(orientation.radians);
            auto *blend = decimal(orientation.blend, .005, .5, 3);
            blend->setSingleStep(.005);
            form->addRow("加速度单位", units);
            form->addRow("角速度单位", gyro);
            form->addRow("加速度修正权重", blend);
            auto *reset = new QPushButton("恢复自动识别");
            QObject::connect(reset, &QPushButton::clicked, &box, [fields] {
                for (auto *c : fields)
                    c->clearEditText();
            });
            form->addRow(reset);
            form->addRow(new QLabel("六轴模式的偏航来自陀螺积分，长期可能漂移。"));
            if (!acceptDialog(box, form))
                return;
            for (int j = 0; j < 6; ++j)
                orientation.mapping[j] = fields[j]->currentText().trimmed();
            orientation.blend = blend->value();
            orientation.mps = units->currentIndex();
            orientation.radians = gyro->currentIndex();
            orientation.clear();
            zero->setText("相对归零");
            dirty = true;
        });
        axes = new QCheckBox("参考刻度");
        axes->setChecked(true);
        bar->addWidget(axes);
        QObject::connect(axes, &QCheckBox::toggled, q, [this](bool b) { axisView->guides = b; });
        bar->addStretch();
        button(bar, "俯视", [this] { axisView->camera(0, 0); });
        button(bar, "正视", [this] { axisView->camera(0, 90); });
        button(bar, "右视", [this] { axisView->camera(-90, 90); });
        button(bar, "复位", [this] { axisView->camera(); });
    }
    void setupSpectrum() {
        auto *bar = makePage(fft);
        fftChannel = new QComboBox;
        fftChannel->setMinimumContentsLength(5);
        fftChannel->setMaximumWidth(145);
        fftChannel->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        fftChannel->setPlaceholderText("通道");
        bar->addWidget(fftChannel, 1);
        rate = decimal(0, 0, 1e8, 3);
        rate->setSpecialValueText("自动估算");
        rate->setSuffix(" Hz");
        rate->setMaximumWidth(135);
        rate->setToolTip("采样率必须与设备一致，输入 0 使用当前时基估算");
        bar->addWidget(rate);
        fftSize = new QComboBox;
        for (int k = 32; k <= maxFftSize; k *= 2)
            fftSize->addItem(QString::number(k) + " 点", k);
        fftSize->setCurrentIndex(2);
        bar->addWidget(fftSize);
        fftWindow = new QComboBox;
        fftWindow->addItems({"Hann 窗", "矩形窗"});
        bar->addWidget(fftWindow);
        removeDc = new QCheckBox("去直流");
        removeDc->setChecked(true);
        bar->addWidget(removeDc);
        QObject::connect(fftChannel, &QComboBox::currentTextChanged, q, [this](const QString &s) {
            preferredChannel = s;
            spectrumDirty = true;
        });
        for (auto *c : {fftWindow, fftSize})
            QObject::connect(c, &QComboBox::currentIndexChanged, q, [this] { spectrumDirty = true; });
        QObject::connect(rate, &QDoubleSpinBox::valueChanged, q, [this] { spectrumDirty = true; });
        QObject::connect(removeDc, &QCheckBox::toggled, q, [this] { spectrumDirty = true; });
        fftPause = button(bar, "暂停", [this] {
            bool stopped = fftPause->isChecked();
            fftPause->setText(stopped ? "继续" : "暂停");
            if (!stopped)
                spectrumDirty = true;
            for (QWidget *control : QList<QWidget *>{fftChannel, fftWindow, fftSize, rate, removeDc})
                control->setEnabled(!stopped);
        });
        fftPause->setCheckable(true);
        button(bar, "CSV", [this] {
            refreshSpectrum();
            if (!fft->bins.isEmpty())
                saveCsv(q, "spectrum.csv", fft->csv());
        });
    }
    void refresh() {
        if (namesDirty && !fftPause->isChecked()) {
            QSignalBlocker block(fftChannel);
            fftChannel->clear();
            fftChannel->addItems(live.names);
            int idx = live.names.indexOf(preferredChannel);
            if (!live.names.isEmpty())
                fftChannel->setCurrentIndex(qMax(0, idx));
            namesDirty = false;
        }
        if (pages->currentIndex() == 1)
            zero->setEnabled(orientation.mode != Orientation::Idle);
        dirty = false;
    }
    void refreshSpectrum() {
        if (!spectrumDirty || fftPause->isChecked())
            return;
        if (namesDirty)
            refresh();
        fft->compute(live, fftChannel->currentIndex(), fftSize->currentData().toInt(), rate->value(),
                     !fftWindow->currentIndex(), removeDc->isChecked());
        spectrumDirty = false;
    }
    void resetPending() {
        captureDeadline.stop();
        pendingTrigger.reset();
    }
    void clearCaptures() {
        resetPending();
        rearmAt = missing;
        scope->clearCaptures();
    }
    void completeCapture(bool limited = false) {
        if (!pendingTrigger)
            return;
        const Sample trigger = *pendingTrigger;
        resetPending();
        const double start = live.snapBoundary(trigger.ms - pre, trigger.ms);
        const double stop = live.snapBoundary(trigger.ms + post, trigger.ms);
        // 其他通道仍在采样时，也要识别触发通道从此静默的情况。
        if (post && !limited) {
            const int index = live.names.indexOf(triggerName);
            const auto first = live.beginAt(trigger.ms);
            limited = index < 0 || std::none_of(first, live.samples.cend(), [&](const Sample &s) {
                return s.ms > trigger.ms && s.ms <= stop && std::isfinite(s.v[index]);
            });
        }
        scope->freezeTrigger(start, stop, trigger, limited || live.samples.front().ms > start,
                             std::move(pendingLink), repeat);
        if (repeat)
            rearmAt = trigger.ms + holdoff;
    }
    double append(qint64 hostMs, quint64 id, const QMap<QString, double> &values, quint64 batch,
                  const QByteArray &bytes, const QString &note) {
        if (values.isEmpty() || (clock.mode == "device" && values.size() == 1 && values.contains(clock.field)))
            return missing;
        const double ms = clock.next(hostMs, values);
        if (!std::isfinite(ms))
            return missing;
        if (!batch)
            batch = id;
        auto v = values;
        if (mathOp && !v.contains(mathName) && v.contains(mathLeft) && v.contains(mathRight)) {
            double x = v.value(mathLeft), y = v.value(mathRight);
            double result = mathOp == 1   ? x + y
                            : mathOp == 2 ? x - y
                            : mathOp == 3 ? x * y
                            : y != 0      ? x / y
                                          : missing;
            if (std::isfinite(result))
                v.insert(mathName, result);
        }
        if (clock.mode == "device")
            v.remove(clock.field);
        // 间隔很长的下一帧不能进入冻结窗口，也不能在截取前挤掉触发帧。
        if (pendingTrigger && ms > pendingTrigger->ms + post && !sameSampleTime(ms, pendingTrigger->ms + post))
            completeCapture();
        if (pendingTrigger && live.samples.size() >= 120000 && live.samples.front().id == pendingTrigger->id)
            completeCapture(true);
        int before = live.names.size();
        bool changed = live.append(ms, id, v, hostMs, batch);
        if (changed) {
            // 首帧本身解码失败时，改用第一个有效采样定位。异常不伪造数值。
            for (auto it = scope->faults.rbegin(); it != scope->faults.rend() && !it->anchor; ++it) {
                it->anchor = id;
                it->ms = ms;
            }
        }
        changed = orientation.feed(ms, values) || changed;
        if (!changed)
            return ms;
        dirty = spectrumDirty = true;
        namesDirty = namesDirty || before != live.names.size();
        if (triggerMode && v.contains(triggerName) && !live.samples.empty() && live.samples.back().id == id) {
            double x = v.value(triggerName);
            const int direction = detector.feed(triggerMode, x, level, hysteresis);
            if (direction && (!hold || (!scope->paused && !pendingTrigger &&
                                        (!repeat || !std::isfinite(rearmAt) || ms >= rearmAt || sameSampleTime(ms, rearmAt))))) {
                const QString event = triggerMode == Below ? "低于阈值" : triggerMode == Above ? "高于阈值"
                                      : direction > 0 ? "上升沿" : "下降沿";
                const auto label = QString("%1 = %2   %3 · %4").arg(triggerName, number(x), event, number(level));
                if (hold) {
                    pendingTrigger = live.samples.back();
                    pendingLink = {id, batch, id, hostMs, ms, label + "\n" + note.left(256),
                                   bytes.left(4096), bytes.size()};
                    if (post && !replayMode && clock.mode == "host")
                        captureDeadline.start(post);
                }
                emit q->alarm(id, label);
            }
        }
        if (pendingTrigger) {
            if (ms >= pendingTrigger->ms + post || sameSampleTime(ms, pendingTrigger->ms + post))
                completeCapture();
            else if (!replayMode && clock.mode != "host")
                // 非主机时基的触发只按采样进度完成，墙钟仅用来处理设备静默。
                captureDeadline.start(std::max(2000, post * 2));
        }
        return ms;
    }
    void clear() {
        live = History();
        clock.reset();
        live.clockLabel = clock.label();
        clearCaptures();
        scope->faults.clear();
        orientation.clear();
        zero->setText("相对归零");
        zero->setEnabled(false);
        scope->resume();
        detector = {};
        if (fftPause->isChecked())
            fftPause->click();
        namesDirty = dirty = spectrumDirty = true;
        refreshSpectrum();
        emit q->samplesCleared();
    }
};

AnalysisPanel::AnalysisPanel(QWidget *parent) : QWidget(parent), d(std::make_unique<Impl>(this)) {}
AnalysisPanel::~AnalysisPanel() = default;
void AnalysisPanel::setPage(int page) {
    if (!page)
        d->scope->returnToCapture();
    d->pages->setCurrentIndex(std::clamp(page, 0, 2));
    d->refresh();
    if (d->pages->currentIndex() == 2)
        d->refreshSpectrum();
}
double AnalysisPanel::addSample(qint64 timeMs, quint64 id, const QMap<QString, double> &values,
                                quint64 batch, const QByteArray &bytes, const QString &note) {
    return d->append(timeMs, id, values, batch, bytes, note);
}
void AnalysisPanel::addDecodeError(qint64 timeMs, quint64 id, quint64 batch,
                                   const QByteArray &bytes, const QString &note) {
    auto &faults = d->scope->faults;
    if (faults.size() >= 64)
        faults.pop_front();
    const auto *point = d->live.samples.empty() ? nullptr : &d->live.samples.back();
    faults.push_back({id, batch, point ? point->id : 0, timeMs, point ? point->ms : 0,
                      note.left(256), bytes.left(4096), bytes.size()});
}
void AnalysisPanel::setReplayMode(bool replay) {
    if (d->replayMode != replay) {
        finishPendingCapture();
        d->replayMode = replay;
    }
}
void AnalysisPanel::advanceReplayTime(qint64 timeMs) {
    if (d->replayMode && d->clock.mode == "host" && d->pendingTrigger && timeMs >= d->pendingTrigger->ms + d->post)
        d->completeCapture();
}
void AnalysisPanel::finishPendingCapture() {
    d->completeCapture(true);
}
void AnalysisPanel::clearData() {
    d->clear();
}
bool AnalysisPanel::selectFrame(quint64 id) {
    for (const auto &fault : d->scope->faults)
        if (fault.id == id)
            return fault.anchor && d->scope->locate(fault.anchor);
    return d->scope->locate(id);
}

void AnalysisPanel::refreshSpectrum() {
    d->refreshSpectrum();
}

QJsonObject AnalysisPanel::spectrumState() {
    d->refreshSpectrum();
    auto result = d->fft->snapshot();
    result["channels"] = QJsonArray::fromStringList(d->live.names);
    result["channel"] = d->fftChannel->currentText();
    result["paused"] = d->fftPause->isChecked();
    return result;
}

void AnalysisPanel::setSpectrumChannel(const QString &name) {
    if (d->fftPause->isChecked())
        return;
    if (d->namesDirty)
        d->refresh();
    const auto index = d->live.names.indexOf(name);
    if (index >= 0) {
        d->preferredChannel = name;
        d->fftChannel->setCurrentIndex(index);
    }
}

void AnalysisPanel::setSpectrumPaused(bool paused) {
    if (d->fftPause->isChecked() != paused) {
        if (paused)
            d->refreshSpectrum();
        d->fftPause->click();
    }
}

QJsonObject AnalysisPanel::orientationSettings() const {
    const auto &att = d->orientation;
    QJsonArray fields;
    for (const auto &name : att.mapping)
        fields.append(name);
    return {{"mapping", fields}, {"radians", att.radians}, {"mps", att.mps}, {"blend", att.blend}};
}

QJsonObject AnalysisPanel::scopeTriggerState() const {
    if (!d->triggerMode && !d->scope->capture)
        return {};
    const auto &capture = d->scope->capture;
    QJsonObject state{{"field", d->triggerName}, {"mode", d->triggerMode},
                      {"repeat", d->repeat}, {"count", qint64(d->scope->captures.size())},
                      {"state", capture ? "captured" : d->pendingTrigger ? "capturing"
                                : !d->hold ? "mark" : d->scope->paused ? "paused" : "armed"}};
    if (capture) {
        state["frame"] = qint64(capture->trigger.id);
        state["time"] = capture->trigger.ms;
        state["hostMs"] = capture->trigger.hostMs;
        state["start"] = capture->start;
        state["end"] = capture->end;
        state["limited"] = capture->limited;
        state["browsing"] = d->scope->browsing.has_value();
    }
    return state;
}

QJsonObject AnalysisPanel::clockState() const {
    auto state = d->clock.settings();
    state["label"] = d->clock.label();
    state["skipped"] = d->clock.skipped;
    state["reason"] = d->clock.reason;
    return state;
}

QJsonObject AnalysisPanel::timeline() const {
    QJsonArray faults;
    for (const auto &fault : d->scope->faults)
        faults.append(fault.describe());
    const auto &cursor = d->scope->a;
    return {{"captures", d->scope->historyItems()}, {"errors", faults},
            {"sampleCount", d->clock.count}, {"timebase", clockState()},
            {"cursorFrame", cursor ? qint64(cursor->id) : 0}};
}

QJsonObject AnalysisPanel::frameInfo(quint64 id, bool payload) const {
    return d->scope->details(id, payload);
}

QJsonObject AnalysisPanel::scopeCommand(const QJsonObject &o) {
    const auto op = o["action"].toString();
    const auto fail = [](const QString &message) { return QJsonObject{{"ok", false}, {"error", message}}; };
    auto *scope = d->scope;
    if (op == "timebase") {
        SampleClock next;
        const auto error = next.configure(o);
        if (!error.isEmpty())
            return fail(error);
        if (next.settings() != d->clock.settings()) {
            d->clock = next;
            d->clear();
            emit samplingChanged();
        }
    } else if (op == "trigger") {
        const auto mode = o["mode"].toInt(-1);
        const auto name = o["field"].toString().trimmed();
        if (mode < Disabled || mode > Either || name.size() > 64 || (mode && name.isEmpty()))
            return fail("触发条件需要 0 至 5 的 mode，启用时请指定字段 field");
        const auto level = o.value("level").toDouble();
        const auto band = o.value("hysteresis").toDouble();
        const auto pre = o.value("pre").toInt(1000), post = o.value("post").toInt();
        const auto holdoff = o.value("holdoff").toInt(100);
        const bool hold = o.value("hold").toBool(true), repeat = o["repeat"].toBool();
        for (const auto key : {"level", "hysteresis", "pre", "post", "holdoff"})
            if (o.contains(key) && !o[key].isDouble())
                return fail("触发阈值和时间需要数字");
        for (const auto key : {"pre", "post", "holdoff"})
            if (o.contains(key) && o[key].toInt(-1) < 0)
                return fail("触发时长须为非负整数毫秒");
        for (const auto key : {"hold", "repeat"})
            if (o.contains(key) && !o[key].isBool())
                return fail("hold 和 repeat 须为布尔值");
        if (std::abs(level) > 1e12 || band < 0 || band > 1e12 || pre > 60000 || post > 60000 ||
            holdoff < 10 || holdoff > 60000 || (mode && hold && !pre && !post) || (repeat && !hold))
            return fail("请核对触发阈值、捕获时长和最短间隔");
        d->triggerName = name;
        d->triggerMode = mode;
        d->level = level;
        d->hysteresis = band;
        d->pre = pre;
        d->post = post;
        d->hold = hold;
        d->repeat = repeat;
        d->holdoff = holdoff;
        d->rearmAt = missing;
        d->detector = {};
        scope->resume();
    } else if (op == "capture" || op == "locate" || op == "frame") {
        qint64 frame = o["frame"].toInteger();
        if (op == "capture" && !o.contains("frame") && !scope->captures.empty())
            frame = qint64(scope->captures.back().info.trigger.id);
        if (frame <= 0)
            return fail("请指定有效帧号 frame");
        if (op == "frame") {
            auto result = frameInfo(frame, o["payload"].toBool());
            if (result.isEmpty())
                return fail("该帧不在采样或事件缓存内");
            result["ok"] = true;
            return result;
        }
        if (op == "capture" ? !scope->openCapture(frame) : !selectFrame(frame))
            return fail("关联采样不在当前缓存内，请打开录制查看");
        emit frameSelected(frame);
    } else if (op == "resume") {
        scope->resume();
    } else if (op == "return") {
        if (!scope->capture)
            return fail("当前未查看触发快照");
        scope->returnToCapture();
        scope->resetView();
    } else if (op == "clearCaptures") {
        d->clearCaptures();
    } else if (op != "status") {
        return fail("未知波形操作");
    }
    auto result = timeline();
    result["triggerState"] = scopeTriggerState();
    result["ok"] = true;
    return result;
}

QJsonObject AnalysisPanel::scopeMetrics() const {
    auto &scope = *d->scope;
    scope.updateStats();
    const auto &history = scope.dataSet();
    QJsonArray rows;
    for (int i = 0; i < history.names.size(); ++i)
        rows.append(scope.measurement(i));
    return {{"channels", rows}, {"start", scope.left()}, {"end", scope.right()}, {"paused", scope.paused}};
}

QJsonObject AnalysisPanel::settings() const {
    const auto orientation = orientationSettings();
    return {{"window", d->period->currentData().toInt()},
            {"timebase", d->clock.settings()},
            {"metricChannel", d->scope->metricChannel},
            {"hidden", QJsonArray::fromStringList(d->scope->hidden.values())},
            {"fixed", d->scope->manual},
            {"yMin", d->scope->yLow},
            {"yMax", d->scope->yHigh},
            {"mapping", orientation["mapping"]},
            {"radians", orientation["radians"]},
            {"mps", orientation["mps"]},
            {"blend", orientation["blend"]},
            {"axes", d->axes->isChecked()},
            {"fftField", d->preferredChannel},
            {"fftRate", d->rate->value()},
            {"fftSize", d->fftSize->currentData().toInt()},
            {"hann", !d->fftWindow->currentIndex()},
            {"removeDc", d->removeDc->isChecked()},
            {"mathA", d->mathLeft},
            {"mathB", d->mathRight},
            {"mathOp", d->mathOp},
            {"mathName", d->mathName},
            {"trigger", d->triggerMode},
            {"triggerField", d->triggerName},
            {"level", d->level},
            {"hysteresis", d->hysteresis},
            {"pre", d->pre},
            {"hold", d->hold},
            {"repeat", d->repeat},
            {"holdoff", d->holdoff},
            {"post", d->post}};
}
void AnalysisPanel::setSettings(const QJsonObject &o) {
    d->clock = SampleClock{};
    d->clock.configure(o["timebase"].toObject());
    d->clear();
    auto &att = d->orientation;
    auto fields = o["mapping"].toArray();
    for (int j = 0; j < 6; ++j)
        att.mapping[j] = j < fields.size() ? fields.at(j).toString() : QString();
    att.blend = std::clamp(o["blend"].toDouble(.04), .005, .5);
    att.mps = o["mps"].toBool();
    att.radians = o["radians"].toBool();
    d->axes->setChecked(o["axes"].toBool(true));
    d->axisView->camera();
    auto *scope = d->scope;
    int period = d->period->findData(o["window"].toInt(10));
    d->period->setCurrentIndex(period < 0 ? 2 : period);
    scope->hidden.clear();
    scope->metricChannel = o["metricChannel"].toString();
    if (!o["hidden"].isArray())
        scope->hidden.insert("Seq");
    for (auto entry : o["hidden"].toArray())
        scope->hidden.insert(entry.toString());
    scope->manual = o["fixed"].toBool();
    scope->yLow = o["yMin"].toDouble(-1);
    scope->yHigh = o["yMax"].toDouble(1);
    if (!(scope->yLow < scope->yHigh)) {
        scope->yLow = -1;
        scope->yHigh = 1;
        scope->manual = false;
    }
    scope->comparison.clear();
    d->compare->setText("对比");
    d->range->setText(scope->manual ? "固定量程" : "自动量程");
    d->preferredChannel = o["fftField"].toString();
    d->rate->setValue(o["fftRate"].toDouble());
    int index = d->fftSize->findData(o["fftSize"].toInt(128));
    d->fftSize->setCurrentIndex(index < 0 ? 2 : index);
    d->fftWindow->setCurrentIndex(!o["hann"].toBool(true));
    d->removeDc->setChecked(o["removeDc"].toBool(true));
    d->mathLeft = o["mathA"].toString();
    d->mathRight = o["mathB"].toString();
    d->mathName = o["mathName"].toString();
    d->mathOp = std::clamp(o["mathOp"].toInt(), 0, 4);
    d->triggerMode = std::clamp(o["trigger"].toInt(), 0, int(Either));
    d->triggerName = o["triggerField"].toString();
    d->level = o["level"].toDouble();
    d->hysteresis = std::clamp(o["hysteresis"].toDouble(), 0., 1e12);
    d->hold = o["hold"].toBool();
    d->repeat = d->hold && o["repeat"].toBool();
    d->holdoff = std::clamp(o["holdoff"].toInt(100), 10, 60000);
    d->pre = std::clamp(o["pre"].toInt(1000), 0, 60000);
    d->post = std::clamp(o["post"].toInt(), 0, 60000);
    if (!d->pre && !d->post)
        d->pre = 1000;
    d->dirty = true;
}
