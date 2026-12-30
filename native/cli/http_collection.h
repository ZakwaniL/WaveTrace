#pragma once
#include <QJsonObject>
#include <QString>

namespace WtCli {
QJsonObject runCollection(const QString &window, const QString &path, bool dryRun);
}
