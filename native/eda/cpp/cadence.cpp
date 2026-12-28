#include "cadence_allegro.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#ifdef Q_OS_WIN
#  include <windows.h>
#  include <memory>
#endif

namespace EdaCpp {
namespace Cadence {
namespace {
bool writeNew(const QString &path, const QByteArray &bytes) {
    if (bytes.isEmpty()) return false;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return false;
    if (file.write(bytes) == bytes.size() && file.flush()) return true;
    file.remove();
    return false;
}

struct Tools {
    QString root, tcl, dll, schema, allegro;
    bool capture() const { return !tcl.isEmpty() && !dll.isEmpty() && !schema.isEmpty(); }
    bool pcb() const { return !allegro.isEmpty(); }
};

// Run only the specific SPB binaries in a local installation the user selected.
// Neither the process search path nor the export folder is used for discovery.
Tools locate(const QString &folder) {
#ifndef Q_OS_WIN
    Q_UNUSED(folder);
    return {};
#else
    if (folder.isEmpty() || !QDir::isAbsolutePath(folder)) return {};
    const QString root = QFileInfo(folder).canonicalFilePath();
    if (root.isEmpty() || root.startsWith("//") || QDir(root).isRoot()
            || root.contains(';') || !QFileInfo(root).isDir()) return {};
    auto file = [&](const QString &rel) -> QString {
        const QFileInfo f(QDir(root).filePath(rel));
        if (!f.isFile() || f.isSymLink() || f.size() == 0) return {};
        const QString path = f.canonicalFilePath();
        return path.startsWith(root + '/', Qt::CaseInsensitive) ? path : QString();
    };
    return {root, file("tools/bin/tclsh.exe"), file("tools/bin/orDb_Dll_Tcl64.dll"),
            file("tools/capture/tclscripts/capDB/olb.xsd"), file("tools/bin/allegro.exe")};
#endif
}

bool invoke(const Tools &tools, const QString &exe, const QStringList &arguments,
            const QString &work, int remaining) {
    if (remaining <= 0 || exe.isEmpty()) return false;
    QProcess process;
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert("CDSROOT", QDir::toNativeSeparators(tools.root));
    env.insert("PATH", QDir::toNativeSeparators(tools.root + "/tools/bin") + ';' + env.value("PATH"));
    env.remove("TCLLIBPATH");
    env.remove("TCL_LIBRARY");
    process.setProcessEnvironment(env);
    process.setWorkingDirectory(work);
    process.setStandardInputFile(QProcess::nullDevice());
    process.setStandardErrorFile(QProcess::nullDevice());
    process.setStandardOutputFile(QProcess::nullDevice());
#ifdef Q_OS_WIN
    // If WaveTrace cancels the worker, its SPB batch must not continue writing
    // files or occupying a licence after the worker's handles are closed.
    using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
    Handle batch(CreateJobObjectW(nullptr, nullptr), CloseHandle);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!batch || !SetInformationJobObject(batch.get(), JobObjectExtendedLimitInformation, &limit, sizeof(limit)))
        return false;
    process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags |= CREATE_NO_WINDOW;
        args->startupInfo->dwFlags |= STARTF_USESHOWWINDOW;
        args->startupInfo->wShowWindow = SW_HIDE;
    });
#endif
    process.start(exe, arguments);
    bool started = process.waitForStarted(qMin(4000,remaining));
#ifdef Q_OS_WIN
    if (started) {
        Handle child(OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE,
                                 DWORD(process.processId())), CloseHandle);
        started = child && AssignProcessToJobObject(batch.get(), child.get());
    }
#endif
    if (!started || !process.waitForFinished(qMin(90000,remaining))) {
        process.kill();
        process.waitForFinished(2000);
        return false;
    }
    return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}

// Compare Capture's read-back pin assignments with the source, including the
// package and section. A non-empty output alone does not prove conversion.
using Signature = QMap<QString, QString>;
Signature pinsIn(const QByteArray &data) {
    QXmlStreamReader reader(data);
    QString parent, package, key;
    int section = 0;
    Signature result;
    while (!reader.atEnd()) {
        if (reader.readNext() != QXmlStreamReader::StartElement) continue;
        if (reader.name() != QLatin1String("Defn")) {
            parent = reader.name().toString();
            continue;
        }
        const auto fields = reader.attributes();
        if (parent == "Package") {
            package = fields.value("name").toString().toUpper();
            section = 0;
        } else if (parent == "LibPart") {
            key = package + "/" + QString::number(++section) + "/";
        } else if (parent == "PinNumber" || parent == "SymbolPinScalar") {
            const auto item = key + parent + "/" + fields.value("position").toString();
            if (result.contains(item)) return {};
            result[item] = fields.value(parent == "PinNumber" ? "number" : "name").toString();
        }
    }
    return reader.hasError() ? Signature{} : result;
}

bool compileXml(const Tools &tools, const QByteArray &xml, const QString &out, int remaining) {
    static const char convert[] =
        "lassign $argv dll schema\n"
        "load $dll DboTclWriteBasic\n"
        "DboTclHelper_sCreateSession\n"
        "set target [file normalize symbols.olb]\n"
        "XMATIC_XML2OLB [file normalize in.xml] $target 0 [file normalize import.log] {}\n"
        "XMATIC_OLB2XML $target [file normalize check.xml] $schema [file normalize export.log]\n";
    QTemporaryDir work;
    if (!work.isValid() || !writeNew(work.filePath("in.xml"),xml)
            || !writeNew(work.filePath("build.tcl"),convert)
            || !invoke(tools, tools.tcl, {"build.tcl",tools.dll,tools.schema}, work.path(), remaining))
        return false;
    QFile check(work.filePath("check.xml"));
    const auto expected = pinsIn(xml);
    if (expected.isEmpty() || !check.open(QIODevice::ReadOnly) || check.size() > 256 * 1024 * 1024
            || pinsIn(check.readAll()) != expected)
        return false;
    const auto built = work.filePath("symbols.olb");
    return QFileInfo(built).size() > 0 && !QFileInfo(built).isSymLink() && QFile::copy(built,out);
}

bool compilePackage(const Tools &tools, const Package &pkg, const QString &name,
                    const QDir &destination, int remaining) {
    QTemporaryDir work;
    if (!work.isValid() || !writeNew(work.filePath("geometry.il"),pkg.skill.toLatin1())
            || !writeNew(work.filePath("package.scr"),pkg.script.toLatin1())
            || !invoke(tools, tools.allegro, {"-nographic","-s","package.scr"}, work.path(), remaining))
        return false;
    QFile marker(work.filePath("geometry.ok"));
    if (!marker.open(QIODevice::ReadOnly) || marker.read(3) != "ok") return false;
    QStringList files{name+".dra",name+".psm"};
    for (const auto &stack : pkg.stacks) files << stack + ".pad";
    for (const auto &file : files) {
        const QFileInfo info(work.filePath(file));
        if (!info.isFile() || info.isSymLink() || info.size() == 0) return false;
    }
    for (const auto &file : files)
        if (!QFile::copy(work.filePath(file), destination.filePath(file))) return false;
    return true;
}

QString label(QString s) {
    static const QRegularExpression invalid("[^A-Za-z0-9_]");
    s.replace(invalid, "_");
    return s;
}

QString footprintName(const Part &part) {
    // Keep identifiers unique even for vendor part names exceeding 31 characters.
    return "WT_" + label(part.id).left(12) + "_" + label(part.name).left(14);
}

} // namespace
} // namespace Cadence

bool cadenceAvailable(const QString &root) {
    const auto tools = Cadence::locate(root);
    return tools.capture() && tools.pcb();
}

QJsonObject writeCadence(const Job &job, const QList<Part> &parts) {
    using namespace Cadence;
    const auto tools = locate(job.cadenceRoot);
    QDir folder(job.output);
    QStringList warnings, failed;
    auto note = [&](const QString &s) {
        if (warnings.size() < 32 && !warnings.contains(s)) warnings.append(s);
    };
    auto fail = [&](const Part &part, const QString &s) {
        if (!failed.contains(part.id)) failed.append(part.id);
        note(part.id + " · " + s);
    };
    auto result = [&]() -> QJsonObject {
        const int successes = int(parts.size()) - int(failed.size());
        return {{"ok",successes > 0 && failed.isEmpty()}, {"success",successes},
                {"message", warnings.isEmpty() ? "Cadence 导出完成" : warnings.first()},
                {"failed", QJsonArray::fromStringList(failed)},
                {"warnings",QJsonArray::fromStringList(warnings)}};
    };
    if (parts.isEmpty() || !(job.symbol || job.footprint || job.model) || !folder.isAbsolute()
            || !folder.exists() || folder.isRoot() || QFileInfo(job.output).isSymLink()
            || !folder.isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)
            || job.library.trimmed().isEmpty() || job.library.size() > 64
            || job.library.contains(QRegularExpression(R"([^ \p{L}\p{N}_.-])"))) {
        for (const auto &part : parts) failed.append(part.id);
        note("请使用有效库名、新建空输出目录并选择元件及导出内容");
        return result();
    }
    QElapsedTimer clock;
    clock.start();
    auto remaining = [&]() { return 220000 - int(clock.elapsed()); };
#ifdef Q_OS_WIN
    constexpr bool sourceOnly = false;
    if ((job.symbol && !tools.capture()) || (job.footprint && !tools.pcb()))
        note("未找到所需 Cadence SPB 工具，仅生成导入源文件，未完成二进制库转换");
#else
    constexpr bool sourceOnly = true;
    if (job.symbol || job.footprint)
        note("仅导出 Cadence 导入源文件，未生成二进制库。请参照 README.txt 在 Windows 中使用 SPB 导入");
#endif
    CaptureXml xml(job.library);
    QList<const Part *> symbols;
    QJsonArray models;
    QSet<QString> names;
    for (const auto &part : parts) {
        const auto name = footprintName(part);
        if (names.contains(name.toUpper()) || part.key.isEmpty()) {
            fail(part,"缺少唯一的库名称");
            continue;
        }
        names.insert(name.toUpper());
        if (job.symbol) {
            if (part.pins.isEmpty() || part.units < 1 || part.units > 256) {
                fail(part,"缺少引脚或元件分组无效");
            } else if (xml.package(part, name)) {
                symbols.append(&part);
            } else {
                fail(part,"Capture XML 超过大小限制，请分成较小的批次");
            }
        }
        if (job.model && !part.step.isEmpty()) {
            if (writeNew(folder.filePath(name+".step"), part.step)) {
                models.append(QJsonObject{{"footprint",name},{"file",name+".step"},
                           {"offset_mm",QJsonArray{part.x,part.y,part.z}},
                           {"rotation_deg",QJsonArray{part.rx,part.ry,part.rz}}});
            } else {
                fail(part,"无法写入 STEP 文件");
            }
        } else if (job.model) {
            if (job.symbol || job.footprint) note(part.id + " 未提供 STEP 模型");
            else fail(part, "未提供 STEP 模型");
        }
        if (!job.footprint) continue;
        const Package pkg = packageSource(part, name);
        if (!pkg.error.isEmpty()) {
            fail(part,pkg.error);
            continue;
        }
        if (pkg.squareCorners) note(part.id+" 圆角焊盘使用同尺寸矩形，请核对焊盘形状");
        const QDir destination(folder.filePath(name));
        if (!folder.mkdir(name) || !writeNew(destination.filePath("geometry.il"),pkg.skill.toLatin1())
                || (!pkg.stencil.isEmpty() && !writeNew(destination.filePath("paste.dxf"),pkg.stencil.toLatin1()))
                || !writeNew(destination.filePath("package.scr"),pkg.script.toLatin1())) {
            fail(part,"无法写入 Allegro 导入文件");
            continue;
        }
        if (!pkg.stencil.isEmpty())
            note(part.id+" 含独立钢网开窗，请将 paste.dxf 的轮廓按毫米导入对应的钢网层并填充");
        if (!tools.pcb()) {
            if (!sourceOnly) failed.append(part.id);
        } else if (!compilePackage(tools, pkg, name, destination, remaining())) {
            fail(part,"Allegro 未完成封装或焊盘生成，请检查许可证和 SPB 版本");
        }
    }

    if (!symbols.isEmpty()) {
        const auto bytes = xml.finish();
        const bool saved = writeNew(folder.filePath(job.library+".xml"),bytes);
        const bool built = saved && tools.capture() &&
            compileXml(tools,bytes,folder.filePath(job.library+".olb"),remaining());
        if (!saved) note("无法写入 Capture Library XML");
        else if (tools.capture() && !built) note("Capture 库生成或引脚回读校验失败，已保留 XML");
        if (!saved || (!sourceOnly && !built))
            for (const auto *part : symbols) failed << part->id;
    }
    if (!models.isEmpty()) {
        if (writeNew(folder.filePath("placement.json"),QJsonDocument(models).toJson()))
            note("STEP 单独导出，请参照 placement.json 在 Allegro 中关联并核对方向");
        else note("无法写入模型定位信息，请人工确认模型位置");
    }
    failed.removeDuplicates();
    const QString guide =
        "WaveTrace · Cadence 导入说明\n\n"
        "本目录按所选内容生成文件。XML、IL 和 SCR 是导入源文件，仅生成它们并不表示已建库。\n"
        "• Capture 打开 File → Import → Library XML，选择导出的 XML，将 OLB 保存到新位置。\n"
        "• Allegro 请将每个封装的 geometry.il 和 package.scr 放到单独的空目录，在该目录用 "
        "Allegro PCB Editor 加载 package.scr。运行前检查脚本。完成后检查 DRA、PSM 和 PAD 文件。\n"
        "• 3D 模型按封装名保存。placement.json 记录位移（毫米）及绕各轴的角度（度）。\n"
        "• 请核对引脚映射、尺寸、丝印、阻焊与钢网开窗。一般开窗采用 1:1，曲线用折线近似。"
        "如有 paste.dxf，需另行导入独立开窗轮廓并在对应钢网层填充。\n\n"
        + warnings.join('\n');
    if (!writeNew(folder.filePath("README.txt"),guide.toUtf8())) note("无法写入导入说明");
    return result();
}
} // namespace EdaCpp
