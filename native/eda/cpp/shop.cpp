#include "shop.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

namespace EdaCpp::Shop {
namespace {
using Object = QJsonObject;
const QRegularExpression sku(R"(\AC[1-9][0-9]{0,9}\z)");
const QRegularExpression key(R"(\A[1-9][0-9]{0,13}\z)");

QString number(const QJsonValue &value) {
    const QString s = value.isDouble() ? QString::number(value.toInteger(-1)) : value.toString();
    return key.match(s).hasMatch() ? s : QString();
}

Object pageData(const QByteArray &body) {
    const qsizetype tag = body.indexOf("id=\"__NEXT_DATA__\"");
    if (tag < 0) return {};
    const auto start = body.indexOf('>', tag);
    const auto end = body.indexOf("</script>", start + 1);
    if (start < 0 || end <= start || end - start > 3 * 1024 * 1024) return {};
    const auto data = QJsonDocument::fromJson(body.mid(start + 1, end - start - 1)).object();
    return data["props"].toObject()["pageProps"].toObject();
}

Object details(const QString &id, const Object &product) {
    return {{"id", id}, {"productId", number(product["productId"])},
            {"catalog", product["productType"].toString().simplified().left(96)},
            {"brand", product["productGradePlateName"].toString().simplified().left(120)},
            {"name", product["productModel"].toString().simplified().left(160)},
            {"package", product["encapsulationModel"].toString().simplified().left(140)}};
}
} // namespace

QUrl productUrl(const QString &id, const QString &productId) {
    if (!sku.match(id).hasMatch()) return {};
    if (key.match(productId).hasMatch())
        return QUrl("https://item.szlcsc.com/" + productId + ".html");
    return QUrl("https://so.szlcsc.com/global.html?k=" + id);
}

Object search(const QString &id, const QByteArray &body) {
    if (!sku.match(id).hasMatch() || body.size() > 4 * 1024 * 1024) return {};
    const auto so = pageData(body)["soData"].toObject();
    const auto records = so["searchResult"].toObject()["productRecordList"].toArray();
    for (const auto &record : records) {
        const auto product = record.toObject()["productVO"].toObject();
        if (product["productCode"] == id) return details(id, product);
    }
    return {};
}

Object domestic(const QString &id, const QByteArray &body) {
    if (!sku.match(id).hasMatch() || body.size() > 4 * 1024 * 1024) return {};
    const auto web = pageData(body)["webData"].toObject();
    const auto product = web["productRecord"].toObject();
    if (product["productCode"] != id) return {};
    auto result = details(id, product);
    const auto catalog = web["currentCatalog"].toObject()["catalogName"].toString().simplified();
    if (!catalog.isEmpty()) result["catalog"] = catalog.left(96);
    return result;
}
} // namespace EdaCpp::Shop
