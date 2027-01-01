#include "window.h"
#include "widgets_p.h"
#include "web/session_bridge.h"
#include <cmath>

using namespace WorkbenchUi;

void Workbench::log(Event e) {
    if (webSession && !showRaw->isChecked())
        webSession->appendEvent(e);
    queue.push_back(std::move(e));
    if (queue.size() > 5000)
        queue.remove(0, 1000);
}
// 先保存传输层的原始批次，再将流交给解析器。一批数据可能不足一帧，也可能包含多帧。
// 主机时间戳和设备序号都可能重复，波形与原始帧通过会话内的唯一 ID 关联。
void Workbench::ingest(Event e) {
    if (!replay) {
        e.route = routeGeneration;
        if (e.dir == "RX") e.selected = link->isNetworkSource(e.note);
        if (e.selected && (e.dir == "TX" || e.dir == "RX"))
            meter.bytes(e.dir == "RX", e.data.size());
    }
    if (!replay && recorder.active() && !recorder.append(e, protocol->pendingBytes(), nextId))
        finishRecord();
    // 自动应答可能同步触发 TX，需在回调前为本批次及其第一帧占用 ID。
    e.id = ++nextId;
    const auto source = replay ? replayTransport : link->type();
    if (!replay && (e.dir == "RX" || e.dir == "TX"))
        dataShare.publishRaw(source, e);
    if (rawQueue.size() >= 5000)
        rawQueue.remove(0, 1000);
    rawQueue.append(e);
    if (webSession && showRaw->isChecked())
        webSession->appendEvent(e);
    if (e.dir == "GAP") {
        protocol->resetStream();
        log(e);
        return;
    }
    if (e.dir == "MARK" && !replay)
        marks->addItem(fmtTime(e.time) + "    " + e.note);
    if (e.dir == "TX")
        tx += e.data.size();
    if (e.dir != "RX") {
        log(e);
        return;
    }
    rx += e.data.size();
    // 端点切换时丢弃尚未解出的半帧，防止回放时将不同连接的数据拼成一条报文。
    if (!e.selected) {
        log(e);
        return;
    }
    if (replay && (replaySource != e.note || replayRoute != e.route)) {
        protocol->resetStream();
        replaySource = e.note;
        replayRoute = e.route;
    }
    const bool messageBoundary = source == "mqtt" || source == "udp" || source == "can" || source == "hid";
    if (!replay)
        automation->feed(e.data, messageBoundary);
    const auto mode = protocol->mode();
    if (!replay)
        pendingSource = e.note;
    const auto decoded = protocol->feed(e.data, messageBoundary);
    const bool framed = protocol->mode() == "binary" ||
                        protocol->mode() == "justfloat" || protocol->mode().startsWith("modbus");
    for (qsizetype i = 0; i < decoded.size(); ++i) {
        const auto &f = decoded.at(i);
        if (!replay) meter.frame(f.error, f.values, e.note);
        const auto id = i == 0 ? e.id : ++nextId;
        if (!replay)
            dataShare.publishParsed(source, e, id, mode, f);
        auto text = f.error.isEmpty() ? f.description : f.error;
        Event item{e.time, f.error.isEmpty() ? "RX" : "ERR", f.raw, (e.note + "  " + text).trimmed(), id,
                   e.traceIndex};
        if (!f.values.isEmpty() || !f.error.isEmpty()) {
            references.insert(id, item);
            refOrder.enqueue(id);
            referenceBytes += item.data.size() + 2 * item.note.size();
            while (refOrder.size() > 120000 || referenceBytes > 64 * 1024 * 1024) {
                const auto old = references.take(refOrder.dequeue());
                referenceBytes -= old.data.size() + 2 * old.note.size();
            }
        }
        if (!f.error.isEmpty()) {
            analysis->addDecodeError(e.time, id, e.id, f.raw, item.note);
        } else if (!f.values.isEmpty()) {
            const double ms = analysis->addSample(e.time, id, f.values, e.id, f.raw, item.note);
            if (webSession && std::isfinite(ms))
                webSession->sample(ms, id, e.id, f.values);
            if (!replay)
                automation->sample(f.values);
        }
        if (framed || decoded.size() > 1)
            log(item);
        else {
            e.dir = item.dir;
            e.note = item.note;
        }
    }
    if (!framed && decoded.size() < 2)
        log(e);
}
// GATT 主动读取及调试探针输出不进入终端连续流，也不触发自动发送。
void Workbench::shareAuxiliary(const QString &source, const QString &peer, const QByteArray &data) {
    if (replay || (!dataShare.wantsRaw() && !dataShare.wantsParsed())) {
        if (source == "rtt")
            traceStream.pending.clear();
        return;
    }
    const Event e{QDateTime::currentMSecsSinceEpoch(), "RX", data, peer, ++nextId};
    dataShare.publishRaw(source, e);
    if (!dataShare.wantsParsed())
        return;
    auto decoder = protocol->independentStream();
    if (source == "rtt" && traceStream.mode == decoder.mode)
        decoder.pending.swap(traceStream.pending);
    const auto frames = decoder.feed(data, source != "rtt");
    if (source == "rtt")
        traceStream = std::move(decoder);
    for (qsizetype i = 0; i < frames.size(); ++i)
        dataShare.publishParsed(source, e, i ? ++nextId : e.id, protocol->mode(), frames.at(i));
}

// 定时批量刷新显示缓存。暂停仅冻结视图，采集和录制仍由 ingest 继续处理。
void Workbench::flush() {
    if (!queue.isEmpty() || !rawQueue.isEmpty()) {
        if (queue.size() > 4000)
            queue = queue.last(4000);
        visible += queue;
        if (visible.size() > 4000)
            visible.remove(0, visible.size() - 4000);
        if (rawQueue.size() > 4000)
            rawQueue = rawQueue.last(4000);
        rawCache += rawQueue;
        if (rawCache.size() > 4000)
            rawCache.remove(0, rawCache.size() - 4000);
        if (direction->currentIndex()) {
            const auto &source = showRaw->isChecked() ? rawCache : visible;
            QVector<Event> part;
            for (const auto &e : source)
                if (e.dir == direction->currentText())
                    part << e;
            model->reset(part);
        } else
            model->append(showRaw->isChecked() ? rawQueue : queue);
        queue.clear();
        rawQueue.clear();
    }
    if (rateClock.isValid() && rateClock.elapsed() >= 500) {
        rate = 1000. * (rx - prevRx) / rateClock.restart();
        prevRx = rx;
    }
}
void Workbench::reveal(quint64 id) {
    const auto info = analysis->frameInfo(id, !references.contains(id));
    const auto batch = info.value("batch").toInteger(id);
    if (!references.contains(id)) {
        if (info.contains("hex")) {
            notify(QString("帧 #%1 · %2 · %3").arg(id).arg(info["hex"].toString().left(96), info["note"].toString()));
            if (webSession)
                webSession->focusFrame(showRaw->isChecked() ? quint64(batch) : id);
            return;
        }
        notify("对应帧已超出缓存，可载入录制查看", true);
        return;
    }
    const auto e = references.value(id);
    selected = e.data;
    selectedId = id;
    notify(
        QString("帧 #%1   %2    %3    %4").arg(id).arg(fmtTime(e.time), hexBytes(e.data.left(32)), e.note));
    if (webSession)
        webSession->focusFrame(showRaw->isChecked() ? quint64(batch) : id);
}
void Workbench::clearSession() {
    if (webSession)
        webSession->clear();
    rx = tx = prevRx = selectedId = 0;
    // 录制继续时，清屏不能截断接收流或让后续索引重复使用既有帧号。
    if (!recorder.active()) {
        nextId = 0;
        protocol->resetStream();
    }
    replaySource.clear();
    replayRoute = -1;
    rate = 0;
    rateClock.restart();
    visible.clear();
    queue.clear();
    selected.clear();
    model->reset();
    rawCache.clear();
    rawQueue.clear();
    // 回放倒退时只重建数据，保留整条时间轴上的标记。
    if (!replay)
        marks->clear();
    references.clear();
    referenceBytes = 0;
    refOrder.clear();
    analysis->clearData();
    flush();
}
