#if defined(_WIN32) && (!defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00)
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include "mqtt_broker.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFuture>
#include <QJsonArray>
#include <QMap>
#include <QNetworkInterface>
#include <QPasswordDigestor>
#include <QProcess>
#include <QPromise>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimer>
#ifdef Q_OS_WIN
#include <windows.h>
#elif defined(Q_OS_MACOS)
#include <QSocketNotifier>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {
const QString local = QStringLiteral("127.0.0.1");

QStringList addresses() {
    QStringList list{local};
    for (const auto &net : QNetworkInterface::allInterfaces()) {
        if (!net.flags().testFlag(QNetworkInterface::IsUp) ||
            !net.flags().testFlag(QNetworkInterface::IsRunning)) continue;
        for (const auto &entry : net.addressEntries()) {
            const auto ip = entry.ip();
            if (ip.protocol() == QAbstractSocket::IPv4Protocol && ip.isGlobal() &&
                !list.contains(ip.toString())) list.append(ip.toString());
        }
    }
    return list;
}

QString programPath() {
    QStringList locations{QCoreApplication::applicationDirPath()};
#ifdef WAVETRACE_MQTT_BIN
    locations.append(QString::fromUtf8(WAVETRACE_MQTT_BIN));
#endif
    for (const auto &dir : locations) {
        if (!QDir::isAbsolutePath(dir)) continue;
#ifdef Q_OS_WIN
        const QFileInfo exe(QDir(dir).filePath("mosquitto.exe"));
#else
        const QFileInfo exe(QDir(dir).filePath("mosquitto"));
#endif
        if (exe.isFile() && exe.isExecutable() && !exe.isSymLink()) return exe.absoluteFilePath();
    }
    return {};
}

bool save(const QString &path, const QByteArray &data) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly, QFileDevice::ReadOwner | QFileDevice::WriteOwner) &&
           file.write(data) == data.size() && file.flush();
}

// Mosquitto 2.1 password_file ($7$). Only the salted verifier goes to disk.
QByteArray verifier(const QByteArray &secret) {
    constexpr int iterations = 20000;
    quint32 random[16];
    QRandomGenerator::system()->fillRange(random);
    const QByteArray salt(reinterpret_cast<const char *>(random), sizeof random);
    const auto hash = QPasswordDigestor::deriveKeyPbkdf2(QCryptographicHash::Sha512, secret, salt, iterations, 64);
    if (hash.size() != 64) return {};
    return "$7$" + QByteArray::number(iterations) + '$' + salt.toBase64() + '$' + hash.toBase64();
}

#ifdef Q_OS_WIN
// Assign the child at creation, so even an abrupt exit before QProcess::started
// cannot orphan a listening server. The job handle is not inheritable.
class BrokerJob {
    HANDLE job = nullptr;
    QByteArray storage;
    STARTUPINFOEXW startup{};
public:
    ~BrokerJob() {
        if (startup.lpAttributeList) DeleteProcThreadAttributeList(startup.lpAttributeList);
        if (job) CloseHandle(job);
    }
    bool prepare(QProcess &process) {
        job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
        info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof info))
            return false;
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        storage.resize(qsizetype(size));
        auto *attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        if (!size || !InitializeProcThreadAttributeList(attrs, 1, 0, &size)) return false;
        startup.lpAttributeList = attrs;
        if (!UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &job,
                                       sizeof job, nullptr, nullptr)) return false;
        process.setCreateProcessArgumentsModifier([this](QProcess::CreateProcessArguments *args) {
            startup.StartupInfo = *args->startupInfo;
            startup.StartupInfo.cb = sizeof startup;
            args->startupInfo = &startup.StartupInfo;
            args->flags |= CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT;
        });
        return true;
    }
};
#endif
} // namespace

#ifdef Q_OS_MACOS
// The parent keeps the worker's stdin open. EOF is delivered even if the GUI
// crashes or is force-quit. Only the bundled broker and fixed config are run.
int MqttBroker::runWorker() {
    const auto program = programPath();
    const QDir dir = QDir::current();
    const QFileInfo config(dir.filePath("broker.conf"));
    struct stat info{};
    if (program.isEmpty() || fstat(STDIN_FILENO, &info) != 0 ||
        (!S_ISFIFO(info.st_mode) && !S_ISSOCK(info.st_mode)) ||
        !dir.dirName().startsWith("WaveTrace-mqtt-") || dir.isRoot() ||
        QFileInfo(dir.absolutePath()).dir().canonicalPath() != QDir::temp().canonicalPath() ||
        !config.isFile() || config.isSymLink() || config.ownerId() != getuid())
        return 2;
    QProcess broker;
    broker.setProcessChannelMode(QProcess::ForwardedChannels);
    broker.setStandardInputFile(QProcess::nullDevice());
    QSocketNotifier parentPipe(STDIN_FILENO, QSocketNotifier::Read);
    QObject::connect(&parentPipe, &QSocketNotifier::activated, [] { QCoreApplication::quit(); });
    QObject::connect(&broker, &QProcess::finished, [] { QCoreApplication::quit(); });
    broker.start(program, {"-c", "broker.conf", "-v"});
    if (!broker.waitForStarted(3000)) return 3;
    if (broker.state() != QProcess::NotRunning)
        QCoreApplication::exec();
    if (broker.state() != QProcess::NotRunning) {
        broker.terminate();
        if (!broker.waitForFinished(1000)) {
            broker.kill();
            broker.waitForFinished(500);
        }
    }
    // QTemporaryDir in the GUI normally removes these. In an abnormal shutdown
    // remove only our two known files, never a tree supplied as an argument.
    QFile::remove(dir.filePath("users"));
    QFile::remove(config.absoluteFilePath());
    QDir::setCurrent(QDir::tempPath());
    QDir().rmdir(dir.absolutePath());
    return broker.exitCode();
}
#endif

struct MqttBroker::Impl {
    MqttBroker *owner;
    QString status = "stopped", host = local, username, password, error;
    QStringList hosts = addresses();
    int port = 1883;
    bool auth = false;
    qint64 received = 0, sent = 0;
    quint64 generation = 0;
    QMap<QString, QString> clients; // IPv4:port -> display ID
    QJsonArray events;
    QTimer notify, deadline;
    std::unique_ptr<QTemporaryDir> dir;
#ifdef Q_OS_WIN
    std::unique_ptr<BrokerJob> job;
#endif
    QProcess server;
    QByteArray pending;
    bool dropping = false;

    explicit Impl(MqttBroker *broker) : owner(broker) {
        notify.setSingleShot(true);
        deadline.setSingleShot(true);
        QObject::connect(&notify, &QTimer::timeout, broker, &MqttBroker::changed);
        QObject::connect(&deadline, &QTimer::timeout, broker, [this] {
            fail("MQTT 服务启动超时，请检查监听地址和端口");
        });
        server.setProcessChannelMode(QProcess::MergedChannels);
#ifndef Q_OS_MACOS
        server.setStandardInputFile(QProcess::nullDevice());
#endif
        QObject::connect(&server, &QProcess::readyReadStandardOutput, broker, [this] { readLogs(); });
        QObject::connect(&server, &QProcess::errorOccurred, broker, [this](QProcess::ProcessError e) {
            if (e == QProcess::FailedToStart) fail("无法运行 Mosquitto，请检查安装文件及权限");
        });
        QObject::connect(&server, &QProcess::finished, broker, [this] {
            readLogs();
            if (status == "stopping") finish();
            else fail(status == "starting" ? "MQTT 服务启动失败，请检查监听端口及安装文件"
                                           : "MQTT 服务意外退出");
        });
    }

    ~Impl() {
        server.disconnect(owner);
        if (server.state() != QProcess::NotRunning) {
#ifdef Q_OS_MACOS
            server.closeWriteChannel();
            if (server.waitForFinished(2500)) return;
#endif
            server.kill();
            server.waitForFinished(1500);
        }
    }

    void event(const QString &text) {
        if (events.size() >= 100) events.removeFirst();
        events.append(QJsonObject{{"time", QDateTime::currentMSecsSinceEpoch()}, {"text", text}});
        if (!notify.isActive()) notify.start(100);
    }

    void finish() {
        ++generation;
        deadline.stop();
        password.clear();
        clients.clear();
        dir.reset();
#ifdef Q_OS_WIN
        job.reset();
#endif
        pending.clear();
        dropping = false;
        status = error.isEmpty() ? "stopped" : "error";
        event(error.isEmpty() ? "MQTT 服务已停止" : error);
        notify.start(0);
    }

    void stop() {
        deadline.stop();
        password.clear();
        if (server.state() == QProcess::NotRunning) return finish();
        status = "stopping";
        notify.start(0);
#ifdef Q_OS_MACOS
        server.closeWriteChannel();
#else
        server.kill();
#endif
    }

    void fail(const QString &message) {
        error = message;
        stop();
    }

    void start(const QJsonObject &request) {
        if (status != "stopped" && status != "error") return;
        error.clear();
        hosts = addresses();
        const auto ip = request.value("host").toString(local);
        const auto number = request.value("port").toInt(-1);
        if ((request.contains("host") && !request.value("host").isString()) || !hosts.contains(ip))
            return fail("请选择本机可用的 IPv4 地址");
        if (number < 1 || number > 65535) return fail("端口范围为 1 到 65535");
        if (request.contains("auth") && !request.value("auth").isBool())
            return fail("请选择有效的身份验证方式");
        host = ip;
        port = number;
        auth = request.value("auth").toBool();
        username = auth ? request.value("username").toString().trimmed() : QString();
        if (ip != local && !auth) return fail("监听局域网地址必须设置用户名和密码");
        if (auth) {
            static const QRegularExpression disallowed(R"([:\p{Cc}])");
            if (!username.isValidUtf16() || username.isEmpty() || username.startsWith('#') || username.toUtf8().size() > 128 ||
                disallowed.match(username).hasMatch()) {
                username.clear();
                return fail("用户名须为 1 至 128 字节，不能以 # 开头或包含冒号、控制字符");
            }
            password = request.value("password").toString();
            if (!password.isValidUtf16() || password.isEmpty() || password.contains(QChar::Null) || password.toUtf8().size() > 1024)
                return fail("请输入 1 至 1024 字节的有效密码");
        }
        const auto program = programPath();
        if (program.isEmpty()) return fail("未找到可执行的 Mosquitto，请检查安装文件及权限");
#ifdef Q_OS_MACOS
        server.setProgram(QCoreApplication::applicationFilePath());
#else
        server.setProgram(program);
#endif
        status = "starting";
        received = sent = 0;
        event("正在启动 MQTT 服务");
        notify.start(0);
        deadline.start(10000);
        if (!auth) return launch({});
        // Hash off the UI thread. Ignore stale results after cancellation or restart.
        QPromise<QByteArray> task;
        task.start();
        task.future().then(owner, [this, serial = generation](const QByteArray &hash) {
            if (serial == generation && status == "starting") launch(hash);
        });
        QThreadPool::globalInstance()->start([task = std::move(task), secret = password.toUtf8()]() mutable {
            task.addResult(verifier(secret));
            secret.fill(0);
            task.finish();
        });
    }

    void launch(const QByteArray &hash) {
        if (auth && hash.isEmpty()) return fail("无法生成 MQTT 身份验证信息");
        QTcpServer probe;
        if (!probe.listen(QHostAddress(host), quint16(port))) {
            return fail(probe.serverError() == QAbstractSocket::AddressInUseError
                ? QString("端口 %1 已被占用，请更换端口").arg(port)
                : QString("无法监听 %1:%2，请检查端口占用和权限").arg(host).arg(port));
        }
        probe.close();
        dir = std::make_unique<QTemporaryDir>(QDir::temp().filePath("WaveTrace-mqtt-XXXXXX"));
        if (!dir->isValid()) return fail("无法创建 MQTT 临时目录");
        QByteArray config = "listener " + QByteArray::number(port) + " " + host.toLatin1() +
            "\nsocket_domain ipv4\npersistence false\nmax_connections 128\n"
            "log_dest stderr\nlog_timestamp false\nconnection_messages true\n";
        if (auth) {
            if (!save(dir->filePath("users"), username.toUtf8() + ':' + hash + '\n'))
                return fail("无法写入 MQTT 身份验证信息");
            config += "allow_anonymous false\npassword_file users\n";
        } else config += "allow_anonymous true\n";
        if (!save(dir->filePath("broker.conf"), config)) return fail("无法写入 MQTT 临时配置");
#ifdef Q_OS_WIN
        job = std::make_unique<BrokerJob>();
        if (!job->prepare(server)) return fail("无法为 MQTT 服务启用进程回收保护");
#endif
        server.setWorkingDirectory(dir->path());
#ifdef Q_OS_MACOS
        server.setArguments({"--mqtt-worker"});
#else
        server.setArguments({"-c", "broker.conf", "-v"});
#endif
        server.start();
    }

    void parse(const QByteArray &line) {
        if (status == "starting") {
            if (line.startsWith("mosquitto version ") && line.endsWith(" running")) {
                deadline.stop();
                // No live reload: once the broker has loaded its in-memory users,
                // a later crash need not leave the password file behind.
                if (auth && !QFile::remove(dir->filePath("users")))
                    return fail("无法清理临时身份验证文件");
                status = "running";
                event(QString("MQTT 服务已启动 · %1:%2").arg(host).arg(port));
                notify.start(0);
            } else if (line.contains("Address already in use") || line.contains("10048")) {
                fail(QString("端口 %1 已被占用，请更换端口").arg(port));
            }
            return;
        }
        if (status != "running") return;
        // Never forward raw broker output, authentication data, topics or payloads.
        if (line.startsWith("Received PUBLISH from ")) ++received;
        else if (line.startsWith("Sending PUBLISH to ")) ++sent;
        else if (line.startsWith("New client connected from ")) {
            static const QRegularExpression login(
                R"(^New client connected from ([0-9.]+:[0-9]+) as (.+) \(p[0-9]+, c[01], k[0-9]+)");
            const auto m = login.match(QString::fromUtf8(line));
            if (!m.hasMatch()) return;
            auto id = m.captured(2);
            if (!password.isEmpty()) id.replace(password, "***");
            if (clients.size() >= 128) clients.erase(clients.begin());
            clients.insert(m.captured(1), id.left(160));
            event("客户端已连接 · " + m.captured(1));
        } else if (line.startsWith("Client ")) {
            static const QRegularExpression logout(R"( \[([0-9.]+:[0-9]+)\] disconnected)");
            const auto m = logout.match(QString::fromUtf8(line));
            if (m.hasMatch() && clients.remove(m.captured(1)))
                event("客户端已断开 · " + m.captured(1));
            else if (line.endsWith("not authorised.")) event("客户端身份验证失败");
        } else return;
        if (!notify.isActive()) notify.start(100);
    }

    void readLogs() {
        const auto data = server.readAllStandardOutput();
        qsizetype start = 0;
        while (start < data.size()) {
            const auto nl = data.indexOf('\n', start);
            const auto end = nl < 0 ? data.size() : nl;
            if (end - start + pending.size() > 8192) dropping = true;
            if (!dropping) pending.append(data.constData() + start, end - start);
            if (nl < 0) break;
            if (!dropping) parse(pending.trimmed());
            pending.clear();
            dropping = false;
            start = nl + 1;
        }
    }
};

MqttBroker::MqttBroker(QObject *parent) : QObject(parent), d(std::make_unique<Impl>(this)) {}
MqttBroker::~MqttBroker() = default;

void MqttBroker::handle(const QJsonObject &request) {
    const auto action = request.value("action").toString();
    if (action == "start") d->start(request);
    else if (action == "stop") {
        d->error.clear();
        d->stop();
    } else if (action == "clear") {
        d->events = {};
        d->received = d->sent = 0;
        d->notify.start(0);
    } else if (action == "refresh") {
        d->hosts = addresses();
        d->notify.start(0);
    }
}

QJsonObject MqttBroker::state() const {
    QJsonArray clients;
    for (auto it = d->clients.cbegin(); it != d->clients.cend(); ++it)
        clients.append(QJsonObject{{"id", it.value()}, {"peer", it.key()}});
    return {{"status", d->status}, {"host", d->host}, {"port", d->port}, {"auth", d->auth},
            {"username", d->username}, {"addresses", QJsonArray::fromStringList(d->hosts)},
            {"error", d->error}, {"clients", clients}, {"events", d->events},
            {"received", d->received}, {"sent", d->sent}};
}

QJsonObject MqttBroker::clientConfig() const {
    if (d->status != "running") return {};
    return {{"broker", d->host}, {"port", d->port}, {"username", d->username},
            {"password", d->password}, {"tls", false}};
}
