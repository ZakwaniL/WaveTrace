#pragma once

#include <QString>

class QLocalSocket;

namespace WtCli {
quint32 processId(const QString &id);
QString serverPath(const QString &id);
bool trustedClient(QLocalSocket *socket);
bool connectWindow(const QString &id, QLocalSocket *socket);
} // namespace WtCli
