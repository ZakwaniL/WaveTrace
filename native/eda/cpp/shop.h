#pragma once

#include <QJsonObject>
#include <QUrl>

namespace EdaCpp::Shop {
// Product IDs in domestic URLs and LCSC part numbers are different identifiers.
QUrl productUrl(const QString &id, const QString &productId = {});
QJsonObject search(const QString &id, const QByteArray &body);
QJsonObject domestic(const QString &id, const QByteArray &body);
} // namespace EdaCpp::Shop
