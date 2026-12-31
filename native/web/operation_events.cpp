#include "operation_events.h"
#include "app/operation_log.h"
#include "app/widgets_p.h"
#include <QUuid>

namespace {
const QStringList webTools{"terminal", "scope", "axis", "spectrum", "mqtt", "broker", "tcp",
                           "udp", "ble", "http", "serialRate", "eda", "catalog", "ota", "bandwidth",
                           "netdiag", "relay", "rtos", "codec", "timestamp", "regex"};
const QStringList connections{"serial", "tcp", "server", "udp", "ble", "mqtt", "can", "hid"};
const QStringList devices{"can", "hid"};

// 每次只返回表中的常量，未知操作绝不回退到原始值或控件标题。
QString known(const QStringList &list, const QString &value) {
    const auto index = list.indexOf(value);
    return index < 0 ? QString() : list.at(index);
}

QString actionName(const QJsonObject &request) {
    static const QHash<QString, QString> names{
        {"connect", "请求串口连接"}, {"disconnect", "请求断开连接"}, {"openDevice", "切换设备连接"},
        {"send", "终端发送"}, {"transmit", "高级发送"}, {"baud", "设置波特率"}, {"mode", "设置解析模式"},
        {"open", "打开配置或录制"}, {"export", "导出终端记录"}, {"clear", "清空会话"},
        {"record", "切换录制"}, {"mark", "添加标记"}, {"crc", "计算校验"}, {"newSession", "请求新建窗口"},
        {"channel.connect", "请求连接"}, {"channel.disconnect", "请求断开连接"},
        {"channel.send", "通道发送"}, {"channel.target", "选择目标"}, {"channel.kick", "断开客户端"},
        {"channel.refresh", "刷新蓝牙设备"}, {"channel.discover", "发现蓝牙服务"}, {"channel.read", "读取蓝牙特征"},
        {"mqtt.connect", "请求 MQTT 连接"}, {"mqtt.subscribe", "MQTT 订阅"},
        {"mqtt.version", "选择 MQTT 版本"}, {"http.send", "发送 HTTP 请求"},
        {"http.cancel", "取消 HTTP 请求"}, {"http.import", "导入接口集合"},
        {"http.export", "导出接口集合"}, {"http.store", "保存接口集合"},
        {"mqtt.unsubscribe", "MQTT 取消订阅"}, {"mqtt.publish", "MQTT 发布"},
        {"mqtt.clearRetained", "清除 MQTT 保留消息"}, {"mqtt.saveProfile", "保存 MQTT 连接"},
        {"mqtt.removeProfile", "删除 MQTT 连接"}, {"speed.start", "开始实际测速"},
        {"speed.stop", "停止实际测速"}, {"speed.clear", "清空实际测速"},
        {"modbus.start", "启动 Modbus 从站"}, {"modbus.stop", "停止 Modbus 任务"},
        {"modbus.set", "调整模拟寄存器或应答"}, {"modbus.clear", "清空 Modbus 统计"},
        {"modbus.request", "发送 Modbus 请求"}, {"modbus.poll", "启动 Modbus 轮询"},
        {"mqttBroker.start", "启动本机服务器"}, {"mqttBroker.stop", "停止本机服务器"},
        {"share.start", "启动本机数据共享"}, {"share.stop", "停止本机数据共享"},
        {"ota.start", "启动 OTA 服务"}, {"ota.stop", "停止 OTA 服务"},
        {"bandwidth.start", "启动带宽测试"}, {"bandwidth.stop", "停止带宽测试"},
        {"netdiag.start", "启动网络诊断"}, {"netdiag.stop", "停止网络诊断"},
        {"rtos.start", "开始 FreeRTOS 采集"}, {"rtos.stop", "停止 FreeRTOS 采集"},
        {"rtos.open", "打开 FreeRTOS 录制"}, {"rtos.record", "录制 FreeRTOS 数据"},
        {"rtos.finish", "结束 FreeRTOS 录制"}, {"rtos.threads", "查询调试器线程"},
        {"relay.start", "启动通信转发"}, {"relay.stop", "停止通信转发"},
        {"mqttBroker.connect", "连接本机服务器"}, {"mqttBroker.clear", "清空服务器记录"},
        {"frame.inspect", "检查报文"}, {"frame.bytes", "查看报文字节"}, {"frame.mark", "标记报文"},
        {"frame.prepare", "填入发送区"}, {"frame.full", "查看完整报文"},
        {"update.check", "检查更新"}, {"update.download", "下载更新"}, {"update.cancel", "取消更新"},
        {"update.launch", "运行安装程序"}, {"update.toggleAuto", "设置更新检查"},
        {"eda.export", "导出元件库"}, {"eda.merge", "合并元件库"}, {"eda.import", "导入元件清单"},
        {"eda.scan", "扫描元件库"}, {"eda.search", "检索元件"}, {"eda.inspect", "查看库内元件"},
        {"eda.partPreview", "预览元件"}, {"eda.chooseStep", "打开 STEP 模型"},
        {"eda.chooseAppend", "选择追加库"}, {"eda.saveList", "导出元件清单"}, {"eda.saveIndex", "导出库索引"},
        {"eda.cancel", "取消元件库任务"}, {"eda.rememberLibrary", "设置目录记忆"}};
    const auto type = request["type"].toString();
    if (type.contains('.')) return {};
    if (type == "eda" || type == "mqtt" || type == "mqttBroker" || type == "channel" || type == "share" ||
        type == "frame" || type == "update" || type == "http" || type == "ota" || type == "bandwidth" ||
        type == "netdiag" || type == "relay" || type == "rtos" || type == "speed" || type == "modbus")
        return names.value(type + '.' + request["action"].toString());
    return names.value(type);
}

// 定时发送、脚本及故障重试只记录每段连续活动的第一次。
bool firstInBurst(QElapsedTimer &timer) {
    const bool first = !timer.isValid() || timer.elapsed() >= 3000;
    timer.start();
    return first;
}

bool sending(const QJsonObject &request) {
    const auto type = request["type"].toString();
    return type == "send" || type == "transmit" ||
           (type == "channel" && request["action"] == "send") ||
           (type == "modbus" && request["action"] == "request") ||
           (type == "mqtt" && (request["action"] == "publish" || request["action"] == "clearRetained"));
}
} // namespace

OperationEvents::OperationEvents(bool temporary)
    : window(QUuid::createUuid().toString(QUuid::Id128).left(12)) {
    record("创建会话", {{"temporary", temporary}});
}

OperationEvents::~OperationEvents() {
    record("关闭会话");
}

void OperationEvents::record(const QString &event, QJsonObject fields) const {
    fields["window"] = window;
    fields["tool"] = current;
    OperationLog::record(event, fields);
}

void OperationEvents::visit(const QString &tool) {
    if (tool.isEmpty() || current == tool) return;
    current = tool;
    record("切换工具");
}

void OperationEvents::webTool(const QString &tool) {
    visit(tool == "tools" ? QStringLiteral("catalog") : known(webTools, tool));
}

void OperationEvents::nativeTool(int group, int tab, const QString &device) {
    static const QList<QStringList> tools{
        {"projects"}, {"sender"}, {"protocol", "crc", "modbus"}, {"scope", "axis", "spectrum"},
        {"playback"}, {"bytes", "hardware", "glyph", "firmware", "debug", "bus", "elf", "traceLog"}, {"automation"}};
    visit(group == WorkbenchUi::Devices ? known(devices, device) : tools.value(group).value(tab));
}

void OperationEvents::request(const QJsonObject &request) {
    const auto name = actionName(request);
    if (name.isEmpty() || (sending(request) && !firstInBurst(sends))) return;
    QJsonObject fields;
    if (request["type"] == "channel")
        fields["source"] = known(connections, request["source"].toString());
    if (request["type"] == "mode")
        fields["mode"] = known(WorkbenchUi::modes, request["mode"].toString());
    record(name, fields);
}

void OperationEvents::form(QWidget *widget, const QString &op, bool dialog) {
    if (!widget || !widget->isEnabled()) return;
    QString action;
    if (op == "click") {
        const auto *button = qobject_cast<QAbstractButton *>(widget);
        if (!button) return;
        static const QStringList labels{
            "确定", "取消", "关闭", "恢复默认", "导入配置", "打开录制", "另存片段", "添加标记", "播放",
            "暂停", "退出回放", "载入 BIN", "发送\nCtrl+Enter", "连接", "断开", "导入 CSV", "导出 CSV",
            "导入 DBC", "解码", "重新解码", "识别目标", "写入并校验…", "比较 A / B", "预览合并",
            "另存 BIN", "另存 Intel HEX", "打开图片", "导入点阵", "批量生成字库…", "导出", "填入发送区",
            "单次请求", "开始轮询", "停止轮询", "开始测试", "停止", "启用应答", "停用应答", "导出报告", "清空结果"};
        action = known(labels, button->text()).section('\n', 0, 0);
        if (action.isEmpty()) action = "点击按钮";
    } else if (op == "set" && (qobject_cast<QAbstractButton *>(widget) || qobject_cast<QGroupBox *>(widget))) {
        action = "切换选项";
    } else if (op == "select" && qobject_cast<QTabWidget *>(widget)) {
        action = "切换页签";
    } else if (op == "select" && qobject_cast<QComboBox *>(widget)) {
        action = "选择选项";
    } else if (op == "activate" && qobject_cast<QAbstractItemView *>(widget)) {
        action = "打开列表项";
    } else {
        return;
    }
    record("表单操作", {{"action", action}, {"dialog", dialog}});
}

void OperationEvents::state(const QJsonObject &before, const QJsonObject &after) {
    if (before.isEmpty()) return;
    if (before["recording"] != after["recording"])
        record(after["recording"].toBool() ? "开始录制" : "结束录制");
    if (before["replay"] != after["replay"])
        record(after["replay"].toBool() ? "进入回放" : "退出回放");
    if (before["layout"] != after["layout"]) record("调整图表布局");
    if (before["pins"] != after["pins"]) record("调整固定工具");
    if (before["railCollapsed"] != after["railCollapsed"])
        record(after["railCollapsed"].toBool() ? "收起侧栏" : "展开侧栏");
    if (before["design"] != after["design"]) record("切换外观");
    if (before["raw"] != after["raw"] || before["encoding"] != after["encoding"] ||
        before["display"] != after["display"] || before["timestamps"] != after["timestamps"])
        record("调整终端显示");
}

void OperationEvents::connection(const QString &source, bool active, bool online) {
    if (connected == active && ready == online) return;
    connected = active;
    ready = online;
    record(!active ? "连接关闭" : online ? "连接就绪" : "等待连接",
           {{"source", known(connections, source)}});
}

void OperationEvents::broker(const QString &status) {
    static const QStringList states{"starting", "running", "stopping", "stopped", "error"};
    const auto value = known(states, status);
    if (value.isEmpty() || value == brokerStatus) return;
    brokerStatus = value;
    record("本机服务器状态变化", {{"status", value}});
}

void OperationEvents::eda(const QString &operation, bool ok, bool canceled) {
    const auto name = actionName({{"type", "eda"}, {"action", operation}});
    if (!name.isEmpty())
        record("元件库操作结束", {{"action", name}, {"ok", ok}, {"canceled", canceled}});
}

void OperationEvents::failure(bool communication) {
    if (firstInBurst(communication ? linkFailures : failures))
        record(communication ? "通信异常" : "操作失败");
}

void OperationEvents::access(const QString &mode, bool ok) {
    static const QStringList modes{"off", "read", "control"};
    const auto value = known(modes, mode);
    if (!value.isEmpty()) record("设置命令行访问", {{"mode", value}, {"ok", ok}});
}

std::function<void(bool)> OperationEvents::cli(const QJsonObject &input) {
    // 只跟踪控制指令，异步回调仅保留已筛选的动作名，不持有原始请求。
    const auto cmd = input["cmd"].toString();
    QString action;
    if (cmd == "open") action = "切换工具";
    else if (cmd == "http") action = input["prepareCollection"].toBool() ? "检查 HTTP 集合" : "发送 HTTP 请求";
    else if (cmd == "close") action = "关闭窗口";
    else if (cmd == "playback" && input["action"] != "status") action = "录制与回放";
    else if (cmd == "action") {
        const auto request = input["request"].toObject();
        if (sending(request) && !firstInBurst(sends)) return {};
        if (request["type"] == "form") action = "设置表单";
        else if (request["type"] == "options") action = "调整设置";
        else if (request["type"] == "ports") action = "刷新串口";
        else action = actionName(request);
        if (action.isEmpty()) action = "其他指令";
    } else return {};
    return [this, action](bool ok) {
        record("命令行操作", {{"action", action}, {"ok", ok}});
    };
}
