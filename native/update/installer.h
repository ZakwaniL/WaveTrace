#pragma once

#include <QString>

namespace WaveUpdate {
// 调用方已校验下载文件的 SHA-256。安装到独立版本目录，不启动程序或覆盖旧版本。
bool install(const QString &zipPath, const QString &version, const QString &parentDir, QString *exePath,
             QString *error);
bool installerSelfTest(QString &error);
} // namespace WaveUpdate
