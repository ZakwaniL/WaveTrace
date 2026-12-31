#include "service.h"
#include "library.h"
#include "metadata.h"
#include "cpp/shop.h"
#include "cpp/types.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QMimeData>
#include <QPromise>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QThreadPool>
#include <QUrl>
#include <memory>

namespace {

QString collectionPath() {
    const auto dir = qApp->property("cliDataDir").toString();
    const QDir root(dir.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) : dir);
    return root.filePath("eda/collection.json");
}

bool validLibraryDirectory(const QString &path) {
    if (path.isEmpty() || !QDir::isAbsolutePath(path)) return false;
    const QFileInfo info(path);
    return info.isDir() && info.isReadable() && !info.isSymLink() && !info.isJunction();
}

QJsonObject readCollection() {
    QFile f(collectionPath());
    if (!f.open(QIODevice::ReadOnly) || f.size() > 4 * 1024 * 1024)
        return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}

QJsonArray cleanItems(const QJsonArray &raw) {
    static const QRegularExpression pattern(R"(\AC[1-9][0-9]{0,9}\z)");
    QJsonArray rows;
    QSet<QString> known;
    for (const auto &item : raw) {
        const auto obj = item.toObject();
        const auto id = obj["id"].toString().toUpper();
        if (!pattern.match(id).hasMatch() || known.contains(id))
            continue;
        known.insert(id);
        rows.append(QJsonObject{{"id", id}, {"name", obj["name"].toString().left(96)},
                                {"package", obj["package"].toString().left(48)},
                                {"brand", obj["brand"].toString().left(48)},
                                {"catalog", obj["catalog"].toString().left(96)},
                                {"description", obj["description"].toString().left(160)}});
        if (rows.size() >= 1000)
            break;
    }
    return rows;
}

QJsonObject cleanSettings(const QJsonObject &source) {
    QJsonObject settings;
    for (const auto *key : {"symbol", "footprint", "model", "merge", "english"})
        if (source[key].isBool())
            settings[key] = source[key];
    for (const auto *key : {"format", "library"})
        if (source[key].isString())
            settings[key] = source[key].toString().left(64);
    if (source["parallel"].isDouble())
        settings["parallel"] = qBound(1, source["parallel"].toInt(2), 6);
    return settings;
}

} // namespace

EdaService::EdaService(QWidget *window, bool temporary, QObject *parent)
    : QObject(parent), window(window), temporary(temporary) {
    metadata = new EdaMetadata(this);
    connect(metadata, &EdaMetadata::message, this, &EdaService::message);
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, this, [this] { abortEngine("转换引擎长时间未响应，任务已停止"); });
    if (temporary)
        return;
    QSettings prefs;
    output = prefs.value("eda/output").toString();
    cadenceRoot = prefs.value("eda/cadenceRoot").toString();
    libraryCheck.setInterval(1000);
    connect(&libraryCheck, &QTimer::timeout, this, &EdaService::validateLibrary);
    restoreLibrary();
    lastOutput = prefs.value("eda/lastOutput").toString();
}

void EdaService::respond(const QString &action, QJsonObject payload) {
    payload["action"] = action;
    payload["type"] = "eda";
    if (!payload.contains("ok"))
        payload["ok"] = true;
    emit message(payload);
}

void EdaService::error(const QString &action, const QString &reason) {
    respond(action, {{"ok", false}, {"message", reason}});
}

void EdaService::canceled(const QString &action) {
    respond(action, {{"ok", false}, {"canceled", true}});
}

void EdaService::setJob(const QString &action) {
    job = action;
    respond("busy", {{"busy", !job.isEmpty()}, {"job", job}});
}

// 尚未打开元件库时也可查询持久设置，无需创建服务或访问剪贴板。
QJsonObject EdaService::storedOptions() {
    QSettings prefs;
    auto result = cleanSettings(readCollection()["settings"].toObject());
    result["watchPreferred"] = prefs.value("eda/watchEnabled", true).toBool();
    result["rememberLibrary"] = prefs.value("eda/rememberLibrary", false).toBool();
    result["output"] = prefs.value("eda/output").toString();
    result["cadenceRoot"] = prefs.value("eda/cadenceRoot").toString();
    const auto dir = prefs.value("eda/rememberedLibrary").toString();
    if (result["rememberLibrary"].toBool() && validLibraryDirectory(dir))
        result["libraryPath"] = dir;
    return result;
}

void EdaService::state() {
    validateLibrary();
    const auto saved = temporary ? QJsonObject{} : readCollection();
    const auto rows = cleanItems(saved["items"].toArray());
    const auto links = saved["productIds"].toObject();
    for (const auto &row : rows) {
        const auto id = row.toObject()["id"].toString();
        if (metadata->productId(id).isEmpty())
            metadata->rememberProduct(id, links[id].toString());
    }
    respond("state", {{"engine", true}, {"temporary", temporary},
                      {"altiumAvailable", EdaCpp::hasAltium},
#ifndef Q_OS_WIN
                      {"cadenceSourceOnly", true},
#endif
                      {"watchPreferred", !temporary && QSettings().value("eda/watchEnabled", true).toBool()},
                      {"output", output}, {"cadenceRoot", cadenceRoot}, {"libraryPath", libraryPath},
                      {"rememberLibrary", rememberLibrary},
                      {"watch", bool(clipboard)}, {"busy", !job.isEmpty()}, {"job", job},
                      {"items", rows},
                      {"settings", cleanSettings(saved["settings"].toObject())}});
}

void EdaService::save(const QJsonObject &request) {
    if (!request["items"].isArray() || request["items"].toArray().size() > 1000)
        return error("save", "元件清单最多可保存 1000 项");
    auto rows = cleanItems(request["items"].toArray());
    if (rows.size() != request["items"].toArray().size())
        return error("save", "清单中存在重复或无效的立创料号，未保存");
    // Only persist IDs established by the native lookup, never a link from the UI or BOM.
    QJsonObject links;
    for (const auto &row : rows) {
        const auto id = row.toObject()["id"].toString();
        const auto key = metadata->productId(id);
        if (!key.isEmpty()) links.insert(id, key);
    }
    const QJsonDocument doc(QJsonObject{{"items", rows}, {"productIds", links},
                                       {"settings", cleanSettings(request["settings"].toObject())}});
    const auto data = doc.toJson(QJsonDocument::Compact);
    QSaveFile f(collectionPath());
    if (!QDir().mkpath(QFileInfo(f.fileName()).absolutePath()) || !f.open(QIODevice::WriteOnly) ||
        f.write(data) != data.size() || !f.commit())
        error("save", "本机清单保存失败，请检查磁盘和目录权限");
}

void EdaService::deactivate() {
    if (job == "partPreview" && process) abortEngine("已离开元件库");
    stopWatching();
    metadata->stop();
    if (libraryActive) {
        closeLibrary();
        respond("libraryReset");
    }
}

void EdaService::restoreLibrary() {
    QSettings prefs;
    rememberLibrary = prefs.value("eda/rememberLibrary", false).toBool();
    libraryPath.clear();
    if (rememberLibrary) libraryPath = prefs.value("eda/rememberedLibrary").toString();
    if (!validLibraryDirectory(libraryPath)) {
        libraryPath.clear();
        prefs.remove("eda/rememberedLibrary");
    }
}

void EdaService::closeLibrary() {
    ++libraryEpoch;
    selectedStep.clear();
    libraryActive = false;
    libraryCheck.stop();
    libraryPath.clear();
    catalog = {};
}

void EdaService::validateLibrary() {
    if (libraryPath.isEmpty()) return;
    if (!validLibraryDirectory(libraryPath)) return invalidateLibrary();
    if (catalog.isEmpty()) return;
    // 每次只检查一个仍存在的文件。它消失后才在现有索引里找下一个，
    // 同一符号库的多条记录共用一次检查，不重复扫描目录树。
    const QDir root(libraryPath);
    QString previous;
    for (qsizetype i = 0; i < catalog.size(); ++i) {
        const auto index = (librarySample + i) % catalog.size();
        const auto relative = catalog.at(index).toObject()["path"].toString();
        if (relative == previous) continue;
        previous = relative;
        const QFileInfo file(root.filePath(relative));
        if (file.isFile() && file.isReadable() && !file.isSymLink()) {
            librarySample = index;
            return;
        }
    }
    invalidateLibrary();
}

void EdaService::invalidateLibrary() {
    // 只撤销当前目录的索引，不清除另一个窗口刚刚记住的不同目录。
    QSettings prefs;
    if (prefs.value("eda/rememberedLibrary").toString() == libraryPath)
        prefs.remove("eda/rememberedLibrary");
    libraryCheck.stop();
    libraryPath.clear();
    catalog = {};
    respond("libraryReset");
}

void EdaService::saveLibraryPreference() {
    QSettings prefs;
    prefs.setValue("eda/rememberLibrary", rememberLibrary);
    if (rememberLibrary && !catalog.isEmpty() && validLibraryDirectory(libraryPath))
        prefs.setValue("eda/rememberedLibrary", libraryPath);
    else
        prefs.remove("eda/rememberedLibrary");
}

void EdaService::stopWatching() {
    if (clipboard) {
        disconnect(clipboard);
        clipboard = {};
        respond("watch", {{"watch", false}});
    }
}

void EdaService::watch(bool enable) {
    if (enable && !clipboard) {
        // 只处理打开监听后的文本变化，不读取旧内容，也不把剪贴板原文传给页面或网络。
        auto *board = QApplication::clipboard();
        clipboard = connect(board, &QClipboard::dataChanged, this, [this, board] {
            const auto *mime = board->mimeData();
            if (!clipboard || !mime || !mime->hasText())
                return;
            const auto text = mime->text();
            if (text.isEmpty() || text.size() > 65536)
                return;
            const auto parsed = EdaLibrary::parseText(text);
            if (parsed["ok"].toBool() && !parsed["items"].toArray().isEmpty())
                respond("clipboard", parsed);
        });
    } else if (!enable && clipboard) {
        return stopWatching();
    }
    respond("watch", {{"watch", bool(clipboard)}});
}


bool EdaService::chooseDirectory(const QString &action) {
    const bool cad = action == "chooseCadence";
    auto &target = cad ? cadenceRoot : output;
    const auto path = QFileDialog::getExistingDirectory(
        window, cad ? "选择 Cadence SPB 安装根目录" : "选择元件库输出目录",
        target.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) : target);
    if (path.isEmpty())
        return false;
    target = QDir::cleanPath(path);
    const QString key = cad ? "cadenceRoot" : "output";
    QSettings().setValue("eda/" + key, target);
    if (!cad) {
        lastOutput.clear();
        QSettings().remove("eda/lastOutput");
    }
    respond(action, {{key, target}});
    return true;
}

// 网页只提交已经索引的相对路径。再校验一次，避免用户扫描后文件被替换为指向目录外的链接。
QString EdaService::libraryFile(const QString &relative) const {
    if (libraryPath.isEmpty() || relative.isEmpty() || !QDir::isRelativePath(relative))
        return {};
    for (const auto &item : catalog) {
        if (item.toObject()["path"].toString() != relative)
            continue;
        const auto root = QDir(libraryPath).canonicalPath();
        const QFileInfo target(QDir(root).filePath(relative));
        const auto path = target.canonicalFilePath();
        if (root.isEmpty() || path.isEmpty() || !target.isFile() || target.isSymLink() ||
            !path.startsWith(QDir(root).filePath(""), Qt::CaseInsensitive))
            return {};
        const auto rel = QDir(root).relativeFilePath(path);
        if (!QDir::isRelativePath(rel) || rel.startsWith("../") || rel == "..")
            return {};
        return path;
    }
    return {};
}

void EdaService::writeList(const QJsonObject &request, bool index) {
    const QString action = index ? "saveIndex" : "saveList";
    QJsonArray rows;
    if (index) {
        QSet<int> used;
        for (const auto &entry : request["indexes"].toArray()) {
            const int i = entry.toInt(-1);
            if (i < 0 || i >= catalog.size() || used.contains(i))
                return error(action, "索引已变化，请刷新后再导出");
            used.insert(i);
            rows.append(catalog.at(i));
        }
    } else {
        rows = cleanItems(request["items"].toArray());
    }
    if (rows.isEmpty())
        return error(action, "请先选择需要导出的内容");
    QString formats = "CSV (*.csv);;JSON (*.json)";
    if (!index) formats += ";;料号文本 (*.txt)";
    const QString path = QFileDialog::getSaveFileName(window, "另存为", index ? "EDA-Index" : "元件清单", formats);
    if (path.isEmpty())
        return canceled(action);
    background(action, [rows, path, index] {
        return index ? EdaLibrary::exportIndex(path, rows) : EdaLibrary::exportList(path, rows);
    });
}

void EdaService::background(const QString &action, std::function<QJsonObject()> work, const QString &path) {
    setJob(action);
    auto *watcher = new QFutureWatcher<QJsonObject>(this);
    const bool refreshing = action == "scan" && path == libraryPath;
    connect(watcher, &QFutureWatcher<QJsonObject>::finished, this, [this, watcher, action, path, epoch = libraryEpoch, refreshing] {
        watcher->deleteLater();
        auto data = watcher->result();
        if (action == "chooseAppend" && data["ok"].toBool())
            setAppendTargets(data);
        if (action == "export" && data["ok"].toBool() && !path.isEmpty()) {
            lastOutput = path;
            QSettings().setValue("eda/lastOutput", lastOutput);
            data["path"] = lastOutput;
        }
        if (action == "scan") {
            if (epoch != libraryEpoch || (refreshing && path != libraryPath)) {
                setJob({});
                return canceled(action);
            }
            if (!validLibraryDirectory(path)) {
                validateLibrary();
                setJob({});
                return error(action, "目录已失效，请重新选择本地库目录");
            }
            if (data["ok"].toBool()) {
                const auto items = data["items"].toArray();
                // 允许手动浏览空目录，但恢复或刷新后不保留已失效的库。
                if (items.isEmpty() && path == libraryPath && (!catalog.isEmpty() ||
                    QSettings().value("eda/rememberedLibrary").toString() == path)) {
                    invalidateLibrary();
                    setJob({});
                    return canceled(action);
                }
                libraryPath = path;
                catalog = items;
                librarySample = 0;
                if (rememberLibrary) saveLibraryPreference();
                data["libraryPath"] = path;
                libraryCheck.start();
            }
        }
        setJob({});
        respond(action, data);
    });
    auto promise = std::make_shared<QPromise<QJsonObject>>();
    promise->start();
    watcher->setFuture(promise->future());
    QThreadPool::globalInstance()->start([promise, work = std::move(work)] {
        promise->addResult(work());
        promise->finish();
    });
}

void EdaService::handle(const QJsonObject &request) {
    const auto action = request["action"].toString();
    if (action == "state")
        return state();
    if (temporary)
        return error(action, "临时会话不访问本机文件和网络");
    if (action == "libraryView") {
        if (!request["active"].toBool()) {
            closeLibrary();
            return;
        }
        if (!libraryActive) restoreLibrary();
        libraryActive = true;
        validateLibrary();
        if (!libraryPath.isEmpty()) libraryCheck.start();
        return respond(action, {{"rememberLibrary", rememberLibrary}, {"libraryPath", libraryPath}});
    }
    if (action == "rememberLibrary") {
        if (!request["enabled"].isBool()) return error(action, "目录记忆选项无效");
        validateLibrary();
        rememberLibrary = request["enabled"].toBool();
        saveLibraryPreference();
        return respond(action, {{"rememberLibrary", rememberLibrary}});
    }
    if (action == "scan" || action == "partPreview" || action == "openLibrary" || action == "inspect" ||
        action == "saveIndex" || action == "merge")
        validateLibrary();
    if (action == "save")
        return save(request);
    if (action == "watch") {
        const bool enabled = request["enabled"].toBool();
        if (request["remember"].toBool())
            QSettings().setValue("eda/watchEnabled", enabled);
        return watch(enabled);
    }
    if (action == "openProduct") {
        const auto id = request["id"].toString().toUpper();
        const auto url = EdaCpp::Shop::productUrl(id, metadata->productId(id));
        if (!url.isValid() || url.isEmpty() || !QDesktopServices::openUrl(url))
            error(action, "无法打开立创商品页");
        return;
    }
    if (action == "metadata")
        return metadata->enqueue(request["ids"].toArray());
    if (action == "stopMetadata")
        return metadata->stop();
    if (action == "cancelPreview") {
        selectedStep.clear();
        if (job == "partPreview" && process) abortEngine("已关闭预览");
        return;
    }
    if (action == "stepRuntime") {
        // Only the fixed Qt resources can supply worker code. Neither the library nor
        // the selected model controls these paths. Keep them out of the dashboard HTML.
        QFile glue(":/step/occt-import-js.js"), wasm(":/step/occt-import-js.wasm");
        if (!glue.open(QIODevice::ReadOnly) || !wasm.open(QIODevice::ReadOnly))
            return error(action, "缺少内置 STEP 解析器，请重新安装 WaveTrace");
        return respond(action, {{"glue", QString::fromUtf8(glue.readAll())},
                                {"wasm", QString::fromLatin1(wasm.readAll().toBase64())}});
    }
    if (action == "cancel") {
        if (process)
            abortEngine("已停止任务");
        return;
    }
    if (action == "openOutput" || action == "openLibrary") {
        QString path = lastOutput.isEmpty() ? output : lastOutput;
        if (action == "openLibrary") {
            const auto rel = request["path"].toString();
            path = libraryPath;
            if (!rel.isEmpty()) {
                const auto file = libraryFile(rel);
                if (file.isEmpty())
                    return error(action, "文件已变化，请刷新本地库");
                path = QFileInfo(file).absolutePath();
            }
        }
        if (path.isEmpty() || !QFileInfo(path).isDir() ||
            !QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
            error(action, "无法打开目录，请重新选择");
        return;
    }
    if (!job.isEmpty())
        return error(action, "请等待当前任务完成");
    if (action == "chooseStep") {
        selectedStep.clear();
        const auto path = QFileDialog::getOpenFileName(window, "打开 STEP 模型", libraryPath,
            "STEP 模型 (*.step *.stp *.STEP *.STP)", nullptr, QFileDialog::DontResolveSymlinks);
        if (path.isEmpty() || !libraryActive) return canceled(action);
        const QFileInfo file(path);
        const auto ext = file.suffix().toLower();
        if ((ext != "step" && ext != "stp") || !file.isFile() || file.isSymLink())
            return error(action, "请选择本地 STEP 或 STP 文件");
        selectedStep = file.canonicalFilePath();
        if (selectedStep.isEmpty()) return error(action, "文件不可用，请重新选择");
        return respond(action, {{"name", file.fileName()}});
    }
    if (action == "chooseAppend")
        return chooseAppend();
    if (action == "chooseAppendLibrary")
        return chooseAppendLibrary(request["index"].toInt(-1));
#ifndef Q_OS_WIN
    if (action == "chooseCadence")
        return error(action, "本平台仅导出 Cadence 导入源文件，生成最终库请在 Windows 中使用 SPB");
#endif
    if (action == "chooseOutput" || action == "chooseCadence") {
        if (!chooseDirectory(action))
            canceled(action);
    } else if (action == "parse") {
        const auto text = request["text"].toString();
        if (text.size() > 256 * 1024)
            return error(action, "粘贴内容过长，请改用文件导入");
        respond(action, EdaLibrary::parseText(text));
    } else if (action == "import") {
        const auto path = QFileDialog::getOpenFileName(window, "导入 EDA 导出的 BOM", {},
            "元件清单 (*.xlsx *.csv *.tsv *.txt *.json)");
        if (path.isEmpty())
            return canceled(action);
        background(action, [path] { return EdaLibrary::importList(path); });
    } else if (action == "saveList" || action == "saveIndex") {
        writeList(request, action == "saveIndex");
    } else if (action == "scan") {
        auto path = libraryPath;
        if (request["choose"].toBool()) {
            path = QFileDialog::getExistingDirectory(window, "选择本地元件库目录", path,
                                                       QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
            if (path.isEmpty()) return canceled(action);
        }
        if (!validLibraryDirectory(path)) return error(action, "请重新选择有效的本地库目录");
        libraryActive = true;
        background(action, [path] { return EdaLibrary::scan(path); }, path);
    } else if (action == "partPreview" || action == "export" || action == "search" || action == "inspect" || action == "merge") {
        startEngine(action, request);
    } else {
        error(action, "未知元件库操作");
    }
}
