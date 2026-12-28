#pragma once

#include "types.h"
#include <functional>

namespace EdaCpp {
struct Download {
    Part part;
    QString error;
    QStringList warnings;
    qint64 bytes = 0;
};

// Interpret EasyEDA Pro document records or a Standard document object.
// Returns a descriptive error on incomplete or unsupported electrical geometry.
QString parseGeometry(Part &part, const QJsonValue &document, bool symbol, QStringList &warnings);
QJsonObject search(const QString &query);
QJsonObject lookupMetadata(const QJsonArray &ids, const std::function<void(const QJsonObject &)> &publish);
Download fetch(const Job &job, const QString &format, const QString &id);
} // namespace EdaCpp
