#include "rtos_monitor.h"
#include "link.h"
#include "tools/tools.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHostAddress>
#include <QUrl>

namespace {
constexpr int maxBytes = 32 * 1024 * 1024;
constexpr int maxFrames = 250000;
const QString limitNotice = "单次录制上限为 32 MiB 或 25 万帧";
}

RtosMonitor::RtosMonitor(LinkPanel *primary, ToolsPanel *panel, QWidget *owner, QObject *parent)
    : QObject(parent), link(primary), tools(panel), window(owner) {
    connect(&threads, &RtosThreads::changed, this, &RtosMonitor::changed);
    connect(link, &LinkPanel::received, this, [this](const QByteArray &data, const QString &meta) {
        if (running && source == "terminal" && link->isNetworkSource(meta)) {
            connected = true;
            ingest(data);
        }
    });
    connect(link, &LinkPanel::stateChanged, this, [this] {
        if (!running || source != "terminal") return;
        if (connected && !link->ready()) return stop("终端连接已断开，采集已结束");
        connected = link->ready();
        dirty = true;
    });
    connect(link, &LinkPanel::routingChanged, this, [this] {
        if (running && connected && source == "terminal") stop("终端数据源已更改，请重新采集");
    });
    connect(tools, &ToolsPanel::traceData, this, [this](quint16 number, const QByteArray &data) {
        if (!running || source != "rtt") return;
        if (!number) return stop("RTT / SWO 日志已断开");
        connected = true;
        port = number;
        dirty = true;
        if (!data.isEmpty()) ingest(data);
    });
    probe.setReadBufferSize(256 * 1024);
    connect(&probe, &QTcpSocket::connected, this, [this] { connected = dirty = true; });
    connect(&probe, &QTcpSocket::readyRead, this, [this] {
        if (running && source == "probe") ingest(probe.readAll());
    });
    connect(&probe, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
        if (running && source == "probe")
            stop(error == QAbstractSocket::RemoteHostClosedError ? "探针已断开，采集已结束" :
                "请检查本机探针及 TCP 端口 · " + probe.errorString());
    });
    // 限制 UI 更新频率，原始二进制流仍逐包解析和录制。
    connect(&refresh, &QTimer::timeout, this, [this] {
        if (dirty) {
            dirty = false;
            emit changed();
        }
        if (!running && !player.isActive()) refresh.stop();
    });
    refresh.setInterval(125);
    connect(&player, &QTimer::timeout, this, [this] {
        seek(playhead + qRound64(elapsed.restart() * 1000 * speed));
        dirty = true;
    });
    player.setInterval(33);
}

QJsonObject RtosMonitor::settings() const {
    return {{"ok", true}, {"running", running}, {"source", source}, {"port", port},
            {"connected", connected}, {"recording", recording.isOpen()}, {"speed", speed},
            {"playing", player.isActive()}, {"paused", !frozen.isEmpty()}};
}

QJsonObject RtosMonitor::status() const {
    auto result = settings();
    const auto values = frozen.isEmpty() ? model.snapshot() : frozen;
    for (auto it = values.begin(); it != values.end(); ++it) result[it.key()] = it.value();
    const auto duration = frames.isEmpty() ? 0 : frames.constLast().time;
    result["fileName"] = fileName;
    result["fileRevision"] = fileRevision;
    result["durationUs"] = duration;
    result["elapsedUs"] = playhead;
    result["position"] = duration ? double(playhead) / duration : (frames.isEmpty() ? 0. : 1.);
    result["bytes"] = bytes;
    result["recordedBytes"] = recordedBytes;
    result["warning"] = warning;
    result["linkName"] = source == "terminal" ? link->caption() :
                         source == "file" ? fileName : QString("127.0.0.1:%1").arg(port);
    result["threadText"] = threads.text();
    return result;
}

void RtosMonitor::ingest(const QByteArray &data) {
    bytes += data.size();
    model.feed(data, [this](const QByteArray &frame) {
        if (recording.isOpen()) save(frame);
    });
    if (frozen.isEmpty()) dirty = true;
}

void RtosMonitor::finish(const QString &notice) {
    if (!recording.isOpen()) return;
    const bool ok = recording.flush();
    recording.close();
    if (!notice.isEmpty()) warning = notice;
    if (!ok) warning = "录制写入失败，请检查可用空间";
    dirty = true;
}

void RtosMonitor::stop(const QString &notice) {
    running = connected = false;
    probe.abort();
    frozen = {};
    player.stop();
    if (!notice.isEmpty()) warning = notice;
    finish();
    dirty = true;
}

void RtosMonitor::reset() {
    model.reset(running);
    frozen = {};
    bytes = playhead = next = 0;
    warning.clear();
    if (!recording.isOpen()) {
        fileName.clear();
        recordedBytes = 0;
    }
    if (source == "file") {
        player.stop();
        archive.clear();
        frames.clear();
        source = "terminal";
    }
}

void RtosMonitor::save(const QByteArray &frame) {
    if (recordedFrames >= maxFrames || recordedBytes + frame.size() > maxBytes)
        return finish(limitNotice + "，已自动结束录制");
    if (recording.write(frame) != frame.size()) return finish("无法写入，已停止录制");
    ++recordedFrames;
    recordedBytes += frame.size();
    if (sinceFlush.elapsed() >= 1000) {
        if (!recording.flush()) return finish("录制写入失败，请检查可用空间");
        sinceFlush.restart();
    }
}

// 先完整校验，再替换当前视图。索引使用采集端时间，允许 32 位计数器回绕。
QString RtosMonitor::load(const QString &path) {
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly)) return "无法读取录制文件";
    if (file.size() > maxBytes) return limitNotice;
    QVector<Index> index;
    QByteArray contents;
    RtosModel candidate;
    qint64 first = 0;
    qint64 time = 0;
    qint64 total = 0;
    const auto append = [&](const QByteArray &frame) {
        if (index.size() > maxFrames) return;
        if (index.isEmpty()) first = candidate.frameTimeUs();
        time = candidate.frameTimeUs() - first;
        contents += frame;
        index.append({int(contents.size()), time});
    };
    while (!file.atEnd()) {
        const auto data = file.read(65536);
        if (data.isEmpty()) return "读取录制文件时出错";
        total += data.size();
        if (total > maxBytes) return limitNotice;
        candidate.feed(data, append);
        if (index.size() > maxFrames) return limitNotice;
    }
    if (index.isEmpty()) return "没有找到通过校验的 WTRT 数据帧";
    reset();
    if (contents.size() != total) {
        warning = QString("已跳过 %1 字节损坏或不完整的数据，仅回放有效帧").arg(total - contents.size());
        // 载入和后续跳转都仅呈现有效帧，避免拖动后错误计数不一致。
        candidate.reset();
        candidate.feedIndexed(contents);
    }
    source = "file";
    ++fileRevision;
    fileName = QFileInfo(path).fileName();
    archive = std::move(contents);
    frames = std::move(index);
    model = std::move(candidate);
    bytes = total;
    next = frames.size();
    playhead = time;
    return {};
}

void RtosMonitor::seek(qint64 time) {
    if (frames.isEmpty()) return;
    if (time < playhead) {
        next = 0;
        model.reset();
    }
    playhead = qBound<qint64>(0, time, frames.constLast().time);
    const int start = next == 0 ? 0 : frames.at(next - 1).end;
    while (next < frames.size() && frames.at(next).time <= playhead) ++next;
    if (next && frames.at(next - 1).end > start)
        model.feedIndexed(QByteArray::fromRawData(archive.constData() + start, frames.at(next - 1).end - start));
    if (next == frames.size()) player.stop();
}

QString RtosMonitor::perform(const QJsonObject &request, bool fromCli) {
    const auto action = request.value("action").toString();
    const auto tcpPort = [&](int fallback) {
        const int value = request.contains("port") ? request["port"].toInt() : fallback;
        return value >= 1 && value <= 65535 ? value : 0;
    };
    if (action == "status") return {};
    if (action == "guide" && !fromCli) {
        auto dir = QDir(QCoreApplication::applicationDirPath());
#ifdef Q_OS_MACOS
        dir.cdUp();
        dir.cd("Resources");
#endif
        const auto path = dir.filePath("integrations/freertos");
        if (!QFileInfo(path + "/wavetrace.h").isFile() ||
            !QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
            return "未找到采集库，请打开源码的 integrations/freertos 目录";
    } else if (action == "threads") {
        const int number = tcpPort(3333);
        if (!number) return "请输入有效的本机 GDB 端口";
        if (!threads.query(quint16(number))) return "正在查询线程，请稍候";
    } else if (action == "start") {
        if (running) return "请先停止当前采集";
        const auto mode = request.contains("source") ? request.value("source").toString() : QString("terminal");
        if (mode != "terminal" && mode != "probe" && mode != "rtt") return "未知的 FreeRTOS 数据来源";
        if (mode == "probe" && !tcpPort(19021)) return "请输入有效的本机探针端口";
        reset();
        source = mode;
        running = true;
        refresh.start();
        connected = false;
        if (source == "terminal") connected = link->ready();
        else if (source == "rtt") {
            connected = tools->tracePort() != 0;
            if (connected) port = tools->tracePort();
        } else {
            port = tcpPort(19021);
            probe.connectToHost(QHostAddress::LocalHost, quint16(port));
        }
    } else if (action == "stop") {
        stop();
    } else if (action == "clear") {
        reset();
    } else if (action == "pause" && running) {
        if (frozen.isEmpty()) frozen = model.snapshot();
    } else if (action == "resume" && running) {
        frozen = {};
    } else if (action == "open" || action == "record") {
        const bool writing = action == "record";
        if (writing && (!running || recording.isOpen())) return "请在采集中开始一次新录制";
        if (!writing && running) return "请先停止实时采集";
        const auto filter = QString("FreeRTOS 录制 (*.wtrt)");
        QString path;
        if (fromCli) {
            path = request["path"].toString();
            if (path.isEmpty() || path.contains(QChar::Null) || !QFileInfo(path).isAbsolute() ||
                path.startsWith("//") || path.startsWith("\\\\")) return "请提供本机文件的绝对路径";
        } else {
            path = writing ? QFileDialog::getSaveFileName(window, "新建 FreeRTOS 录制",
                QDateTime::currentDateTime().toString("'FreeRTOS-'yyyyMMdd-HHmmss'.wtrt'"), filter)
                : QFileDialog::getOpenFileName(window, "打开 FreeRTOS 录制", {}, filter);
            if (path.isEmpty()) return {};
            if (writing && QFileInfo(path).suffix().isEmpty()) path += ".wtrt";
        }
        if (QFileInfo(path).suffix().compare("wtrt", Qt::CaseInsensitive)) return "请选择 .wtrt 文件";
        if (!writing) return load(path);
        // 对话框打开期间，探针可能已经掉线。
        if (!running) return "采集已结束";
        recording.setFileName(path);
        if (!recording.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            return "无法新建录制文件，请选用未占用的文件名和可写目录";
        recordedBytes = recordedFrames = 0;
        fileName = QFileInfo(path).fileName();
        warning.clear();
        sinceFlush.start();
    } else if (action == "finish") {
        finish();
    } else if (source == "file") {
        if (action == "play") {
            if (!frames.constLast().time) return "仅有一个时间点，已显示全部数据";
            if (next == frames.size()) seek(0);
            elapsed.start();
            player.start();
            refresh.start();
        } else if (action == "pause") {
            player.stop();
        } else if (action == "seek") {
            const double fraction = request["position"].toDouble(-1);
            if (fraction < 0 || fraction > 1) return "回放位置须为 0 到 1";
            seek(qRound64(frames.constLast().time * fraction));
            elapsed.start();
        } else if (action == "speed") {
            const double factor = request["speed"].toDouble();
            if (!QList<double>{0.25, 0.5, 1, 2, 4}.contains(factor)) return "不支持该回放倍速";
            speed = factor;
        } else return "当前回放不支持此操作";
    } else return "请检查采集状态或打开 .wtrt 录制";
    return {};
}

QJsonObject RtosMonitor::handle(const QJsonObject &request, bool fromCli) {
    const auto error = perform(request, fromCli);
    auto result = status();
    if (!error.isEmpty()) {
        result["ok"] = false;
        result["error"] = error;
    }
    return result;
}
