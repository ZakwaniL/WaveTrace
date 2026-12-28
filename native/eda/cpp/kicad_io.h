#pragma once

#include "types.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSaveFile>

namespace EdaCpp::KiCad {

inline QString quoted(QString s) {
    s.replace('\\', "\\\\").replace('"', "\\\"").replace('\n', "\\n").replace('\r', "\\r").replace('\t', "\\t");
    static const QRegularExpression controls(R"([\x00-\x1F\x7F])");
    return '"' + s.replace(controls, " ") + '"';
}

inline bool validName(const QString &name) {
    static const QRegularExpression disallowed(
        R"rx([<>:"/\\|?*\x00-\x1F\x7F]|\A(?:CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9])(?:\.|$))rx",
        QRegularExpression::CaseInsensitiveOption);
    return !name.isEmpty() && name.size() <= 200 && name.trimmed() == name &&
        !name.startsWith('.') && !name.endsWith('.') && !disallowed.match(name).hasMatch();
}

inline QString modelRef(const Job &job, const QString &file) {
    return "${KIPRJMOD}/" + job.library + ".3dshapes/" + file;
}

inline QJsonObject failure(const QString &msg) {
    return {{"ok", false}, {"success", 0}, {"message", msg}};
}

inline QJsonObject report(int n, const QString &message, const QStringList &warnings, const QStringList &failed = {}) {
    return {{"ok", n > 0}, {"success", n}, {"message", message},
            {"warnings", QJsonArray::fromStringList(warnings.mid(0, 25))},
            {"failed", QJsonArray::fromStringList(failed)}};
}

// The caller always creates a new task directory. Never write to an existing library.
inline bool save(const QString &path, const QByteArray &data) {
    const QFileInfo info(path);
    const QFileInfo folder(info.absolutePath());
    if (info.exists() || info.isSymLink() || data.isEmpty() || folder.isSymLink() ||
        folder.isJunction() || !QDir().mkpath(info.absolutePath()))
        return false;
    QSaveFile out(path);
    return out.open(QIODevice::WriteOnly) && out.write(data) == data.size() && out.commit();
}

inline QByteArray libraryHeader(int version = 20211014) {
    return "(kicad_symbol_lib (version " + QByteArray::number(version) + ") (generator WaveTrace)\n";
}
} // namespace EdaCpp::KiCad
