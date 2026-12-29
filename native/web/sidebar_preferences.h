#pragma once

#include <QJsonArray>
#include <QStringList>

namespace SidebarPreferences {
QStringList validatedPins(const QJsonArray &items);
QStringList loadPins();
bool loadCollapsed();
bool savePins(const QStringList &pins);
bool saveCollapsed(bool collapsed);
} // namespace SidebarPreferences
