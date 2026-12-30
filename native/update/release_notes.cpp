#include "release_notes.h"

#include <QDir>
#include <QFile>
#include <QLockFile>
#include <QSettings>
#include <QStandardPaths>
#include <QVersionNumber>

namespace {
QVersionNumber parseVersion(const QString &text) {
    qsizetype end = 0;
    const auto version = QVersionNumber::fromString(text, &end);
    return end == text.size() && version.segmentCount() == 3 ? version : QVersionNumber{};
}
} // namespace

namespace WaveUpdate {
QString releaseNotes(const QString &version) {
    QFile log(":/CHANGELOG.md");
    if (!log.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    const auto heading = QStringLiteral("## ") + version;
    QString notes;
    bool found = false;
    while (!log.atEnd()) {
        const auto line = QString::fromUtf8(log.readLine());
        if (line.startsWith("## ")) {
            if (found)
                break;
            found = line.trimmed() == heading;
        } else if (found) {
            notes += line;
        }
    }
    return notes.trimmed();
}

bool claimReleaseNotes(QSettings &updates, const QString &current, bool defer) {
    const auto version = parseVersion(current);
    const auto dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (version.isNull() || dir.isEmpty() || !QDir().mkpath(dir))
        return false;
    // 两个进程同时启动时只让一个窗口展示。锁不可用时避免阻塞启动。
    QLockFile lock(QDir(dir).filePath("release-notes.lock"));
    if (!lock.tryLock())
        return false;
    updates.sync();
    const auto previous = parseVersion(updates.value("highestStartedVersion").toString());
    // 等待回放表单或日志授权时先保留旧版本。此时退出也不会丢掉尚未展示的更新。
    const bool upgrade = !previous.isNull() && previous < version;
    const auto highest = previous > version || (defer && upgrade) ? previous.toString() : current;
    if (updates.value("highestStartedVersion").toString() != highest) {
        updates.setValue("highestStartedVersion", highest);
        updates.sync();
    }
    return !defer && upgrade && updates.status() == QSettings::NoError;
}
} // namespace WaveUpdate
