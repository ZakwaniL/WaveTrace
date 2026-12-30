#include "session_bridge.h"
#include "sidebar_preferences.h"
#include "app/widgets_p.h"
#include "app/window.h"
#include "web_dialog.h"

using namespace WorkbenchUi;

namespace {
const QStringList terminalLayouts{"split", "scope", "axis", "log", "charts", "plot", "triad"};
const QStringList spectrumLayouts{"fft", "fftLog", "scopeFft", "axisFft", "scopeFftLog", "axisFftLog",
                                  "allCharts", "all"};

int splitPercent(int value, int fallback) {
    return value >= 10 && value <= 90 ? value : fallback;
}

void savePreference(bool temporary, const QString &name, const QVariant &value) {
    if (temporary)
        return;
    QSettings settings;
    if (settings.value(name) != value)
        settings.setValue(name, value);
}
} // namespace

void SessionBridge::restoreLayout() {
    if (owner->temporary)
        return;
    QSettings settings;
    // 图表每次展开时均分宽度，只恢复上下高度比例和时间戳偏好。
    timestamps = settings.value("timestamps", true).toBool();
    railCollapsed = SidebarPreferences::loadCollapsed();
    splitY = splitPercent(settings.value("splitY").toString().toInt(), splitY);
}

bool SessionBridge::showsSpectrum() const {
    return page < 0 && spectrumVisible && spectrumLayouts.contains(terminalLayout);
}

QStringList &SessionBridge::pinnedTools() {
    if (owner->temporary)
        return temporaryPins;
    // 多窗口在工作台线程共享固定工具，当前布局仍由各窗口独立控制。
    static QStringList pins = SidebarPreferences::loadPins();
    return pins;
}

void SessionBridge::showPage(int group, int tab) {
    if (group >= 0)
        operations.nativeTool(group, tab, owner->link->type());
    if (page == Terminal && group != Terminal)
        owner->senderOpen = false;
    page = group;
    if (group >= 0)
        lastSpectrum = {};
    section = tab;
    ++epoch;
    if (group < 0)
        emit message({{"type", "home"},
                      {"view", owner->link->active() && owner->link->type() == "mqtt" ? "mqtt" : "terminal"}});
    publishPage();
}

// 每轮只发送当前页可见的表单数据。模态窗口独占动作目标，退出后恢复原来的工具页。
void SessionBridge::publishPage() {
    if (!active || !ready)
        return;
    auto dialog = WebDialog::current(owner);
    if (dialog != activeDialog || modal != bool(dialog)) {
        activeDialog = dialog;
        modal = dialog;
        ++epoch;
    }
    QJsonObject result{
        {"type", "panel"}, {"page", page}, {"tab", section}, {"epoch", epoch}, {"modal", modal}};
    if (page == Devices)
        result["deviceSource"] = owner->link->type();
    forms.begin();
    if (dialog) {
        result["body"] = forms.describe(dialog);
        result["title"] = dialog->windowTitle();
        result["locked"] = dialog->property("webLocked").toBool();
    } else {
        QWidget *root = nullptr;
        switch (page) {
        case Projects:
            root = owner->projectPage;
            break;
        case Terminal:
            root = owner->sendPanel;
            break;
        case Protocol:
            root = owner->protocol;
            break;
        case Analysis:
            if (section == 2)
                owner->analysis->refreshSpectrum();
            root = owner->analysis;
            break;
        case Playback:
            root = owner->playPage;
            break;
        case Toolbox:
            root = owner->tools;
            break;
        case Automation:
            root = owner->automation;
            break;
        case Devices:
            root = owner->link->deviceForm();
            break;
        }
        if (root) {
            result["body"] = forms.describe(root);
            result["tabs"] = QJsonArray::fromStringList(sections.at(page));
        }
        if (owner->replay)
            result["transport"] = forms.describe(owner->replayBar);
    }
    forms.end();
    if (result != lastPage) {
        lastPage = result;
        emit message(result);
    }
}

void SessionBridge::formAction(const QJsonObject &action) {
    // 切页及弹窗前排队的输入不允许命中新页面，尤其不能重复提交确认。
    if (action["epoch"].toInt(-1) != epoch || WebDialog::current(owner) != activeDialog ||
        modal != bool(activeDialog))
        return;
    if (action["type"] == "dismiss")
        WebDialog::cancel(owner);
    else {
        // 点击可能销毁控件或打开嵌套对话框，在交给 Qt 前记录动作类型。
        const auto op = action["op"].toString();
        if (op == "click" || op == "select" || op == "activate" || (op == "set" && action["value"].isBool()))
            operations.form(forms.lookup(action["id"].toInt(-1)), op, modal);
        if (!forms.apply(action))
            lastPage = {};
    }
    publishPage();
    publishState();
}

void SessionBridge::options(const QJsonObject &obj) {
    const auto layoutName = obj["layout"].toString();
    if (obj.contains("layout") && !terminalLayouts.contains(layoutName) && !spectrumLayouts.contains(layoutName))
        return notice("layout 不是支持的终端布局");
    if (obj.contains("splitY") && splitPercent(obj["splitY"].toInt(), -1) < 0)
        return notice("splitY 必须是 10 到 90 之间的整数");
    for (auto key : {"raw","split","timestamps","spectrumVisible","railCollapsed","sidebar"})
        if (obj.contains(key) && !obj[key].isBool())
            return notice(QString::fromLatin1(key) + " 须为布尔值");
    if (obj.contains("encoding") && owner->encoding->findText(obj["encoding"].toString()) < 0)
        return notice("encoding 不支持该编码");
    if (obj.contains("display") && owner->viewMode->findText(obj["display"].toString()) < 0)
        return notice("display 不支持该显示格式");
    const auto oldEncoding = owner->encoding->currentText();
    const bool raw = owner->showRaw->isChecked();
    if (obj.contains("raw"))
        owner->showRaw->setChecked(obj["raw"].toBool());
    if (obj.contains("encoding"))
        owner->encoding->setCurrentText(obj["encoding"].toString());
    if (obj.contains("display"))
        owner->viewMode->setCurrentText(obj["display"].toString());
    if (obj.contains("search"))
        owner->search->setText(obj["search"].toString().left(120));
    if (obj.contains("direction")) {
        auto direction = obj["direction"].toString();
        owner->direction->setCurrentText(direction.isEmpty() ? "全部" : direction);
    }
    if (obj.contains("split"))
        owner->split = obj["split"].toBool();
    const auto layout = obj["layout"].toString();
    if (terminalLayouts.contains(layout) || spectrumLayouts.contains(layout))
        terminalLayout = layout;
    if (obj["timestamps"].isBool() && timestamps != obj["timestamps"].toBool()) {
        timestamps = obj["timestamps"].toBool();
        savePreference(owner->temporary, "timestamps", timestamps);
    }
    if (obj["spectrumVisible"].isBool())
        spectrumVisible = obj["spectrumVisible"].toBool();
    const auto paused = obj["spectrumPaused"];
    if (paused.isBool() && !paused.toBool())
        owner->analysis->setSpectrumPaused(false);
    if (obj["spectrumChannel"].isString())
        owner->analysis->setSpectrumChannel(obj["spectrumChannel"].toString());
    if (paused.isBool() && paused.toBool())
        owner->analysis->setSpectrumPaused(true);
    const int nextHeight = splitPercent(obj["splitY"].toInt(), splitY);
    if (nextHeight != splitY) {
        splitY = nextHeight;
        savePreference(owner->temporary, "splitY", splitY);
    }
    if (obj["railCollapsed"].isBool() && obj["railCollapsed"].toBool() != railCollapsed) {
        railCollapsed = obj["railCollapsed"].toBool();
        if (!owner->temporary && !SidebarPreferences::saveCollapsed(railCollapsed))
            notice("侧栏展开状态未能保存，重启后可能恢复为原设置");
    }
    if (obj["pins"].isArray()) {
        const auto pins = SidebarPreferences::validatedPins(obj["pins"].toArray());
        auto &current = pinnedTools();
        if (current != pins) {
            current = pins;
            if (!owner->temporary && !SidebarPreferences::savePins(pins))
                notice("固定工具和顺序未能保存，重启后可能恢复为原设置");
        }
    }
    const auto design = obj["design"].toString();
    if (designs.contains(design) && owner->design != design) {
        owner->design = design;
        // 新建会话使用最近一次主动选择的外观，其他窗口关闭时不覆盖。
        savePreference(owner->temporary, "dashboardDesign", design);
    }
    if (obj.contains("sidebar"))
        owner->sidebar = obj["sidebar"].toBool();
    if (raw != owner->showRaw->isChecked() || oldEncoding != owner->encoding->currentText()) {
        owner->flush();
        events.clear();
        droppedEvents = 0;
        emit message({{"type", "logReset"}});
        const auto &list = owner->showRaw->isChecked() ? owner->rawCache : owner->visible;
        for (auto i = qMax<qsizetype>(0, list.size() - 4000); i < list.size(); ++i) {
            appendEvent(list.at(i));
            if (events.size() >= 120)
                publish();
        }
    }
    publish();
}

void SessionBridge::focusFrame(quint64 id) {
    // 定位前先推送尚未到达网页的帧，避免回放刚加载时被 reset 清掉选中项。
    publish();
    emit message({{"type", "focus"}, {"id", qint64(id)}});
}

void SessionBridge::annotate(quint64 id, int traceIndex) {
    const auto text = WebDialog::getText(owner, "添加标记", "事件说明", QLineEdit::Normal,
                                         id ? QString("帧 #%1 ").arg(id) : QString())
                          .trimmed();
    if (!text.isEmpty())
        owner->mark(text, traceIndex);
}

void SessionBridge::frame(const QJsonObject &request) {
    owner->flush();
    const auto id = request["id"].toInteger();
    if (id <= 0)
        return;
    const auto &list = owner->showRaw->isChecked() ? owner->rawCache : owner->visible;
    const auto it =
        std::find_if(list.crbegin(), list.crend(), [=](const Event &e) { return e.id == quint64(id); });
    Event event = it == list.crend() ? Event{} : *it;
    if (!event.id && !owner->showRaw->isChecked())
        event = owner->references.value(id);
    if (!event.id)
        return notice("该帧已离开缓存，请打开录制查看");
    const auto action = request["action"].toString();
    if (action == "full") {
        QDialog box(owner);
        box.setWindowTitle(QString("完整报文  #%1 · %2 B").arg(id).arg(event.data.size()));
        auto *layout = new QVBoxLayout(&box);
        auto *text = new QPlainTextEdit(owner->model->display(event));
        text->setReadOnly(true);
        layout->addWidget(text);
        layout->addLayout(WebDialog::actions(box));
        WebDialog::exec(box);
    } else if (action == "inspect") {
        owner->protocol->inspectBytes(event.data);
        owner->navigate(Protocol, 0);
    } else if (action == "bytes") {
        owner->tools->inspectBytes(event.data);
        owner->navigate(Toolbox, 0);
    } else if (action == "plot") {
        if (owner->analysis->frameInfo(id).isEmpty())
            return notice("该帧不含可定位的采样值或已离开缓存");
        owner->navigate(Analysis);
        if (!owner->analysis->selectFrame(id))
            return notice("关联的采样已离开缓存，请打开录制查看");
        owner->reveal(id);
    } else if (action == "copy") {
        QApplication::clipboard()->setText(owner->model->display(event));
        notice("已复制完整报文", false);
    } else if (action == "prepare") {
        owner->prepare(event.data);
    } else if (action == "mark") {
        annotate(id, event.traceIndex);
    }
}
