#include "rtos.h"
#include "protocol/checksum.h"

#include <QByteArrayView>
#include <QHash>
#include <QList>
#include <QJsonArray>
#include <QSet>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <deque>
#include <utility>

namespace {
constexpr int headerSize = 16;
constexpr int crcSize = 2;
constexpr int maxPayload = 16384;
constexpr qint64 clockPeriod = qint64(1) << 32;
constexpr quint32 unknown = 0xffffffffu;

// 不同编译器可能有不同的对齐与填充，WTRT 所有多字节字段都按小端读取。
quint32 u32(const char *p) { return qFromLittleEndian<quint32>(p); }
quint16 u16(const char *p) { return qFromLittleEndian<quint16>(p); }
quint8 u8(const char *p) { return quint8(*p); }

QJsonValue measured(quint32 value) {
    return value == unknown ? QJsonValue() : QJsonValue(qint64(value));
}

bool readName(const char *&p, const char *end, QString &name) {
    if (p == end)
        return false;
    const auto len = u8(p++);
    if (len > 63 || end - p < len)
        return false;
    const QByteArrayView bytes(p, len);
    if (!bytes.isValidUtf8() || bytes.contains('\0'))
        return false;
    name = QString::fromUtf8(bytes);
    p += len;
    return true;
}

struct Task {
    quint32 id, run, total, minimum;
    quint8 state, priority, core;
    bool idle;
    QString name;
    QJsonValue cpu;
};

struct Snapshot {
    quint32 ticks = 0, heapTotal = unknown, heapFree = unknown, heapMinFree = unknown, dropped = 0;
    bool gapPending = false;
    QList<Task> tasks;
    QJsonArray objects;
    QJsonValue cpu;

    bool hasCounters() const {
        // 禁用运行统计时，协议要求总计数与所有任务的运行计数同时为零。
        return ticks || std::any_of(tasks.begin(), tasks.end(), [](const Task &t) { return t.run != 0; });
    }

    bool decode(const char *p, const char *end) {
        if (end - p < 24)
            return false;
        ticks = u32(p);
        heapTotal = u32(p + 4);
        heapFree = u32(p + 8);
        heapMinFree = u32(p + 12);
        dropped = u32(p + 16);
        const auto nt = u16(p + 20), no = u16(p + 22);
        p += 24;
        if (nt > 128 || no > 128 || end - p < nt * 21 + no * 27)
            return false;
        QSet<quint32> ids;
        tasks.reserve(nt);
        for (int i = 0; i < nt; ++i) {
            if (end - p < 21)
                return false;
            if (i == 0)
                gapPending = u8(p + 18) & 0x80;
            Task t{u32(p), u32(p + 4), u32(p + 8), u32(p + 12), u8(p + 16), u8(p + 17), u8(p + 19),
                   bool(u8(p + 18) & 1), {}, {}};
            p += 20;
            if (!t.id || ids.contains(t.id) || t.state > 5 || !readName(p, end, t.name))
                return false;
            ids.insert(t.id);
            tasks.append(std::move(t));
        }
        ids.clear();
        for (int i = 0; i < no; ++i) {
            if (end - p < 27)
                return false;
            const auto id = u32(p);
            const auto kind = u8(p + 4), flags = u8(p + 5);
            const auto *fields = p + 6;
            p += 26;
            QString name;
            if (!id || ids.contains(id) || kind < 1 || kind > 6 || !readName(p, end, name))
                return false;
            ids.insert(id);
            objects.append(QJsonObject{{"id", qint64(id)}, {"name", name}, {"type", kind},
                                       {"value", measured(u32(fields))},
                                       {"capacity", measured(u32(fields + 4))},
                                       {"owner", qint64(u32(fields + 8))},
                                       {"sends", measured(u32(fields + 12))},
                                       {"receives", measured(u32(fields + 16))},
                                       {"active", bool(flags & 1)}, {"autoReload", bool(flags & 2)}});
        }
        return p == end;
    }
};

// 记录一次任务切入至切出的净执行耗时，嵌套中断时间不计入任务。
struct Timing {
    qint64 generation = 0, validFrom = 0;
    QString name;
    qint64 switches = 0, count = 0;
    qint64 last = 0, minimum = 0, maximum = 0, sum = 0;

    void finish(qint64 duration) {
        last = duration;
        minimum = count ? std::min(minimum, last) : last;
        maximum = std::max(maximum, last);
        sum += last;
        ++count;
    }
};

struct Slice {
    qint64 start, end;
    quint32 id;
    quint8 core;
    bool isr;
    qint64 generation;
    QString name;
};

struct Core {
    qint64 since = 0, elapsed = 0, generation = 0;
    quint32 task = 0;
    QList<quint32> interrupts;

    Slice slice(quint8 cpu, qint64 end) const {
        const bool isr = !interrupts.isEmpty();
        return {since, end, isr ? interrupts.last() : task, cpu, isr, isr ? 0 : generation, {}};
    }
};

struct RateBin {
    qint64 ms = -1, count = 0;
};

// 事件可在环形缓冲中滞后一段时间才上报，相对包头求最近的微秒时刻。
qint64 eventDelta(quint32 eventUs, quint32 packetUs) {
    const auto diff = eventUs - packetUs;
    return diff <= 0x7fffffffu ? qint64(diff) : qint64(diff) - clockPeriod;
}

int packetSize(const char *p) {
    const int kind = u8(p + 5), length = u16(p + 6);
    if (p[4] != 1 || kind < 1 || kind > 3 || length > maxPayload ||
        (kind == 1 && length < 24) || (kind == 2 && (!length || length % 10)) ||
        (kind == 3 && (length < 37 || length > 100)))
        return 0;
    return headerSize + length + crcSize;
}

bool hasCrc(const char *p, int size) {
    return wt_modbus_crc(p, size - crcSize) == u16(p + size - crcSize);
}
} // namespace

struct RtosModel::Impl {
    QByteArray pending;
    qsizetype scanFrom = 4;
    qint64 frames = 0, errors = 0, lost = 0, switches = 0;
    quint64 revision = 0;
    quint32 seq = 0, micros = 0;
    qint64 headerUs = 0, nowUs = 0, epochUs = 0, snapshotUs = 0;
    bool haveSnapshot = false, awaitingBootEvents = false;
    Snapshot latest;
    QHash<quint32, Timing> timing;
    QHash<quint32, Timing> confirmed;
    size_t unconfirmedSlices = 0;
    qint64 generation = 0;
    QList<QByteArray> restartCandidates;
    QHash<quint8, Core> cores;
    std::array<RateBin, 1000> rate{};
    std::deque<Slice> timeline;
    QJsonArray history, faults;

    void update(Snapshot &&next);
    void shiftBootHeaders(qint64 shift);
    Timing &track(quint32 id);
    void event(qint64 time, quint32 id, quint8 type, quint8 cpu);
    bool accept(const char *packet, int size, bool restart = false);
    qsizetype resync(qsizetype pos);
    void feed(const std::function<void(const QByteArray &)> &onFrame, bool indexed);
    QJsonArray tasks() const;
    QJsonArray slices() const;
};

Timing &RtosModel::Impl::track(quint32 id) {
    auto &stats = timing[id];
    if (!stats.generation) {
        stats.generation = ++generation;
        // 上次完整快照没有该句柄。更早的积压事件不能认作新任务。
        stats.validFrom = snapshotUs;
    }
    return stats;
}

void RtosModel::Impl::update(Snapshot &&next) {
    // 首张快照的累计值还包括接入之前的溢出，只能作为基线。
    if (haveSnapshot && next.dropped != latest.dropped && !next.gapPending) {
        // 旧固件只有快照中的累计丢弃数，无法确定缺口位置。撤销上个快照后
        // 不可靠的耗时和片段，保留已确认的统计及实际收到的切入计数。
        for (auto it = timing.begin(); it != timing.end(); ++it) {
            const auto switchesSeen = it->switches;
            const auto identity = it->generation;
            *it = confirmed.value(it.key());
            it->switches = switchesSeen;
            it->generation = identity;
        }
        while (unconfirmedSlices && !timeline.empty()) {
            timeline.pop_back();
            --unconfirmedSlices;
        }
        cores.clear();
        awaitingBootEvents = false;
        epochUs = headerUs; // 快照先于积压事件发出时，后到的旧事件也不能重新配对。
    }
    QHash<quint32, const Task *> previous;
    for (const auto &t : std::as_const(latest.tasks))
        previous.insert(t.id, &t);

    QSet<quint32> present;
    // 无符号相减同时处理计数器回绕。总时钟未启用、首帧或任务句柄被复用时留空。
    const quint32 dt = next.ticks - latest.ticks;
    const bool timed = haveSnapshot && dt && next.hasCounters() && latest.hasCounters();
    int idleTasks = 0, idleSamples = 0;
    qint64 idleTicks = 0;
    for (auto &t : next.tasks) {
        present.insert(t.id);
        if (t.idle)
            ++idleTasks;
        const auto *before = previous.value(t.id);
        if (before && (before->name != t.name || before->idle != t.idle)) {
            timing.remove(t.id);
            // v1 没有任务创建时间。只从确认新身份的时刻起为新任务累计耗时。
            track(t.id).validFrom = headerUs;
            continue;
        }
        if (!timed || !before)
            continue;
        const quint32 used = t.run - before->run;
        if (used > dt)
            continue;
        t.cpu = used * 100.0 / dt;
        if (t.idle) {
            ++idleSamples;
            idleTicks += used;
        }
    }
    if (idleTasks && idleSamples == idleTasks)
        next.cpu = 100.0 * (1.0 - double(idleTicks) / (qint64(dt) * idleTasks));
    timing.removeIf([&](auto it) { return !present.contains(it.key()); });
    // 旧句柄被回收或复用时，未结束的切换片段不能记给下一份任务。
    for (auto &core : cores) {
        if (!core.task) continue;
        const auto stats = timing.constFind(core.task);
        if (stats == timing.cend() || stats->generation != core.generation) {
            core.task = 0;
            core.elapsed = 0;
            core.generation = 0;
        }
    }
    bool bindNames = false;
    for (const auto &task : std::as_const(next.tasks)) {
        auto &stats = track(task.id);
        if (stats.name.isEmpty() && !task.name.isEmpty() && stats.switches)
            bindNames = true;
        stats.name = task.name;
    }
    if (bindNames) {
        // 切换片段先于首份任务表到达。只补同一代次的名称，不回写已复用的 ID。
        for (auto &slice : timeline) {
            if (slice.isr || !slice.generation || !slice.name.isEmpty()) continue;
            const auto stats = timing.constFind(slice.id);
            if (stats != timing.cend() && slice.generation == stats->generation)
                slice.name = stats->name;
        }
    }
    snapshotUs = headerUs;
    confirmed = timing;
    unconfirmedSlices = 0;

    if (history.size() == 300)
        history.removeFirst();
    history.append(QJsonObject{{"timeUs", headerUs}, {"cpu", next.cpu}, {"heapFree", measured(next.heapFree)}});
    haveSnapshot = true;
    latest = std::move(next);
}

void RtosModel::Impl::event(qint64 time, quint32 id, quint8 type, quint8 cpu) {
    auto &core = cores[cpu];
    // 可能从 ISR 或任务执行中间才接入。首尾配不上的片段不参与耗时统计。
    if (time < core.since || (type == 2 && id != core.task) ||
        (type == 4 && (core.interrupts.isEmpty() || core.interrupts.last() != id)) ||
        (type == 3 && core.interrupts.size() >= 32)) {
        core = {};
        return;
    }
    auto segment = core.slice(cpu, time);
    if ((segment.isr || segment.id) && segment.end > segment.start) {
        if (!segment.isr) {
            const auto stats = timing.constFind(segment.id);
            if (stats != timing.cend() && stats->generation == segment.generation)
                segment.name = stats->name;
            core.elapsed += segment.end - segment.start;
        }
        if (timeline.size() == 1024)
            timeline.pop_front();
        timeline.push_back(std::move(segment));
        unconfirmedSlices = std::min(unconfirmedSlices + 1, timeline.size());
    }
    core.since = time;
    if (type == 3) {
        core.interrupts.append(id);
        return;
    }
    if (type == 4) {
        core.interrupts.removeLast();
        return;
    }
    // 连续两次切入可能是采集端缓冲溢出丢掉了切出。只有收到明确的
    // 配对切出，才把该段纳入最短、最长及平均执行耗时。
    if (type == 2) {
        if (auto it = timing.find(core.task); it != timing.end() && it->generation == core.generation)
            it->finish(core.elapsed);
    }
    core.elapsed = 0;
    core.generation = 0;
    core.task = type == 1 ? id : 0;
    if (type == 1) {
        // 允许先收到切换事件、稍后才收到任务名。未登记句柄总数也有上限。
        if (timing.size() < 256 || timing.contains(id)) {
            auto &stats = track(id);
            if (time >= stats.validFrom) {
                core.generation = stats.generation;
                ++stats.switches;
            }
        }
        ++switches;
        const auto ms = time / 1000;
        auto &slot = rate[size_t(ms % 1000)];
        if (slot.ms < ms)
            slot = {ms, 0};
        if (slot.ms == ms)
            ++slot.count;
    }
}

// 首批事件之前仅有快照和故障。若后到的事件证明时钟原点过早，
// 同步平移本次启动的包头和身份边界，不改动重启前已确认的数据。
void RtosModel::Impl::shiftBootHeaders(qint64 shift) {
    headerUs += shift;
    nowUs += shift;
    if (haveSnapshot) snapshotUs += shift;
    for (auto *table : {&timing, &confirmed})
        for (auto &task : *table)
            if (task.validFrom >= epochUs) task.validFrom += shift;
    for (auto *rows : {&history, &faults}) {
        for (auto i = rows->size(); i > 0; --i) {
            auto row = rows->at(i - 1).toObject();
            const auto time = row["timeUs"].toInteger();
            if (time < epochUs) break;
            row["timeUs"] = time + shift;
            rows->replace(i - 1, row);
        }
    }
}

bool RtosModel::Impl::accept(const char *packet, int size, bool restart) {
    const auto kind = u8(packet + 5);
    const auto serial = u32(packet + 8), stamp = u32(packet + 12);
    const auto *p = packet + headerSize, *end = packet + size - crcSize;
    const quint32 step = serial - seq;
    // 0 也是普通序号回绕后的首包，跨过 0xffffffff 的漏帧仍应统计。
    const bool restarted = restart || (frames && serial == 0 &&
        (step > 0x7fffffffu || (step != 1 && eventDelta(stamp, micros) < 0)));
    if (frames && !restarted && (!step || step > 0x7fffffffu))
        return false;

    // 先完整检查这一包，不能让坏包中的部分事件改变调度上下文、历史或时基。
    Snapshot next;
    QString reason;
    // 负的小幅抖动不应让播放轴多出约 71 分钟。时钟回绕时按相邻帧的
    // 最短有符号差扩展，迟到的事件仍相对于各自包头定位。
    qint64 base = !frames ? stamp : headerUs + eventDelta(stamp, micros);
    if (restarted) {
        // 重置采集序号不一定重置硬件计时器。连续时只计增量，计时器回退时
        // 将新纪元的零点接在旧轴末端，保留首份快照前已排队的切换事件。
        base = stamp < micros ? nowUs + 1 + stamp : std::max(nowUs + 1, base);
    }
    if (kind == 1 && !next.decode(p, end))
        return false;
    if (kind == 2) {
        const auto originalBase = base;
        for (const auto *e = p; e < end; e += 10) {
            const auto type = u8(e + 8);
            if (!type || type > 5 || (type <= 2 && !u32(e + 4)) ||
                (type == 5 && (end - p != 10 || u8(e + 9) != 255)))
                return false;
            const auto offset = eventDelta(u32(e), stamp);
            if (!frames && base + offset < 0)
                base += clockPeriod;
            if (restarted)
                base = std::max(base, nowUs + 1 - offset);
            else if (awaitingBootEvents && step == 1 && type != 5)
                base = std::max(base, epochUs - offset);
        }
        // 不凭首张快照的时间判断硬件是否归零。仅在整帧验证后，
        // 按最早事件与旧段末尾的实际重叠量修正新段，保留事件间隔。
        if (!restarted && awaitingBootEvents && base > originalBase)
            shiftBootHeaders(base - originalBase);
    }
    if (kind == 3) {
        const auto *str = p + 36;
        if (!readName(str, end, reason) || str != end)
            return false;
    }

    if (restarted) {
        // 重启后的设备时间接在旧时间轴之后；保留已经完成的历史和故障现场。
        epochUs = nowUs + 1;
        awaitingBootEvents = true;
        cores.clear();
        timing.clear();
        confirmed.clear();
        unconfirmedSlices = 0;
        snapshotUs = 0;
        latest = {};
        haveSnapshot = false;
        rate = {};
    } else if (frames && step != 1) {
        lost += step - 1;
        awaitingBootEvents = false;
        cores.clear();
        latest.gapPending = false;
    }
    seq = serial;
    if (base >= headerUs) {
        micros = stamp;
        headerUs = base;
    }
    nowUs = std::max(nowUs, headerUs);
    ++frames;
    if (kind == 1) {
        update(std::move(next));
    } else if (kind == 2) {
        awaitingBootEvents = false;
        for (const auto *e = p; e < end; e += 10) {
            if (u8(e + 8) == 5) {
                // 标记携带累计值。即使没有下一份快照，也要立即反映这次溢出。
                latest.dropped = u32(e + 4);
                latest.gapPending = false;
                cores.clear();
                continue;
            }
            const auto t = base + eventDelta(u32(e), stamp);
            if (t >= epochUs) {
                nowUs = std::max(nowUs, t);
                event(t, u32(e + 4), u8(e + 8), u8(e + 9));
            }
        }
    } else {
        if (faults.size() == 64)
            faults.removeFirst();
        QJsonObject fault{{"timeUs", headerUs}, {"reason", reason}};
        for (const auto key : {"taskId", "pc", "lr", "sp", "xpsr", "cfsr", "hfsr", "mmfar", "bfar"}) {
            fault[key] = qint64(u32(p));
            p += 4;
        }
        const auto task = timing.constFind(quint32(fault["taskId"].toInteger()));
        if (task != timing.cend() && !task->name.isEmpty() && base >= task->validFrom) {
            fault["taskName"] = task->name;
            fault["taskGeneration"] = task->generation;
        }
        faults.append(fault);
    }
    return true;
}

// 串口掉字节有可能让残帧宣称一个很长的负载。只有后续帧完整且 CRC 正确
// 才提前跳过前缀，分段收到的合法包不因名字中包含 WTRT 而被切断。
qsizetype RtosModel::Impl::resync(qsizetype pos) {
    qsizetype resume = pending.size() - 3;
    auto next = pending.indexOf("WTRT", pos + scanFrom);
    while (next >= 0) {
        const auto available = pending.size() - next;
        if (available < headerSize) {
            resume = std::min(resume, next);
            break;
        }
        const auto *p = pending.constData() + next;
        const auto size = packetSize(p);
        if (size > available)
            resume = std::min(resume, next);
        else if (size && hasCrc(p, size))
            return next;
        next = pending.indexOf("WTRT", next + 4);
    }
    scanFrom = resume - pos;
    return -1;
}

void RtosModel::Impl::feed(const std::function<void(const QByteArray &)> &onFrame, bool indexed) {
    qsizetype used = 0;
    while (used < pending.size()) {
        const auto pos = pending.indexOf("WTRT", used);
        if (pos < 0) {
            // 普通日志也可能混在同一串口，保留可能切开的四字节魔数即可。
            used = std::max(used, pending.size() - 3);
            break;
        }
        used = pos;
        const auto remaining = pending.size() - used;
        if (remaining < headerSize)
            break;
        const auto *p = pending.constData() + used;
        const auto size = packetSize(p);
        if (size > remaining) {
            const auto next = resync(used);
            if (next < 0)
                break;
            used = next;
            scanFrom = 4;
            ++errors;
            ++revision;
            continue;
        }
        scanFrom = 4;
        ++revision;
        if (!size || !hasCrc(p, size)) {
            ++errors;
            used += 4;
            continue;
        }
        const auto serial = u32(p + 8), stamp = u32(p + 12);
        const auto step = serial - seq;
        if (!restartCandidates.isEmpty()) {
            const auto *last = restartCandidates.constLast().constData();
            if (serial != u32(last + 8) + 1 || stamp < u32(last + 12)) {
                errors += restartCandidates.size();
                restartCandidates.clear();
            }
        }
        // 无启动标识的 v1：序号 0 丢失时，要求序号与设备时间同时大幅回退，
        // 且从启动初期起连续三帧有效。单个迟到包、重复包、计数器回绕均不触发。
        const bool possibleRestart = frames && serial && serial <= 32 && serial <= seq / 2 &&
            step > 0x7fffffffu && stamp < micros && stamp <= micros / 2;
        if (!indexed && (possibleRestart || !restartCandidates.isEmpty())) {
            restartCandidates.append(QByteArray(p, size));
            used += size;
            if (restartCandidates.size() < 3)
                continue;
            Impl probe;
            const bool valid = std::all_of(restartCandidates.cbegin(), restartCandidates.cend(),
                [&](const QByteArray &frame) { return probe.accept(frame.constData(), int(frame.size())); });
            if (valid) {
                bool first = true;
                for (const auto &frame : std::as_const(restartCandidates)) {
                    accept(frame.constData(), int(frame.size()), first);
                    first = false;
                    if (onFrame)
                        onFrame(frame);
                }
            } else {
                errors += restartCandidates.size();
            }
            restartCandidates.clear();
            continue;
        }
        if (!accept(p, size, indexed && possibleRestart))
            ++errors;
        else if (onFrame)
            onFrame(QByteArray(p, size));
        used += size;
    }
    pending.remove(0, used);
}

QJsonArray RtosModel::Impl::tasks() const {
    QJsonArray result;
    for (const auto &t : latest.tasks) {
        const auto stats = timing.value(t.id);
        result.append(QJsonObject{
            {"id", qint64(t.id)}, {"name", t.name}, {"generation", stats.generation},
            {"state", t.state}, {"priority", t.priority},
            {"idle", t.idle}, {"core", t.core == 255 ? QJsonValue() : QJsonValue(int(t.core))},
            {"cpu", t.cpu}, {"runTime", qint64(t.run)}, {"stackTotal", measured(t.total)},
            {"stackMinFree", measured(t.minimum)}, {"switches", stats.switches},
            {"lastUs", stats.count ? QJsonValue(stats.last) : QJsonValue()},
            {"minUs", stats.count ? QJsonValue(stats.minimum) : QJsonValue()},
            {"maxUs", stats.count ? QJsonValue(stats.maximum) : QJsonValue()},
            {"avgUs", stats.count ? QJsonValue(double(stats.sum) / stats.count) : QJsonValue()}
        });
    }
    return result;
}

QJsonArray RtosModel::Impl::slices() const {
    QJsonArray result;
    const auto append = [&](const Slice &s) {
        QJsonObject slice{{"startUs", s.start}, {"endUs", s.end}, {"core", s.core},
                          {"id", qint64(s.id)}, {"isr", s.isr}};
        if (!s.isr) {
            const auto current = timing.constFind(s.id);
            if (current == timing.cend() || current->generation != s.generation) {
                slice["generation"] = s.generation;
                slice["name"] = s.name;
                slice["historical"] = true;
            }
        }
        result.append(slice);
    };
    for (const auto &s : timeline)
        append(s);
    // 未到达缺口位置时不能把当前任务的临时片段延长至新快照时刻。
    if (latest.gapPending)
        return result;
    for (auto it = cores.cbegin(); it != cores.cend(); ++it) {
        const auto s = it->slice(it.key(), nowUs);
        if ((s.isr || s.id) && s.start < s.end) {
            if (result.size() == 1024)
                result.removeFirst();
            append(s);
        }
    }
    return result;
}

RtosModel::RtosModel() : d(std::make_unique<Impl>()) {}
RtosModel::~RtosModel() = default;
RtosModel::RtosModel(RtosModel &&) noexcept = default;
RtosModel &RtosModel::operator=(RtosModel &&) noexcept = default;

void RtosModel::reset(bool keepPartialFrame) {
    auto next = std::make_unique<Impl>();
    if (keepPartialFrame) {
        // 实时清空统计时保留尚未收齐的帧，录制文件不会因此丢包。
        next->pending = std::move(d->pending);
        next->scanFrom = d->scanFrom;
    }
    next->revision = d->revision + 1;
    d = std::move(next);
}

void RtosModel::feed(const QByteArray &bytes, const std::function<void(const QByteArray &)> &onFrame) {
    ingest(bytes, onFrame, false);
}

void RtosModel::feedIndexed(const QByteArray &bytes) {
    ingest(bytes, {}, true);
}

void RtosModel::ingest(const QByteArray &bytes, const std::function<void(const QByteArray &)> &onFrame, bool indexed) {
    // 即使一次读入整份抓包，暂存区也只需容纳一个待补齐帧和一个输入块。
    for (qsizetype offset = 0; offset < bytes.size(); offset += maxPayload) {
        d->pending.append(bytes.constData() + offset, std::min<qsizetype>(maxPayload, bytes.size() - offset));
        d->feed(onFrame, indexed);
    }
}

quint64 RtosModel::revision() const {
    return d->revision;
}

qint64 RtosModel::frameTimeUs() const {
    return d->headerUs;
}

QJsonObject RtosModel::snapshot() const {
    qint64 switchRate = 0;
    for (const auto &slot : d->rate)
        if (slot.ms > d->nowUs / 1000 - 1000)
            switchRate += slot.count;
    return {
        {"frames", d->frames}, {"errors", d->errors}, {"lost", d->lost},
        {"dropped", qint64(d->latest.dropped)}, {"nowUs", d->nowUs}, {"cpu", d->latest.cpu},
        {"heapTotal", measured(d->latest.heapTotal)}, {"heapFree", measured(d->latest.heapFree)},
        {"heapMinFree", measured(d->latest.heapMinFree)}, {"switches", d->switches},
        {"switchRate", switchRate}, {"tasks", d->tasks()}, {"objects", d->latest.objects},
        {"timeline", d->slices()}, {"history", d->history}, {"faults", d->faults}
    };
}
