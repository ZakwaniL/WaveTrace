#include "sidebar_preferences.h"

#include <QCoreApplication>
#include <QSettings>

namespace SidebarPreferences {
namespace {
const QString pinsKey = QStringLiteral("pinnedTools");
const QString collapsedKey = QStringLiteral("railCollapsed");

// 侧栏属于当前用户，不跟随工程格式、版本号或程序安装目录。
// 沿用默认格式及路径，确保 CLI 独立调试窗口只访问自己的临时目录。
QSettings sidebar() {
    return QSettings(QSettings::defaultFormat(), QSettings::UserScope,
                     QCoreApplication::organizationName(), QStringLiteral("DesktopSidebar"));
}

bool save(const QString &key, const QVariant &value) {
    auto settings = sidebar();
    settings.setValue(key, value);
    settings.sync();
    return settings.status() == QSettings::NoError;
}

QVariant load(const QString &key) {
    auto settings = sidebar();
    settings.setFallbacksEnabled(false);
    // 已有键即代表用户做过选择。空列表和 false 也必须优先于历史值。
    if (settings.contains(key))
        return settings.value(key);
    // 1.1.0 至 1.2.1 共用第一个标识。逐项迁移，禁止读取其他工作区数据。
    for (const auto &profile : {QStringLiteral("WaveTrace-Desktop-1.1.0"),
                                QStringLiteral("WaveTrace-Desktop-1.0.0")}) {
        QSettings old(QSettings::defaultFormat(), QSettings::UserScope,
                      QCoreApplication::organizationName(), profile);
        old.setFallbacksEnabled(false);
        if (!old.contains(key))
            continue;
        const auto value = old.value(key);
        // 即使本次无法写入，仍使用原记录，下次启动可再尝试。
        save(key, value);
        return value;
    }
    return {};
}
} // namespace

QStringList validatedPins(const QJsonArray &items) {
    static const QStringList allowed{"mqtt", "http", "tcp", "udp", "ble", "serialRate", "eda", "2-1", "2-2", "4-0", "5-0",
                                     "5-1", "5-2", "5-3", "5-4", "5-5", "5-6", "5-7", "6-0", "7-can", "7-hid",
                                     "broker", "liveRate", "modbusSlave", "modbusStats", "library",
                                     "pwm", "uartCalc", "adc", "divider", "rgb565", "dbc",
                                     "ota", "bandwidth", "netdiag", "relay", "codec", "timestamp", "regex"};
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
