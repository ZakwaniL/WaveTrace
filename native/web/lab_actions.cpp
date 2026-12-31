#include "session_bridge.h"
#include "app/window.h"
#include "transport/link.h"
#include "transport/network_lab.h"
#include "transport/ota_server.h"
#include "transport/relay.h"
#include "transport/rtos_monitor.h"
#include "transport/baud.h"

QJsonObject SessionBridge::labStatus(const QString &tool) const {
    const QJsonObject request{{"type", tool}, {"action", "status"}};
    if (ota && tool == "ota") return ota->handle(request, true);
    if (network && (tool == "bandwidth" || tool == "netdiag")) return network->handle(request, true);
    if (rtos && tool == "rtos") return rtos->settings();
    if (relay && tool == "relay") return relay->status();
    if (tool == "speed") return owner->meter.status();
    return {{"ok", true}, {"running", false}};
}

void SessionBridge::publishLab(const QString &tool) {
    if (!active || !ready) return;
    if (tool == "rtos" && !rtosVisible) return;
    QJsonObject result;
    if (tool == "rtos") result = rtos->status();
    else if (tool == "speed") result = owner->meter.status();
    else if (tool == "ota") result = ota->status();
    else if (tool == "relay") result = relay->status();
    else result = network->status(tool);
    result["type"] = tool;
    emit message(result);
}

QJsonObject SessionBridge::labAction(const QJsonObject &request, bool fromCli) {
    const auto tool = request["type"].toString();
    QJsonObject result;
    if (tool == "rtos") {
        if (!fromCli) {
            rtosVisible = request["action"] != "hide";
            if (!rtosVisible) return {{"ok", true}};
        }
        if (!rtos) {
            rtos = new RtosMonitor(owner->link, owner->tools, owner, this);
            connect(rtos, &RtosMonitor::changed, this, [this] { publishLab("rtos"); });
        }
        result = rtos->handle(request, fromCli);
    } else if (tool == "speed") {
        const auto action = request["action"].toString();
        auto &meter = owner->meter;
        auto *link = owner->link;
        QString error;
        if (action == "start") {
            const int ms = request.contains("timeoutMs") ? request["timeoutMs"].toInt() : 1000;
            const auto field = request["sequenceField"].toString().trimmed();
            const int seqBits = request.contains("sequenceBits") ? request["sequenceBits"].toInt() : 16;
            if (meter.active()) error = "测速进行中，请先停止";
            else if ((request.contains("sequenceField") && !request["sequenceField"].isString()) || field.size() > 64 ||
                     (seqBits != 8 && seqBits != 16 && seqBits != 32)) error = "序号字段最长 64 字符，位宽须为 8、16 或 32";
            else if (!link->ready() || owner->replay) error = "请先连接串口或通信设备";
            else if (ms < 1 || ms > 60000) error = "应答超时须为 1 至 60000 毫秒的整数";
            else {
                const auto params = link->settings();
                const double bits = 1 + params["bits"].toString().toInt() + (params["parity"] != "N")
                                    + params["stop"].toString().toDouble();
                const auto capacity = link->type() == "serial" ? SerialBaud::parse(params["baud"]) / bits : 0.;
                meter.start(link->type(), capacity, ms, field, seqBits);
            }
        } else if (action == "stop") meter.stop();
        else if (action == "clear" && !meter.active()) meter = RateMeter{};
        else if (action != "status") error = "请停止测速后再清零";
        result = meter.status();
        if (!error.isEmpty()) {
            result["ok"] = false;
            result["error"] = error;
        }
    } else if (tool == "ota") {
        if (!ota) {
            ota = new OtaServer(this);
            connect(ota, &OtaServer::changed, this, [this] { publishLab("ota"); });
        }
        result = ota->handle(request, fromCli);
    } else if (tool == "relay") {
        if (!relay) {
            relay = new DataRelay(owner->link, [this](const QByteArray &data) {
                return owner->dispatch(data);
            }, this);
            connect(relay, &DataRelay::changed, this, [this] { publishLab("relay"); });
        }
        result = relay->handle(request);
    } else if (tool == "bandwidth" || tool == "netdiag") {
        if (!network) {
            network = new NetworkLab(this);
            connect(network, &NetworkLab::changed, this, &SessionBridge::publishLab);
        }
        result = network->handle(request, fromCli);
    } else {
        return {{"ok", false}, {"error", "未知工具"}};
    }
    if (fromCli) {
        if (request["action"] != "status") publishLab(tool);
    } else {
        result["type"] = tool;
        emit message(result);
    }
    return result;
}
