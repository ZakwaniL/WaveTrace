#pragma once

#include <QString>

class QSettings;

namespace WaveUpdate {
QString releaseNotes(const QString &version);
bool claimReleaseNotes(QSettings &updates, const QString &current, bool defer = false);
} // namespace WaveUpdate
