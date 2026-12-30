#include "ipc_mac.h"
#include "ipc.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocalSocket>

#include <bsm/libbsm.h>
#include <cerrno>
#include <libproc.h>
#include <mach/mach.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace WtCli {
namespace {
bool currentToken(audit_token_t &token) {
    mach_msg_type_number_t count = TASK_AUDIT_TOKEN_COUNT;
    return task_info(mach_task_self(), TASK_AUDIT_TOKEN, reinterpret_cast<task_info_t>(&token), &count)
               == KERN_SUCCESS && count == TASK_AUDIT_TOKEN_COUNT;
}

QString installDirectory() {
    return QDir(QCoreApplication::applicationDirPath()).canonicalPath();
}

// Darwin ignores socket mode bits. Use a short, owner-only directory under the
// sticky system temp directory, independent of the calling shell's TMPDIR.
QString socketDirectory(bool create) {
    audit_token_t ours{};
    const auto install = installDirectory();
    if (install.isEmpty() || !currentToken(ours))
        return {};
    const auto scope = QCoreApplication::applicationName().toUtf8() + '\0' + install.toUtf8() +
                       '\0' + QByteArray::number(audit_token_to_asid(ours));
    const auto tag = QCryptographicHash::hash(scope, QCryptographicHash::Sha256).toHex().left(24);
    const auto dir = QString("/private/tmp/.wtc-%1-%2").arg(geteuid()).arg(QString::fromLatin1(tag));
    const auto name = QFile::encodeName(dir);
    if (create && ::mkdir(name.constData(), 0700) != 0 && errno != EEXIST)
        return {};
    struct stat st{};
    if (::lstat(name.constData(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() ||
        (st.st_mode & 0777) != 0700)
        return {};
    return dir;
}

// A filename or PID alone is not a credential. Authenticate both ends using
// the kernel's peer token and look up the executable for that exact PID version.
bool trustedPeer(QLocalSocket *socket, const QString &executable, quint32 expectedPid = 0) {
    const int fd = int(socket->socketDescriptor());
    audit_token_t ours{}, peer{};
    socklen_t length = sizeof(peer);
    uid_t uid;
    gid_t gid;
    if (fd < 0 || getpeereid(fd, &uid, &gid) != 0 || uid != geteuid() || !currentToken(ours) ||
        getsockopt(fd, SOL_LOCAL, LOCAL_PEERTOKEN, &peer, &length) != 0 || length != sizeof(peer))
        return false;
    const auto pid = audit_token_to_pid(peer);
    if (pid <= 0 || (expectedPid && quint32(pid) != expectedPid) || audit_token_to_euid(peer) != uid ||
        audit_token_to_ruid(peer) != getuid() || audit_token_to_asid(peer) != audit_token_to_asid(ours))
        return false;
    char path[PROC_PIDPATHINFO_MAXSIZE]{};
    if (proc_pidpath_audittoken(&peer, path, sizeof(path)) <= 0)
        return false;
    const auto install = installDirectory();
    if (install.isEmpty())
        return false;
    const QFileInfo expected(QDir(install).filePath(executable));
    return expected.isFile() && expected.isExecutable() && !expected.isSymLink() &&
           QFileInfo(QFile::decodeName(path)).canonicalFilePath() == expected.absoluteFilePath();
}

bool connectPeer(const QString &dir, const QString &id, QLocalSocket &socket) {
    const auto pid = processId(id);
    if (!pid || dir.isEmpty())
        return false;
    const auto path = QDir(dir).filePath(id);
    struct stat st{};
    if (::lstat(QFile::encodeName(path).constData(), &st) != 0 || !S_ISSOCK(st.st_mode) ||
        st.st_uid != geteuid())
        return false;
    socket.connectToServer(path);
    if (socket.state() != QLocalSocket::ConnectedState && !socket.waitForConnected(250))
        return false;
    return trustedPeer(&socket, "WaveTrace", pid);
}
} // namespace

QString serverPath(const QString &id) {
    const auto dir = socketDirectory(true);
    if (dir.isEmpty() || !processId(id))
        return {};
    const auto path = QDir(dir).filePath(id);
    if (QFile::encodeName(path).size() >= qsizetype(sizeof(sockaddr_un::sun_path)))
        return {};
    return path;
}

bool trustedClient(QLocalSocket *socket) {
    return trustedPeer(socket, "WaveTrace-cli");
}

bool connectWindow(const QString &id, QLocalSocket *socket) {
    return socket && connectPeer(socketDirectory(false), id, *socket);
}

QStringList windows() {
    const auto dir = socketDirectory(false);
    if (dir.isEmpty())
        return {};
    QStringList result;
    // Random socket names let a restarted app ignore stale sockets after a
    // crash. Never remove an endpoint or send a request while enumerating.
    const auto ids = QDir(dir).entryList(QDir::System | QDir::NoSymLinks | QDir::NoDotAndDotDot, QDir::Name);
    for (const auto &id : ids) {
        QLocalSocket probe;
        if (connectPeer(dir, id, probe))
            result.append(id);
    }
    return result;
}
} // namespace WtCli
