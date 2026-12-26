#include "app/window.h"
#include "app/widgets_p.h"
#include "release.h"
#include "protocol/checksum.h"
#include "web/session_bridge.h"
#include "update/updater.h"
#include <QNetworkDatagram>
#include <QUdpSocket>
#include <cmath>

using namespace WorkbenchUi;

bool linkSelfTest(QString *error);
bool prepareTestUdp(LinkPanel &panel, QUdpSocket &peer);
bool Workbench::selfTest(QString &error) {
    auto fail = [&](QString reason) {
        error = reason;
        return false;
    };
    if (windowTitle() != QStringLiteral("WaveTrace"))
        return fail("unexpected main window title");
    if (!WaveUpdate::updaterSelfTest(error))
        return false;
    if (!protocolSelfTest(&error) || !analysisSelfTest(&error) || !toolsSelfTest(&error) ||
        !automationSelfTest(&error) || !sessionSelfTest(&error) || !linkSelfTest(&error) ||
        !SessionBridge::selfTest(&error))
        return false;
    QTemporaryDir tmp;
    if (!tmp.isValid())
        return fail("temp");
    for (int i = 0; i < names.size(); i++)
        for (int j = 0; j < qMax(1, int(sections[i].size())); j++)
            navigate(i, j);
    navigate(Terminal);
    auto p = tmp.filePath("project.wtp");
    projectName->setText("测试工程");
    commands->addItem("read", QByteArray("abc"));
    const auto saved = project();
    if (!isCurrentProject(saved) || saved["schema"] != WaveTraceRelease::projectFormat ||
        saved["appVersion"] != WaveTraceRelease::version || saved.contains("version"))
        return fail("project version");
    auto legacy = saved;
    legacy.remove("schema");
    if (isCurrentProject(legacy))
        return fail("project without schema");
    legacy.remove("appVersion");
    for (const auto version : {"1.0.0", "1.1.0", "1.1.1"}) {
        legacy["version"] = version;
        if (isCurrentProject(legacy) || QStringLiteral("WaveTrace-") + version == WaveTraceRelease::applicationId)
            return fail("legacy project or application identifier");
    }
    if (!atomicWrite(p, QJsonDocument(saved).toJson(), error))
        return false;
    projectName->setText("尚未打开");
    openFile(p);
    if (projectName->text() != "测试工程" || commands->count() != 1 || link->active())
        return fail("project roundtrip");
    // 导入只读取配置。工作台后续的修改不能写回来源文件。
    projectName->setText("本机修改");
    QFile source(p);
    if (!source.open(QIODevice::ReadOnly) || source.readAll() != QJsonDocument(saved).toJson())
        return fail("configuration source changed after import");
    // 不匹配的文件不得修改本机配置。
    const auto rejected = tmp.filePath("invalid.wtp");
    for (const QJsonValue &version : QJsonArray{5, 1, "0.9.0", "99.0.0", QJsonValue::Null}) {
        auto other = saved;
        other["name"] = "不应载入";
        other["appVersion"] = version;
        if (!atomicWrite(rejected, QJsonDocument(other).toJson(), error))
            return false;
        openFile(rejected);
        if (projectName->text() != "本机修改" || commands->count() != 1)
            return fail("mismatched project overwritten current state");
    }
    const auto previousMode = protocol->mode();
    protocol->setMode("text");
    ingest({1000, "RX", "{bad}\n", {}});
    ingest({1001, "RX", "{bad}\n{bad}\n", {}});
    flush();
    if (visible.size() != 3 || visible[0].dir != "ERR" || visible[1].dir != "ERR" ||
        visible[2].dir != "ERR" || rawCache.size() != 2 || rawCache[0].dir != "RX" ||
        rawCache[1].dir != "RX")
        return fail("single/multi-frame error classification");
    mark("实时标记");
    if (marks->count() != 1)
        return fail("live marker missing");
    clearSession();
    if (marks->count())
        return fail("live marker survived session reset");
    {
        // 通过工作台发送，逐字节核验回环端收到的数据，再用独立报文验证接收路径。
        QUdpSocket peer;
        if (!prepareTestUdp(*link, peer))
            return fail("UDP loopback setup");
        toggleConnection();
        if (!link->ready())
            return fail("UDP loopback bind");
        const QByteArray command("PING\n"), response("PONG\n");
        prepare(command);
        transmit();
        if (!peer.hasPendingDatagrams() && !peer.waitForReadyRead(2500))
            return fail("UDP transmit timeout");
        const auto sent = peer.receiveDatagram();
        const auto local = link->settings()["local"].toString().toUShort();
        if (sent.senderAddress() != QHostAddress(QHostAddress::LocalHost) || sent.senderPort() != local ||
            sent.data() != command || tx != quint64(command.size()))
            return fail("UDP transmitted bytes");
        QEventLoop wait;
        connect(link, &LinkPanel::received, &wait, &QEventLoop::quit);
        QTimer::singleShot(2500, &wait, &QEventLoop::quit);
        if (peer.writeDatagram(response, QHostAddress::LocalHost, local) != response.size())
            return fail("UDP loopback write");
        if (!rx)
            wait.exec(QEventLoop::ExcludeUserInputEvents);
        flush();
        if (rx != quint64(response.size()) || rawCache.size() != 2 || rawCache.last().data != response)
            return fail("UDP received bytes");
        // 自动应答在接收回调内同步发送，原始 RX 应关联采样帧而非应答 TX。
        const auto previous = automation->settings();
        automation->setSettings({{"pattern", "CH1="}, {"reply", "ACK"}, {"limit", 1}});
        for (auto *button : automation->findChildren<QPushButton *>())
            if (button->text() == "启用应答") {
                button->click();
                break;
            }
        ingest({1002, "RX", "CH1=2.5\n", {}});
        flush();
        automation->setSettings(previous);
        if (rawCache.size() != 4 || rawCache[2].dir != "RX" || rawCache[3].dir != "TX" ||
            rawCache[3].data != "ACK" || rawCache[2].id == rawCache[3].id ||
            !references.contains(rawCache[2].id))
            return fail("auto reply frame linkage");
        toggleConnection();
        if (link->active() || dispatch(command))
            return fail("send after disconnect");
    }
    protocol->setMode(previousMode);
    Recorder w;
    auto name = tmp.filePath("power.wtr");
    if (!w.start(name, {{"example", true}}).isEmpty())
        return fail("wtr open");
    auto b = QByteArray::fromHex("AA55042BDC0A01E3B1");
    w.append({1000, "RX", b.left(4), {}});
    w.append({1000, "TX", "CMD", {}});
    w.append({1020, "RX", b.mid(4) + b, {}});
    if (!w.finish().isEmpty())
        return fail("record");
    loadTrace(name);
    seek(3);
    if (!replay || dispatch("illegal") || link->active() || references.size() != 2 || tx != 3 || rx != 18)
        return fail("playback isolation/reassembly");
    mark("回放标记");
    seek(1);
    seek(3);
    if (references.size() != 2 || marks->count() != 1)
        return fail("seek consistency");
    showRaw->setChecked(true);
    flush();
    if (model->rowCount() != 3)
        return fail("raw batch count");
    showRaw->setChecked(false);
    navigate(Analysis);
    split = true;
    reveal(nextId);
    if (selected != b)
        return fail("frame linkage");
    exitReplay();
    // 固定时间戳验证每秒 25 帧、持续一小时的录制顺序，无需等待实际采集。
    protocol->setMode("power");
    auto longTrace = tmp.filePath("hour.wtr");
    if (!recorder.start(longTrace, {{"protocol", protocol->settings()}}).isEmpty())
        return fail("open stress recording");
    for (int n = 0; n < 90000; ++n) {
        b[3] = char(n);
        auto crc = wt_modbus_crc(b.constData(), 7);
        b[7] = char(crc);
        b[8] = char(crc >> 8);
        ingest({1000LL + n * 40, "RX", b, {}});
        if (n % 2000 == 0)
            flush();
    }
    flush();
    if (!recorder.active() || !recorder.finish().isEmpty() || rx != 810000 || references.size() != 90000 ||
        model->rowCount() != 4000)
        return fail("stream count or UI retention");
    QVector<Event> test;
    QJsonObject snapshot;
    if (!loadCapture(longTrace, test, snapshot, error) || test.size() != 90000 || test.last().time != 3600960)
        return fail("recording count or timestamp");
    for (int i = 0; i < test.size(); ++i)
        if (test[i].data.size() != 9 || uchar(test[i].data[3]) != uchar(i) ||
            wt_modbus_crc(test[i].data.constData(), 9) != 0)
            return fail("stream order or CRC");
    clearSession();
    return true;
}
