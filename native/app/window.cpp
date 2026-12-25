#include "window.h"
#include "widgets_p.h"
#include "web/session_bridge.h"
#include "web/web_dialog.h"

using namespace WorkbenchUi;

Workbench::Workbench(bool temp) : temporary(temp) {
    setWindowTitle(QStringLiteral("WaveTrace"));
    setAttribute(Qt::WA_DeleteOnClose, !temp);
    setWindowIcon(QIcon(":/logo.png"));
    setMinimumSize(1000, 660);
    resize(qMin(1450, screen()->availableGeometry().width() - 36),
           qMin(900, screen()->availableGeometry().height() - 65));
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
        if (s.contains("geometry"))
            restoreGeometry(s.value("geometry").toByteArray());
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
        s.setValue("geometry", saveGeometry());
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
    connect(link, &LinkPanel::stateChanged, this, &Workbench::updateState);
    // 更换网络对端后不能沿用上一台设备的半帧或自动发送任务。
    connect(link, &LinkPanel::routingChanged, this, [this] {
        loop->setChecked(false);
        cycle.stop();
        protocol->stopPolling();
        automation->stop();
        protocol->resetStream();
    });
    connect(link, &LinkPanel::message, this, &Workbench::notify);
    connect(link, &LinkPanel::received, this, [this](auto b, auto meta) {
        if (!replay)
            ingest({QDateTime::currentMSecsSinceEpoch(), "RX", b, meta});
    });
    connect(link, &LinkPanel::transmitted, this, [this](auto b, auto meta) {
        if (!replay)
            ingest({QDateTime::currentMSecsSinceEpoch(), "TX", b, meta});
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
        auto target = trace.at(startIndex).time + qint64(elapsed.elapsed() * speed->currentData().toDouble());
        int end = cursor;
        while (end < trace.size() && end - cursor < 1000 && trace[end].time <= target)
            ++end;
        step(end);
    });
    connect(parser, &QComboBox::currentIndexChanged, this,
            [this](int i) { protocol->setMode(modes.value(i)); });
    connect(protocol, &ProtocolPanel::modeChanged, this, [this](const QString &s) {
        QSignalBlocker block(parser);
        parser->setCurrentIndex(modes.indexOf(s));
        analysis->clearData();
        if (replay && !seeking)
            seek(cursor);
    });
    connect(protocol, &ProtocolPanel::prepareSend, this, &Workbench::prepare);
    connect(tools, &ToolsPanel::prepareSend, this, &Workbench::prepare);
    connect(protocol, &ProtocolPanel::sendRequested, this, [this](QByteArray b) {
        if (!dispatch(b))
            protocol->stopPolling();
    });
    connect(analysis, &AnalysisPanel::frameSelected, this, &Workbench::reveal);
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
    if (replay && group == Toolbox && index == 4) {
        notify("请退出只读回放后使用烧录与调试", true);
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
    if (wasActive && !link->active()) {
        loop->setChecked(false);
        cycle.stop();
        protocol->stopPolling();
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
