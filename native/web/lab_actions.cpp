#include "session_bridge.h"
#include "app/window.h"
#include "transport/link.h"
#include "transport/network_lab.h"
#include "transport/ota_server.h"
#include "transport/relay.h"

QJsonObject SessionBridge::labStatus(const QString &tool) const {
    const QJsonObject request{{"type", tool}, {"action", "status"}};
    if (ota && tool == "ota") return ota->handle(request, true);
    if (network && (tool == "bandwidth" || tool == "netdiag")) return network->handle(request, true);
    if (relay && tool == "relay") return relay->status();
    return {{"ok", true}, {"running", false}};
}

void SessionBridge::publishLab(const QString &tool) {
    if (!active || !ready) return;
    auto result = tool == "ota" ? ota->status() : tool == "relay" ? relay->status() : network->status(tool);
    result["type"] = tool;
    emit message(result);
}

QJsonObject SessionBridge::labAction(const QJsonObject &request, bool fromCli) {
    const auto tool = request["type"].toString();
    QJsonObject result;
    if (tool == "ota") {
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
