#include "window.h"
#include "widgets_p.h"
#include "web/session_bridge.h"
#include "web/web_dialog.h"
#include "web/web_host.h"

using namespace WorkbenchUi;

namespace {
QSize workbenchSize(const QRect &area) {
    // Qt 工作区为逻辑像素，已扣除任务栏。为原生标题栏、边框和桌面边距留出空间。
    const auto room = (area.size() - QSize(24, 52)).expandedTo(QSize(1, 1));
    for (const auto &size : {QSize(1440, 900), QSize(1280, 800), QSize(1184, 720), WebHost::compactSize})
        if (room.width() >= size.width() && room.height() >= size.height())
            return size;
    return WebHost::compactSize.scaled(room, Qt::KeepAspectRatio).expandedTo(QSize(1, 1));
}
} // namespace

Workbench::Workbench(bool temp) : temporary(temp) {
    setWindowTitle(qApp->property("cliSession").toBool() ? QStringLiteral("WaveTrace · CLI 独立调试")
                                                       : QStringLiteral("WaveTrace"));
    setAttribute(Qt::WA_DeleteOnClose, !temp);
    setWindowIcon(QIcon(":/logo.png"));
    setWindowFlag(Qt::WindowMaximizeButtonHint, false);
    setWindowFlag(Qt::WindowMinimizeButtonHint, true);
#ifdef Q_OS_WIN
    // 单独锁定 Qt 尺寸仍会保留 Windows 的可拖动粗边框。
    setWindowFlag(Qt::MSWindowsFixedSizeDialogHint, true);
#endif
    setFixedSize(workbenchSize(screen()->availableGeometry()));
    setup();
    navigate(Terminal);
    defaults = project();
    if (!temporary) {
        QSettings s;
        const auto last = QJsonDocument::fromJson(s.value("workbench").toByteArray()).object();
        if (isCurrentProject(last))
            applyProject(last);
        for (auto text : s.value("history").toStringList().mid(0, 20)) {
            QByteArray b = QByteArray::fromHex(text.toLatin1());
            if (!b.isEmpty() && b.size() <= 32768)
                history->addItem(hexBytes(b.left(18)) + (b.size() > 18 ? " …" : ""), b);
        }
        recent->addItems(s.value("recent").toStringList());
        // 只记住位置，旧窗口的自由尺寸和最大化状态不再影响新窗口。
        const auto saved = s.value("windowPosition");
        if (saved.isValid()) {
            if (auto *target = QGuiApplication::screenAt(saved.toPoint()))
                setScreen(target);
        }
        winId();
        followScreen(screen());
        connect(windowHandle(), &QWindow::screenChanged, this, &Workbench::followScreen);
        const auto area = screen()->availableGeometry();
        if (saved.isValid() && area.contains(QRect(saved.toPoint(), frameSize())))
            move(saved.toPoint());
        else
            move(area.topLeft() + QPoint((area.width() - frameSize().width()) / 2,
                                          (area.height() - frameSize().height()) / 2));
        const auto savedDesign = s.value("dashboardDesign").toString();
        if (designs.contains(savedDesign))
            design = savedDesign;
    }
    updateState();
    rateClock.start();
    tick.start(40);
    playerTimer.setInterval(15);
    if (!temporary)
        setupDashboard();
}
void Workbench::followScreen(QScreen *target) {
    disconnect(screenAreaConnection);
    if (!target)
        return;
    auto fit = [this](const QRect &area) {
        const auto next = workbenchSize(area);
        if (size() != next)
            setFixedSize(next);
        if (isVisible() && !isMinimized() && !area.contains(frameGeometry())) {
            const auto space = (area.size() - frameSize()).expandedTo(QSize(0, 0));
            move(qBound(area.left(), x(), area.left() + space.width()),
                 qBound(area.top(), y(), area.top() + space.height()));
        }
    };
    screenAreaConnection = connect(target, &QScreen::availableGeometryChanged, this, fit);
    fit(target->availableGeometry());
}
Workbench::~Workbench() {
    link->stop();
    recorder.finish();
}
void Workbench::closeEvent(QCloseEvent *e) {
    if (!WebDialog::canClose(this)) {
        e->ignore();
        return;
    }
    WebDialog::shutdown(this);
    if (webSession)
        webSession->setActive(false);
    exitReplay();
    link->stop();
    finishRecord();
    if (!temporary) {
        QSettings s;
        if (!isMinimized())
            s.setValue("windowPosition", pos());
        s.setValue("workbench", QJsonDocument(project()).toJson(QJsonDocument::Compact));
        QStringList localHistory;
        for (int i = 0; i < history->count(); ++i)
            localHistory << QString::fromLatin1(history->itemData(i).toByteArray().toHex());
        s.setValue("history", localHistory);
    }
    QMainWindow::closeEvent(e);
}
void Workbench::setup() {
    // 每个会话的解析器、设备和各工具持有独立的参数及信号绑定。
    // 模型树不进入窗口布局。只有 WebHost 能成为可见的工作台。
    models = new QWidget(this);
    models->hide();
    link = new LinkPanel(models);
    analysis = new AnalysisPanel(models);
    tools = new ToolsPanel(models);
    protocol = new ProtocolPanel(models);
    automation = new AutomationPanel(models);
    parser = combo(modeNames);
    parser->setParent(models);
    setupLog();
    projectPage = projects();
    playPage = player();
    sendPanel = editor();
    for (auto page : {projectPage, playPage, sendPanel, replayBar})
        page->setParent(models);
    bindSession();
}

// 所有来源经过同一条收发路径。回放只读，命令预览不能直接写设备。
void Workbench::bindSession() {
    protocol->bindModbus([this] {
        auto state = link->settings();
        state["ready"] = link->ready();
        state["replay"] = replay;
        return state;
    }, [this](const QByteArray &b) { return dispatch(b); });
    connect(link, &LinkPanel::stateChanged, this, &Workbench::updateState);
    // 更换网络对端或 MQTT 意外掉线后不能沿用此前的半帧或自动发送任务。
    connect(link, &LinkPanel::routingChanged, this, [this] {
        ++routeGeneration;
        analysis->finishPendingCapture();
        meter.stop("通信目标已切换，测速已停止");
        loop->setChecked(false);
        cycle.stop();
        protocol->stopModbus(true);
        automation->stop();
        protocol->resetStream();
    });
    connect(link, &LinkPanel::message, this, &Workbench::notify);
    connect(link, &LinkPanel::received, this, [this](auto b, auto meta) {
        if (!replay) {
            ingest({QDateTime::currentMSecsSinceEpoch(), "RX", b, meta});
            if (link->type() == "serial")
                protocol->feedModbusSerial(b);
        }
    });
    connect(link, &LinkPanel::transmitted, this, [this](auto b, auto meta) {
        if (!replay)
            ingest({QDateTime::currentMSecsSinceEpoch(), "TX", b, meta});
    });
    connect(link, &LinkPanel::bluetoothValue, this,
            [this](const QString &id, const QString &service, const QString &characteristic, const QByteArray &bytes) {
                shareAuxiliary("ble", id + "/" + service + "/" + characteristic, bytes);
            });
    connect(tools, &ToolsPanel::traceData, this, [this](quint16 port, const QByteArray &bytes) {
        if (bytes.isEmpty())
            traceStream.pending.clear();
        else
            shareAuxiliary("rtt", QString("127.0.0.1:%1").arg(port), bytes);
    });
    connect(&tick, &QTimer::timeout, this, &Workbench::flush);
    connect(&cycle, &QTimer::timeout, this, [this] {
        if (!dispatch(outgoing()))
            loop->setChecked(false);
    });
    connect(&playerTimer, &QTimer::timeout, this, [this] {
        if (!replay || cursor >= trace.size()) {
            playerTimer.stop();
            playBtn->setText("播放");
            return;
        }
        const auto target = qint64(playbackTime());
        step(cursor + qMin(1000, trace.size() - cursor), target);
    });
    connect(parser, &QComboBox::currentIndexChanged, this,
            [this](int i) { protocol->setMode(modes.value(i)); });
    connect(protocol, &ProtocolPanel::modeChanged, this, [this](const QString &s) {
        QSignalBlocker block(parser);
        parser->setCurrentIndex(modes.indexOf(s));
        analysis->clearData();
        if (recorder.active())
            recorder.protocolChanged(protocol->settings());
        if (replay && !seeking) {
            replayCustom = true;
            seek(cursor);
        }
    });
    connect(protocol, &ProtocolPanel::modbusAddressChanged, this, [this] {
        if (recorder.active())
            recorder.protocolChanged(protocol->settings());
    });
    connect(protocol, &ProtocolPanel::prepareSend, this, &Workbench::prepare);
    connect(tools, &ToolsPanel::prepareSend, this, &Workbench::prepare);
    connect(analysis, &AnalysisPanel::frameSelected, this, &Workbench::reveal);
    connect(analysis, &AnalysisPanel::samplingChanged, this, [this] {
        if (replay && !seeking)
            seek(cursor);
    });
    connect(analysis, &AnalysisPanel::alarm, this, [this](quint64 id, QString s) {
        if (seeking || replay)
            return;
        auto t = references.value(id).time;
        ingest({t ? t : QDateTime::currentMSecsSinceEpoch(), "MARK", {}, s});
        notify(s, true);
    });
    connect(automation, &AutomationPanel::sendRequested, this, [this](QByteArray b) {
        if (!dispatch(b))
            automation->stop();
    });
    connect(automation, &AutomationPanel::message, this, &Workbench::notify);
}

void Workbench::navigate(int group, int index) {
    if (replay && group == Toolbox && (index == 4 || index == 7)) {
        notify("请退出只读回放后使用" + sections.at(Toolbox).at(index), true);
        return;
    }
    current = group;
    tab = index;
    protocol->setProperty("webActive", group == Protocol);
    if (group == Protocol)
        protocol->setPage(index);
    else if (group == Analysis)
        analysis->setPage(index);
    else if (group == Toolbox)
        tools->setPage(index);
    if (webSession)
        webSession->showPage(group == Terminal && !senderOpen ? -1 : group, index);
    updateState();
}

void Workbench::notify(const QString &message, bool error) {
    if (webSession)
        webSession->report(message, error);
}

void Workbench::updateState() {
    if (!projectName)
        return;
    if (!link->ready()) meter.stop("连接已断开，保留最后一次结果");
    if (wasActive && !link->active()) {
        analysis->finishPendingCapture();
        loop->setChecked(false);
        cycle.stop();
        protocol->stopModbus(true);
        automation->stop();
        finishRecord();
        protocol->resetStream();
    }
    wasActive = link->active();
    sendBtn->setEnabled(link->ready() && !replay);
    loop->setEnabled(link->ready() && !replay);
}
void Workbench::toggleConnection() {
    if (replay)
        return;
    if (link->active()) {
        link->stop();
        notify("连接已关闭");
        return;
    }
    clearSession();
    link->open();
}
