#include "ipc.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>
#include <QUuid>
#ifdef Q_OS_WIN
#include <windows.h>
#elif defined(Q_OS_MACOS)
#include "ipc_mac.h"
#include <time.h>
#endif

namespace WtCli {
quint32 processId(const QString &id) {
    static const QRegularExpression format(R"(\A([1-9][0-9]{0,9})-[a-f0-9]{32}\z)");
    return format.match(id).captured(1).toUInt();
}

namespace {
constexpr int maxRequest = 1024 * 1024;
constexpr int maxReply = 24 * 1024 * 1024;
constexpr int maxClients = 16;
constexpr int maxLifetime = 5000;
int lifetime(const QJsonObject &request) {
    if (request["cmd"] == "playback" && request["action"] != "status")
        return playbackTimeout;
    if (request["cmd"] != "http")
        return maxLifetime;
    return request["runScripts"].toBool() ? httpScriptTimeout : httpTimeout;
}

qint64 nowMs() {
#ifdef Q_OS_WIN
    return qint64(GetTickCount64());
#elif defined(Q_OS_MACOS)
    return qint64(clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1000000);
#endif
}

QJsonObject failure(const QString &error) {
    return {{"ok", false}, {"error", error}};
}

#ifdef Q_OS_WIN
const QString pipeRoot = QStringLiteral("\\\\.\\pipe\\");

QString prefix() {
    // Scope discovery to this installation. The prefix is not an authenticator.
    const auto scope = QCoreApplication::applicationName().toUtf8() + '\0' +
                       QCoreApplication::applicationDirPath().toCaseFolded().toUtf8();
    return "WaveTrace-cli-v2-" +
           QString::fromLatin1(QCryptographicHash::hash(scope, QCryptographicHash::Sha256).toHex().left(16)) +
           "-";
}

struct Handle {
    HANDLE value;
    ~Handle() {
        if (value && value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
    }
};

bool user(HANDLE process, QByteArray &buffer) {
    Handle token{nullptr};
    if (!OpenProcessToken(process, TOKEN_QUERY, &token.value))
        return false;
    buffer.resize(sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE);
    DWORD bytes;
    return GetTokenInformation(token.value, TokenUser, buffer.data(), DWORD(buffer.size()), &bytes);
}

bool sameInstallation(DWORD pid, const QString &name) {
    DWORD ourSession, session;
    if (!pid || !ProcessIdToSessionId(GetCurrentProcessId(), &ourSession) ||
        !ProcessIdToSessionId(pid, &session) || ourSession != session)
        return false;
    Handle process{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid)};
    if (!process.value || WaitForSingleObject(process.value, 0) != WAIT_TIMEOUT)
        return false;
    wchar_t path[32768];
    DWORD length = DWORD(std::size(path));
    if (!QueryFullProcessImageNameW(process.value, 0, path, &length))
        return false;
    const auto expected = QDir(QCoreApplication::applicationDirPath()).filePath(name);
    const auto actual = QDir::fromNativeSeparators(QString::fromWCharArray(path, int(length)));
    if (expected.compare(actual, Qt::CaseInsensitive))
        return false;
    QByteArray ours, theirs;
    return user(GetCurrentProcess(), ours) && user(process.value, theirs) &&
           EqualSid(reinterpret_cast<const TOKEN_USER *>(ours.constData())->User.Sid,
                    reinterpret_cast<const TOKEN_USER *>(theirs.constData())->User.Sid);
}

bool trustedClient(QLocalSocket *socket) {
    const auto pipe = reinterpret_cast<HANDLE>(socket->socketDescriptor());
    // A local pipe has no remote computer name. Reject network clients and
    // all other errors before interpreting a reported PID as a local PID.
    wchar_t computer[256];
    if (GetNamedPipeClientComputerNameW(pipe, computer, sizeof computer) || GetLastError() != ERROR_PIPE_LOCAL)
        return false;
    ULONG pid = 0;
    return GetNamedPipeClientProcessId(pipe, &pid) && sameInstallation(pid, "WaveTrace-cli.exe");
}

bool connectWindow(const QString &id, QLocalSocket *socket) {
    const auto expected = processId(id);
    if (!expected || !sameInstallation(expected, "WaveTrace.exe"))
        return false;
    const auto path = (pipeRoot + prefix() + id).toStdWString();
    // Open only a local pipe. Authenticate the exact connected instance before
    // writing any bytes: Windows allows multiple servers with the same name.
    Handle pipe{CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr)};
    ULONG actual = 0;
    if (pipe.value == INVALID_HANDLE_VALUE || !GetNamedPipeServerProcessId(pipe.value, &actual) ||
        actual != expected || !sameInstallation(actual, "WaveTrace.exe"))
        return false;
    if (!socket)
        return true;
    if (!socket->setSocketDescriptor(reinterpret_cast<qintptr>(pipe.value)))
        return false;
    pipe.value = nullptr; // QLocalSocket owns it now.
    return true;
}
#endif

QByteArray encode(const QJsonObject &data) {
    return QJsonDocument(data).toJson(QJsonDocument::Compact) + '\n';
}

QJsonDocument decode(const QByteArray &line) {
    if (!line.endsWith('\n') || line.indexOf('\n') != line.size() - 1 || !line.isValidUtf8())
        return {};
    return QJsonDocument::fromJson(line);
}

void acceptRequest(QLocalSocket *socket, const QString &id, const Handler &handler) {
    socket->setReadBufferSize(maxRequest + 1);
    QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
    auto *deadline = new QTimer(socket);
    deadline->setTimerType(Qt::PreciseTimer);
    deadline->setSingleShot(true);
    QObject::connect(deadline, &QTimer::timeout, socket, [socket] {
        socket->abort();
        socket->deleteLater();
    });
    deadline->start(maxLifetime);
    auto receive = [socket, id, handler, deadline] {
        if (socket->bytesAvailable() > maxRequest || socket->property("handled").toBool()) {
            socket->abort();
            return;
        }
        if (!socket->canReadLine())
            return;
        socket->setProperty("handled", true);
        const auto message = decode(socket->readAll()).object();
        const auto expires = message.value("expires").toInteger();
        if (message.value("window") != id || !message.value("request").isObject() ||
            expires <= nowMs()) {
            socket->abort();
            return;
        }
        // Only complete, authenticated HTTP or recording commands may extend the deadline.
        const auto request = message.value("request").toObject();
        if (lifetime(request) > maxLifetime)
            deadline->start(int(qBound(qint64(1), expires - nowMs(), qint64(lifetime(request)))));
        // Each connection carries exactly one request. A late WebView callback
        // must never write to a disconnected socket or to a subsequent request.
        handler(request,
                [peer = QPointer<QLocalSocket>(socket), expires](QJsonObject data) {
                    if (!peer || peer->state() != QLocalSocket::ConnectedState ||
                        peer->property("replied").toBool() || expires <= nowMs())
                        return;
                    peer->setProperty("replied", true);
                    auto line = encode(data);
                    if (line.size() > maxReply)
                        line = encode(failure("命令响应过大，请缩小查询范围"));
                    if (peer->write(line) != line.size())
                        peer->abort();
                    else
                        peer->flush();
                });
    };
    QObject::connect(socket, &QLocalSocket::readyRead, socket, receive);
    if (socket->bytesAvailable())
        receive();
}
} // namespace

Server::Server(QObject *parent) : QObject(parent), listener(new QLocalServer(this)) {}

bool Server::start(Handler handler) {
    if (!handler || listener->isListening())
        return false;
    const auto id = QString::number(QCoreApplication::applicationPid()) + "-" + QUuid::createUuid().toString(QUuid::Id128);
#ifdef Q_OS_WIN
    listener->setSocketOptions(QLocalServer::UserAccessOption);
    const auto endpoint = prefix() + id;
#elif defined(Q_OS_MACOS)
    const auto endpoint = serverPath(id);
#endif
    listener->setMaxPendingConnections(maxClients);
    if (endpoint.isEmpty() || !listener->listen(endpoint))
        return false;
    window = id;
    connect(listener, &QLocalServer::newConnection, this, [this, handler] {
        while (auto *socket = listener->nextPendingConnection()) {
            if (listener->findChildren<QLocalSocket *>(QString(), Qt::FindDirectChildrenOnly).size() >
                    maxClients ||
                !trustedClient(socket)) {
                socket->abort();
                socket->deleteLater();
                continue;
            }
            acceptRequest(socket, window, handler);
        }
    });
    return true;
}

QString Server::id() const {
    return window;
}

#ifdef Q_OS_WIN
QStringList windows() {
    // The kernel removes a pipe when the last handle closes. There is no
    // editable registry of paths or stale on-disk window index to follow.
    QStringList result;
    const auto start = prefix();
    const auto pattern = (pipeRoot + start + "*").toStdWString();
    WIN32_FIND_DATAW data{};
    const auto search = FindFirstFileW(pattern.c_str(), &data);
    if (search == INVALID_HANDLE_VALUE)
        return result;
    do {
        const auto name = QString::fromWCharArray(data.cFileName);
        if (!name.startsWith(start))
            continue;
        const auto id = name.mid(start.size());
        if (connectWindow(id, nullptr))
            result.append(id);
    } while (FindNextFileW(search, &data));
    FindClose(search);
    result.sort();
    return result;
}
#endif

QJsonObject call(const QString &id, const QJsonObject &request, int timeoutMs) {
    if (!processId(id))
        return failure("无效的 WaveTrace 窗口 ID");
    if (timeoutMs <= 0)
        return failure("等待时间必须大于零");
    const qint64 expires = nowMs() + qMin(timeoutMs, lifetime(request));
    const auto remaining = [expires] { return qMax(0, int(expires - nowMs())); };
    const auto line = encode({{"window", id}, {"expires", expires}, {"request", request}});
    if (line.size() > maxRequest)
        return failure("命令请求过大");
    QLocalSocket socket;
    socket.setReadBufferSize(maxReply + 1);
    if (!connectWindow(id, &socket))
        return failure("窗口不可用或身份校验失败，请重新列出窗口");
    if (!remaining())
        return failure("连接窗口超时，命令未发送");
    if (socket.write(line) != line.size())
        return failure("无法发送命令");
    const auto interrupted = [&] {
        return failure(remaining() ? "窗口连接已断开，命令结果未知" : "窗口响应超时，命令结果未知");
    };
    while (socket.bytesToWrite() > 0)
        if (!remaining() || !socket.waitForBytesWritten(remaining()))
            return interrupted();
    while (!socket.canReadLine()) {
        if (socket.bytesAvailable() > maxReply)
            return failure("窗口响应过大");
        if (!remaining() || !socket.waitForReadyRead(remaining()))
            return interrupted();
    }
    if (socket.bytesAvailable() > maxReply)
        return failure("窗口响应过大");
    const auto reply = decode(socket.readAll());
    if (!reply.isObject())
        return failure("窗口响应格式无效");
    return reply.object();
}
} // namespace WtCli
