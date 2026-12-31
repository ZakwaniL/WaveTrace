#include "control.h"
#include "tools/common_p.h"
#include "app/window.h"
#include "eda/service.h"
#include "transport/mqtt_broker.h"
#include "transport/http_client.h"
#include <QUuid>
#include "web/session_bridge.h"
#include "web/web_dialog.h"

namespace {
const QStringList toolNames{"terminal", "scope",  "axis",       "spectrum", "mqtt",     "broker", "tcp",
                            "udp",      "ble",    "http",       "serialRate", "eda",    "projects", "sender", "protocol",
                            "crc",      "modbus", "playback",   "bytes",    "hardware", "glyph",  "firmware",
                            "debug",    "bus",    "elf",        "traceLog", "automation", "can", "hid", "catalog",
                            "ota", "bandwidth", "netdiag", "relay", "rtos", "codec", "timestamp", "regex"};
const QStringList labNames{"ota", "bandwidth", "netdiag", "relay", "rtos", "speed"};
const QStringList converters{"codec", "timestamp", "regex"};
const QStringList pages{"bytes", "hardware", "glyph", "firmware", "debug", "bus", "elf", "traceLog"};

QJsonObject fail(const QString &error) {
    return {{"ok", false}, {"error", error}};
}

bool localAttachment(const QJsonObject &request) {
    if (request.contains("fileId"))
        return true;
    for (const auto &value : request["parts"].toArray()) {
        const auto part = value.toObject();
        if (part.contains("fileId") || part.contains("path") || part.contains("filePath") || part.contains("src"))
            return true;
    }
    return false;
}

QJsonObject subset(const QJsonObject &data, QStringList keys) {
    QJsonObject result;
    for (const auto &key : keys)
        if (data.contains(key))
            result[key] = data[key];
    return result;
}

// 地址内含本次共享的密钥。只从原生状态中提取允许公开的字段，设置快照永不返回地址。
QJsonObject shareFields(const QJsonObject &state, bool includeUrls = false) {
    QStringList keys{"ok", "running", "port", "mode", "rawClients", "parsedClients",
                     "rawCount", "parsedCount", "dropped"};
    if (includeUrls)
        keys << "rawUrl" << "parsedUrl";
    auto result = subset(state, keys);
    result["error"] = state["error"].toString();
    return result;
}

// 仅提取设置控件。表格、文本转储、收发正文、历史列表和密码不进入设置快照。
void controls(const QJsonObject &node, QJsonArray &list, QString &label, bool live) {
    if (node.isEmpty() || list.size() >= 250 || node["password"].toBool())
        return;
    const auto kind = node["kind"].toString();
    if (kind == "label") {
        label = node["text"].toString().simplified().left(80);
    } else if (kind == "select" || kind == "tabs" || kind == "number" || kind == "slider" || kind == "check" ||
               kind == "input" || (kind == "group" && node["checkable"].toBool())) {
        QJsonObject field =
            subset(node, {"kind", "disabled", "readonly", "index", "value", "checked", "placeholder", "min",
                          "max", "step", "editable", "prefix", "suffix", "decimals"});
        if (live)
            field["id"] = node["id"];
        if (node.contains("text"))
            field["text"] = node["text"].toString().left(512);
        if (!label.isEmpty())
            field["label"] = label;
        label.clear();
        if (kind == "tabs" || (live && kind == "select")) {
            const auto items = node["items"].toArray();
            QJsonArray options;
            for (auto item : items) {
                if (options.size() == 128)
                    break;
                options.append(item.toString().left(128));
            }
            field["options"] = options;
        }
        list.append(field);
    }
    for (const auto &child : node["children"].toArray())
        controls(child.toObject(), list, label, live);
}

QJsonArray fields(const QJsonObject &node, bool live = false) {
    QJsonArray result;
    QString label;
    controls(node, result, label, live);
    return result;
}

QJsonArray pageFields(QWidget *root) {
    if (!root)
        return {};
    FormModel view;
    view.begin();
    const auto data = view.describe(root);
    view.end();
    return fields(data);
}

QJsonObject pageSettings(QWidget *root) {
    QJsonObject result;
    if (auto *tabs = qobject_cast<QTabWidget *>(root)) {
        result["tab"] = tabs->currentIndex();
        QJsonArray items;
        for (int i = 0; i < tabs->count(); ++i)
            items.append(QJsonObject{{"name", tabs->tabText(i)}, {"fields", pageFields(tabs->widget(i))}});
        result["tabs"] = items;
    } else {
        result["fields"] = pageFields(root);
    }
    return result;
}
} // namespace

LocalControl::LocalControl(Workbench *window, SessionBridge *bridge)
    : QObject(bridge), window(window), bridge(bridge), isolated(qApp->property("cliSession").toBool()) {}

void LocalControl::access(const QString &mode) {
    if (mode != "off" && mode != "read" && mode != "control")
        return;
    if (mode != accessMode) {
        if (http.client) {
            // 权限撤回后，即使响应已到达，也不再向旧连接回传正文、认证头或脚本结果。
            auto task = std::exchange(http, {});
            task.client->disconnect(this);
            task.client->deleteLater();
            task.reply(fail("窗口访问权限已变更"));
        }
        const auto waiting = std::exchange(pending, {});
        for (const auto &q : waiting)
            q.reply(fail("窗口访问权限已变更"));
    }
    if (mode == "off") {
        delete server;
        server = nullptr;
    } else if (!server) {
        server = new WtCli::Server(this);
        if (!server->start(
                [this](const QJsonObject &input, WtCli::Reply reply) { request(input, std::move(reply)); })) {
            delete server;
            server = nullptr;
            bridge->report("无法创建本机命令行通道", true);
        }
    }
    accessMode = server ? mode : "off";
    bridge->operations.access(accessMode, accessMode == mode);
    emit bridge->message(
        {{"type", "cliAccess"}, {"mode", accessMode}, {"id", server ? server->id() : QString()}});
}

void LocalControl::fromView(const QJsonObject &msg) {
    const auto type = msg["type"].toString();
    if (type == "cliAccess")
        return access(msg["mode"].toString());
    if (type == "cliHttpResult")
        return httpScriptResult(msg);
    if (type == "cliResult") {
        auto q = pending.take(msg["id"].toString());
        if (!q.reply)
            return;
        if (!msg["error"].toString().isEmpty())
            return q.reply(fail(msg["error"].toString()));
        if (q.command == "run") {
            if (!msg["result"].isObject()) return q.reply(fail("未收到转换结果"));
            return q.reply(msg["result"].toObject());
        }
        if (!msg["tools"].isObject())
            return q.reply(fail("工作台未返回有效设置"));
        auto result = status();
        result["view"] = msg["view"];
        if (q.command == "settings") {
            result["tools"] = settings(q.tool, msg["tools"].toObject());
            if (q.tool.isEmpty())
                result["share"] = shareFields(bridge->shareStatus(false));
        }
        return q.reply(result);
    }
    const bool initial = type == "ready" && !bridge->ready;
    bridge->handle(msg);
    // 只在首次握手时开启操作权限，后续页面刷新保留本窗口手动选择的权限。
    if (initial)
        access("control");
}

QJsonObject LocalControl::brokerState() const {
    if (bridge->broker)
        return bridge->broker->state();
    return {{"status", "stopped"},
            {"clients", QJsonArray{}},
            {"received", 0},
            {"sent", 0},
            {"events", QJsonArray{}}};
}

QJsonObject LocalControl::status() const {
    const auto *link = window->link;
    const auto b = brokerState();
    auto result = QJsonObject{{"ok", true},
                              {"window", server->id()},
                              {"pid", qApp->applicationPid()},
                              {"access", accessMode},
                              {"isolated", isolated},
                              {"initialized", bridge->ready && bridge->active},
                              {"project", QFileInfo(window->projectName->text()).fileName().left(128)},
                              {"source", link->type()},
                              {"active", link->active()},
                              {"ready", link->ready()},
                              {"recording", window->recorder.active()},
                              {"replay", window->replay},
                              {"rx", qint64(window->rx)},
                              {"tx", qint64(window->tx)},
                              {"broker", subset(b, {"status", "host", "port", "received", "sent", "error"})}};
    result["clients"] = b["clients"].toArray().size();
    if (link->type() == "mqtt")
        result["mqtt"] =
            subset(link->mqttState(), {"broker", "port", "version", "effectiveClientId", "subscriptions", "topic"});
    return result;
}

QJsonObject LocalControl::settings(const QString &tool, const QJsonObject &ui) const {
    const auto *link = window->link;
    const auto values = link->settings();
    QJsonObject data;
    const auto requested = tool.isEmpty() ? toolNames : QStringList{tool};
    for (const auto &name : requested) {
        QJsonObject native;
        if (name == "terminal") {
            native = subset(values, {"port", "baud", "bits", "parity", "stop", "flow"});
            native["layout"] = bridge->terminalLayout;
            native["timestamps"] = bridge->timestamps;
            native["splitY"] = bridge->splitY;
            native["mode"] = window->protocol->mode();
            native["raw"] = window->showRaw->isChecked();
            native["encoding"] = window->encoding->currentText();
            native["display"] = window->viewMode->currentText();
        } else if (name == "serialRate") {
            native = window->meter.status();
        } else if (name == "catalog") {
            native = {{"design", window->design},
                      {"pins", QJsonArray::fromStringList(bridge->pinnedTools())},
                      {"collapsed", bridge->railCollapsed}};
        } else if (name == "mqtt") {
            native = link->mqttState();
            native["connected"] = link->type() == "mqtt" && link->ready();
        } else if (labNames.contains(name)) {
            native = bridge->labStatus(name);
        } else if (name == "http") {
            native = bridge->httpClient ? bridge->httpClient->status() : QJsonObject{{"busy", false}};
            native.remove("id");
            native["cliBusy"] = bool(http.client);
        } else if (name == "broker") {
            native = brokerState();
            native.remove("events");
        } else if (name == "tcp" || name == "udp") {
            native = link->networkState()[name].toObject();
        } else if (name == "ble") {
            native = link->bluetoothState();
        } else if (name == "eda" && !ui[name].toObject()["loaded"].toBool()) {
            native = EdaService::storedOptions();
        } else if (name == "hid" || name == "can") {
            native = name == "can"
                         ? subset(values, {"plugin", "interface", "bitrate", "fd", "datarate", "id", "filter"})
                         : subset(values, {"report", "size"});
            if (link->type() == name)
                native["fields"] = pageFields(link->deviceForm());
        } else if (name == "axis") {
            native = window->analysis->orientationSettings();
        } else if (name == "scope" || name == "spectrum") {
            native = window->analysis->settings();
            if (name == "scope") {
                native["measurements"] = window->analysis->scopeMetrics();
                native["triggerState"] = window->analysis->scopeTriggerState();
                const auto timeline = window->analysis->timeline();
                for (auto it = timeline.constBegin(); it != timeline.constEnd(); ++it)
                    native.insert(it.key(), it.value());
            }
            if (name == "spectrum")
                native = subset(native, {"fftField", "fftRate", "fftSize", "hann", "removeDc", "timebase"});
            else
                for (const auto key : {"fftField", "fftRate", "fftSize", "hann", "removeDc", "mapping",
                                       "radians", "mps", "blend"})
                    native.remove(key);
        } else if (name == "protocol" || name == "crc" || name == "modbus") {
            const auto all = window->protocol->settings();
            native = name == "protocol" ? subset(all, {"mode", "template", "binary"}) : all[name].toObject();
            if (name == "modbus") native["runtime"] = window->protocol->modbusStatus(false);
        } else if (name == "automation") {
            native = window->automation->settings();
        } else if (name == "projects") {
            native = {{"name", window->projectName->text()}, {"commands", window->commands->count()}};
        } else if (name == "sender") {
            native = {{"format", window->format->currentText()},
                      {"ending", window->ending->currentText()},
                      {"loop", window->loop->isChecked()},
                      {"period", window->period->value()}};
        } else if (name == "playback") {
            native = window->playbackState();
        } else if (pages.contains(name)) {
            auto stack = window->tools->findChild<QStackedWidget *>(QString(), Qt::FindDirectChildrenOnly);
            if (stack)
                native = pageSettings(stack->widget(pages.indexOf(name)));
        }
        QJsonObject entry{{"ui", ui[name].toObject()}};
        if (!native.isEmpty())
            entry["native"] = native;
        data[name] = entry;
    }
    return data;
}

QJsonObject LocalControl::messages(int limit, bool payload) const {
    if (limit < 1 || limit > 100)
        return fail("记录条数范围为 1 至 100");
    const auto &cache = window->rawCache;
    const auto &batch = window->rawQueue;
    const auto total = cache.size() + batch.size();
    QJsonArray items;
    for (auto i = qMax<qsizetype>(0, total - limit); i < total; ++i) {
        const auto &e = i < cache.size() ? cache.at(i) : batch.at(i - cache.size());
        QJsonObject item{{"time", e.time},
                         {"id", qint64(e.id)},
                         {"direction", e.dir},
                         {"peer", e.note.left(1024)},
                         {"size", e.data.size()}};
        if (payload) {
            const auto bytes = e.data.left(4096);
            item["hex"] = QString::fromLatin1(bytes.toHex());
            if (bytes.isValidUtf8())
                item["text"] = QString::fromUtf8(bytes);
            item["truncated"] = bytes.size() < e.data.size();
        }
        items.append(item);
    }
    return {{"ok", true}, {"messages", items}, {"available", total}};
}

void LocalControl::query(const QString &cmd, const QString &tool, WtCli::Reply reply, const QJsonObject &params) {
    if ((!tool.isEmpty() || cmd == "open") && !toolNames.contains(tool))
        return reply(fail("未知工具，请用 tools 查看可用名称"));
    if (pending.size() >= 8)
        return reply(fail("正在读取设置，请稍后重试"));
    const auto id = QUuid::createUuid().toString(QUuid::Id128);
    pending.insert(id, {cmd, tool, std::move(reply)});
    QTimer::singleShot(2100, this, [this, id] {
        auto q = pending.take(id);
        if (q.reply)
            q.reply(fail("工作台未及时返回。请检查窗口状态，操作不会自动重试"));
    });
    if (cmd == "run")
        return emit bridge->message({{"type","cliLab"},{"id",id},{"tool",tool},{"params",params}});
    emit bridge->message(
        {{"type", "cliQuery"}, {"id", id}, {"action", cmd == "open" ? "open" : "inspect"}, {"tool", tool}});
}

void LocalControl::request(const QJsonObject &input, WtCli::Reply reply) {
    if (auto audit = bridge->operations.cli(input)) {
        reply = [audit = std::move(audit), done = std::move(reply)](QJsonObject result) {
            audit(result["ok"].toBool());
            done(std::move(result));
        };
    }
    if (!server || accessMode == "off" || !bridge->active || !bridge->ready)
        return reply(fail("窗口未就绪"));
    const auto cmd = input["cmd"].toString();
    if (cmd == "status")
        return reply(status());
    if (cmd == "tools")
        return reply({{"ok", true}, {"tools", QJsonArray::fromStringList(toolNames)}});
    if (cmd == "shareStatus") {
        const bool urls = accessMode == "control";
        auto result = shareFields(bridge->shareStatus(urls), urls);
        result["ok"] = true;
        return reply(result);
    }
    if (cmd == "settings" && input["tool"] == "share") {
        auto result = status();
        const QJsonObject share{{"native", shareFields(bridge->shareStatus(false))}};
        result["tools"] = QJsonObject{{"share", share}};
        return reply(result);
    }
    if (cmd == "settings")
        return query(cmd, input["tool"].toString(), std::move(reply));
    const auto task = input["request"].toObject();
    const auto lab = task["type"].toString();
    if (cmd == "labStatus" && labNames.contains(input["tool"].toString()))
        return reply(bridge->labAction({{"type",input["tool"]},{"action","status"}}, true));
    if (cmd == "modbusStatus")
        return reply(window->protocol->modbusStatus(accessMode == "control"));
    if (cmd == "playback" && input["action"] == "status")
        return reply(window->playbackCommand(input));
    if (cmd == "messages")
        return reply(messages(input["limit"].toInt(), input["payload"].toBool()));
    if (cmd == "logs")
        return reply({{"ok", true}, {"events", brokerState()["events"]}});
    if (cmd == "panel") {
        if (WebDialog::current(window))
            return reply(fail("不读取对话框内容"));
        const auto &p = bridge->lastPage;
        if (p["modal"].toBool() || p["epoch"].toInt(-1) != bridge->epoch || !p.contains("body"))
            return reply(fail("当前没有可读取的原生工具表单，请使用 settings"));
        return reply({{"ok", true},
                      {"page", bridge->page},
                      {"tab", bridge->section},
                      {"epoch", bridge->epoch},
                      {"fields", fields(p["body"].toObject(), true)}});
    }
    if (accessMode != "control")
        return reply(fail("窗口为只读，请在该窗口的 F1 → 本机命令行中选择允许操作"));
    if (bridge->handling || WebDialog::current(window) || QApplication::activeModalWidget())
        return reply(fail("请先完成当前操作或关闭对话框"));
    if (cmd == "open")
        return query(cmd, input["tool"].toString(), std::move(reply));
    if (cmd == "playback") {
        if (bridge->requests >= 64) return reply(fail("命令过于频繁，请稍后再试"));
        QScopedValueRollback guard(bridge->handling,true);
        ++bridge->requests;
        const auto result = window->playbackCommand(input);
        bridge->publishPage();
        bridge->publishState();
        return reply(result);
    }
    if (cmd == "http")
        return beginHttp(input, std::move(reply));
    if (cmd == "action" && lab == "logic" && task["action"] == "run")
        return reply(wt::tools_private::decodeLogicRequest(task));
    if (cmd == "action" && lab == "scope") {
        if (bridge->requests >= 64)
            return reply(fail("命令过于频繁，请稍后再试"));
        QScopedValueRollback guard(bridge->handling, true);
        ++bridge->requests;
        auto response = window->analysis->scopeCommand(task);
        if (task["action"] == "frame" && task["payload"].toBool() && response["ok"].toBool() &&
            !response.contains("hex")) {
            const auto it = window->references.constFind(task["frame"].toInteger());
            if (it == window->references.constEnd())
                return reply(fail("该帧原文已离开缓存，请打开录制查看"));
            response["size"] = it->data.size();
            response["truncated"] = it->data.size() > 4096;
            response["hex"] = QString::fromLatin1(it->data.left(4096).toHex(' '));
            response["note"] = it->note.left(256);
        }
        return reply(response);
    }
    if (cmd == "action" && converters.contains(lab) && task["action"] == "run")
        return query("run", lab, std::move(reply), task);
    if (cmd == "action" && lab == "modbus") {
        if (bridge->requests >= 64) return reply(fail("命令过于频繁，请稍后再试"));
        QScopedValueRollback guard(bridge->handling, true);
        ++bridge->requests;
        return reply(window->protocol->modbusCommand(task));
    }
    if (cmd == "action" && labNames.contains(lab)) {
        if (bridge->requests >= 64) return reply(fail("命令过于频繁，请稍后再试"));
        QScopedValueRollback guard(bridge->handling, true);
        ++bridge->requests;
        return reply(bridge->labAction(task, true));
    }
    if (cmd == "action")
        return reply(action(input["request"].toObject(), input["shareUrls"].toBool()));
    if (cmd == "close" && isolated) {
        if (window->recorder.active())
            return reply(fail("请先停止录制"));
        QTimer::singleShot(120, window, &QWidget::close);
        return reply({{"ok", true}, {"accepted", true}});
    }
    reply(fail("不支持此操作或目标不是独立调试窗口"));
}

void LocalControl::beginHttp(const QJsonObject &input, WtCli::Reply reply) {
    if (http.client || bridge->requests >= 64)
        return reply(fail("已有命令行请求进行中或操作过于频繁"));
    ++bridge->requests;
    const auto request = input["request"].toObject();
    // 只有 http run 和 http collection 在外层设置执行标志。
    const bool scripts = input["runScripts"].toBool();
    const bool preparing = input["prepareCollection"].toBool();
    for (const auto key : {"preScript", "testScript"}) {
        if (preparing) break;
        const auto script = request.value(key);
        if (script.isUndefined() || (script.isString() && script.toString().isEmpty()))
            continue;
        if (!scripts)
            return reply(fail("请求包含脚本，请使用 http run - 显式执行"));
        if (!script.isString() || script.toString().size() > 32768)
            return reply(fail("每段脚本须为不超过 32768 个字符的文本"));
    }
    if (localAttachment(request))
        return reply(fail("命令行附件只支持标准输入中的 fileName 和 dataBase64"));

    // 每个命令独享 HTTP 会话、临时变量和结果，不使用编辑器的 Cookie 或附件。
    http.client = new HttpClient(this, HttpClient::FileSource::InlineData);
    http.reply = std::move(reply);
    http.id = QUuid::createUuid().toString(QUuid::Id128);
    http.scripts = scripts;
    if (preparing) {
        http.request = request;
        return runHttpScript("collection");
    }
    http.collectionRow = input["collectionRow"];
    connect(http.client, &HttpClient::message, this, [this](const QJsonObject &result) {
        if (result["action"] != "response" || result["id"] != http.id || !http.stage.isEmpty())
            return;
        if (http.scripts && result["truncated"].toBool())
            return finishHttp("响应已截断，无法执行完整测试");
        if (!result["error"].toString().isEmpty() || http.testScript.trimmed().isEmpty())
            return finishHttp();
        runHttpScript("test");
    });
    if (!scripts)
        return sendHttp(request);
    http.testScript = request["testScript"].toString();
    http.request = request;
    runHttpScript("pre");
}

void LocalControl::sendHttp(const QJsonObject &request) {
    if (localAttachment(request))
        return finishHttp("命令行附件只支持标准输入中的 fileName 和 dataBase64");
    // 仅接受原生 HTTP 字段。不能将脚本返回的消息类型、操作或标识透传给其他接口。
    http.request = subset(request, {"method", "url", "headers", "auth", "bodyType", "body", "parts",
                                    "timeoutMs", "followRedirects"});
    http.request["type"] = "http";
    http.request["action"] = "send";
    http.request["id"] = http.id;
    http.stage.clear();
    http.client->handle(http.request);
}

void LocalControl::runHttpScript(const QString &stage) {
    if (!bridge->ready || !bridge->active || accessMode != "control")
        return finishHttp("窗口未就绪或访问权限已变更");
    http.stage = stage;
    QJsonObject message{{"type", "cliHttpScript"}, {"id", http.id}, {"stage", stage}, {"request", http.request}};
    if (http.collectionRow.isObject())
        message["collectionRow"] = http.collectionRow;
    if (stage == "test") {
        message["testScript"] = http.testScript;
        message["context"] = http.context;
        message["response"] = http.client->lastResponse();
    }
    QTimer::singleShot(4500, Qt::PreciseTimer, http.client, [this, id = http.id, stage] {
        if (http.id == id && http.stage == stage)
            finishHttp(stage == "collection" ? "集合预检超时，未发送任何请求" :
                       stage == "pre" ? "请求前脚本未及时返回，请求未发送" : "响应后脚本未及时返回");
    });
    emit bridge->message(message);
}

void LocalControl::httpScriptResult(const QJsonObject &msg) {
    if (!http.client || http.stage.isEmpty() || msg["id"] != http.id || msg["stage"] != http.stage)
        return;
    if (!bridge->ready || !bridge->active || accessMode != "control")
        return finishHttp("窗口未就绪或访问权限已变更");
    const auto tests = msg["tests"].toArray();
    if (http.stage == "collection") {
        if (!msg["error"].toString().isEmpty() || !msg["items"].isArray() || !msg["rows"].isArray())
            return finishHttp(msg["error"].toString("集合预检失败").left(512));
        const auto items = msg["items"].toArray();
        for (qsizetype i = 0; i < items.size(); ++i) {
            const auto error = HttpClient::validateCollectionItem(items[i].toObject());
            if (!error.isEmpty())
                return finishHttp(QString("第 %1 个请求 · %2").arg(i + 1).arg(error));
        }
        auto task = std::exchange(http, {});
        task.client->deleteLater();
        auto plan = subset(msg, {"items","variables","rows","stopOnFailure"});
        plan["ok"] = true;
        return task.reply(plan);
    }
    if (!msg["tests"].isArray() || tests.size() > 160 || (msg.contains("error") && !msg["error"].isString()))
        return finishHttp("脚本结果格式无效");
    bool failed = false;
    for (const auto &entry : tests) {
        const auto line = entry.toObject();
        const auto type = line["type"].toString();
        if (type != "pass" && type != "fail" && type != "skip" && type != "log")
            return finishHttp("脚本结果格式无效");
        failed |= type == "fail";
        http.tests.append(QJsonObject{{"type", type}, {"stage", http.stage == "pre" ? "请求前" : "响应后"},
                                      {"label", line["label"].toString().left(800)},
                                      {"error", line["error"].toString().left(400)}});
    }
    const auto error = msg["error"].toString().left(512);
    if (http.stage == "test" && http.collectionRow.isObject() && msg["variables"].isObject())
        http.context["variables"] = msg["variables"];
    if (!error.isEmpty() || failed || http.stage == "test")
        return finishHttp(error.isEmpty() && failed ? QStringLiteral("脚本测试未通过") : error);
    if (!msg["request"].isObject() || !msg["context"].isObject())
        return finishHttp("请求前脚本未返回有效请求");
    http.context = msg["context"].toObject();
    if (http.collectionRow.isObject() && msg["variables"].isObject())
        http.context["variables"] = msg["variables"];
    sendHttp(msg["request"].toObject());
}

void LocalControl::finishHttp(const QString &error) {
    auto task = std::exchange(http, {});
    task.client->disconnect(this);
    auto result = task.client->lastResponse();
    task.client->deleteLater();
    if (task.scripts)
        result["tests"] = task.tests;
    if (task.collectionRow.isObject()) {
        // 脚本已读完响应，批量报告无需在进程间重复传输整份正文及认证头。
        result = subset(result, {"tests", "status", "elapsedMs", "error", "truncated"});
        result["collectionDone"] = true;
        if (task.context["variables"].isObject())
            result["variables"] = task.context["variables"];
    }
    if (!error.isEmpty())
        result["error"] = error;
    result["ok"] = result["error"].toString().isEmpty();
    task.reply(std::move(result));
}

QJsonObject LocalControl::action(const QJsonObject &input, bool shareUrls) {
    const auto type = input["type"].toString();
    const auto op = input["action"].toString();
    // 允许既有调试命令，不允许透传脚本、文件操作、固件烧录、更新、确认按钮或权限变更。
    static const QStringList allowed{"connect", "disconnect", "send",       "mode", "baud",  "options",
                                     "channel", "mqtt",       "mqttBroker", "form", "ports", "crc", "share"};
    if (!allowed.contains(type))
        return fail("该操作不在本机命令行支持范围内");
    if (type == "mqttBroker" && !QStringList{"start", "stop", "connect", "refresh"}.contains(op))
        return fail("不支持此服务器操作");
    if (bridge->requests >= 64)
        return fail("命令过于频繁，请稍后再试");
    if (type == "share") {
        if (op != "start" && op != "stop")
            return fail("不支持此数据共享操作");
        QScopedValueRollback guard(bridge->handling, true);
        QScopedValueRollback fromCli(bridge->cliAction, true);
        ++bridge->requests;
        const auto state = bridge->shareRequest(input);
        return shareFields(state, shareUrls && op == "start" && state["ok"].toBool());
    }
    if (type == "form") {
        if (bridge->modal || input["epoch"].toInt(-1) != bridge->epoch)
            return fail("页面已变化，请重新读取 panel");
        auto *w = bridge->forms.lookup(input["id"].toInt(-1));
        const auto operation = input["op"].toString();
        auto *line = qobject_cast<QLineEdit *>(w);
        if (!w || (operation != "set" && operation != "select") ||
            !((line && line->echoMode() == QLineEdit::Normal && !line->property("webFileField").toBool()) ||
              qobject_cast<QAbstractSpinBox *>(w) || qobject_cast<QComboBox *>(w) ||
              qobject_cast<QTabWidget *>(w)))
            return fail("只可设置当前表单的普通输入框、数值、选项和页签");
        QScopedValueRollback guard(bridge->handling, true);
        if (!bridge->forms.apply(input))
            return fail("当前控件不可用或值无效");
        bridge->publishPage();
        bridge->publishState();
        return {{"ok", true}, {"accepted", true}};
    }
    if (type == "mqttBroker" && op == "start" &&
        QStringList{"starting", "running", "stopping"}.contains(brokerState()["status"].toString()))
        return fail("服务器已启动或正在切换状态");
    QJsonObject result{{"ok", true}, {"accepted", true}};
    const auto capture = connect(
        bridge, &SessionBridge::message, this,
        [&result](const QJsonObject &msg) {
            if (msg["type"] == "notice" && msg["error"].toBool())
                result = fail(msg["text"].toString());
            if (msg["type"] == "ports" || msg["type"] == "crc")
                result["data"] = msg;
        },
        Qt::DirectConnection);
    QScopedValueRollback fromCli(bridge->cliAction, true);
    bridge->handle(input);
    disconnect(capture);
    if (type == "mqttBroker" && op == "start" && brokerState()["status"] == "error")
        return fail(brokerState()["error"].toString());
    return result;
}
