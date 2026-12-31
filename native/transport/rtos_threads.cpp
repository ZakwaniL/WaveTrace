#include "rtos_threads.h"
#include <QHostAddress>
#include <QRegularExpression>

namespace {
QByteArray checksum(const QByteArray &data) {
    quint8 sum = 0;
    for (char c : data) sum += quint8(c);
    return QByteArray(1, char(sum)).toHex();
}
}

RtosThreads::RtosThreads() {
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, this, [this] { finish("查询超时，请检查本机 GDB 服务和目标状态"); });
    connect(&socket, &QTcpSocket::connected, this, [this] { send("qfThreadInfo"); });
    connect(&socket, &QTcpSocket::readyRead, this, &RtosThreads::read);
    connect(&socket, &QTcpSocket::errorOccurred, this, [this] { finish("无法查询线程 · " + socket.errorString()); });
    socket.setReadBufferSize(32768);
}

bool RtosThreads::query(quint16 port) {
    if (busy) return false;
    busy = true;
    input.clear();
    ids.clear();
    index = -1;
    output = "正在查询本机调试器…";
    timer.start(6000);
    socket.connectToHost(QHostAddress::LocalHost, port);
    return true;
}

void RtosThreads::finish(const QString &message) {
    if (!busy) return;
    timer.stop();
    busy = false;
    if (socket.state() == QAbstractSocket::ConnectedState)
        socket.disconnectFromHost(); // 先发出最后一包 ACK
    else
        socket.abort();
    output = message;
    emit changed();
}

void RtosThreads::send(const QByteArray &payload) {
    socket.write("$" + payload + "#" + checksum(payload));
}

void RtosThreads::read() {
    input += socket.readAll();
    while (busy && input.size() > 0) {
        if (input.startsWith('+')) { input.remove(0, 1); continue; }
        const auto end = input.indexOf('#');
        if (!input.startsWith('$') || end > 16384 || (end < 0 && input.size() > 16384))
            return finish("调试器响应异常，请确认使用 GDB 端口");
        if (end < 0 || input.size() < end + 3) return;
        const auto body = input.mid(1, end - 1);
        if (checksum(body) != input.mid(end + 1, 2).toLower())
            return finish("GDB 报文校验失败");
        socket.write("+");
        input.remove(0, end + 3);
        // 忽略探针异步控制台信息。
        if (!body.startsWith('O')) response(body);
    }
}

void RtosThreads::response(const QByteArray &data) {
    if (index == -1) {
        if (data.startsWith('m')) {
            static const QRegularExpression idPattern(R"(\A(?:p[0-9a-fA-F]{1,16}\.)?[0-9a-fA-F]{1,16}\z)");
            for (const auto &id : data.mid(1).split(',')) {
                if (ids.size() >= 128) return finish("线程数超过 128，已停止查询");
                if (!idPattern.match(QString::fromLatin1(id)).hasMatch() || ids.contains(id))
                    return finish("调试器返回了无效或重复的线程编号");
                ids.append(id);
            }
            return send("qsThreadInfo");
        }
        if (data != "l" || ids.isEmpty()) return finish("未取得线程，请检查 OpenOCD 是否已启用 FreeRTOS 支持");
        output.clear();
        index = 0;
    } else {
        static const QRegularExpression hexPattern(R"(\A(?:[0-9a-fA-F]{2}){1,256}\z)");
        const auto info = hexPattern.match(QString::fromLatin1(data)).hasMatch()
            ? QString::fromUtf8(QByteArray::fromHex(data)).simplified() : QString{};
        output += QString("%1  %2\n").arg(QString::fromLatin1(ids.at(index++)),
                                           info.isEmpty() ? QString("无附加信息") : info);
    }
    if (index == ids.size()) return finish(output.trimmed());
    send("qThreadExtraInfo," + ids.at(index));
}
