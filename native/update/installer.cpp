#include "installer.h"
#include "protocol/checksum.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QtCore/private/qzipreader_p.h>
#include <QtEndian>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace WaveUpdate {
namespace {
constexpr qint64 MiB = 1024 * 1024;

quint16 u16(const QByteArray &b, qsizetype pos) {
    return qFromLittleEndian<quint16>(b.constData() + pos);
}
quint32 u32(const QByteArray &b, qsizetype pos) {
    return qFromLittleEndian<quint32>(b.constData() + pos);
}

// 发布包的文件名均为 ASCII。排除盘符、反斜线、数据流、短文件名别名及 Windows 保留名。
bool validPath(const QString &name) {
    static const QRegularExpression part(R"(\A[a-zA-Z0-9_][a-zA-Z0-9_.+() -]*\z)");
    static const QRegularExpression device(R"(\A(?:CON|PRN|AUX|NUL|COM[0-9]|LPT[0-9]) *(?:\.|\z))",
                                           QRegularExpression::CaseInsensitiveOption);
    const auto parts = name.split('/');
    if (parts.size() > 16)
        return false;
    for (const auto &p : parts)
        if (!part.match(p).hasMatch() || p.endsWith('.') || p.endsWith(' ') || device.match(p).hasMatch())
            return false;
    return true;
}

// Qt 可能先清理 ZIP 路径。先检查未经处理的中央目录，限制内存开销并核对本地文件头。
// 仅接受单卷、非 ZIP64、未加密的普通文件和目录，压缩方式限定为存储或 Deflate。
struct Entry {
    QString path;
    quint32 size, crc;
};

bool inspect(QFile &zip, const QString &root, QList<Entry> &entries) {
    const auto length = zip.size();
    if (length < 22 || length > 512 * MiB || !zip.seek(qMax<qint64>(0, length - 65557)))
        return false;
    const auto tail = zip.readAll();
    const auto end = tail.lastIndexOf("PK\005\006");
    if (end < 0 || end + 22 > tail.size() || end + 22 + u16(tail, end + 20) != tail.size() ||
        u32(tail, end + 4) != 0)
        return false;
    const int count = u16(tail, end + 10);
    const qint64 start = u32(tail, end + 16), bytes = u32(tail, end + 12);
    if (!count || count > 4096 || count != u16(tail, end + 8) || bytes > 4 * MiB ||
        start + bytes != length - tail.size() + end || !zip.seek(start))
        return false;
    const auto index = zip.read(bytes);
    if (index.size() != bytes)
        return false;
    qsizetype pos = 0;
    qint64 total = 0;
    QSet<QString> seen;
    for (int i = 0; i < count; ++i) {
        if (pos + 46 > bytes || u32(index, pos) != 0x02014b50 || u16(index, pos + 34))
            return false;
        const int flags = u16(index, pos + 8), method = u16(index, pos + 10);
        const auto crc = u32(index, pos + 16), packed = u32(index, pos + 20), size = u32(index, pos + 24);
        const auto attributes = u32(index, pos + 38);
        const int type = (attributes >> 16) & 0170000;
        const int n = u16(index, pos + 28);
        const qint64 offset = u32(index, pos + 42);
        if ((flags & ~0x080e) || (method != 0 && method != 8) || (!method && size != packed) ||
            (type && type != 0100000 && type != 0040000) || (attributes & 0x400) || size > 256 * MiB ||
            packed > 256 * MiB || (total += size) > 1024 * MiB || n < 1 || n > 240 || pos + 46 + n > bytes)
            return false;
        const auto raw = index.mid(pos + 46, n);
        auto name = QString::fromLatin1(raw);
        if (name.endsWith('/'))
            name.chop(1);
        const auto key = name.toLower();
        if ((name != root && !name.startsWith(root + '/')) || !validPath(name) || seen.contains(key))
            return false;
        seen.insert(key);
        if (offset + 30 + n + packed > start || !zip.seek(offset))
            return false;
        const auto header = zip.read(30);
        if (header.size() != 30 || u32(header, 0) != 0x04034b50 || u16(header, 6) != flags ||
            u16(header, 8) != method || u16(header, 26) != n || zip.read(n) != raw ||
            offset + 30 + n + u16(header, 28) + packed > start)
            return false;
        if (!(flags & 8) && (u32(header, 14) != crc || u32(header, 18) != packed || u32(header, 22) != size))
            return false;
        entries.append({name, size, crc});
        pos += 46 + n + u16(index, pos + 30) + u16(index, pos + 32);
    }
    return pos == bytes && zip.seek(0);
}

// 仅读取文件头，不加载或执行安装包中的程序和 DLL。
bool isPe64(const QByteArray &data, bool dll) {
    if (data.size() < 64 || !data.startsWith("MZ"))
        return false;
    const qint64 pe = u32(data, 60);
    return pe >= 64 && pe + 26 <= data.size() && u32(data, pe) == 0x4550 && u16(data, pe + 4) == 0x8664 &&
           u16(data, pe + 24) == 0x20b && (u16(data, pe + 22) & 0x2002) == (dll ? 0x2002 : 0x0002);
}

quint32 crc32(const QByteArray &data) {
    static const wt_crc_spec spec{"CRC-32/ISO-HDLC", 32, 0x04c11db7, 0xffffffff, 0xffffffff, 1, 1, 0, 0};
    return quint32(wt_crc(data.constData(), size_t(data.size()), &spec));
}
} // namespace

bool install(const QString &zipPath, const QString &version, const QString &parentDir, QString *exePath,
             QString *error) {
    if (exePath)
        exePath->clear();
    if (error)
        error->clear();
    auto fail = [error](const QString &why) {
        if (error)
            *error = why;
        return false;
    };
    static const QRegularExpression release(R"(\A(?:0|[1-9][0-9]{0,8})(?:\.(?:0|[1-9][0-9]{0,8})){2}\z)");
    if (!release.match(version).hasMatch())
        return fail("版本号无效。");
    const QString root = "WaveTrace-" + version;
    const QDir parent(parentDir);
    if (parentDir.isEmpty() || !parent.exists())
        return fail("请选择已存在的安装目录。");
    const auto destination = parent.absoluteFilePath(root);
    if (QFileInfo::exists(destination))
        return fail("版本目录已存在，请选择其他位置。");
    QFile zip(zipPath);
    QList<Entry> entries;
    if (!zip.open(QIODevice::ReadOnly) || !inspect(zip, root, entries))
        return fail("更新包格式、文件路径或大小不符合要求。");
    QZipReader archive(&zip);
    const auto files = archive.fileInfoList();
    if (archive.status() != QZipReader::NoError || files.size() != entries.size())
        return fail("无法读取更新包目录。");

    QTemporaryDir pending(parent.absoluteFilePath(".WaveTrace-XXXXXX"));
    if (!pending.isValid())
        return fail("无法在所选目录创建临时文件夹，请检查写入权限。");
    QSet<QString> required{"WaveTrace.exe",
                           "WebView2Loader.dll",
                           "Qt6Core.dll",
                           "Qt6Gui.dll",
                           "Qt6Widgets.dll",
                           "Qt6Network.dll",
                           "Qt6SerialPort.dll",
                           "Qt6SerialBus.dll",
                           "Qt6Bluetooth.dll",
                           "Qt6Mqtt.dll",
                           "plugins/platforms/qwindows.dll",
                           "plugins/tls/qschannelbackend.dll",
                           "qt.conf"};
    for (qsizetype i = 0; i < files.size(); ++i) {
        const auto &file = files.at(i);
        const auto &entry = entries.at(i);
        if (file.isSymLink || file.isFile == file.isDir || file.size != entry.size || file.crc != entry.crc ||
            (file.filePath != entry.path && !(file.isDir && file.filePath == entry.path + '/')))
            return fail("更新包包含不支持的文件类型或不一致的记录。");
        if (file.isDir && !file.size)
            continue;
        if (!file.isFile || !file.size || entry.path == root)
            return fail("更新包包含空文件或错误目录。");
        const auto path = entry.path.mid(root.size() + 1);
        const auto data = archive.fileData(file.filePath);
        if (archive.status() != QZipReader::NoError || data.size() != file.size || crc32(data) != file.crc)
            return fail("解压或校验文件失败：" + path);
        const bool dll = path.endsWith(".dll", Qt::CaseInsensitive);
        if ((dll || path == "WaveTrace.exe") && !isPe64(data, dll))
            return fail("更新包缺少有效的 Windows x64 文件：" + path);
        if (path == "qt.conf" && data.simplified() != "[Paths] Prefix=. Plugins=plugins")
            return fail("Qt 插件路径配置不正确。");
        QFile target(pending.filePath(path));
        if (!QDir().mkpath(QFileInfo(target).absolutePath()) ||
            !target.open(QIODevice::WriteOnly | QIODevice::NewOnly) || target.write(data) != data.size() ||
            !target.flush())
            return fail("无法写入文件，请检查磁盘空间和权限：" + path);
        required.remove(path);
    }
    if (!required.isEmpty())
        return fail("更新包缺少必要文件：" + *required.cbegin());
    // 暂存目录位于目标目录的同一父目录下。最后一步不允许覆盖并发创建的同名目录。
#ifdef Q_OS_WIN
    if (!MoveFileW(QDir::toNativeSeparators(pending.path()).toStdWString().c_str(),
                   QDir::toNativeSeparators(destination).toStdWString().c_str()))
#else
    if (!QDir().rename(pending.path(), destination))
#endif
        return fail("无法完成安装，版本目录可能已存在或没有写入权限。");
    pending.setAutoRemove(false);
    if (exePath)
        *exePath = QDir(destination).filePath("WaveTrace.exe");
    return true;
}
} // namespace WaveUpdate
