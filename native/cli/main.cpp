#include "ipc.h"
#include "http_collection.h"
#include "release.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtMqtt/QMqttTopicFilter>
#include <QDir>
#include <QThread>
#include <cstdio>
#ifdef Q_OS_WIN
#include <windows.h>
#elif defined(Q_OS_MACOS)
#include <QFileInfo>
#include <QProcess>
#endif

namespace {
const char help[] = R"(WaveTrace-cli [--window ID] COMMAND
  list                      运行中的窗口、角色、状态与访问权限
  new                       新建独立调试窗口，不读取或覆盖日常配置
  status | tools            连接状态、可用工具名称
  settings [TOOL]           实时设置，省略工具名获取全部
  messages [N] [--payload]  最近 1~100 条原始收发，正文需显式请求
  broker status | logs      本机服务、在线客户端或最近日志
  share status              数据共享状态，允许操作时包含带密钥的连接地址
  settings share            共享设置和统计，不含连接地址或密钥
  mqtt status               客户端的实际连接、订阅状态及界面设置
  http status               HTTP 编辑器与请求状态，不含认证或报文内容
  rtos status | start - | stop | clear | pause | resume | threads -
  rtos record - | finish | open - | play | seek - | speed -
  ota|bandwidth|netdiag|relay status | start - | stop | clear
                            本地服务、测试与转发，start 从标准输入读取 JSON
  codec|timestamp|regex|logic run -   从标准输入读取 JSON 并转换
  http METHOD URL           发送无正文的 HTTP 请求，返回状态、响应头和正文
  http send -               从标准输入读取一条 JSON 请求，不执行脚本
  http run -                从标准输入读取 JSON，执行请求前及响应后脚本并返回测试结果
  http collection --dry-run FILE|-    仅检查集合，预览执行顺序，不执行脚本或发送请求
  http collection FILE|-    顺序执行可信集合及脚本，默认失败即停，输出逐条断言
  mqtt check                核对全部可见窗口当前发布主题与已确认订阅的匹配关系
  playback status           分卷设置、录制状态、时间索引和回放位置
  panel                     当前原生工具表单与可用控件编号

新窗口默认允许以下操作。按 F1 → 本机命令行可切换为只读或关闭。
  open TOOL                 切换工具
  broker start [PORT] | stop | connect
  share start [PORT] [raw|parsed|both]   启动本机共享，默认端口 8765、模式 raw
  share stop                停止数据共享并断开订阅端
  mqtt version VERSION      连接前选择 3.1、3.1.1（默认）或 5.0
  mqtt connect HOST PORT [ID] | subscribe TOPIC [QOS] | unsubscribe TOPIC
  mqtt publish TOPIC TEXT [QOS] | publish-hex TOPIC HEX [QOS]
  mqtt clear-retained TOPIC --confirm  清除指定主题的保留消息
  speed status | start [超时毫秒] | stop | clear    当前通信连接被动测速
  modbus status | start - | set - | read - | request - | poll - | stop | clear
                            Modbus 从站、模拟值、主站请求和站点统计
  playback record PATH [size MiB|time 秒|none] | stop  新建 .wtr 录制或停止
  playback open PATH | play | pause | seek 序号 | time 相对毫秒 | exit
  playback export PATH 起始序号 结束序号  跨卷导出片段，文件路径使用绝对路径
  disconnect                断开当前设备连接
  call -                    从标准输入读取一条 UTF-8 JSON 操作
  close                     仅关闭由 new 创建的独立调试窗口
多窗口操作必须指定 --window ID。异步命令返回已受理，请用 status 或 settings 核实结果。
)";

int print(const QByteArray &data, int code) {
#ifdef Q_OS_WIN
    auto handle = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode, written;
    if (GetConsoleMode(handle, &mode)) {
        const auto str = QString::fromUtf8(data);
        for (qsizetype pos = 0; pos < str.size();) {
            const auto length = qMin<qsizetype>(8192, str.size() - pos);
            if (!WriteConsoleW(handle, str.utf16() + pos, DWORD(length), &written, nullptr) || !written)
                return 1;
            pos += written;
        }
        return code;
    }
#endif
    return std::fwrite(data.constData(), 1, data.size(), stdout) == size_t(data.size()) ? code : 1;
}

int output(const QJsonObject &result) {
    return print(QJsonDocument(result).toJson(QJsonDocument::Compact) + '\n', result["ok"].toBool() ? 0 : 1);
}

int fail(const QString &error) {
    return output({{"ok", false}, {"error", error}});
}

int newWindow() {
#ifdef Q_OS_WIN
    const auto dir = QDir::toNativeSeparators(QCoreApplication::applicationDirPath()).toStdWString();
    const auto exe = dir + L"\\WaveTrace.exe";
    auto args = L"\"" + exe + L"\" --cli-session";
    // 禁止继承父进程的所有管道句柄，保证脚本读取 CLI 输出时无需等 GUI 退出。
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(exe.c_str(), args.data(), nullptr, nullptr, FALSE, CREATE_NEW_PROCESS_GROUP, nullptr,
                        dir.c_str(), &startup, &child))
        return fail("无法启动同目录下的 WaveTrace.exe");
    const auto pid = child.dwProcessId;
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
#elif defined(Q_OS_MACOS)
    // Launch the executable inside this exact bundle. Launch Services may otherwise
    // reuse a window from another installation and cannot supply our child's PID.
    const QDir dir(QCoreApplication::applicationDirPath());
    const QFileInfo exe(dir.filePath("WaveTrace"));
    if (!exe.isFile() || !exe.isExecutable() || exe.isSymLink())
        return fail("找不到同目录下的 WaveTrace 主程序");
    QProcess child;
    child.setProgram(exe.absoluteFilePath());
    child.setArguments({"--cli-session"});
    child.setWorkingDirectory(dir.absolutePath());
    child.setStandardInputFile(QProcess::nullDevice());
    child.setStandardOutputFile(QProcess::nullDevice());
    child.setStandardErrorFile(QProcess::nullDevice());
    qint64 pid = 0;
    if (!child.startDetached(&pid) || pid <= 0)
        return fail("无法启动同目录下的 WaveTrace 主程序");
#endif
    QElapsedTimer elapsed;
    elapsed.start();
    while (elapsed.elapsed() < 20000) {
        QThread::msleep(125);
        for (const auto &id : WtCli::windows()) {
            if (!id.startsWith(QString::number(pid) + '-'))
                continue;
            const auto result = WtCli::call(id, {{"cmd", "status"}});
            if (result["ok"].toBool() && result["initialized"].toBool())
                return output(result);
        }
    }
    return fail("等待新窗口超时，请用 list 核对启动状态，进程号 " + QString::number(pid));
}

// 仅做本机可见订阅的静态匹配，不发送探测消息，也不把匹配视作投递回执。
int checkTopics(const QStringList &windows) {
    struct Client {
        QString id, host, topic;
        QJsonObject live;
    };
    QList<Client> clients;
    QJsonArray servers, failures, routes;
    for (const auto &id : windows) {
        const auto info = WtCli::call(id, {{"cmd", "settings"}, {"tool", "mqtt"}});
        if (!info["ok"].toBool()) {
            failures.append(QJsonObject{{"window", id}, {"error", info["error"]}});
            continue;
        }
        auto server = info["broker"].toObject();
        if (server["status"] != "stopped") {
            server["window"] = id;
            server["clients"] = info["clients"];
            servers.append(server);
        }
        const auto mqtt = info["tools"].toObject()["mqtt"].toObject();
        const auto live = mqtt["native"].toObject();
        if (!live["connected"].toBool())
            continue;
        auto host = live["broker"].toString().trimmed().toLower();
        if (host == "localhost")
            host = "127.0.0.1";
        clients.append({id, host, mqtt["ui"].toObject()["topic"].toString(), live});
    }
    for (const auto &source : clients) {
        const QMqttTopicName topic(source.topic);
        QJsonArray matches;
        for (const auto &target : clients) {
            if (!topic.isValid() || source.host != target.host || source.live["port"] != target.live["port"] ||
                source.live["tls"] != target.live["tls"])
                continue;
            QJsonArray filters;
            for (const auto &item : target.live["subscriptions"].toArray()) {
                const auto subscription = item.toObject();
                if (subscription["state"] != "subscribed")
                    continue;
                const auto name = subscription["topic"].toString();
                const QMqttTopicFilter filter(name.startsWith("$share/") ? name.section('/', 2) : name);
                if (filter.isValid() &&
                    filter.match(topic, QMqttTopicFilter::WildcardsDontMatchDollarTopicMatchOption))
                    filters.append(name);
            }
            if (!filters.isEmpty())
                matches.append(
                    QJsonObject{{"window", target.id}, {"self", source.id == target.id}, {"filters", filters}});
        }
        routes.append(QJsonObject{{"window", source.id},
                                  {"clientId", source.live["effectiveClientId"]},
                                  {"host", source.host},
                                  {"port", source.live["port"]},
                                  {"tls", source.live["tls"]},
                                  {"topic", source.topic},
                                  {"valid", topic.isValid()},
                                  {"matches", matches},
                                  {"subscriptions", source.live["subscriptions"]}});
    }
    return output(
        {{"ok", failures.isEmpty()}, {"servers", servers}, {"publishers", routes}, {"unavailable", failures}});
}

int number(const QStringList &args, int index, int fallback) {
    if (index >= args.size())
        return fallback;
    bool ok;
    const int value = args[index].toInt(&ok);
    return ok ? value : -1;
}

QJsonObject command(QStringList args) {
    const auto cmd = args.value(0);
    const int n = args.size();
    if (n == 1 && QStringList{"status", "tools", "panel", "close"}.contains(cmd))
        return {{"cmd", cmd}};
    if (n == 2 && cmd == "open")
        return {{"cmd", cmd}, {"tool", args[1]}};
    if (cmd == "settings" && n <= 2)
        return {{"cmd", cmd}, {"tool", args.value(1)}};
    if (cmd == "playback") {
        const auto action = args.value(1);
        QJsonObject request{{"cmd",cmd},{"action",action}};
        if (n == 2 && QStringList{"status","stop","play","pause","exit"}.contains(action))
            return request;
        if (n == 3 && action == "seek")
            request["position"] = number(args,2,-1);
        else if (n == 3 && action == "time") {
            bool ok;
            const auto ms = args[2].toLongLong(&ok);
            if (!ok) return {};
            request["offsetMs"] = ms;
        } else if (n == 3 && action == "open")
            request["path"] = args[2];
        else if (action == "record" && (n == 3 || (n == 4 && args[3] == "none") ||
                 (n == 5 && (args[3] == "size" || args[3] == "time")))) {
            request["path"] = args[2];
            if (n >= 4) request["split"] = args[3];
            if (n == 5) request["limit"] = number(args,4,-1);
        } else if (action == "export" && n == 5) {
            request["path"] = args[2];
            request["start"] = number(args,3,-1);
            request["end"] = number(args,4,-1);
        } else return {};
        return request;
    }
    if (cmd == "messages") {
        const bool body = args.last() == "--payload";
        if (body)
            args.removeLast();
        if (args.size() <= 2)
            return {{"cmd", cmd}, {"limit", number(args, 1, 20)}, {"payload", body}};
        return {};
    }
    if (n == 2 && (cmd == "broker" || cmd == "mqtt" || cmd == "http") && args[1] == "status")
        return {{"cmd", "settings"}, {"tool", cmd}};
    if (cmd == "broker" && n == 2 && args[1] == "logs")
        return {{"cmd", "logs"}};

    QJsonObject action;
    const auto op = args.value(1);
    const bool lab = QStringList{"ota","bandwidth","netdiag","relay","rtos","speed"}.contains(cmd);
    const bool convert = QStringList{"codec","timestamp","regex","logic"}.contains(cmd);
    if (cmd == "modbus" && n == 2 && QStringList{"status","stop","clear"}.contains(op)) {
        if (op == "status") return {{"cmd","modbusStatus"}};
        action = {{"type",cmd},{"action",op}};
    } else if (lab && n == 2 && QStringList{"status","stop","clear","refresh"}.contains(op)) {
        if (op == "status") return {{"cmd","labStatus"},{"tool",cmd}};
        if (op == "refresh" && (cmd == "ota" || cmd == "relay" || cmd == "rtos")) return {};
        action = {{"type",cmd},{"action",op}};
    } else if (cmd == "rtos" && n == 2 && QStringList{"pause","resume","finish","play"}.contains(op)) {
        action = {{"type",cmd},{"action",op}};
    } else if (cmd == "speed" && op == "start" && (n == 2 || (n == 3 && args[2] != "-"))) {
        action = {{"type","speed"},{"action","start"},{"timeoutMs",number(args,2,1000)}};
    } else if (cmd == "share") {
        if (op == "status" && n == 2)
            return {{"cmd", "shareStatus"}};
        if (op == "start" && n <= 4) {
            const QStringList modes{"raw", "parsed", "both"};
            const bool modeOnly = n == 3 && modes.contains(args[2]);
            const int port = modeOnly ? 8765 : number(args, 2, 8765);
            const auto mode = modeOnly ? args[2] : args.value(3, "raw");
            if (port < 1 || port > 65535 || !modes.contains(mode))
                return {};
            action = {{"type", "share"}, {"action", op}, {"port", port}, {"mode", mode}};
        } else if (op == "stop" && n == 2) {
            action = {{"type", "share"}, {"action", op}};
        }
    } else if (cmd == "http" && n == 3 && op != "send" && op != "run") {
        return {{"cmd", "http"}, {"request", QJsonObject{{"method", op.toUpper()}, {"url", args[2]}}}};
    } else if ((cmd == "call" && n == 2 && op == "-") ||
               (cmd == "modbus" && n == 3 && args[2] == "-" &&
                QStringList{"start","set","read","request","poll"}.contains(op)) ||
               (n == 3 && args[2] == "-" && ((lab && op == "start") ||
               (cmd == "rtos" && QStringList{"open","record","seek","speed","threads"}.contains(op)) || (convert && op == "run"))) ||
               (cmd == "http" && n == 3 && (op == "send" || op == "run") && args[2] == "-")) {
        QFile in;
        if (!in.open(stdin, QIODevice::ReadOnly))
            return {};
        constexpr int limit = 512 * 1024;
        const auto data = in.read(limit + 1);
        if (data.size() > limit)
            return {};
        const auto doc = QJsonDocument::fromJson(data);
        action = doc.object();
        if (lab || convert || cmd == "modbus") {
            if (!doc.isObject()) return {};
            action["type"] = cmd;
            action["action"] = op;
        }
        if (cmd == "http" && !action.isEmpty())
            return {{"cmd", "http"}, {"request", action}, {"runScripts", op == "run"}};
        if (action["type"] == "http" && action["action"] == "send")
            return {{"cmd", "http"}, {"request", action}};
    } else if (cmd == "disconnect" && n == 1) {
        action = {{"type", "disconnect"}};
    } else if (cmd == "broker" && n >= 2) {
        if (op == "start" && n <= 3)
            action = {{"type", "mqttBroker"},
                      {"action", op},
                      {"port", number(args, 2, 1883)},
                      {"host", "127.0.0.1"},
                      {"auth", false}};
        else if (n == 2 && (op == "stop" || op == "connect"))
            action = {{"type", "mqttBroker"}, {"action", op}};
    } else if (cmd == "mqtt") {
        if (op == "version" && n == 3) {
            action = {{"type", "mqtt"}, {"action", op}, {"version", args[2]}};
        } else if (op == "connect" && (n == 4 || n == 5)) {
            QJsonObject config{{"broker", args[2]}, {"port", number(args, 3, -1)}, {"tls", false}};
            if (n == 5)
                config["clientId"] = args[4];
            action = {{"type", "mqtt"}, {"action", op}, {"config", config}};
        } else if ((op == "subscribe" && (n == 3 || n == 4)) || (op == "unsubscribe" && n == 3)) {
            action = {{"type", "mqtt"}, {"action", op}, {"topic", args[2]}, {"qos", number(args, 3, 0)}};
        } else if (op == "clear-retained" && n == 4 && args[3] == "--confirm") {
            action = {{"type","mqtt"},{"action","clearRetained"},{"topic",args[2]},{"confirmTopic",args[2]}};
        } else if ((op == "publish" || op == "publish-hex") && (n == 4 || n == 5)) {
            action = {{"type", "mqtt"},
                      {"action", "publish"},
                      {"topic", args[2]},
                      {"payload", args[3]},
                      {"qos", number(args, 4, 0)},
                      {"retain", false},
                      {"format", op == "publish" ? "text" : "hex"}};
        }
    }
    if (action.isEmpty())
        return {};
    // 只有专用命令显式索取连接地址。call - 提交的 JSON 始终位于 request 内。
    return {{"cmd", "action"}, {"request", action}, {"shareUrls", cmd == "share" && op == "start"}};
}
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName("WaveTrace");
    QCoreApplication::setApplicationName(WaveTraceRelease::applicationId);
    auto args = app.arguments().mid(1);
    if (args.isEmpty() || args.first() == "--help" || args.first() == "help")
        return print(help, 0);
    if (args.first() == "--version")
        return print(QByteArray("WaveTrace-cli ") + WaveTraceRelease::version + "\n", 0);
    if (args == QStringList{"new"})
        return newWindow();
    QString id;
    if (args.first() == "--window" || args.first() == "-w") {
        if (args.size() < 3 || args[1].isEmpty())
            return fail("缺少窗口 ID 或命令");
        id = args[1];
        args = args.mid(2);
    }
    const auto windows = WtCli::windows();
    if (id.isEmpty() && args == QStringList{"mqtt", "check"})
        return checkTopics(windows);
    if (id.isEmpty() && args == QStringList{"list"}) {
        QJsonArray entries;
        for (const auto &window : windows) {
            auto info = WtCli::call(window, {{"cmd", "status"}}, 1200);
            info["window"] = window;
            entries.append(info);
        }
        return output({{"ok", true}, {"windows", entries}});
    }
    const bool collection = args.size() >= 2 && args[0] == "http" && args[1] == "collection";
    const bool dryRun = collection && args.size() == 4 && args[2] == "--dry-run";
    if (collection && !dryRun && (args.size() != 3 || args[2].startsWith("--")))
        return fail("用法为 http collection [--dry-run] FILE|-");
    const auto request = collection ? QJsonObject{{"cmd","collection"}} : command(args);
    if (request.isEmpty())
        return fail("无效命令、参数或 JSON，请用 --help 查看用法");
    if (id.isEmpty()) {
        if (windows.size() != 1)
            return fail(windows.isEmpty() ? "未发现可用窗口，请启动同目录下的 WaveTrace"
                                          : "有多个窗口，请使用 list 查看后用 --window ID 指定目标");
        id = windows.first();
    }
    if (!windows.contains(id))
        return fail("窗口不存在或已关闭");
    if (collection)
        return output(WtCli::runCollection(id, args.last(), dryRun));
    if (request["cmd"] == "playback")
        return output(WtCli::call(id, request, WtCli::playbackTimeout));
    if (request["cmd"] == "http")
        return output(WtCli::call(id, request, request["runScripts"].toBool() ? WtCli::httpScriptTimeout
                                                                            : WtCli::httpTimeout));
    return output(WtCli::call(id, request));
}
