#include "service.h"
#include "cpp/append.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFileDialog>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSettings>
#include <QTemporaryDir>
#include <utility>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
bool containsParts(const QString &format, const QJsonObject &request) {
    return format == "source" || format == "step" || format == "obj" || request["symbol"].toBool() ||
           request["footprint"].toBool() || (format != "altium" && request["model"].toBool());
}

int countOutputs(const QString &path) {
    QDirIterator it(path, QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
    int count = 0;
    while (it.hasNext()) {
        it.next();
        const auto name = it.fileName();
        if (!name.startsWith('.') && name != "lcsc-ids.txt")
            ++count;
    }
    return count;
}
} // namespace

EdaService::~EdaService() {
    if (process) {
        process->disconnect(this);
        process->kill();
        process->waitForFinished(1500);
    }
}

QString EdaService::createOutput(const QString &parent, const QString &name) {
    // 新建目录成功才继续，避免同名库、并行窗口或重复导出覆盖用户已有的库。
    QDir folder(parent);
    if (parent.isEmpty() || !folder.isAbsolute() || !folder.exists())
        return {};
    const auto base = name + "-" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss");
    for (int i = 0; i < 100; ++i) {
        const auto dir = i ? base + "-" + QString::number(i) : base;
        if (folder.mkdir(dir))
            return folder.absoluteFilePath(dir);
        if (!folder.exists(dir))
            break;
    }
    return {};
}

// The web view selects an index, never an arbitrary destination path. Only
// a successful native directory scan can replace the candidates in this session.
void EdaService::chooseAppend() {
    const QString action = "chooseAppend";
    const auto prior = appendIndex < 0 ? QString() : appendCandidates.at(appendIndex).toObject().value("path").toString();
    const auto start = !prior.isEmpty() ? prior : !lastOutput.isEmpty() ? lastOutput : output;
    const auto folder = QFileDialog::getExistingDirectory(window, "选择已有元件库所在目录", start,
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);
    if (folder.isEmpty()) return canceled(action);
    background(action, [folder] { return EdaCpp::discoverAppendLibraries(folder); });
}

void EdaService::setAppendTargets(const QJsonObject &data) {
    appendCandidates = data["candidates"].toArray();
    appendIndex = data["index"].toInt(-1);
}

void EdaService::chooseAppendLibrary(int index) {
    const QString action = "chooseAppendLibrary";
    if (index < 0 || index >= appendCandidates.size())
        return error(action, "请在当前目录中选择一套库");
    appendIndex = index;
    auto selected = appendCandidates.at(index).toObject();
    selected["index"] = index;
    selected["candidates"] = appendCandidates;
    respond(action, selected);
}

void EdaService::startEngine(const QString &action, const QJsonObject &request) {
    QJsonObject input{{"action", action}};
    currentOutput.clear();
    if (action == "partPreview") {
        const auto id = request["id"].toString();
        const bool model = request["model"].toBool();
        const auto relative = request["path"].toString();
        static const QRegularExpression valid(R"(\AC[1-9][0-9]{0,9}\z)");
        input["model"] = model;
        if (valid.match(id).hasMatch()) input["id"] = id;
        if (request["pickedStep"].toBool()) {
            const QFileInfo selected(selectedStep);
            if (!model || selectedStep.isEmpty() || !libraryActive || selected.isSymLink() ||
                selected.canonicalFilePath() != selectedStep)
                return error(action, "文件已变化，请重新打开 STEP 模型");
            input["input"] = selectedStep;
            input["step"] = true;
        } else if (!relative.isEmpty()) {
            const auto file = libraryFile(relative);
            if (file.isEmpty()) return error(action, "文件已变化，请重新扫描本地库");
            QString sibling;
            if (model && (relative.endsWith(".step", Qt::CaseInsensitive) ||
                          relative.endsWith(".stp", Qt::CaseInsensitive))) {
                input["step"] = true;
            } else if (model && relative.endsWith(".obj", Qt::CaseInsensitive)) {
                sibling = relative.chopped(4) + ".mtl";
            } else if (!model && relative.endsWith("_symbol_easyeda.json", Qt::CaseInsensitive)) {
                sibling = relative.chopped(20) + "_footprint_easyeda.json";
            } else if (!model && relative.endsWith("_footprint_easyeda.json", Qt::CaseInsensitive)) {
                sibling = relative.chopped(23) + "_symbol_easyeda.json";
            } else return error(action, "仅支持本地 STEP、OBJ 和导出的 EasyEDA 源文件预览");
            input["input"] = file;
            if (!sibling.isEmpty()) input["sibling"] = libraryFile(sibling);
        } else {
            if (!input.contains("id")) return error(action, "预览需要有效的立创料号");
            if (model && request["step"].toBool()) input["step"] = true;
            if (!model && !request["refresh"].toBool()) {
                if (auto cached = exportedParts.object(id)) {
                    auto geometry = QJsonDocument::fromJson(*cached).object();
                    geometry["origin"] = "export";
                    return respond(action, geometry);
                }
            }
        }
    } else if (action == "search") {
        const auto keyword = request["keyword"].toString().trimmed();
        if (keyword.isEmpty() || keyword.size() > 120)
            return error(action, "请输入不超过 120 字的型号或料号");
        input["keyword"] = keyword;
    } else if (action == "inspect") {
        const auto path = libraryFile(request["path"].toString());
        static const QStringList kinds{"schlib", "pcblib", "kicad_sym", "kicad_mod"};
        if (path.isEmpty() || !kinds.contains(QFileInfo(path).suffix().toLower()))
            return error(action, "请选择已索引的 Altium 或 KiCad 库文件");
        if (!EdaCpp::hasAltium && !QFileInfo(path).suffix().startsWith("kicad_", Qt::CaseInsensitive))
            return error(action, EdaCpp::altiumUnavailable);
        input["input"] = path;
    } else {
        const auto library = request["library"].toString().trimmed();
        if (!EdaCpp::Append::validLibrary(library))
            return error(action, "请填写有效库名，可使用中英文、数字、空格、点、短横线和下划线");
        input["library"] = library;
        QString destination;
        if (action == "merge") {
            if (catalog.isEmpty() || libraryPath.isEmpty() || !QFileInfo(libraryPath).isDir())
                return error(action, "请先扫描要合并的本地库目录");
            input["input"] = libraryPath;
            destination = QFileDialog::getExistingDirectory(window, "选择新库的存放目录", output);
            if (destination.isEmpty())
                return canceled(action);
        } else {
            static const QStringList formats{"kicad", "altium", "cadence", "step", "obj", "source"};
            static const QRegularExpression id(R"(\AC[1-9][0-9]{0,9}\z)");
            const auto format = request["format"].toString();
            if (!EdaCpp::hasAltium && format == "altium")
                return error(action, EdaCpp::altiumUnavailable);
            const auto ids = request["ids"].toArray();
            if (ids.isEmpty() || ids.size() > 1000 || !formats.contains(format))
                return error(action, "请选择导出格式以及 1 至 1000 个立创料号");
            QSet<QString> known;
            for (const auto &entry : ids) {
                const auto part = entry.toString();
                if (!id.match(part).hasMatch() || known.contains(part))
                    return error(action, "料号重复或格式有误，请检查清单");
                known.insert(part);
            }
            const bool append = request["append"].toBool();
            if (!append && !containsParts(format, request))
                return error(action, "请至少选择一项导出内容");
            input["format"] = format;
            input["cacheGeometry"] = !append;
            input["ids"] = ids;
            for (const auto *key : {"symbol", "footprint", "model", "merge", "english"})
                input[key] = request[key].toBool();
            input["parallel"] = qBound(1, request["parallel"].toInt(2), 6);
            if (format == "cadence")
                input["cadenceRoot"] = cadenceRoot;
            if (append) {
                if (appendIndex < 0 || appendIndex != request["appendIndex"].toInt(-1))
                    return error(action, "请在当前目录中选择一套库");
                const auto selected = appendCandidates.at(appendIndex).toObject();
                if (format != selected["format"].toString() || library != selected["library"].toString())
                    return error(action, "所选库已改变，请重新选择库目录");
                for (const auto *key : {"symbol", "footprint", "model"})
                    input[key] = selected[key].toBool();
                auto temp = std::make_shared<QTemporaryDir>();
                if (!temp->isValid()) return error(action, "无法创建临时库目录");
                staged = std::move(temp);
                input["merge"] = true;
                appendRequest = input;
            } else {
                if ((output.isEmpty() || !QFileInfo(output).isDir()) && !chooseDirectory("chooseOutput"))
                    return canceled(action);
                destination = output;
            }
        }
        if (staged) {
            input["output"] = staged->path();
        } else {
            currentOutput = createOutput(destination, library);
            if (currentOutput.isEmpty())
                return error(action, "无法新建输出目录，请选择有写入权限的文件夹");
            input["output"] = currentOutput;
        }
    }

    result = {};
    diagnostic.clear();
    pending.clear();
    abortReason.clear();
    process = new QProcess(this);
    // The worker is this exact executable. Paths from settings or the web view are never executed.
    process->setProgram(QCoreApplication::applicationFilePath());
    process->setArguments({"--eda-worker"});
    process->setWorkingDirectory(QCoreApplication::applicationDirPath());
    process->setProcessChannelMode(QProcess::SeparateChannels);
#ifdef Q_OS_WIN
    process->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags |= CREATE_NO_WINDOW;
    });
#endif
    connect(process, &QProcess::started, this, [this, input] {
        process->write(QJsonDocument(input).toJson(QJsonDocument::Compact) + '\n');
        process->closeWriteChannel();
    });
    connect(process, &QProcess::readyReadStandardOutput, this, [this] { readOutput(); });
    connect(process, &QProcess::readyReadStandardError, this, [this] {
        diagnostic = (diagnostic + process->readAllStandardError()).right(2048);
    });
    connect(process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError code) {
        if (code == QProcess::FailedToStart) {
            abortReason = "无法启动内置转换任务，请检查运行环境";
            finishEngine(false);
        }
    });
    connect(process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        finishEngine(status == QProcess::NormalExit && code == 0);
    });
    setJob(action);
    timeout.start(action == "search" || action == "partPreview" ? 60000 : 300000);
    process->start();
}

void EdaService::abortEngine(const QString &reason) {
    if (!process || !abortReason.isEmpty())
        return;
    abortReason = reason;
    process->kill();
}

// 标准输出按行传 JSON，诊断信息只走 stderr。不要假定一次读取就是一条完整记录。
void EdaService::readOutput(bool last) {
    auto from = pending.size();
    pending += process->readAllStandardOutput();
    if (last && !pending.isEmpty())
        pending.append('\n');
    const qsizetype maxLine = (job == "partPreview" ? 24 : 4) * 1024 * 1024;
    while (!pending.isEmpty()) {
        const auto end = pending.indexOf('\n', from);
        from = 0;
        if (end > maxLine || (end < 0 && pending.size() > maxLine))
            return abortEngine("转换引擎返回的数据过大");
        if (end < 0)
            return;
        const auto line = pending.left(end);
        const auto event = QJsonDocument::fromJson(line).object();
        pending.remove(0, end + 1);
        if (event["type"] == "exportGeometry" && job == "export" && event["part"].isObject()) {
            exportedParts.insert(event["id"].toString(), new QByteArray(line), line.size());
        } else if (event["type"] == "stepChunk" && job == "partPreview" && abortReason.isEmpty()) {
            respond("stepChunk", {{"index", event["index"]}, {"bytes", event["bytes"]}});
        } else if (event["type"] == "progress") {
            timeout.start();
            respond("progress", {{"message", event["message"].toString().left(400)},
                                 {"done", event["done"].toInt()}, {"total", event["total"].toInt()}});
        } else if (event["type"] == "result" && event["ok"].isBool()) {
            result = event;
        }
    }
}

void EdaService::finishEngine(bool success) {
    if (!process)
        return;
    readOutput(true);
    timeout.stop();
    process->disconnect(this);
    process->deleteLater();
    process = nullptr;
    if (!success || !abortReason.isEmpty() || result.isEmpty()) {
        auto reason = abortReason;
        if (reason.isEmpty()) {
            const auto detail = QString::fromUtf8(diagnostic).simplified().right(200);
            reason = "转换引擎未正常完成，请检查版本及运行环境";
            if (!detail.isEmpty()) reason += " · " + detail;
        }
        result = {{"ok", false}, {"message", reason}};
    }
    if (staged)
        return finishAppend();
    if (!currentOutput.isEmpty()) {
        const auto files = countOutputs(currentOutput);
        if (files) {
            lastOutput = currentOutput;
            QSettings().setValue("eda/lastOutput", lastOutput);
            result["path"] = currentOutput;
            result["files"] = files;
        } else {
            // 只回收本次创建的空目录，不递归删除失败时留下的部分文件。
            QDir().rmdir(currentOutput);
            if (result["ok"].toBool())
                result = {{"ok", false}, {"message", "转换完成但未找到输出文件，请检查所选料号"}};
        }
        currentOutput.clear();
    }
    const auto action = job;
    setJob({});
    respond(action, result);
    result = {};
}

void EdaService::finishAppend() {
    // The worker has no access to the chosen library. Publish only after the
    // complete batch succeeded. A cancellation can only discard this staging area.
    const auto temp = std::move(staged);
    const auto request = std::exchange(appendRequest, QJsonObject{});
    auto report = std::exchange(result, QJsonObject{});
    const auto count = request["ids"].toArray().size();
    if (!report["ok"].toBool() || report["success"].toInt() != count) {
        report["ok"] = false;
        report["message"] = "未写入已有库。" + report["message"].toString();
        report["success"] = 0;
        report["failed"] = count;
        report.remove("failedIds");
        setJob({});
        return respond("export", report);
    }

    EdaCpp::Job batch;
    batch.output = temp->path();
    const auto selection = appendCandidates.at(appendIndex).toObject();
    batch.library = selection["library"].toString();
    batch.symbol = request["symbol"].toBool();
    batch.footprint = request["footprint"].toBool();
    batch.model = request["model"].toBool();
    const auto format = selection["format"].toString();
    const auto target = selection["path"].toString();
    background("export", [batch, format, target, selection, temp, report, count]() mutable {
        auto outcome = EdaCpp::appendLibrary(batch, format, target, selection);
        auto warnings = report["warnings"].toArray();
        for (const auto &warning : outcome["warnings"].toArray()) warnings.append(warning);
        outcome["warnings"] = warnings;
        outcome["appended"] = true;
        outcome["success"] = outcome["ok"].toBool() ? count : 0;
        outcome["failed"] = outcome["ok"].toBool() ? 0 : count;
        return outcome;
    }, target);
    respond("progress", {{"committing", true}, {"message", "正在校验并追加到 " + batch.library}});
}
