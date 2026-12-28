#include "append.h"
#include "kicad_io.h"

#include <QDirIterator>
#include <QLockFile>
#include <QMap>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <algorithm>
#include <utility>

namespace EdaCpp {
namespace {
constexpr qint64 maxFile = 256LL * 1024 * 1024;
constexpr qint64 maxTotal = maxFile * 4;

bool link(const QFileInfo &f) { return f.isSymLink() || f.isJunction(); }

bool directory(const QString &path) {
    const QFileInfo info(path);
    return info.isAbsolute() && info.isDir() && !link(info) && !info.canonicalFilePath().isEmpty();
}

bool exists(const QString &path, bool folder = false) {
    const QFileInfo info(path);
    if (link(info) || (info.exists() && !(folder ? info.isDir() : info.isFile())))
        throw QString("追加目标类型错误或为链接 " + info.fileName());
    return info.exists();
}

// Group only companions with a matching format, directory and base name.
// Merely having two files in the same directory is not enough to pair them.
QJsonObject describe(const QDir &dir, const QString &format, const QString &name,
                     const QString &relative) {
    if (!directory(dir.path()) || dir.canonicalPath().compare(dir.path(), Qt::CaseInsensitive) != 0)
        throw QString("目标目录已改变或不可用");
    if (!Append::validLibrary(name)) throw QString("已有库名称含不支持的字符，或超过 64 字");
    const bool ad = format == "altium";
    if (ad && !hasAltium) throw QString::fromUtf8(altiumUnavailable);
    const auto base = dir.filePath(name);
    const auto sym = base + (ad ? ".SchLib" : ".kicad_sym");
    const auto pcb = base + (ad ? ".PcbLib" : ".pretty");
    const bool symbol = exists(sym);
    const bool footprint = exists(pcb, !ad);
    const bool model = ad ? footprint && Append::embeddedModels(pcb) : exists(base + ".3dshapes", true);
    if (!symbol && !footprint && !model) throw QString("未找到同名元件库");
    return {{"format", format}, {"library", name}, {"path", dir.path()}, {"relative", relative},
            {"symbol", symbol}, {"footprint", footprint}, {"model", model}};
}

bool reserved(const QString &name) {
    return name.startsWith("WaveTrace-backup-", Qt::CaseInsensitive) ||
           name.startsWith(".wt-append-", Qt::CaseInsensitive);
}

bool kiDirectory(const QString &extension) {
    return extension == "pretty" || extension == "3dshapes";
}

QJsonArray discover(const QString &folder) {
    using Key = std::pair<QString, QString>; // format, case-folded name
    static const QString narrow = "该目录中的文件或库太多，请选择更具体的库目录";
    if (!directory(folder) || !QFileInfo(folder).isReadable() || QDir(folder).isRoot() ||
        reserved(QFileInfo(folder).fileName()))
        throw QString("请选择可读取的元件库目录，不可选择根目录、链接或备份目录");
    const QFileInfo picked(QDir(folder).canonicalPath());
    if (kiDirectory(picked.suffix().toLower())) {
        const auto parent = picked.dir();
        if (reserved(parent.dirName())) throw QString("请在原库目录中追加，备份目录只供恢复");
        return {describe(parent, "kicad", picked.completeBaseName(), ".")};
    }

    const QDir base(picked.absoluteFilePath());
    QList<QDir> pending{base};
    QJsonArray choices;
    QString problem;
    int examined = 0;
    // Inspect the selected folder plus one level of library folders (including
    // WaveTrace's <library>-<date>-<time> layout). Never descend into backups,
    // model trees, footprint folders, junctions, or arbitrary nested trees.
    for (int index = 0; index < pending.size(); ++index) {
        const auto dir = pending.at(index);
        if (!directory(dir.path())) continue;
        const auto relative = index == 0 ? QStringLiteral(".") : base.relativeFilePath(dir.path());
        QMap<Key, QString> groups;
        QDirIterator it(dir.path(), QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
        while (it.hasNext()) {
            const auto entry = it.nextFileInfo();
            if (++examined > 20000) throw narrow;
            if (link(entry) || !entry.isReadable() || reserved(entry.fileName())) continue;
            const auto ext = entry.suffix().toLower();
            QString format;
            if (entry.isDir()) {
                if (kiDirectory(ext)) format = "kicad";
                else {
                    if (index == 0) {
                        if (pending.size() >= 512) throw narrow;
                        pending.append(QDir(entry.absoluteFilePath()));
                    }
                    continue;
                }
            } else if (ext == "kicad_sym") format = "kicad";
            else if (ext == "schlib" || ext == "pcblib") format = "altium";
            else continue;
            const auto name = entry.completeBaseName();
            groups.insert({format, name.toCaseFolded()}, name);
            if (groups.size() + choices.size() > 256) throw narrow;
        }
        for (auto it = groups.cbegin(); it != groups.cend(); ++it) {
            try {
                choices.append(describe(dir, it.key().first, it.value(), relative));
            } catch (const QString &why) {
                if (problem.isEmpty()) problem = it.value() + " · " + why;
            }
        }
    }
    if (choices.isEmpty()) throw problem.isEmpty() ?
        QString("未识别到 KiCad 或 Altium 元件库，请选择已有库所在目录") : problem;
    return choices;
}

bool equalFiles(const QString &a, const QString &b) {
    QFile left(a), right(b);
    if (!left.open(QIODevice::ReadOnly) || !right.open(QIODevice::ReadOnly) ||
        left.size() != right.size() || left.size() > maxFile) return false;
    for (auto remaining = left.size(); remaining > 0;) {
        const auto size = qMin<qint64>(remaining, 65536);
        const auto bytes = left.read(size);
        if (bytes.size() != size || bytes != right.read(size)) return false;
        remaining -= size;
    }
    return true;
}

bool copyContents(const QString &from, QFileDevice &file) {
    QFile reader(from);
    if (!reader.open(QIODevice::ReadOnly)) return false;
    for (auto remaining = reader.size(); remaining > 0;) {
        const auto size = qMin<qint64>(remaining, 65536);
        const auto data = reader.read(size);
        if (data.size() != size || file.write(data) != size) return false;
        remaining -= size;
    }
    return file.flush();
}

bool replaceFile(const QString &from, const QString &dest) {
    QSaveFile file(dest);
    file.setDirectWriteFallback(false);
    return file.open(QIODevice::WriteOnly) && copyContents(from, file) && file.commit();
}

// A new KiCad footprint or model belongs inside its existing companion directory.
// Stage on that volume so the final rename never has to copy across drives.
bool publishNew(const QString &from, const QString &dest) {
    QTemporaryFile file(QFileInfo(dest).dir().filePath(".wt-new-XXXXXX"));
    if (!file.open() || !copyContents(from, file)) return false;
    file.close();
    if (!equalFiles(from, file.fileName()) || !file.rename(dest)) return false;
    file.setAutoRemove(false);
    return true;
}

struct Change {
    QString name, source, target, original;
};

// Keep the original files in temporary storage until all writes succeed. New
// files are published first, followed by footprints and finally symbols.
class Transaction {
    const Job &job;
    const QDir dir;
    QTemporaryDir work;
    QList<Change> files;
    qint64 total = 0;

    void checkSize(const QFileInfo &file) {
        if (!file.isFile() || link(file) || file.size() <= 0 || file.size() > maxFile ||
            (total += file.size()) > maxTotal)
            throw QString("追加文件为空、为链接或超出大小限制 " + file.fileName());
    }

    void addNew(const QString &name) {
        const auto source = QDir(job.output).filePath(name);
        const auto target = dir.filePath(name);
        checkSize(QFileInfo(source));
        if (exists(target)) {
            if (!equalFiles(source, target)) throw QString("已有同名文件，内容冲突 " + name);
            return;
        }
        files.append(Change{name, source, target, {}});
    }

    void addFolder(const QString &suffix, const QString &ext) {
        const auto folder = job.library + suffix;
        if (!exists(dir.filePath(folder), true))
            throw QString("未找到原库目录，请重新选择 " + folder);
        const QDir source(QDir(job.output).filePath(folder));
        const bool optional = suffix == ".3dshapes" && (job.symbol || job.footprint);
        if (!exists(source.path(), true)) {
            if (optional) return;
            throw QString("未生成所选目录 " + folder);
        }
        const auto list = source.entryInfoList({"*" + ext}, QDir::Files | QDir::Hidden | QDir::System);
        if (list.size() > 1000 || (list.isEmpty() && !optional))
            throw QString("待追加文件数量异常 " + folder);
        for (const auto &f : list) {
            if (!KiCad::validName(f.fileName())) throw QString("无效的元件文件名");
            addNew(folder + "/" + f.fileName());
        }
    }

    void addLibrary(const QString &suffix) {
        const auto name = job.library + suffix;
        const auto source = QDir(job.output).filePath(name);
        // Keep the spelling on disk, including the extension's original case.
        const auto matches = dir.entryInfoList({name}, QDir::Files | QDir::Hidden | QDir::System);
        if (matches.size() != 1 || !exists(matches.first().absoluteFilePath()))
            throw QString("原库文件已改变，请重新选择 " + name);
        const auto target = matches.first().absoluteFilePath();
        checkSize(QFileInfo(source));
        checkSize(QFileInfo(target));
        const auto original = work.filePath(name);
        if (!QFile::copy(target, original) || !equalFiles(original, target))
            throw QString("备份失败，请关闭占用元件库的程序，检查权限和可用空间");
        const auto local = work.filePath("merged-" + name);
        const bool changed = suffix == ".kicad_sym" ? Append::symbols(original, source, local)
                                                     : Append::altium(original, source, local);
        if (changed) {
            files.append(Change{name, local, target, original});
        }
    }

    void prepare(bool ad) {
        if (!work.isValid()) throw QString("无法创建本地追加暂存区");
        const auto base = dir.filePath(job.library);
        if (ad) {
            const bool sch = exists(base + ".SchLib");
            const bool pcb = exists(base + ".PcbLib");
            if (!sch && !pcb) throw QString("没有找到所选的 Altium 库");
            if (!job.merge) throw QString("追加 Altium 库需要启用合并导出");
            if (job.footprint) addLibrary(".PcbLib");
            if (job.symbol) addLibrary(".SchLib");
        } else {
            const bool symbols = exists(base + ".kicad_sym");
            const bool footprints = exists(base + ".pretty", true);
            const bool models = exists(base + ".3dshapes", true);
            if (!symbols && !footprints && !models) throw QString("没有找到所选的 KiCad 库");
            if (job.model) addFolder(".3dshapes", ".step");
            if (job.footprint) addFolder(".pretty", ".kicad_mod");
            if (job.symbol) addLibrary(".kicad_sym");
        }
    }

public:
    Transaction(const Job &staged, const QString &root)
        : job(staged), dir(root), work(QDir::temp().filePath("WaveTrace-append-XXXXXX")) {}

    QJsonObject run(bool ad) {
        prepare(ad);
        if (files.isEmpty())
            return {{"ok", true}, {"message", "所选内容已在库中，未重复写入"}, {"files", 0}};

        qsizetype committed = 0;
        try {
            for (const auto &f : std::as_const(files)) {
                const auto parent = QFileInfo(f.target).absolutePath();
                if (!exists(parent, true)) throw QString("原库目录已改变，请重新选择 " + parent);
                const bool prior = exists(f.target);
                if (f.original.isEmpty()) {
                    if (prior || !publishNew(f.source, f.target))
                        throw QString("无法新建，目标已存在或被占用 " + f.name);
                } else {
                    if (!prior || !equalFiles(f.original, f.target))
                        throw QString("追加期间原库发生变化，请重试 " + f.name);
                    if (!replaceFile(f.source, f.target))
                        throw QString("无法原子替换，请关闭占用元件库的程序 " + f.name);
                }
                ++committed;
            }
        } catch (const QString &problem) {
            bool restored = true;
            while (committed > 0) {
                const auto &f = files.at(--committed);
                if (f.original.isEmpty()) {
                    restored &= !link(QFileInfo(f.target)) && equalFiles(f.source, f.target) &&
                                QFile::remove(f.target);
                } else {
                    restored &= !link(QFileInfo(f.target)) && equalFiles(f.source, f.target) &&
                                replaceFile(f.original, f.target);
                }
            }
            if (restored) return KiCad::failure(problem + "。原库保持不变");
            work.setAutoRemove(false);
            return {{"ok", false}, {"message", problem + "。部分改动未能回滚，请查看详情并核对原库"},
                    {"backup", QDir::toNativeSeparators(work.path())}};
        }
        return {{"ok", true}, {"message", QString("已追加到原库 %1，更新 %2 个文件").arg(job.library).arg(files.size())},
                {"files", files.size()}};
    }
};
} // namespace

bool Append::validLibrary(const QString &name) {
    static const QRegularExpression allowed(R"(\A[\p{L}\p{N} _.-]{1,64}\z)");
    return allowed.match(name).hasMatch() && KiCad::validName(name);
}

QJsonObject discoverAppendLibraries(const QString &directory) {
    try {
        const auto candidates = discover(directory);
        QJsonObject result;
        if (candidates.size() == 1) result = candidates.first().toObject();
        result["ok"] = true;
        result["candidates"] = candidates;
        result["index"] = candidates.size() == 1 ? 0 : -1;
        return result;
    } catch (const QString &problem) {
        return KiCad::failure(problem);
    } catch (const std::exception &) {
        return KiCad::failure("目录扫描失败，请选择更具体的库目录");
    }
}

QJsonObject appendLibrary(const Job &staged, const QString &format, const QString &targetDir,
                          const QJsonObject &expected) {
    if (!hasAltium && format == "altium") return KiCad::failure(altiumUnavailable);
    if ((format != "kicad" && format != "altium") || !KiCad::validName(staged.library) ||
        !directory(targetDir) || !directory(staged.output) ||
        QFileInfo(targetDir).canonicalFilePath().compare(QFileInfo(staged.output).canonicalFilePath(),
                                                        Qt::CaseInsensitive) == 0)
        return KiCad::failure("追加格式、库名或目标目录无效");
    QLockFile lock(QDir(targetDir).filePath(".wavetrace-append.lock"));
    if (!lock.tryLock(0)) return KiCad::failure("目录不可写或正在追加，请稍后重试");
    try {
        if (!expected.isEmpty() && expected != describe(QDir(targetDir), format, staged.library,
                                                        expected["relative"].toString()))
            return KiCad::failure("已有库的内容类型发生变化，请重新选择目录");
        return Transaction(staged, targetDir).run(format == "altium");
    } catch (const QString &message) {
        return KiCad::failure(message);
    } catch (const std::exception &) {
        return KiCad::failure("追加时系统资源不足，请分批处理");
    }
}
} // namespace EdaCpp
