#include "window.h"
#include "widgets_p.h"
#include "web/web_dialog.h"

using namespace WorkbenchUi;

QWidget *Workbench::player() {
    auto w = card();
    auto l = new QVBoxLayout(w);
    l->setSpacing(12);
    l->setContentsMargins(18, 17, 18, 17);
    auto limits = row(l);
    limits->addWidget(new QLabel("WTR 分卷"));
    limits->addWidget(volumeMode = combo({"按大小", "按时间", "不分卷"}));
    limits->addWidget(volumeLimit = new QSpinBox);
    limits->addWidget(volumeHint = new QLabel);
    limits->addStretch();
    auto open = button("打开录制", "primary");
    limits->addWidget(open);
    connect(volumeMode, &QComboBox::currentIndexChanged, this, [this](int i) {
        volumeLimit->setRange(1, i == 1 ? 86400 : 4096);
        volumeLimit->setSuffix(i == 1 ? " s" : " MiB");
        volumeLimit->setValue(i == 1 ? 300 : 64);
        volumeLimit->setVisible(i != 2);
    });
    volumeMode->setCurrentIndex(1);
    volumeMode->setCurrentIndex(0);
    l->addWidget(traceName = new QLabel("连接后从顶栏开始录制。分卷 WTR 请与同名 .idx 索引放在一起。"));
    traceName->setTextFormat(Qt::PlainText);
    auto byTime = row(l);
    byTime->addWidget(new QLabel("时间定位"));
    byTime->addWidget(timeOffset = new QLineEdit, 1);
    timeOffset->setMaxLength(15);
    timeOffset->setPlaceholderText("距开始的毫秒数");
    byTime->addWidget(locateTime = button("跳转"));
    byTime->addWidget(offsetInfo = new QLabel);
    byTime->addStretch();
    byTime->addWidget(previousPart = button("上一卷"));
    byTime->addWidget(nextPart = button("下一卷"));
    connect(timeOffset,&QLineEdit::returnPressed,locateTime,&QPushButton::click);
    connect(locateTime,&QPushButton::clicked,this,[this] {
        bool ok;
        const auto ms = timeOffset->text().trimmed().toLongLong(&ok);
        if (!ok || ms < 0 || ms > 253402300799999LL)
            return notify("请输入非负毫秒数", true);
        const int index = trace.findTime(trace.firstTime + ms);
        if (index < 0)
            return playbackFailed();
        seek(index);
    });
    auto jump = [this](int delta) {
        const int part = trace.volumeAt(qMax(0,cursor-1)) + delta;
        if (replay && part > 0 && part <= trace.volumes())
            seek(trace.volumeStart(part));
    };
    connect(previousPart,&QPushButton::clicked,this,[jump] { jump(-1); });
    connect(nextPart,&QPushButton::clicked,this,[jump] { jump(1); });
    auto controls = row(l);
    controls->addWidget(new QLabel("导出事件区间"));
    for (auto p : {&rangeStart, &rangeEnd}) {
        *p = new QSpinBox;
        (*p)->setRange(1, 1);
        controls->addWidget(*p);
    }
    saveClip = button("另存片段");
    controls->addWidget(saveClip);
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
            navigate(-1);
        }
    });
    connect(saveClip, &QPushButton::clicked, this, &Workbench::saveSlice);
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
        // First settle the time spent at the old rate, including any partial gap.
        if (playerTimer.isActive()) {
            playbackAnchor = playbackTime();
            elapsed.restart();
        }
        playbackRate = speed->currentData().toDouble();
    });
    connect(prev, &QPushButton::clicked, this, [this] { seek(qMax(0, cursor - 1)); });
    connect(next, &QPushButton::clicked, this, [this] { seek(cursor + 1); });
    replayBar->hide();
    connect(&tick,&QTimer::timeout,this,[this] {
        if (!recorder.active())
            return;
        if (recorder.writeFailed())
            finishRecord();
        else
            refreshPlayer();
    });
    refreshPlayer();
    return w;
}

QJsonObject Workbench::recordSettings() const {
    return {{"split",QStringList{"size","time","none"}.at(volumeMode->currentIndex())},
            {"limit",volumeLimit->value()}};
}
void Workbench::setRecordSettings(const QJsonObject &settings) {
    const int mode = int(QStringList{"size","time","none"}.indexOf(settings["split"].toString()));
    volumeMode->setCurrentIndex(qMax(0, mode));
    volumeLimit->setValue(settings["limit"].toInt(mode == 1 ? 300 : 64));
    refreshPlayer();
}
void Workbench::refreshPlayer() {
    const bool writing = recorder.active();
    volumeMode->setEnabled(!writing && !replay);
    volumeLimit->setEnabled(!writing && !replay);
    volumeHint->setText(writing ? QString("录制中 · 第 %1 卷").arg(recorder.volumeNumber()) :
                        replay ? QString("第 %1 / %2 卷").arg(trace.volumeAt(qMax(0,cursor-1))).arg(trace.volumes()) :
                                 "CSV 与 BIN 保持单文件");
    rangeStart->setEnabled(replay);
    rangeEnd->setEnabled(replay);
    saveClip->setEnabled(replay);
    timeOffset->setEnabled(replay);
    locateTime->setEnabled(replay);
    offsetInfo->setText(replay ? QString("+%1 ms").arg(cursorTime - trace.firstTime) : QString());
    previousPart->setEnabled(replay && trace.volumeAt(qMax(0,cursor-1)) > 1);
    nextPart->setEnabled(replay && trace.volumeAt(qMax(0,cursor-1)) < trace.volumes());
}

void Workbench::record() {
    if (recorder.active()) {
        finishRecord();
        return;
    }
    if (replay || !link->ready())
        return notify("请先连接数据源", true);
    QString selectedFilter;
    auto path = QFileDialog::getSaveFileName(this, "开始录制",
                                             QDateTime::currentDateTime().toString("yyyyMMdd-hhmmss"),
                                             "WaveTrace 录制 (*.wtr);;收发记录 (*.csv);;原始接收 (*.bin)",
                                             &selectedFilter);
    if (path.isEmpty())
        return;
    const auto suffix = QFileInfo(path).suffix().toLower();
    if (suffix.isEmpty())
        path += selectedFilter.contains("*.csv") ? ".csv" : selectedFilter.contains("*.bin") ? ".bin" : ".wtr";
    else if (suffix != "wtr" && suffix != "csv" && suffix != "bin")
        return notify("录制文件扩展名须为 .wtr、.csv 或 .bin", true);
    // 手动补全扩展名后，文件选择器并未确认覆盖最终路径。
    auto error = startRecord(path,suffix.isEmpty());
    if (!error.isEmpty())
        notify(error,true);
}
QString Workbench::startRecord(const QString &path, bool exclusive) {
    if (replay || recorder.active() || !link->ready())
        return "请先连接数据源或停止当前录制";
    QJsonObject snapshot{{"protocol", protocol->settings()},
                         {"source", link->type()},
                         {"timebase", analysis->settings()["timebase"]},
                         {"encoding", encoding->currentText()},
                         {"display", viewMode->currentText()}};
    // 原始批次可能尚未收齐。只记录解码上下文，不把前缀算作新收到的字节。
    if (!protocol->pendingBytes().isEmpty()) {
        TraceSeed seed;
        seed.pending = protocol->pendingBytes();
        seed.peer = pendingSource;
        seed.route = routeGeneration;
        snapshot["resume"] = traceSeedJson(seed);
    }
    TraceSplit limits;
    if (volumeMode->currentIndex() == 0)
        limits.bytes = qint64(volumeLimit->value()) * 1024 * 1024;
    if (volumeMode->currentIndex() == 1)
        limits.milliseconds = qint64(volumeLimit->value()) * 1000;
    const auto err = recorder.start(path, snapshot, limits, exclusive);
    if (!err.isEmpty())
        return err;
    recordName = path;
    refreshPlayer();
    updateState();
    notify("录制中    " + path);
    return {};
}
QString Workbench::finishRecord() {
    if (!recorder.active())
        return {};
    auto error = recorder.finish(protocol->pendingBytes(),nextId);
    notify(error.isEmpty() ? "录制已保存至 " + recordName : error, !error.isEmpty());
    refreshPlayer();
    updateState();
    return error;
}
QString Workbench::loadTrace(const QString &path) {
    if (path.isEmpty())
        return {};
    int rate = 11520;
    if (path.endsWith(".bin", Qt::CaseInsensitive)) {
        bool ok;
        rate = WebDialog::getInt(this, "模拟时序", "BIN 不含时间戳，指定每秒字节数", 11520, 1, 10000000, 1, &ok);
        if (!ok)
            return {};
    }
    TraceArchive archive;
    QString err;
    if (!archive.open(path,err,rate)) {
        notify(err,true);
        return err;
    }
    const auto fallback = replay ? savedProject["analysis"].toObject()["timebase"].toObject()
                                 : analysis->clockState();
    const auto mode = archive.config.value("timebase").toObject(fallback)["mode"].toString();
    if (!archive.validateStart(mode != "host")) {
        notify(archive.error(),true);
        return archive.error();
    }
    if (link->active() &&
        WebDialog::question(this, "进入回放", "将断开当前设备并停止录制，继续吗？") != WebDialog::Yes)
        return {};
    exitReplay();
    link->stop();
    protocol->stopModbus();
    automation->stop();
    loop->setChecked(false);
    savedProject = project();
    trace = std::move(archive);
    const auto &cfg = trace.config;
    replayTransport = cfg.value("source").toString();
    if (cfg.contains("protocol"))
        protocol->setPlaybackSettings(cfg["protocol"].toObject());
    if (cfg["timebase"].isObject()) {
        auto settings = analysis->settings();
        settings["timebase"] = cfg["timebase"];
        analysis->setSettings(settings);
    }
    if (cfg.contains("encoding"))
        encoding->setCurrentText(cfg["encoding"].toString());
    if (cfg.contains("display"))
        viewMode->setCurrentText(cfg["display"].toString());
    parser->setCurrentIndex(modes.indexOf(protocol->mode()));
    clearSession();
    replay = true;
    replayCustom = false;
    analysis->setReplayMode(true);
    cursor = 0;
    for (const auto &m : trace.marks)
        importMark(m.text,m.position,m.time,true);
    rangeStart->setRange(1, trace.size());
    rangeStart->setValue(1);
    rangeEnd->setRange(1, trace.size());
    rangeEnd->setValue(trace.size());
    timeOffset->clear();
    traceName->setText(QString("%1     %2 条记录     %3 s%4")
                           .arg(QFileInfo(path).fileName())
                           .arg(trace.size())
                           .arg((trace.lastTime - trace.firstTime) * 0.001, 0, 'f', 3)
                           .arg(trace.interrupted ? "     录制中断 · 已恢复此前分卷" :
                                trace.indexed() ? "     已加载时间索引" : ""));
    {
        QSignalBlocker b(slider);
        slider->setRange(0, trace.size());
        slider->setValue(0);
    }
    navigate(-1);
    seek(trace.firstPosition);
    if (replayError.isEmpty())
        notify("只读回放   ·   历史 TX 仅显示，已禁用设备发送");
    return replayError;
}
void Workbench::mark(const QString &title, int index, bool imported) {
    if (!replay) {
        ingest({QDateTime::currentMSecsSinceEpoch(), "MARK", {}, title});
        notify("已标记    " + title);
        return;
    }
    const int n = index > 0 ? index : qMax(1, cursor);
    if (const auto *event = trace.at(n-1))
        importMark(title,n,event->time,imported);
    else
        playbackFailed();
}
void Workbench::importMark(const QString &title, int n, qint64 time, bool imported) {
    auto item = new QListWidgetItem(QString("#%1    %2    %3").arg(n).arg(fmtTime(time), title), marks);
    item->setData(Qt::UserRole, n);
    item->setData(Qt::UserRole + 1, title);
    item->setData(Qt::UserRole + 2, !imported);
}
double Workbench::playbackTime() const {
    return playbackAnchor + elapsed.nsecsElapsed() * 1e-6 * playbackRate;
}
void Workbench::play() {
    if (!replay)
        return;
    if (playerTimer.isActive()) {
        playbackAnchor = playbackTime();
        playerTimer.stop();
        playBtn->setText("播放");
        return;
    }
    if (cursor == trace.size())
        seek(0);
    if (!replayError.isEmpty()) {
        seek(cursor);
        if (!replayError.isEmpty()) return;
    }
    playbackRate = speed->currentData().toDouble();
    elapsed.restart();
    playerTimer.start();
    playBtn->setText("暂停");
}

void Workbench::playbackFailed() {
    playerTimer.stop();
    playBtn->setText("播放");
    replayError = trace.error().isEmpty() ? QStringLiteral("录制位置无效") : trace.error();
    notify(replayError,true);
}
void Workbench::restoreTraceSeed(const TraceSeed &seed) {
    QSignalBlocker block(protocol);
    if (!replayCustom) {
        const auto cfg = seed.protocol.isEmpty() ? trace.config["protocol"].toObject() : seed.protocol;
        if (!cfg.isEmpty() && protocol->settings() != cfg) {
            protocol->setPlaybackSettings(cfg);
            QSignalBlocker freeze(parser);
            parser->setCurrentIndex(modes.indexOf(protocol->mode()));
        }
        protocol->restorePending(seed.pending);
    }
    replayRoute = seed.route;
    replaySource = seed.peer;
    rx = prevRx = seed.rx;
    tx = seed.tx;
    nextId = seed.frame;
}

void Workbench::step(int to,qint64 target) {
    if (!replay)
        return;
    to = qBound(0, to, trace.size());
    while (cursor < to) {
        const auto *stored = trace.at(cursor);
        if (!stored) {
            playbackFailed();
            break;
        }
        if (target >= 0 && stored->time > target) {
            analysis->advanceReplayTime(target);
            break;
        }
        auto event = *stored;
        if (!event.protocol.isEmpty() && !replayCustom) {
            const auto before = protocol->settings();
            QSignalBlocker block(protocol), freeze(parser);
            protocol->setPlaybackSettings(event.protocol);
            parser->setCurrentIndex(modes.indexOf(protocol->mode()));
            // 与实时切换解析器一致，新的设备时钟从此处重新计时。轮询地址变化保留采样。
            const auto mode = protocol->mode();
            if (before["mode"] != mode ||
                ((mode == "template" || mode == "binary") && before[mode] != event.protocol.value(mode)))
                analysis->clearData();
        }
        cursorTime = event.time;
        event.traceIndex = ++cursor;
        ingest(std::move(event));
    }
    if (cursor == trace.size())
        analysis->finishPendingCapture();
    QSignalBlocker block(slider);
    slider->setValue(cursor);
    position->setText(QString("%1 / %2").arg(cursor).arg(trace.size()));
    refreshPlayer();
}

void Workbench::seek(int to) {
    if (!replay || seeking)
        return;
    playerTimer.stop();
    playBtn->setText("播放");
    QScopedValueRollback guard(seeking,true);
    replayError.clear();
    to = qBound(0,to,trace.size());
    // WTI/2 只保存解码状态，没有采样时钟、姿态和频谱窗口。
    // 固定/设备时基向前定位沿用已解析的历史，倒退时从起点重建，避免同一帧随跳转路径变化。
    // 手工更改协议后，原索引中的半帧也不适用于新协议。
    TraceSeed seed = trace.initial;
    const bool indexedSeek = !replayCustom && analysis->clockState()["mode"] == "host";
    const int base = indexedSeek ? trace.checkpoint(to,seed) : 0;
    if (cursor == 0 || to <= cursor || base > cursor) {
        if (base > 0 && !trace.at(base))
            return playbackFailed();
        clearSession();
        restoreTraceSeed(seed);
        cursor = base;
        cursorTime = trace.firstTime;
    }
    step(to);
    playbackAnchor = double(cursorTime);
    flush();
}

void Workbench::exitReplay() {
    if (!replay)
        return;
    replay = false;
    analysis->setReplayMode(false);
    playerTimer.stop();
    playBtn->setText("播放");
    trace = {};
    replayError.clear();
    replayCustom = false;
    marks->clear();
    cursor = 0;
    cursorTime = 0;
    traceName->setText("连接后从顶栏开始录制。分卷 WTR 请与同名 .idx 索引放在一起。");
    timeOffset->clear();
    rangeStart->setRange(1, 1);
    rangeEnd->setRange(1, 1);
    protocol->setPlaybackSettings(savedProject["protocol"].toObject());
    auto settings = analysis->settings();
    settings["timebase"] = savedProject["analysis"].toObject()["timebase"];
    analysis->setSettings(settings);
    parser->setCurrentIndex(modes.indexOf(protocol->mode()));
    encoding->setCurrentText(savedProject["encoding"].toString());
    viewMode->setCurrentText(savedProject["display"].toString());
    automation->stop();
    protocol->stopPolling();
    clearSession();
    refreshPlayer();
    updateState();
    notify("已退出回放，设备保持断开");
}
void Workbench::saveSlice() {
    if (!replay || rangeEnd->value() < rangeStart->value())
        return notify("请先载入录制并选择有效区间", true);
    auto path = QFileDialog::getSaveFileName(this, "保存片段", "clip.wtr", "录制 (*.wtr)");
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().isEmpty())
        path += ".wtr";
    const auto err = exportSlice(path,rangeStart->value(),rangeEnd->value());
    notify(err.isEmpty() ? "片段已保存到 " + path : err, !err.isEmpty());
}

// 独立解码器只预热到片段起点，导出时不打断当前终端或改变用户的播放进度。
QString Workbench::exportSlice(const QString &path, int start, int end) {
    if (!replay || start < 1 || start > end || end > trace.size())
        return "请选择有效事件区间";
    if (!path.endsWith(".wtr",Qt::CaseInsensitive) || QFileInfo::exists(path) ||
        QFileInfo(path).isSymLink() || QFileInfo::exists(path+".idx") || QFileInfo(path+".idx").isSymLink())
        return "请选择尚不存在的 .wtr 文件名，不能覆盖原始录制";
    if (playerTimer.isActive())
        play();
    QTemporaryDir temporaryDir(QFileInfo(path).dir().filePath(".wavetrace-XXXXXX"));
    if (!temporaryDir.isValid())
        return temporaryDir.errorString();
    const auto fileName = QFileInfo(path).fileName();
    const auto staged = temporaryDir.filePath(fileName);
    QMultiMap<int,QString> extra;
    for (int i=0; i<marks->count(); ++i) {
        const auto *m = marks->item(i);
        if (m->data(Qt::UserRole + 2).toBool())
            extra.insert(m->data(Qt::UserRole).toInt(),m->data(Qt::UserRole + 1).toString());
    }

    TraceSeed seed;
    const auto base = replayCustom ? 0 : trace.checkpoint(start,seed);
    if (seed.protocol.isEmpty())
        seed.protocol = replayCustom || !trace.config.contains("protocol") ? protocol->settings() :
                                                                          trace.config["protocol"].toObject();
    ProtocolPanel snapshot;
    snapshot.setSettings(seed.protocol);
    auto decoder = snapshot.independentStream();
    decoder.pending = seed.pending;
    const bool message = replayTransport == "mqtt" || replayTransport == "udp" ||
                         replayTransport == "can" || replayTransport == "hid";
    Recorder out;
    quint64 frame = 0;
    for (int i = base; i < end; ++i) {
        const auto *stored = trace.at(i);
        if (!stored)
            return trace.error();
        Event e = *stored;
        if (replayCustom)
            e.protocol = {};
        if (!e.protocol.isEmpty()) {
            seed.protocol = e.protocol;
            snapshot.setSettings(seed.protocol);
            decoder = snapshot.independentStream();
            if (out.active())
                out.protocolChanged(seed.protocol);
        }
        if (i == start - 1) {
            seed.pending = decoder.pending;
            seed.rx = seed.tx = seed.frame = 0;
            QJsonObject snapshotConfig{{"protocol",seed.protocol},{"source",replayTransport},
                                       {"resume",traceSeedJson(seed)},{"timebase",analysis->settings()["timebase"]},
                                       {"encoding",encoding->currentText()},{"display",viewMode->currentText()}};
            const auto err = out.start(staged,snapshotConfig,trace.indexed() ? TraceSplit{128*1024*1024,0}
                                                                            : TraceSplit{},true);
            if (!err.isEmpty())
                return err;
            out.beginExport();
        }
        if (out.active() && !out.append(e, decoder.pending, frame))
            return out.finish();
        ++frame;
        if (e.dir == "GAP")
            decoder.pending.clear();
        if (e.dir == "RX" && e.selected) {
            if (seed.peer != e.note || seed.route != e.route)
                decoder.pending.clear();
            seed.peer = e.note;
            seed.route = e.route;
            const auto decoded = decoder.feed(e.data,message);
            frame += qMax(0, int(decoded.size())-1);
        }
        if (out.active() && extra.contains(i+1)) {
            for (const auto &note : extra.values(i+1))
                if (!out.append({e.time,"MARK",{},note},decoder.pending,frame++))
                    return out.finish();
        }
    }
    const auto error = out.finish(decoder.pending,frame);
    if (!error.isEmpty())
        return error;
    // 同目录暂存。待所有卷写入成功才公布首卷，任何已有文件都不会被替换。
    const auto directory = QFileInfo(path).dir();
    auto names = QDir(temporaryDir.path()).entryList(QDir::Files | QDir::Hidden);
    names.removeAll(fileName);
    names.append(fileName);
    for (const auto &name : names)
        if (QFileInfo::exists(directory.filePath(name)) || QFileInfo(directory.filePath(name)).isSymLink())
            return "已有同名分卷，请换一个文件名";
    for (const auto &name : names)
        if (!QFile::rename(temporaryDir.filePath(name),directory.filePath(name)))
            return "片段保存失败，请检查目标目录";
    return {};
}

QJsonObject Workbench::playbackState() const {
    auto result = recordSettings();
    result["playing"] = playerTimer.isActive();
    result["recording"] = recorder.active();
    result["replay"] = replay;
    result["position"] = cursor;
    result["total"] = trace.size();
    result["speed"] = speed->currentText();
    result["start"] = rangeStart->value();
    result["end"] = rangeEnd->value();
    result["indexed"] = trace.indexed();
    result["interrupted"] = trace.interrupted;
    result["tailPendingBytes"] = trace.tail.pending.size();
    result["volume"] = recorder.active() ? recorder.volumeNumber() : trace.volumeAt(qMax(0,cursor-1));
    result["volumes"] = recorder.active() ? recorder.volumeNumber() : trace.volumes();
    result["timestamp"] = cursorTime;
    result["firstTime"] = trace.firstTime;
    result["lastTime"] = trace.lastTime;
    result["offsetMs"] = cursorTime - trace.firstTime;
    if (!replayError.isEmpty())
        result["error"] = replayError;
    return result;
}

// 只有 CLI 的独立 playback 命令能携带文件路径。界面和通用 call 不能透传文件操作。
QJsonObject Workbench::playbackCommand(const QJsonObject &request) {
    const auto fail = [](const QString &message) -> QJsonObject {
        return {{"ok",false},{"error",message}};
    };
    const auto op = request["action"].toString();
    const auto path = QDir::fromNativeSeparators(request["path"].toString());
    if (op == "record" || op == "open" || op == "export") {
        if (!QDir::isAbsolutePath(path) || path.startsWith("//") || path.startsWith(':') ||
            path.contains(QChar::Null) || path.mid(2).contains(':') || path.contains("/../") ||
            !path.endsWith(".wtr",Qt::CaseInsensitive) || !QFileInfo(path).dir().exists() ||
            QFileInfo(path).isSymLink() || QFileInfo(path).isJunction())
            return fail("请提供本地 .wtr 文件的绝对路径，不能使用链接");
        if (op != "open" && QFileInfo::exists(path))
            return fail("文件已存在，请换一个文件名");
    }
    QString error;
    if (op == "record") {
        if (recorder.active() || replay || !link->ready())
            return fail("请先连接数据源或停止当前录制");
        const auto previous = recordSettings();
        if (request.contains("split")) {
            const auto mode = request["split"].toString();
            const int limit = request["limit"].toInt(-1);
            if (mode != "none" && !((mode == "time" && limit >= 1 && limit <= 86400) ||
                                    (mode == "size" && limit >= 1 && limit <= 4096)))
                return fail("分卷大小范围 1–4096 MiB，时间范围 1–86400 秒");
            setRecordSettings(request);
        }
        error = startRecord(path,true);
        if (!error.isEmpty())
            setRecordSettings(previous);
    } else if (op == "stop") {
        if (!recorder.active())
            return fail("尚未开始录制");
        error = finishRecord();
    } else if (op == "open") {
        if (link->active() || recorder.active())
            return fail("请先停止录制并断开当前设备");
        error = loadTrace(path);
    } else if (op != "status") {
        if (!replay)
            return fail("请先打开 WTR 录制");
        if (op == "play" || op == "pause") {
            if (playerTimer.isActive() != (op == "play"))
                play();
            error = replayError;
        } else if (op == "exit") {
            exitReplay();
        } else if (op == "seek") {
            const int n = request["position"].toInt(-1);
            if (n < 0 || n > trace.size())
                return fail("事件序号超出范围");
            seek(n);
            error = replayError;
        } else if (op == "time") {
            const auto ms = request["offsetMs"].toInteger(-1);
            if (ms < 0 || ms > 253402300799999LL)
                return fail("请输入非负毫秒数");
            const auto n = trace.findTime(trace.firstTime + ms);
            if (n < 0) return fail(trace.error());
            seek(n);
            error = replayError;
        } else if (op == "export") {
            error = exportSlice(path,request["start"].toInt(),request["end"].toInt());
        } else {
            return fail("不支持的录制或回放操作");
        }
    }
    if (!error.isEmpty())
        return fail(error);
    auto result = playbackState();
    result["ok"] = true;
    return result;
}
