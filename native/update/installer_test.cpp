#include "installer.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtCore/private/qzipwriter_p.h>
#include <QtEndian>

namespace WaveUpdate {
namespace {
const QString version = QStringLiteral("1.2.3");
const QString root = QStringLiteral("WaveTrace-1.2.3/");

// 用不可执行的测试字节覆盖文件头校验，不依赖本机程序、网络或已安装的 Qt 路径。
QByteArray samplePe(bool dll) {
    QByteArray data(512, '\0');
    data.replace(0, 2, "MZ");
    qToLittleEndian<quint32>(64, data.data() + 60);
    data.replace(64, 2, "PE");
    qToLittleEndian<quint16>(0x8664, data.data() + 68);
    qToLittleEndian<quint16>(dll ? 0x2002 : 0x0002, data.data() + 86);
    qToLittleEndian<quint16>(0x20b, data.data() + 88);
    return data;
}

QByteArray package(const QString &extra = {}, const QString &omit = {}) {
    QByteArray data;
    QBuffer buffer(&data);
    buffer.open(QIODevice::WriteOnly);
    QZipWriter writer(&buffer);
    writer.setCompressionPolicy(QZipWriter::AlwaysCompress);
    writer.addDirectory(root.chopped(1));
    writer.addFile(root + "WaveTrace.exe", samplePe(false));
    for (const auto *name :
         {"WebView2Loader.dll", "Qt6Core.dll", "Qt6Gui.dll", "Qt6Widgets.dll", "Qt6Network.dll",
          "Qt6SerialPort.dll", "Qt6SerialBus.dll", "Qt6Bluetooth.dll", "Qt6Mqtt.dll",
          "plugins/platforms/qwindows.dll", "plugins/tls/qschannelbackend.dll"})
        if (omit != name)
            writer.addFile(root + name, samplePe(true));
    writer.setCompressionPolicy(QZipWriter::NeverCompress);
    writer.addFile(root + "qt.conf", QByteArray("[Paths]\r\nPrefix=.\r\nPlugins=plugins\r\n"));
    writer.addFile(root + "licenses/libstdc++/COPYING", QByteArray("checksum-marker"));
    if (extra == "link")
        writer.addSymLink(root + "link", "../outside");
    else if (!extra.isEmpty())
        writer.addFile(extra, QByteArray("extra"));
    writer.close();
    return writer.status() == QZipWriter::NoError ? data : QByteArray{};
}
} // namespace

bool installerSelfTest(QString &error) {
    auto fail = [&](const QString &why) {
        error = "更新安装自检：" + why;
        return false;
    };
    QTemporaryDir temp;
    if (!temp.isValid())
        return fail(temp.errorString());
    const auto archive = temp.filePath("update.zip");
    const auto target = temp.filePath("并行安装");
    if (!QDir().mkdir(target))
        return fail("创建测试目录");
    QString exe, reason;
    const auto write = [&](const QByteArray &data) {
        QFile out(archive);
        return !data.isEmpty() && out.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
               out.write(data) == data.size() && out.flush();
    };
    const auto rejected = [&](const QByteArray &data) {
        return write(data) && !install(archive, version, target, &exe, &reason) && !reason.isEmpty() &&
               exe.isEmpty() && QDir(target).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
    };
    for (const QString &extra : QStringList{
             "link", "outside.txt", "/" + root + "absolute", root + "../escape", root + "COM1.txt",
             root + "x:stream", root + "trailing.", root + "QT.CONF", root + "qt.conf", root + "invalid.dll"})
        if (!rejected(package(extra)) || QFile::exists(temp.filePath("escape")))
            return fail("未拒绝不安全条目或遗留临时文件：" + extra);
    if (!rejected(package({}, "plugins/platforms/qwindows.dll")))
        return fail("缺少平台插件");
    const auto valid = package();
    auto damaged = valid;
    const auto marker = damaged.indexOf("checksum-marker");
    if (marker < 0)
        return fail("未找到校验测试数据");
    damaged[marker] = 'X';
    if (!rejected(damaged) || !rejected(valid.chopped(7)))
        return fail("损坏或截断的压缩包");
    auto oversized = valid;
    const auto central = oversized.indexOf("PK\001\002");
    if (central < 0 || central + 46 > oversized.size())
        return fail("未找到测试目录记录");
    qToLittleEndian<quint32>(0x70000000, oversized.data() + central + 24);
    if (!rejected(oversized))
        return fail("超大条目");
    if (!write(valid) || install(archive, "../bad", target, &exe, &reason) ||
        install(archive, "1.2.4", target, &exe, &reason))
        return fail("非法版本或版本目录不匹配");
    if (!install(archive, version, target, &exe, &reason))
        return fail("安装有效压缩包失败：" + reason);
    if (exe != QDir(target).filePath(root + "WaveTrace.exe") ||
        !QFile::exists(QDir(target).filePath(root + "licenses/libstdc++/COPYING")))
        return fail("安装层级错误");
    QFile installed(exe);
    if (!installed.open(QIODevice::ReadOnly) || installed.readAll() != samplePe(false))
        return fail("解压内容错误");
    installed.close();
    if (install(archive, version, target, &exe, &reason) || !exe.isEmpty() || !installed.exists())
        return fail("已有版本未隔离");
    return true;
}
} // namespace WaveUpdate
