#include "source.h"
#include "preview.h"
#include "shop.h"
#include "release.h"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSet>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <atomic>
#include <cmath>
#include <memory>

namespace EdaCpp {
namespace {
using Object = QJsonObject;
struct Failure { QString text; bool offline = false; bool restricted = false; };
const QString project = "https://pro.lceda.cn/api/";
const QString models = "https://modules.lceda.cn/";
const QString stepPath = "qAxj6KHrDKw4blvCG8QJPs7Y/";
const QRegularExpression product(R"(\AC[1-9][0-9]{0,9}\z)");
const QRegularExpression resource(R"(^[A-Fa-f0-9]{32}$)");

class Client {
    QNetworkAccessManager manager;
    int deadline;
public:
    explicit Client(int timeoutMs = 25000) : deadline(timeoutMs) {}
    QByteArray get(const QString &url, int limitMiB = 12) {
        // Never follow server-provided links or send cookies to third-party hosts.
        QNetworkRequest req{QUrl(url)};
        req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("WaveTrace/" WAVETRACE_VERSION));
        req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        req.setTransferTimeout(15000);
        for (int i = 0; i < 2; ++i) {
            QByteArray body;
            QEventLoop loop;
            QTimer timer;
            timer.setSingleShot(true);
            std::unique_ptr<QNetworkReply> rep(manager.get(req));
            rep->setReadBufferSize(256 * 1024);
            bool exceeded = false;
            const auto collect = [&] {
                if (exceeded) return;
                body += rep->readAll();
                if (body.size() > limitMiB * 1024 * 1024) {
                    exceeded = true;
                    rep->abort();
                }
            };
            QObject::connect(rep.get(), &QIODevice::readyRead, &loop, collect);
            QObject::connect(rep.get(), &QNetworkReply::finished, &loop, &QEventLoop::quit);
            QObject::connect(&timer, &QTimer::timeout, rep.get(), &QNetworkReply::abort);
            timer.start(deadline);
            if (!rep->isFinished()) loop.exec();
            if (exceeded) throw Failure{"数据文件过大"};
            const int status = rep->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (rep->error() == QNetworkReply::NoError && status == 200) {
                collect();
                if (exceeded || body.isEmpty()) throw Failure{"数据文件为空或超限"};
                return body;
            }
            if (i == 0 && (status >= 500 || rep->error() == QNetworkReply::RemoteHostClosedError ||
                           rep->error() == QNetworkReply::TemporaryNetworkFailureError)) continue;
            throw Failure{status ? QString("元件服务返回 HTTP %1").arg(status)
                                 : "网络请求未完成 " + rep->errorString().left(120),
                          status == 0 || status == 429 || status >= 500,
                          (status >= 300 && status < 400) || status == 401 || status == 403 || status == 429};
        }
        throw Failure{"元件服务未响应"};
    }

    Object json(const QString &url) {
        const auto obj = QJsonDocument::fromJson(get(url)).object();
        if (obj.isEmpty()) throw Failure{"无效的元件数据"};
        return obj;
    }
    Object detail(const QString &uuid) {
        if (!resource.match(uuid).hasMatch()) throw Failure{"缺少元件资源编号"};
        auto response = json(project + "components/" + uuid + "?uuid=" + uuid);
        const auto body = response["result"].toObject();
        if (body.isEmpty() || (!body["uuid"].toString().isEmpty() && body["uuid"] != uuid))
            throw Failure{"元件文档为空或编号不匹配"};
        return response;
    }
    Object standard(const QString &id) {
        if (!product.match(id).hasMatch()) throw Failure{"料号无效"};
        auto data = json("https://easyeda.com/api/products/" + id + "/components?version=6.4.19.5")["result"].toObject();
        if (data["lcsc"].toObject()["number"] != id) throw Failure{"没有精确匹配的立创料号"};
        return data;
    }
};

QString prefer(std::initializer_list<QString> names, int limit = 160) {
    for (const auto &s : names) {
        const QString text = s.simplified().left(limit);
        if (!text.isEmpty() && !text.startsWith("={")) return text;
    }
    return {};
}
QString safeName(QString name, const QString &id) {
    name.replace(QRegularExpression(R"([^\p{L}\p{N}_.+-]+)"), "_");
    name.remove(QRegularExpression(R"(^[._+-]+|[._+-]+$)"));
    name = name.left(64);
    if (name.endsWith("_" + id, Qt::CaseInsensitive)) name.chop(id.size() + 1);
    return (name.isEmpty() ? "Part" : name) + "_" + id;
}

struct Record {
    Part part;
    Object attrs, standard;
    QString symbol, footprint;
};
Record metadata(const Object &obj, bool stdDoc = false) {
    Record record;
    if (stdDoc) record.standard = obj;
    record.attrs = stdDoc ? obj["dataStr"].toObject()["head"].toObject()["c_para"].toObject()
                          : obj["attributes"].toObject();
    const auto &a = record.attrs;
    Part &p = record.part;
    p.id = prefer({a["Supplier Part"].toString(), obj["product_code"].toString(),
                   obj["lcsc"].toObject()["number"].toString()}).toUpper();
    if (!product.match(p.id).hasMatch()) return {};
    p.name = prefer({a["Manufacturer Part"].toString(), obj["display_title"].toString(),
                     obj["title"].toString(), a["name"].toString(), p.id});
    p.key = safeName(p.name, p.id);
    p.brand = prefer({a["Manufacturer"].toString()}, 120);
    p.package = prefer({a["Supplier Footprint"].toString(), a["package"].toString(),
                        obj["footprint"].toObject()["display_title"].toString()});
    p.description = prefer({obj["description"].toString(), a["Description"].toString()}, 400);
    p.datasheet = prefer({a["Datasheet"].toString(), a["link"].toString()}, 500);
    p.reference = prefer({a["Designator"].toString(), a["pre"].toString(), "U"}, 16);
    p.reference.remove(QRegularExpression("[^a-zA-Z]"));
    if (p.reference.isEmpty()) p.reference = "U";
    record.symbol = prefer({a["Symbol"].toString(), obj["symbol"].toObject()["uuid"].toString()});
    record.footprint = prefer({a["Footprint"].toString(), obj["footprint"].toObject()["uuid"].toString()});
    return record;
}

QList<Record> lookup(Client &api, const QString &word) {
    const QString upper = word.toUpper();
    const bool exact = product.match(upper).hasMatch();
    const QString query = QString::fromLatin1(QUrl::toPercentEncoding(exact ? upper : word));
    const auto response = api.json(project + "szlcsc/eda/product/list?wd=" + query);
    QSet<QString> seen;
    QList<Record> out;
    for (const auto &item : response["result"].toArray()) {
        const auto row = metadata(item.toObject());
        if (row.part.id.isEmpty() || (exact && row.part.id != upper) || seen.contains(row.part.id)) continue;
        seen.insert(row.part.id);
        out.append(row);
        if (out.size() == 80 || exact) break;
    }
    if (out.isEmpty() && exact) {
        auto row = metadata(api.standard(upper), true);
        if (row.part.id != upper) throw Failure{"没有精确匹配的立创料号"};
        out.append(row);
    }
    return out;
}

Object fields(const Part &p) {
    return {{"id", p.id}, {"name", p.name}, {"brand", p.brand}, {"package", p.package},
            {"description", p.description}, {"datasheet", p.datasheet}};
}

// The domestic search result usually supplies every field in a single request.
Object collectionItem(Client &api, const QString &id, bool &offline, std::atomic_bool &shopRestricted) {
    Object row;
    // Stop requesting search results for this batch on a login redirect or throttle.
    if (!shopRestricted.load()) {
        try {
            row = Shop::search(id, api.get(Shop::productUrl(id).toString(), 4));
        } catch (const Failure &e) {
            offline = e.offline;
            if (e.restricted) shopRestricted.store(true);
        }
    }
    if (!row.value("productId").toString().isEmpty() &&
        !row.value("name").toString().isEmpty() && !row.value("brand").toString().isEmpty() &&
        !row.value("package").toString().isEmpty() && !row.value("catalog").toString().isEmpty())
        return row;
    auto merge = [&row](const Object &other) {
        for (auto it = other.begin(); it != other.end(); ++it)
            if (!row.contains(it.key()) || row.value(it.key()) == "")
                row.insert(it.key(), it.value());
    };
    auto key = row.value("productId").toString();
    try {
        const auto matches = lookup(api, id);
        if (!matches.isEmpty() && matches.first().part.id == id) {
            const auto &record = matches.first();
            merge(fields(record.part));
            // Never follow remote links. Use a numeric hint and verify the SKU.
            if (key.isEmpty()) {
                const QUrl sheet(record.part.datasheet);
                static const QRegularExpression suffix(R"(/([1-9][0-9]{0,13})\.html\z)");
                if (sheet.scheme() == "https" && sheet.host() == "item.szlcsc.com")
                    key = suffix.match(sheet.path()).captured(1);
                if (key.isEmpty())
                    key = record.standard["lcsc"].toObject()["id"].toVariant().toString();
            }
        }
    } catch (const Failure &e) {
        offline = offline || e.offline;
    }
    const auto itemUrl = Shop::productUrl(id, key);
    if (itemUrl.host() == "item.szlcsc.com") {
        try {
            merge(Shop::domestic(id, api.get(itemUrl.toString(), 4)));
        } catch (const Failure &) {}
    }
    return row;
}

void write(const QDir &dir, const QString &name, const QByteArray &data) {
    QFile f(dir.filePath(name));
    if (!f.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        throw Failure{"无法新建 " + name};
    if (data.isEmpty() || f.write(data) != data.size() || !f.flush()) {
        f.remove();
        throw Failure{"写入失败 " + name};
    }
}

void saveObj(const QDir &dir, const QString &key, const QByteArray &raw) {
    QByteArray obj, materials;
    bool vertices = false, faces = false, material = false;
    qsizetype pos = raw.startsWith("\xef\xbb\xbf") ? 3 : 0;
    while (pos < raw.size()) {
        auto eol = raw.indexOf('\n', pos);
        if (eol < 0) eol = raw.size();
        const auto line = raw.mid(pos, eol - pos).trimmed();
        pos = eol + 1;
        if (line.startsWith("newmtl ")) material = true;
        if (line == "endmtl") { material = false; continue; }
        if (material) {
            if (line.startsWith("newmtl ") || line.startsWith("K") || line.startsWith("d ") ||
                line.startsWith("Tr ") || line.startsWith("Ns ") || line.startsWith("illum "))
                materials += line + '\n';
        } else if (line.startsWith("v ") || line.startsWith("vt ") || line.startsWith("vn ") ||
                   line.startsWith("f ") || line.startsWith("usemtl ") || line.startsWith("g ") ||
                   line.startsWith("o ") || line.startsWith("s ") || line.startsWith('#')) {
            obj += line + '\n';
            vertices |= line.startsWith("v ");
            faces |= line.startsWith("f ");
        }
    }
    if (!vertices || !faces || material) throw Failure{"OBJ 模型不完整"};
    if (!materials.isEmpty()) {
        write(dir, key + ".mtl", materials);
        obj.prepend("mtllib " + key.toUtf8() + ".mtl\n");
    }
    write(dir, key + ".obj", obj);
}

QString standardModel(const Object &obj) {
    const auto data = obj["packageDetail"].toObject()["dataStr"].toObject();
    for (const auto &item : data["shape"].toArray()) {
        const auto s = item.toString();
        if (!s.startsWith("SVGNODE~")) continue;
        const auto doc = QJsonDocument::fromJson(s.mid(8).toUtf8());
        const auto uuid = doc.object()["attrs"].toObject()["uuid"].toString();
        if (resource.match(uuid).hasMatch()) return uuid;
    }
    return {};
}

QByteArray model(Client &api, const Record &r, const Object &fp, Part &p, bool obj) {
    const auto model = fp["model_3d"].toObject();
    const auto transform = prefer({r.attrs["3D Model Transform"].toString(), model["transform"].toString()}).split(',');
    if (transform.size() == 9) {
        const auto value = [&](int index) {
            const auto v = transform.at(index).toDouble();
            return std::abs(v) < 100000 ? v : 0.;
        };
        p.rx = value(5);
        p.ry = value(4);
        p.rz = value(3);
        p.x = value(6) * 0.0254;
        p.y = value(7) * 0.0254;
        p.z = value(8) * 0.0254;
    }
    const auto seed = prefer({r.attrs["3D Model"].toString(), model["uri"].toString()});
    QString uuid;
    if (resource.match(seed).hasMatch()) {
        const auto detail = api.detail(seed)["result"].toObject();
        uuid = prefer({detail["3d_model_uuid"].toString(), seed});
    }
    if (uuid.isEmpty()) uuid = standardModel(r.standard.isEmpty() ? api.standard(p.id) : r.standard);
    if (!resource.match(uuid).hasMatch()) throw Failure{"缺少 3D 模型"};
    p.modelName = p.key + ".step";
    if (obj) return api.get(models + "3dmodel/" + uuid, 48);
    QByteArray step;
    try {
        step = api.get(models + stepPath + uuid, 48);
    } catch (const Failure &) {
        step = api.get("https://modules.easyeda.com/" + stepPath + uuid, 48);
    }
    if (!step.left(2048).contains("ISO-10303-21;") || !step.right(2048).contains("END-ISO-10303-21;"))
        throw Failure{"STEP 数据不完整"};
    return step;
}
} // namespace

QJsonObject search(const QString &query) {
    const QString word = query.trimmed();
    static const QRegularExpression invalid(R"([\x00-\x1F]|https?://|C\d+[\s,;，；]+C\d+)",
                                            QRegularExpression::CaseInsensitiveOption);
    if (word.isEmpty() || word.size() > 120 || invalid.match(word).hasMatch())
        return {{"ok", false}, {"message", "一次仅可检索一个型号或料号"}};
    try {
        Client api;
        QJsonArray items;
        for (const auto &record : lookup(api, word)) items.append(fields(record.part));
        return {{"ok", true}, {"items", items}, {"success", items.size()},
                {"message", QString("找到 %1 个元件").arg(items.size())}};
    } catch (const Failure &failure) {
        return {{"ok", false}, {"message", failure.text}};
    }
}

QJsonObject lookupMetadata(const QJsonArray &input, const std::function<void(const QJsonObject &)> &publish) {
    // Unlike manual search, this endpoint accepts only complete LCSC IDs, never free text.
    if (input.isEmpty() || input.size() > 1000)
        return {{"ok", false}, {"message", "一次最多补全 1000 个料号"}};
    QStringList ids;
    QSet<QString> seen;
    for (const auto &value : input) {
        const auto id = value.toString().toUpper();
        if (!product.match(id).hasMatch())
            return {{"ok", false}, {"message", "请提供有效的立创料号"}};
        if (seen.contains(id)) continue;
        seen.insert(id);
        ids.append(id);
    }
    QMutex lock;
    int next = 0, offline = 0;
    std::atomic_bool shopRestricted{false};
    QThreadPool pool;
    // Reuse a network manager on each thread for persistent HTTPS connections.
    for (int i = 0; i < qMin(3, int(ids.size())); ++i) {
        pool.start([&] {
            Client api(9000);
            for (;;) {
                QString id;
                {
                    QMutexLocker guard(&lock);
                    if (next == ids.size() || offline >= 3) return;
                    id = ids.at(next++);
                }
                Object row;
                bool unreachable = false;
                try {
                    row = collectionItem(api, id, unreachable, shopRestricted);
                } catch (const std::exception &) {
                    // Keep the remaining IDs independent of this lookup.
                }
                QMutexLocker guard(&lock);
                offline = unreachable && row.isEmpty() ? offline + 1 : 0;
                publish({{"type", "metadata"}, {"id", id}, {"item", row}});
            }
        });
    }
    pool.waitForDone();
    return {{"ok", offline < 3 && next == ids.size()}};
}

// A preview requests either the two independent drawings or the selected model bytes.
// Neither path may create an output directory, even for a model-only request.
static Download download(const Job &job, const QString &format, const QString &id, QByteArray *preview) {
    Download result;
    try {
        Client api;
        const auto matches = lookup(api, id);
        if (matches.isEmpty() || matches.first().part.id != id) throw Failure{"没有精确匹配的料号"};
        const auto &r = matches.first();
        auto &p = result.part;
        p = r.part;
        if (job.english) {
            const auto english = r.attrs["Description"].toString();
            if (!english.isEmpty()) p.description = english;
            else {
                QStringList params;
                for (auto it = r.attrs.begin(); it != r.attrs.end(); ++it) {
                    const auto key = it.key(), value = it.value().toString();
                    if (key.startsWith("3D ") || key == "Name" || key == "Symbol" || key == "Footprint" ||
                        key == "Designator" || key == "Datasheet" || key == "Convert to PCB" ||
                        key == "Add into BOM" || value.isEmpty() || value.size() > 80) continue;
                    params << key + ": " + value;
                }
                if (!params.isEmpty()) p.description = params.join("; ").left(400);
            }
        }
        const bool raw = format == "source", step = format == "step", obj = format == "obj";
        const bool convert = !raw && !step && !obj;
        Object symbol, footprint;
        const auto document = [&](bool sym) {
            if (r.standard.isEmpty()) return api.detail(sym ? r.symbol : r.footprint);
            return Object{{"result", sym ? r.standard : r.standard["packageDetail"].toObject()}};
        };
        const auto load = [&](bool sym) {
            auto &target = sym ? symbol : footprint;
            target = document(sym);
            const QJsonValue body = target.value("result").toObject().value("dataStr");
            if (!body.isString() && !body.isObject()) throw Failure{"元件文档中没有几何数据"};
            if (convert) {
                const auto err = parseGeometry(p, body, sym, result.warnings);
                if (!err.isEmpty()) throw Failure{err};
            }
        };
        if (preview && convert) {
            for (bool sym : {true, false}) {
                // A failed parse may leave partial geometry. Never display those records.
                const Part before = p;
                try {
                    load(sym);
                } catch (const Failure &e) {
                    p = before;
                    result.warnings << (sym ? "原理图符号 · " : "PCB 封装 · ") + e.text;
                }
            }
            if (p.pins.isEmpty() && p.pads.isEmpty()) throw Failure{result.warnings.join("，")};
        } else {
            if (raw || (convert && job.symbol)) load(true);
            if (raw || (convert && job.footprint)) load(false);
        }
        if (!p.pins.isEmpty() && !p.pads.isEmpty()) {
            QSet<QString> pins, pads;
            for (const auto &pin : std::as_const(p.pins)) pins.insert(pin.number);
            for (const auto &pad : std::as_const(p.pads))
                if (pad.plated && !pad.number.isEmpty()) pads.insert(pad.number);
            if (pins != pads) result.warnings << "符号引脚和封装焊盘编号不完全相同，请核对";
        }
        if (format == "altium") {
            bool independent = false;
            for (const auto &pad : std::as_const(p.pads)) independent |= !pad.paste;
            for (const auto &g : std::as_const(p.footprintGraphics))
                independent |= g.layer == 7 || g.layer == 8;
            if (independent)
                result.warnings << "Altium 未还原独立锡膏开窗，请依据源文件调整钢网层";
        }
        QByteArray bytes;
        if (step || obj || (convert && job.model && (format != "altium" || job.footprint))) {
            try {
                if (footprint.isEmpty() && r.attrs["3D Model"].toString().isEmpty() &&
                    !r.footprint.isEmpty()) footprint = document(false);
                bytes = model(api, r, footprint["result"].toObject(), p, obj);
                if (convert) p.step = bytes;
            } catch (const Failure &e) {
                if (!convert || (!job.symbol && !job.footprint)) throw;
                result.warnings << "3D 模型未取得，" + e.text;
            }
        }
        if (preview) {
            *preview = std::move(bytes);
        } else if (!convert) {
            QDir dir(job.output);
            if (!dir.mkdir(id) || !dir.cd(id)) throw Failure{"无法创建输出目录"};
            if (step) write(dir, p.modelName, bytes);
            if (obj) saveObj(dir, p.key, bytes);
            if (raw) {
                write(dir, p.key + "_symbol_easyeda.json", QJsonDocument(symbol).toJson());
                write(dir, p.key + "_footprint_easyeda.json", QJsonDocument(footprint).toJson());
            }
        }
        result.bytes = p.step.size() + 2048 + 512 * (p.pins.size() + p.pads.size());
        for (const auto *group : {&p.symbolGraphics, &p.footprintGraphics})
            for (const auto &g : *group) result.bytes += 384 + 16 * g.points.size();
    } catch (const Failure &fail) {
        result.error = fail.text;
    } catch (const std::exception &) {
        result.error = "元件解析时资源不足";
    }
    return result;
}

Download fetch(const Job &job, const QString &format, const QString &id) {
    return download(job, format, id, nullptr);
}

QString fetchStepPreview(const QString &id, QByteArray &bytes) {
    if (!product.match(id).hasMatch()) return "料号无效";
    return download(Job{}, "step", id, &bytes).error;
}

QJsonObject previewPart(const QString &id, bool withModel) {
    if (!product.match(id).hasMatch()) return {{"ok", false}, {"message", "料号无效"}};
    Job job;
    job.model = false; // Drawings and OBJ previews must not fetch a second model.
    QByteArray obj;
    const auto result = download(job, withModel ? "obj" : "geometry", id, &obj);
    if (!result.error.isEmpty()) return {{"ok", false}, {"message", result.error}, {"id", id}};
    auto response = withModel ? previewObj(obj) : previewGeometry(result.part, result.warnings);
    response.insert("id", id);
    return response;
}
} // namespace EdaCpp
