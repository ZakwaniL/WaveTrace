#include "sidebar_preferences.h"

#include <QSettings>

namespace SidebarPreferences {
namespace {
const QString pinsKey = QStringLiteral("sidebar/pinnedTools");
const QString collapsedKey = QStringLiteral("sidebar/railCollapsed");

bool save(const QString &key, const QVariant &value) {
    QSettings settings;
    settings.setValue(key, value);
    settings.sync();
    return settings.status() == QSettings::NoError;
}

QVariant load(const QString &key) {
    QSettings settings;
    settings.setFallbacksEnabled(false);
    return settings.value(key);
}
} // namespace

QStringList validatedPins(const QJsonArray &items) {
    static const QStringList allowed{"mqtt", "http", "tcp", "udp", "ble", "serialRate", "eda", "2-1", "2-2", "4-0", "5-0",
                                     "5-1", "5-2", "5-3", "5-4", "5-5", "5-6", "5-7", "6-0", "7-can", "7-hid",
                                     "broker", "liveRate", "modbusSlave", "modbusStats", "library",
                                     "pwm", "uartCalc", "adc", "divider", "rgb565", "dbc",
                                     "ota", "bandwidth", "netdiag", "relay", "rtos", "codec", "timestamp", "regex"};
    QStringList pins;
    for (const auto item : items) {
        const auto id = item.toString();
        if (allowed.contains(id) && !pins.contains(id))
            pins.append(id);
    }
    return pins;
}

QStringList loadPins() {
    return validatedPins(QJsonArray::fromStringList(load(pinsKey).toStringList()));
}

bool loadCollapsed() {
    return load(collapsedKey).toBool();
}

bool savePins(const QStringList &pins) {
    return save(pinsKey, pins);
}

bool saveCollapsed(bool collapsed) {
    return save(collapsedKey, collapsed);
}
} // namespace SidebarPreferences
