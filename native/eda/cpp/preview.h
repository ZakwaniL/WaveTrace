#pragma once

#include "types.h"

namespace EdaCpp {
// The 2D preview is built from the same normalized geometry as the library writers.
// The optional 3D view fetches the matching mesh independently, without writing an export.
QJsonObject previewPart(const QString &id, bool model);
QString fetchStepPreview(const QString &id, QByteArray &bytes);
QJsonObject previewGeometry(const Part &part, const QStringList &warnings = {});
QJsonObject previewObj(const QByteArray &raw);
} // namespace EdaCpp
