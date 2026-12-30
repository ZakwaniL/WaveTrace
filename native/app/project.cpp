#include "release.h"
#include "window.h"
#include "widgets_p.h"
#include "web/web_dialog.h"

using namespace WorkbenchUi;

QWidget *Workbench::projects() {
    auto w = card();
    auto l = new QVBoxLayout(w);
    l->setContentsMargins(23, 21, 23, 19);
    l->setSpacing(14);
    auto label = new QLabel("配置名称");
    label->setObjectName("heading");
    l->addWidget(label);
    auto top = row(l);
    top->addWidget(projectName = new QLineEdit("本机配置"), 1);
    auto reset = button("恢复默认");
    auto open = button("导入配置", "primary");
    top->addWidget(reset);
    top->addWidget(open);
    l->addWidget(new QLabel("关闭窗口时会在本机记住连接参数、常用命令、解析规则和显示设置。"
                            "导入配置后，修改不会写回原文件。"));
    auto files = new QLabel("最近导入");
    files->setObjectName("heading");
    l->addWidget(files);
    l->addWidget(recent = new QListWidget, 1);
    connect(projectName, &QLineEdit::textChanged, this, &Workbench::updateState);
    connect(recent, &QListWidget::itemDoubleClicked, this, [this](auto item) { openFile(item->text()); });
    connect(open, &QPushButton::clicked, this, [this] {
        openFile(QFileDialog::getOpenFileName(this, "导入配置", {}, "WaveTrace 配置 (*.wtp)"));
    });
    connect(reset, &QPushButton::clicked, this, [this] {
        if (WebDialog::question(this, "恢复默认配置",
                                "将断开连接、停止录制并清空本次会话、发送历史和常用命令，继续吗？") !=
            WebDialog::Yes)
            return;
        exitReplay();
        applyProject(defaults);
        navigate(Terminal);
    });
    return w;
}
// 本机工作区恢复和手动打开使用同一规则，在切换设备或修改当前会话前完成检查。
bool Workbench::isCurrentProject(const QJsonObject &obj) {
    const auto version = obj["appVersion"].toString();
    return obj["schema"] == WaveTraceRelease::projectFormat &&
           (version == WaveTraceRelease::version || version == "1.4.1" || version == "1.4.0" || version == "1.3.0" ||
            version == "1.2.1" || version == "1.2.0" || version == "1.1.1" ||
            version == WaveTraceRelease::projectBaseVersion) &&
           obj["link"].isObject() &&
           obj["protocol"].isObject() && obj["analysis"].isObject() && obj["automation"].isObject() &&
           obj["commands"].isArray();
}

QJsonObject Workbench::project() const {
    QJsonArray list;
    for (int i = 0; i < commands->count(); i++)
        list.append(QJsonObject{{"title", commands->itemText(i)},
                                {"hex", hexBytes(commands->itemData(i).toByteArray())}});
    return {{"schema", WaveTraceRelease::projectFormat},
            {"appVersion", WaveTraceRelease::version},
            {"name", projectName->text()},
            {"link", link->settings()},
            {"protocol", protocol->settings()},
            {"analysis", analysis->settings()},
            {"automation", automation->settings()},
            {"recording", recordSettings()},
            {"commands", list},
            {"encoding", encoding->currentText()},
            {"display", viewMode->currentText()},
            {"format", format->currentText()},
            {"ending", ending->currentIndex()},
            {"period", period->value()},
            {"sidebar", sidebar},
            {"sender", senderOpen},
            {"split", split},
            {"raw", showRaw->isChecked()}};
}
// 应用配置前先停止轮询、自动回复和循环发送，避免向设备误发数据。
void Workbench::applyProject(const QJsonObject &obj) {
    link->stop();
    protocol->stopPolling();
    automation->stop();
    loop->setChecked(false);
    clearSession();
    input->clear();
    history->clear();
    commands->clear();
    for (auto v : obj["commands"].toArray()) {
        auto o = v.toObject();
        QByteArray b;
        if (commands->count() < 100 && parseBytes(o["hex"].toString(), "HEX", "", b) && b.size() <= 32768)
            commands->addItem(o["title"].toString(), b);
    }
    link->setSettings(obj["link"].toObject());
    analysis->setSettings(obj["analysis"].toObject());
    protocol->setSettings(obj["protocol"].toObject());
    automation->setSettings(obj["automation"].toObject());
    setRecordSettings(obj["recording"].toObject());
    parser->setCurrentIndex(modes.indexOf(protocol->mode()));
    const auto name = obj["name"].toString().trimmed();
    projectName->setText(name.isEmpty() || name == "未命名工程" ? "本机配置" : name);
    viewMode->setCurrentText(obj["display"].toString("文本"));
    encoding->setCurrentText(obj["encoding"].toString("UTF-8"));
    format->setCurrentText(obj["format"].toString("文本"));
    ending->setCurrentIndex(qBound(0, obj["ending"].toInt(), 3));
    period->setValue(obj["period"].toInt(1000));
    split = obj["split"].toBool();
    showRaw->setChecked(obj["raw"].toBool());
    sidebar = obj["sidebar"].toBool(true);
    senderOpen = obj["sender"].toBool(true);
    updateState();
}

void Workbench::openFile(const QString &path) {
    if (path.isEmpty())
        return;
    const auto suffix = QFileInfo(path).suffix().toLower();
    if (QStringList{"wtr", "csv", "bin"}.contains(suffix)) {
        loadTrace(path);
        return;
    }
    if (suffix != "wtp") {
        notify("请选择 .wtp 配置或 .wtr、.csv、.bin 录制文件", true);
        return;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > 16 * 1024 * 1024) {
        notify("配置读取失败，或超过 16 MiB", true);
        return;
    }
    auto obj = QJsonDocument::fromJson(f.readAll()).object();
    if (!isCurrentProject(obj)) {
        notify(QString("无法导入，请选择有效的 WaveTrace %1 配置文件").arg(WaveTraceRelease::version), true);
        return;
    }
    if (link->active() &&
        WebDialog::question(this, "导入配置", "将断开当前设备并停止录制，继续吗？") != WebDialog::Yes)
        return;
    exitReplay();
    applyProject(obj);
    navigate(Terminal);
    notify("已导入配置，连接与自动发送保持关闭");
    rememberProject(path);
}

void Workbench::rememberProject(const QString &path) {
    if (temporary)
        return;
    QSettings settings;
    auto paths = settings.value("recent").toStringList();
    paths.removeAll(path);
    paths.prepend(path);
    paths = paths.mid(0, 15);
    settings.setValue("recent", paths);
    recent->clear();
    recent->addItems(paths);
}
