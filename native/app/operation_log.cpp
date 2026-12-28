#include "operation_log.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QSysInfo>
#include <QTimer>
#include <QUuid>
#include <memory>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace {
constexpr int keepDays = 7;

QString fileName(QDate date) {
    return QStringLiteral("wavetrace-%1.log").arg(date.toString(Qt::ISODate));
}

#ifdef Q_OS_WIN
std::wstring nativePath(const QString &path) {
    return QDir::toNativeSeparators(path).toStdWString();
}

// 运行标记独占打开。进程终止时系统会释放句柄，其他仍在运行的窗口不会被误判。
// 异常路径不调用 Qt、不分配内存、不获取日志锁，只尽力写入 Windows 异常码。
HANDLE marker = INVALID_HANDLE_VALUE;
LPTOP_LEVEL_EXCEPTION_FILTER previousFilter = nullptr;
LONG WINAPI captureException(EXCEPTION_POINTERS *error) {
    if (marker != INVALID_HANDLE_VALUE && error && error->ExceptionRecord) {
        const DWORD code = error->ExceptionRecord->ExceptionCode;
        DWORD written = 0;
        WriteFile(marker, &code, sizeof code, &written, nullptr);
    }
    return previousFilter ? previousFilter(error) : EXCEPTION_CONTINUE_SEARCH;
}

void beginRun(const QDir &dir, const QString &session, QDate today) {
    const QRegularExpression pattern(QStringLiteral(R"(^run-(\d+)-([0-9a-f]{12})\.pending$)"));
    const auto files = dir.entryInfoList({"run-*.pending"}, QDir::Files | QDir::Hidden | QDir::NoSymLinks);
    for (const auto &file : files) {
        const auto match = pattern.match(file.fileName());
        if (!match.hasMatch())
            continue;
        const auto handle = CreateFileW(nativePath(file.filePath()).c_str(), GENERIC_READ | DELETE, 0, nullptr,
                                        OPEN_EXISTING, FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            continue;
        DWORD code = 0, bytes = 0;
        const bool exception = ReadFile(handle, &code, sizeof code, &bytes, nullptr) && bytes == sizeof code;
        if (file.lastModified().date() > today.addDays(-keepDays)) {
            QJsonObject info{{"previousPid", match.captured(1).toLongLong()}, {"previousSession", match.captured(2)}};
            if (exception)
                info["exceptionCode"] = QString("0x%1").arg(code, 8, 16, QChar('0'));
            OperationLog::record(QStringLiteral("上次运行未正常退出"), info);
        }
        CloseHandle(handle);
    }
    const auto name = QString("run-%1-%2.pending").arg(QCoreApplication::applicationPid()).arg(session);
    marker = CreateFileW(nativePath(dir.filePath(name)).c_str(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
                         FILE_ATTRIBUTE_HIDDEN, nullptr);
    if (marker != INVALID_HANDLE_VALUE)
        previousFilter = SetUnhandledExceptionFilter(captureException);
}

void endRun() {
    if (marker == INVALID_HANDLE_VALUE)
        return;
    SetUnhandledExceptionFilter(previousFilter);
    FILE_DISPOSITION_INFO remove{TRUE};
    SetFileInformationByHandle(marker, FileDispositionInfo, &remove, sizeof remove);
    CloseHandle(marker);
    marker = INVALID_HANDLE_VALUE;
}
#endif

bool appendLine(const QString &path, const QByteArray &line) {
    if (QFileInfo(path).isSymLink())
        return false;
#ifdef Q_OS_WIN
    // FILE_APPEND_DATA 由系统定位文件尾。多进程共用当日日志，每个事件只写一次。
    const auto handle = CreateFileW(nativePath(path).c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    const bool ok = WriteFile(handle, line.constData(), DWORD(line.size()), &written, nullptr) &&
                    written == DWORD(line.size());
    CloseHandle(handle);
    return ok;
#else
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Unbuffered) &&
           file.write(line) == line.size();
#endif
}

struct Journal {
    QDir dir;
    // 该键不属于工程或具体版本。不存在时只能提示，不能创建日志或运行标记。
    QSettings preferences{QSettings::defaultFormat(), QSettings::UserScope,
                          QCoreApplication::organizationName(), QStringLiteral("Diagnostics")};
    bool decided = false, enabled = false;
    const QString session = QUuid::createUuid().toString(QUuid::Id128).left(12);
    QDate day;
    QTimer maintenance;
    QString lastEvent;
    QJsonObject lastFields;
    qint64 lastTime = 0;
    int repeats = 0;

    void rotate(QDate today) {
        if (day == today)
            return;
        day = today;
        // 只清理由本模块生成且日期有效的文件，不按目录或文件修改时间批量删除。
        const auto files = dir.entryInfoList({"wavetrace-*.log"}, QDir::Files | QDir::NoSymLinks);
        for (const auto &file : files) {
            const auto date = QDate::fromString(file.fileName().mid(10, 10), Qt::ISODate);
            if (date.isValid() && file.fileName() == fileName(date) && date <= today.addDays(-keepDays))
                QFile::remove(file.filePath());
        }
#ifdef Q_OS_WIN
        // 关闭记录期间也清理超期的异常退出标记，保留仍由其他进程持有的文件。
        const QRegularExpression pending(QStringLiteral(R"(^run-\d+-[0-9a-f]{12}\.pending$)"));
        for (const auto &f : dir.entryInfoList({"run-*.pending"}, QDir::Files | QDir::Hidden | QDir::NoSymLinks))
            if (pending.match(f.fileName()).hasMatch() && f.lastModified().date() <= today.addDays(-keepDays))
                QFile::remove(f.filePath());
        if (marker != INVALID_HANDLE_VALUE) {
            FILETIME now;
            GetSystemTimeAsFileTime(&now);
            SetFileTime(marker, nullptr, nullptr, &now);
        }
#endif
    }

    bool write(const QDateTime &now, const QString &event, const QJsonObject &fields, int count = 1) {
        QJsonObject entry{{"time", now.toOffsetFromUtc(now.offsetFromUtc()).toString(Qt::ISODateWithMs)},
                          {"pid", QCoreApplication::applicationPid()}, {"session", session}, {"event", event}};
        if (!fields.isEmpty())
            entry["data"] = fields;
        if (count > 1)
            entry["count"] = count;
        auto line = QJsonDocument(entry).toJson(QJsonDocument::Compact);
        line.append('\n');
        return appendLine(dir.filePath(fileName(now.date())), line);
    }

    void flushRepeats() {
        if (repeats) {
            write(QDateTime::fromMSecsSinceEpoch(lastTime), lastEvent, lastFields, repeats);
            repeats = 0;
        }
    }

    void stop() {
        enabled = false;
        repeats = 0;
        lastEvent.clear();
        lastFields = {};
#ifdef Q_OS_WIN
        endRun();
#endif
    }

    void sync(bool startup = false) {
        preferences.sync();
        const auto value = preferences.value("enabled").toString();
        decided = value == "true" || value == "false";
        const bool requested = value == "true" && preferences.status() == QSettings::NoError;
        if (requested == enabled)
            return;
        if (!requested)
            return stop();
        if (!QDir().mkpath(dir.absolutePath()))
            return;
        enabled = true;
        OperationLog::record(startup ? QStringLiteral("程序启动") : QStringLiteral("开始记录操作"),
                             {{"version", QCoreApplication::applicationVersion()}, {"qt", qVersion()},
                              {"os", QSysInfo::prettyProductName()},
                              {"cli", QCoreApplication::instance()->property("cliSession").toBool()}});
        if (lastEvent.isEmpty())
            return stop();
#ifdef Q_OS_WIN
        beginRun(dir, session, day);
#endif
    }

    void tick() {
        sync();
        flushRepeats();
        rotate(QDate::currentDate());
    }
};

std::unique_ptr<Journal> journal;
} // namespace

namespace OperationLog {
void start(const QString &path) {
    if (journal || path.isEmpty())
        return;
    journal = std::make_unique<Journal>();
    journal->dir = QDir(path);
    journal->preferences.setFallbacksEnabled(false);
    journal->rotate(QDate::currentDate());
    journal->sync(true);
    QObject::connect(&journal->maintenance, &QTimer::timeout, &journal->maintenance, [] { journal->tick(); });
    journal->maintenance.start(1000);
}

bool needsChoice() {
    return journal && !journal->decided && !QCoreApplication::instance()->property("cliSession").toBool();
}

bool enabled() {
    return journal && journal->enabled;
}

bool setEnabled(bool value) {
    if (!journal || QCoreApplication::instance()->property("cliSession").toBool())
        return false;
    if (!value)
        journal->stop();
    journal->preferences.setValue("enabled", value);
    journal->sync();
    if (value && !journal->enabled) {
        // 开启失败时保持关闭，避免目录恢复可写后在后台意外启动记录。
        journal->preferences.setValue("enabled", false);
        journal->preferences.sync();
        return false;
    }
    return journal->preferences.status() == QSettings::NoError && journal->enabled == value;
}

bool available() {
    if (!journal || !journal->dir.exists())
        return false;
    const auto today = QDate::currentDate();
    for (int i = 0; i < keepDays; ++i) {
        const QFileInfo file(journal->dir.filePath(fileName(today.addDays(-i))));
        if (file.isFile() && !file.isSymLink() && file.isReadable() && file.size() > 0)
            return true;
    }
    return false;
}

void record(const QString &event, const QJsonObject &fields) {
    if (!enabled())
        return;
    auto &log = *journal;
    const auto now = QDateTime::currentDateTime();
    const auto ms = now.toMSecsSinceEpoch();
    // 自动发送等重复操作保留首条并归并同一秒的后续次数，不缓存尚未写出的首条操作。
    if (log.lastEvent == event && log.lastFields == fields && ms / 1000 == log.lastTime / 1000 &&
        log.day == now.date()) {
        ++log.repeats;
        return;
    }
    log.flushRepeats();
    log.rotate(now.date());
    if (log.write(now, event, fields)) {
        log.lastEvent = event;
        log.lastFields = fields;
        log.lastTime = ms;
    }
}

void finish() {
    if (!journal)
        return;
    if (journal->enabled) {
        journal->sync();
        record(QStringLiteral("程序正常退出"));
    }
    journal->stop();
    journal.reset();
}

QString directory() {
    return journal && journal->dir.exists() ? journal->dir.absolutePath() : QString();
}

bool exportTo(const QString &path) {
    if (!available() || path.isEmpty())
        return false;
    journal->tick();
    const QFileInfo target(path);
    if (target.isSymLink() || target.absoluteDir().canonicalPath().compare(journal->dir.canonicalPath(),
                                                                          Qt::CaseInsensitive) == 0)
        return false;
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly))
        return false;
    for (int days = keepDays - 1; days >= 0; --days) {
        QFile in(journal->dir.filePath(fileName(journal->day.addDays(-days))));
        if (!in.exists() || QFileInfo(in).isSymLink())
            continue;
        if (!in.open(QIODevice::ReadOnly))
            return false;
        // 只取导出开始时的长度，其他窗口仍可正常写入。
        for (qint64 left = in.size(); left > 0;) {
            const auto chunk = in.read(qMin<qint64>(left, 65536));
            if (chunk.isEmpty() || out.write(chunk) != chunk.size())
                return false;
            left -= chunk.size();
        }
    }
    return out.size() > 0 && out.commit();
}
} // namespace OperationLog
