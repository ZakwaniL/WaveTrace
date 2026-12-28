#include "protocol/checksum.h"
#include <cmath>
#include "window.h"
#include "widgets_p.h"
#include "web/web_dialog.h"

using namespace WorkbenchUi;

QWidget *Workbench::player() {
    auto w = card();
    auto l = new QVBoxLayout(w);
    l->setSpacing(12);
    l->setContentsMargins(18, 17, 18, 17);
    auto r = row(l);
    auto title = new QLabel("录制文件");
    title->setObjectName("heading");
    r->addWidget(title);
    r->addStretch();
    auto open = button("打开录制", "primary");
    r->addWidget(open);
    auto sample = button("电压跌落样例");
    r->addWidget(sample);
    l->addWidget(traceName =
                     new QLabel("WTR 包含时间戳和协议快照，CSV 使用收发记录时间，BIN 需要指定模拟速率。"));
    auto controls = row(l);
    controls->addWidget(new QLabel("导出事件区间"));
    for (auto p : {&rangeStart, &rangeEnd}) {
        *p = new QSpinBox;
        (*p)->setRange(1, 1);
        controls->addWidget(*p);
    }
    auto save = button("另存片段");
    controls->addWidget(save);
    controls->addStretch();
    auto note = button("添加标记");
    controls->addWidget(note);
    l->addWidget(new QLabel("事件标记    ·    双击跳转到标记位置"));
    l->addWidget(marks = new QListWidget, 1);
    connect(note, &QPushButton::clicked, this, [this] {
        auto s = WebDialog::getText(this, "添加标记", "事件说明");
        if (!s.trimmed().isEmpty())
            mark(s);
    });
    connect(open, &QPushButton::clicked, this, [this] {
        loadTrace(QFileDialog::getOpenFileName(this, "打开录制", {}, "录制 (*.wtr *.csv *.bin)"));
    });
    connect(marks, &QListWidget::itemDoubleClicked, this, [this](auto item) {
        if (replay && item->data(Qt::UserRole).isValid()) {
            seek(item->data(Qt::UserRole).toInt());
            navigate(Analysis);
        }
    });
    connect(save, &QPushButton::clicked, this, &Workbench::saveSlice);
    connect(sample, &QPushButton::clicked, this, [this] {
        QTemporaryDir tmp;
        Recorder writer;
        auto path = tmp.filePath("电源监测板.wtr");
        if (!writer.start(path, {{"example", true}}).isEmpty())
            return;
        for (int n = 0; n < 151; n++) {
            int v = n == 43 ? 2780 : n == 44 ? 3100 : 3300 + int(10 * std::sin(n * .3));
            auto b = QByteArray::fromHex("AA5504");
            b += char(n);
            b += char(v);
            b += char(v >> 8);
            b += char(v < 3000);
            auto crc = wt_modbus_crc(b.constData(), b.size());
            b += char(crc);
            b += char(crc >> 8);
            writer.append({1780000000000LL + n * 40, "RX", b, {}});
            if (n == 43)
                writer.append({1780000000000LL + n * 40, "MARK", {}, "第 43 号帧 · 电压 2.780 V"});
        }
        if (writer.finish().isEmpty()) {
            loadTrace(path);
            if (replay && trace.size() == 152) {
                seek(152);
                split = true;
                navigate(Analysis);
                analysis->selectFrame(44);
                reveal(44);
            }
        }
    });
    replayBar = card();
    auto bar = new QHBoxLayout(replayBar);
    bar->setContentsMargins(10, 8, 10, 8);
    bar->addWidget(playBtn = button("播放", "primary"));
    auto prev = button("上一步");
    auto next = button("下一步");
    bar->addWidget(prev);
    bar->addWidget(next);
    bar->addWidget(slider = new QSlider(Qt::Horizontal), 1);
    bar->addWidget(position = new QLabel("0 / 0"));
    bar->addWidget(speed = new QComboBox);
    for (double f : {0.25, 0.5, 1., 2., 4., 8., 16.})
        speed->addItem(QString::number(f) + "×", f);
    speed->setCurrentIndex(2);
    auto exit = button("退出回放");
    bar->addWidget(exit);
    connect(exit, &QPushButton::clicked, this, &Workbench::exitReplay);
    connect(playBtn, &QPushButton::clicked, this, &Workbench::play);
    connect(slider, &QSlider::valueChanged, this, [this](int n) {
        if (!slider->isSliderDown())
            seek(n);
    });
    connect(slider, &QSlider::sliderReleased, this, [this] { seek(slider->value()); });
    connect(speed, &QComboBox::currentIndexChanged, this, [this] {
        startIndex = cursor;
        elapsed.restart();
    });
    connect(prev, &QPushButton::clicked, this, [this] { seek(qMax(0, cursor - 1)); });
    connect(next, &QPushButton::clicked, this, [this] { seek(cursor + 1); });
    replayBar->hide();
    return w;
}
void Workbench::record() {
    if (recorder.active()) {
        finishRecord();
        return;
    }
    if (replay || !link->ready()) {
        notify("请先连接数据源", true);
        return;
    }
    auto path = QFileDialog::getSaveFileName(this, "开始录制",
                                             QDateTime::currentDateTime().toString("yyyyMMdd-hhmmss"),
                                             "WaveTrace 录制 (*.wtr);;收发记录 (*.csv);;原始接收 (*.bin)");
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().isEmpty())
        path += ".wtr";
    QJsonObject snapshot{{"protocol", protocol->settings()},
                         {"source", link->type()},
                         {"encoding", encoding->currentText()},
                         {"display", viewMode->currentText()}};
    auto err = recorder.start(path, snapshot);
    if (!err.isEmpty()) {
        notify(err, true);
        return;
    }
    recordName = path;
    updateState();
    notify("录制中    " + path);
}
void Workbench::finishRecord() {
    if (!recorder.active())
        return;
    auto error = recorder.finish();
    notify(error.isEmpty() ? "录制已保存至 " + recordName : error, !error.isEmpty());
    updateState();
}
void Workbench::loadTrace(const QString &path) {
    if (path.isEmpty())
        return;
    int rate = 11520;
    if (path.endsWith(".bin", Qt::CaseInsensitive)) {
        bool ok;
        rate =
            WebDialog::getInt(this, "模拟时序", "BIN 不含时间戳，指定每秒字节数", 11520, 1, 10000000, 1, &ok);
        if (!ok)
            return;
    }
    QJsonObject cfg;
    QVector<Event> events;
    QString err;
    if (!loadCapture(path, events, cfg, err, rate)) {
        notify(err, true);
        return;
    }
    if (link->active() &&
        WebDialog::question(this, "进入回放", "将断开当前设备并停止录制，继续吗？") != WebDialog::Yes)
        return;
    exitReplay();
    link->stop();
    protocol->stopPolling();
    automation->stop();
    loop->setChecked(false);
    savedProject = project();
    // 分帧规则来自录制时的通信方式。CSV、BIN 和样例按连续字节流回放。
    replayTransport = cfg.value("source").toString();
    if (cfg.contains("protocol"))
        protocol->setSettings(cfg["protocol"].toObject());
    if (cfg["example"].toBool())
        protocol->setMode("power");
    if (cfg.contains("encoding"))
        encoding->setCurrentText(cfg["encoding"].toString());
    if (cfg.contains("display"))
        viewMode->setCurrentText(cfg["display"].toString());
    if (cfg["example"].toBool())
        viewMode->setCurrentText("HEX");
    parser->setCurrentIndex(modes.indexOf(protocol->mode()));
    clearSession();
    trace = std::move(events);
    replay = true;
    marks->clear();
    cursor = 0;
    for (int i = 0; i < trace.size(); i++)
        if (trace[i].dir == "MARK" || trace[i].dir == "GAP")
            mark(trace[i].note, i + 1, true);
    rangeStart->setRange(1, trace.size());
    rangeStart->setValue(1);
    rangeEnd->setRange(1, trace.size());
    rangeEnd->setValue(trace.size());
    traceName->setText(QString("%1     %2 条记录     %3 s")
                           .arg(QFileInfo(path).fileName())
                           .arg(trace.size())
                           .arg((trace.last().time - trace.first().time) * 0.001, 0, 'f', 3));
    {
        QSignalBlocker b(slider);
        slider->setRange(0, trace.size());
        slider->setValue(0);
    }
    navigate(-1);
    step(1);
    flush();
    notify("只读回放   ·   历史 TX 仅显示，已禁用设备发送");
}
void Workbench::mark(const QString &title, int index, bool imported) {
    if (!replay) {
        ingest({QDateTime::currentMSecsSinceEpoch(), "MARK", {}, title});
        notify("已标记    " + title);
        return;
    }
    const int n = index > 0 ? index : qMax(1, cursor);
    auto item = new QListWidgetItem(
        QString("#%1    %2    %3").arg(n).arg(fmtTime(trace.at(n - 1).time), title), marks);
    item->setData(Qt::UserRole, n);
    item->setData(Qt::UserRole + 1, title);
    // 从帧详情添加的标记也有明确的记录序号，导出时只排除录制中已有的标记。
    item->setData(Qt::UserRole + 2, !imported);
}
void Workbench::play() {
    if (!replay)
        return;
    if (playerTimer.isActive()) {
        playerTimer.stop();
        playBtn->setText("播放");
        return;
    }
    if (cursor == trace.size())
        seek(0);
    startIndex = cursor;
    elapsed.restart();
    playerTimer.start();
    playBtn->setText("暂停");
}
void Workbench::step(int to) {
    if (!replay)
        return;
    to = qBound(0, to, int(trace.size()));
    while (cursor < to) {
        auto event = trace.at(cursor++);
        event.traceIndex = cursor;
        ingest(std::move(event));
    }
    QSignalBlocker block(slider);
    slider->setValue(cursor);
    position->setText(QString("%1 / %2").arg(cursor).arg(trace.size()));
}
// 倒退或切换协议时从头重放，重建跨批次的半帧和姿态积分状态。
void Workbench::seek(int to) {
    if (!replay || seeking)
        return;
    playerTimer.stop();
    playBtn->setText("播放");
    seeking = true;
    if (to <= cursor) {
        clearSession();
        cursor = 0;
    }
    step(to);
    flush();
    seeking = false;
}
void Workbench::exitReplay() {
    if (!replay)
        return;
    replay = false;
    playerTimer.stop();
    playBtn->setText("播放");
    trace.clear();
    marks->clear();
    cursor = 0;
    traceName->setText("打开 WTR、收发 CSV 或接收 BIN 文件");
    rangeStart->setRange(1, 1);
    rangeEnd->setRange(1, 1);
    protocol->setSettings(savedProject["protocol"].toObject());
    parser->setCurrentIndex(modes.indexOf(protocol->mode()));
    encoding->setCurrentText(savedProject["encoding"].toString());
    viewMode->setCurrentText(savedProject["display"].toString());
    automation->stop();
    protocol->stopPolling();
    clearSession();
    updateState();
    notify("已退出回放，设备保持断开");
}
void Workbench::saveSlice() {
    if (!replay || rangeEnd->value() < rangeStart->value()) {
        notify("请先载入录制并选择有效区间", true);
        return;
    }
    auto path = QFileDialog::getSaveFileName(this, "保存片段", "clip.wtr", "录制 (*.wtr)");
    if (path.isEmpty())
        return;
    Recorder out;
    auto err = out.start(path, {{"protocol", protocol->settings()},
                                {"encoding", encoding->currentText()},
                                {"display", viewMode->currentText()}});
    if (!err.isEmpty()) {
        notify(err, true);
        return;
    }
    QMultiMap<int, QString> extra;
    for (int i = 0; i < marks->count(); i++) {
        auto m = marks->item(i);
        if (m->data(Qt::UserRole + 2).toBool())
            extra.insert(m->data(Qt::UserRole).toInt(), m->data(Qt::UserRole + 1).toString());
    }
    for (int i = rangeStart->value() - 1; i < rangeEnd->value(); i++) {
        const auto &e = trace.at(i);
        if (!out.append(e))
            break;
        for (auto note : extra.values(i + 1))
            out.append({e.time, "MARK", {}, note});
    }
    err = out.finish();
    notify(err.isEmpty() ? "片段已保存到 " + path : err, !err.isEmpty());
}
