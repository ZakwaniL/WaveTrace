#include "session.h"
#include "release.h"
#include <algorithm>

namespace {
using WaveTraceRelease::indexFormat;
constexpr qint64 maxTime = 253402300799999LL;
constexpr qint64 maxIndex = 64 * 1024 * 1024;
constexpr qint64 maxBlock = 16 * 1024 * 1024;
// 为末尾的 8192 字节半帧、最长 65536 字符的端点与计数保留空间。
constexpr qint64 footerReserve = 512 * 1024;
constexpr int maxMarks = 4096;
constexpr int maxVolumes = 100000;
constexpr int blockEvents = 2048;

QByteArray jsonLine(const QJsonObject &obj) {
    return QJsonDocument(obj).toJson(QJsonDocument::Compact) + '\n';
}

// 索引不含路径。只从用户选择的文件名推导同目录内的卷名。
QString volumePath(const QString &root, int volume) {
    return volume == 1 ? root : root + QString(".part-%1.wtr").arg(volume, 6, 10, QChar('0'));
}

bool plainFile(const QString &path) {
    const QFileInfo file(path);
    return file.isFile() && !file.isSymLink() && !file.isJunction();
}

bool readSeed(const QJsonObject &obj, TraceSeed &seed) {
    const auto bytes = QByteArray::fromBase64Encoding(obj["pending"].toString().toLatin1(),
                                                      QByteArray::AbortOnBase64DecodingErrors);
    if (!bytes || bytes.decoded.size() > 8192)
        return false;
    seed.pending = bytes.decoded;
    seed.peer = obj["peer"].toString();
    seed.route = obj["route"].toInteger(-1);
    seed.rx = obj["rx"].toInteger(-1);
    seed.tx = obj["tx"].toInteger(-1);
    seed.frame = obj["frame"].toInteger(-1);
    if (obj.contains("protocol"))
        seed.protocol = obj["protocol"].toObject();
    return seed.peer.size() <= 65536 && seed.rx >= 0 && seed.tx >= 0 && seed.frame >= 0 &&
           seed.rx < (1LL << 56) && seed.tx < (1LL << 56) && seed.frame < (1LL << 53);
}
} // namespace

QJsonObject traceSeedJson(const TraceSeed &seed) {
    return {{"pending", QString::fromLatin1(seed.pending.toBase64())}, {"peer", seed.peer},
            {"route", seed.route}, {"rx", seed.rx}, {"tx", seed.tx}, {"frame", seed.frame}};
}

void Recorder::run(QString path, QJsonObject config, bool exclusive) {
    const bool indexed = split.enabled();
    const auto series = QUuid::createUuid().toString(QUuid::Id128);
    const auto resumeState = config.take("resume").toObject();
    QFile file(path), index(path + ".idx");
    const auto fail = [&](QString reason) {
        std::lock_guard lock(mutex);
        failed = true;
        error = reason.isEmpty() ? QStringLiteral("录制写入失败，已停止") : reason;
        ready = true;
        wake.notify_one();
    };
    auto header = [&](int part, const TraceSeed &seed) {
        auto snapshot = config;
        if (!seed.protocol.isEmpty())
            snapshot["protocol"] = seed.protocol;
        QJsonObject row{{"format",WaveTraceRelease::recordingFormat}, {"config",snapshot}};
        if (!resumeState.isEmpty() && part == 1)
            row["resume"] = resumeState;
        if (indexed) {
            row["series"] = series;
            row["volume"] = part;
            if (part > 1)
                row["resume"] = traceSeedJson(seed);
        }
        return jsonLine(row);
    };
    if (!file.open(QIODevice::WriteOnly | (exclusive ? QIODevice::NewOnly : QIODevice::NotOpen)))
        return fail("无法新建录制文件，已有文件请换名。" + file.errorString());
    if (indexed && !index.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return fail("无法新建录制索引。" + index.errorString());
    QCryptographicHash indexHash(QCryptographicHash::Sha256);
    const auto writeIndex = [&](const QJsonObject &obj) {
        const auto bytes = jsonLine(obj);
        indexHash.addData(bytes);
        return bytes.size() <= maxBlock && index.pos() + bytes.size() <= maxIndex &&
               index.write(bytes) == bytes.size();
    };
    QByteArray firstHeader;
    if (format == CaptureFormat::Trace)
        firstHeader = header(1, {});
    if (format == CaptureFormat::Csv)
        firstHeader = "unix_ms,direction,bytes,hex\r\n";
    if (firstHeader.size() > maxBlock || file.write(firstHeader) != firstHeader.size())
        return fail("录制文件头写入失败。" + file.errorString());
    if (indexed) {
        indexHash.addData(firstHeader);
        if (!writeIndex({{"format",indexFormat},{"series",series},{"checksum","sha256"}}))
            return fail("无法写入录制索引");
    }
    volume = 1;
    {
        std::lock_guard lock(mutex);
        ready = true;
        wake.notify_one();
    }

    // 每个索引块最多 2048 个事件，通常不超过 1 MiB。单条大消息不可截断。
    TraceBlock block;
    QJsonObject lastProtocol, seed;
    QJsonArray marks;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 volumeStart = -1, entries = 0, blockBudget = 0;
    int nmarks = 0;
    const auto closeBlock = [&] {
        if (!block.count)
            return true;
        const bool ok = writeIndex({{"volume",volume.load()}, {"offset",block.offset}, {"bytes",block.bytes},
                                    {"count",block.count}, {"first",block.first}, {"last",block.last},
                                    {"high",block.high}, {"state",seed}, {"marks",marks},
                                    {"sha256",QString::fromLatin1(hash.result().toHex())}});
        marks = {};
        block = {};
        hash.reset();
        return ok;
    };

    const auto closeIndex = [&](const TraceSeed &state, bool interrupted) {
        if (!closeBlock())
            return false;
        auto tail = traceSeedJson(state);
        tail["protocol"] = state.protocol;
        // 协议已保存在最后一块中，极大的快照不应挤占封卷空间。
        if (jsonLine(tail).size() + 512 > footerReserve)
            tail.remove("protocol");
        QJsonObject footer{{"end",entries},{"tail",tail},{"interrupted",interrupted}};
        indexHash.addData(jsonLine(footer));
        footer["sha256"] = QString::fromLatin1(indexHash.result().toHex());
        return writeIndex(footer) && index.flush();
    };

    QElapsedTimer clock;
    clock.start();
    for (;;) {
        std::unique_lock lock(mutex);
        wake.wait_for(lock, std::chrono::milliseconds(400), [this] { return done || !queue.empty(); });
        if (done && queue.empty())
            break;
        std::deque<Item> local;
        queue.swap(local);
        pending = 0;
        lock.unlock();
        wake.notify_one();
        for (const auto &item : local) {
            if (indexed) {
                if (entries >= std::numeric_limits<int>::max() - 1) {
                    if (!file.flush() || !closeIndex(item.before,true))
                        return fail("录制已达事件上限，索引写入失败");
                    return fail("本次录制已达到事件数量上限");
                }
                const bool rotate = volumeStart >= 0 &&
                    ((split.bytes && file.pos() + item.raw.size() > split.bytes) ||
                     (split.milliseconds && item.time - volumeStart >= split.milliseconds));
                if (rotate || block.count >= blockEvents || block.bytes + item.raw.size() > 1024*1024 ||
                    (block.count && item.before.protocol != block.seed.protocol)) {
                    if (!closeBlock())
                        return fail("录制索引写入失败");
                }
                // 在写数据或创建下一卷前估算本块上限，避免最后一块写完才发现索引不能封卷。
                if (!block.count) {
                    seed = traceSeedJson(item.before);
                    if (lastProtocol != item.before.protocol) {
                        lastProtocol = item.before.protocol;
                        seed["protocol"] = lastProtocol;
                    }
                    blockBudget = qMin(maxBlock, maxIndex - index.pos() - footerReserve)
                                  - jsonLine(seed).size() - 512;
                }
                if (!item.mark.isEmpty() && nmarks < maxMarks)
                    blockBudget -= 64 + item.mark.size() * 6; // JSON 转义和标记序号、时间
                if (blockBudget < 0) {
                    if (!file.flush() || !closeIndex(item.before,true))
                        return fail("录制索引已达上限，封卷失败");
                    return fail("录制索引已达上限，已保存此前的分卷");
                }
                if (rotate) {
                    if (!file.flush() || !index.flush())
                        return fail("分卷保存失败，请检查可用磁盘空间");
                    file.close();
                    const auto next = volume.load() + 1;
                    // 分卷失败时，先封存上一卷及其精确半帧状态，避免先前的长录制无法读取。
                    auto interrupted = [&](const QString &reason) {
                        const bool saved = closeIndex(item.before,true);
                        fail(reason + (saved ? " 已保存此前的分卷。" : " 索引写入失败。"));
                    };
                    if (next > maxVolumes)
                        return interrupted("录制已达到分卷数量上限。");
                    file.setFileName(volumePath(path, next));
                    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
                        return interrupted(QString("无法创建第 %1 卷，未覆盖已有文件。").arg(next) + file.errorString());
                    const auto head = header(next, item.before);
                    if (file.write(head) != head.size())
                        return interrupted("分卷文件头写入失败。" + file.errorString());
                    volume = next;
                    volumeStart = -1;
                }
                if (volumeStart < 0)
                    volumeStart = item.time;
                if (!block.count) {
                    block.offset = file.pos();
                    block.first = item.time;
                    block.seed = item.before;
                }
                if (!item.mark.isEmpty() && nmarks < maxMarks) {
                    marks.append(QJsonArray{block.count,item.time,item.mark});
                    ++nmarks;
                }
                block.last = item.time;
                block.high = std::max(block.high,item.time);
                ++block.count;
                ++entries;
                block.bytes += item.raw.size();
                hash.addData(item.raw);
            }
            if (file.write(item.raw) != item.raw.size())
                return fail(file.errorString());
        }
        if (clock.elapsed() > 350) {
            if (!file.flush() || (indexed && !index.flush()))
                return fail("录制写入失败，请检查可用磁盘空间");
            clock.restart();
        }
    }
    if (!file.flush())
        return fail(file.errorString());
    if (indexed && !closeIndex(current,!error.isEmpty()))
        return fail("录制索引未能完整写入，请检查可用磁盘空间");
}

bool TraceArchive::open(const QString &path, QString &error, int rate) {
    *this = {};
    error.clear();
    root = QFileInfo(path).absoluteFilePath();
    if (!plainFile(root)) {
        error = "请选择本地录制文件，不支持链接";
        return false;
    }
    QByteArray firstHeader;
    auto inspect = [&](const QString &p) {
        QFile file(p);
        if (file.open(QIODevice::ReadOnly)) {
            firstHeader = file.readLine(maxBlock + 2);
            auto header = firstHeader.trimmed();
            if (header.startsWith("\xef\xbb\xbf"))
                header = header.mid(3);
            return QJsonDocument::fromJson(header).object();
        }
        return QJsonObject{};
    };
    auto head = path.endsWith(".wtr",Qt::CaseInsensitive) ? inspect(root) : QJsonObject{};
    if (head.contains("format") && head["format"] != WaveTraceRelease::recordingFormat) {
        error = QString("录制格式不匹配。请使用 %1 格式的录制文件。").arg(WaveTraceRelease::recordingFormat);
        return false;
    }
    series = head.value("series").toString();
    if (series.isEmpty()) {
        if (head.contains("volume") || head.contains("series")) {
            error = "录制分卷标识无效，请核对原始文件";
            return false;
        }
        if (!loadCapture(root, page, config, error, rate))
            return false;
        if (head.contains("resume") && !readSeed(head["resume"].toObject(), initial)) {
            error = "录制起始协议状态无效";
            return false;
        }
        total = int(page.size());
        firstTime = page.first().time;
        lastTime = page.last().time;
        for (int i=0; i<total && marks.size()<maxMarks; ++i)
            if (page[i].dir == "MARK" || page[i].dir == "GAP")
                marks.append({i+1,page[i].time,page[i].note.left(256)});
        return true;
    }
    const auto requested = head["volume"].toInt();
    error = "分卷头或索引不完整，请确认首卷、各分卷和 .idx 位于同一目录";
    if (requested < 1 || requested > maxVolumes || series.size() != 32 ||
        head["format"] != WaveTraceRelease::recordingFormat)
        return false;
    if (requested > 1) {
        const auto suffix = volumePath({}, requested);
        if (!root.endsWith(suffix,Qt::CaseInsensitive))
            return false;
        root.chop(suffix.size());
        if (!root.endsWith(".wtr", Qt::CaseInsensitive) || !plainFile(root))
            return false;
        head = inspect(root);
        if (head["format"] != WaveTraceRelease::recordingFormat || head["series"] != series ||
            head["volume"] != 1)
            return false;
    }
    config = head["config"].toObject();
    QFile index(root + ".idx");
    if (!plainFile(index.fileName()) || !index.open(QIODevice::ReadOnly) || index.size() > maxIndex)
        return false;
    const auto firstLine = index.readLine(4096);
    const auto header = QJsonDocument::fromJson(firstLine).object();
    if (header["format"] != indexFormat || header["series"] != series || header["checksum"] != "sha256")
        return false;
    QCryptographicHash indexHash(QCryptographicHash::Sha256);
    indexHash.addData(firstHeader);
    indexHash.addData(firstLine);
    bool ended = false;
    TraceSeed seed;
    while (!index.atEnd()) {
        const auto line = index.readLine(maxBlock + 2);
        auto obj = QJsonDocument::fromJson(line).object();
        if (obj.contains("end")) {
            const auto stored = obj.take("sha256").toString().toLatin1();
            indexHash.addData(jsonLine(obj));
            if (stored != indexHash.result().toHex()) {
                error = "录制文件头或时间索引校验失败，请核对原始录制";
                return false;
            }
            if (obj["end"].toInteger(-1) != total || !index.atEnd() || !readSeed(obj["tail"].toObject(),tail))
                return false;
            interrupted = obj["interrupted"].toBool();
            ended = true;
            break;
        }
        indexHash.addData(line);
        TraceBlock block;
        block.base = total;
        block.volume = obj["volume"].toInt();
        block.offset = obj["offset"].toInteger(-1);
        block.bytes = obj["bytes"].toInteger(-1);
        block.count = obj["count"].toInt();
        block.first = obj["first"].toInteger(-1);
        block.last = obj["last"].toInteger(-1);
        block.high = obj["high"].toInteger(-1);
        block.digest = QByteArray::fromHex(obj["sha256"].toString().toLatin1());
        if (block.volume < 1 || block.volume > maxVolumes || block.volume < lengths.size() ||
            block.volume > lengths.size()+1 || block.count < 1 || block.count > blockEvents ||
            block.bytes < 1 || block.bytes > maxBlock || block.offset < 1 || block.offset > (1LL<<53) ||
            block.first < 0 || block.last < 0 || block.high > maxTime ||
            block.high < qMax(block.first,block.last) || block.digest.size() != 32 ||
            block.count >= std::numeric_limits<int>::max() - total ||
            !readSeed(obj["state"].toObject(),seed))
            return false;
        if (block.volume > lengths.size()) {
            if (block.offset > maxBlock)
                return false;
            if (block.volume == requested)
                firstPosition = block.base + 1;
            lengths.append(block.offset);
        }
        if (block.offset != lengths.last())
            return false;
        lengths.last() += block.bytes;
        total += block.count;
        block.seed = seed;
        if (!blocks.isEmpty())
            block.high = qMax(block.high,blocks.last().high);
        blocks.append(std::move(block));
        for (const auto &value : obj["marks"].toArray()) {
            const auto a = value.toArray();
            if (a.size()!=3 || a[0].toInt(-1)<0 || a[0].toInt(-1)>=blocks.last().count ||
                a[1].toInteger(-1)<0 || a[1].toInteger(-1)>maxTime || marks.size()>=maxMarks)
                return false;
            marks.append({blocks.last().base + a[0].toInt() + 1,a[1].toInteger(),a[2].toString().left(256)});
        }
    }
    if (!ended)
        return false;
    if (!total) {
        error = "录制文件中没有数据";
        return false;
    }
    if (requested > lengths.size())
        return false;
    firstTime = blocks.first().first;
    lastTime = blocks.last().last;
    initial = blocks.first().seed;
    if (!at(firstPosition - 1)) {
        error = failure;
        return false;
    }
    error.clear();
    return true;
}

int TraceArchive::blockFor(int index) const {
    auto end = std::upper_bound(blocks.cbegin(), blocks.cend(), index,
                                [](int value,const TraceBlock &b) { return value < b.base; });
    return qMax(0,int(end-blocks.cbegin()) - 1);
}

int TraceArchive::volumeAt(int index) const {
    return indexed() ? blocks[blockFor(index)].volume : int(total > 0);
}

int TraceArchive::volumeStart(int number) const {
    const auto it = std::lower_bound(blocks.cbegin(),blocks.cend(),number,
                                     [](const TraceBlock &b,int n) { return b.volume < n; });
    return it == blocks.cend() ? total : it->base + 1;
}

// 定位时从前一个块预热图表和终端缓存。顺序播放始终复用工作台当前的解析器。
int TraceArchive::checkpoint(int position, TraceSeed &seed) const {
    if (indexed()) {
        const auto &block = blocks[qMax(0,blockFor(qMax(0,position-1))-1)];
        seed = block.seed;
        return block.base;
    }
    seed = initial;
    return 0;
}

// 打开指定分卷时，首次定位还要读取目标块之前的记录。
// 在替换旧会话前验证整段预读范围，缺卷或校验失败不影响正在查看的文件。
bool TraceArchive::validateStart(bool fromBeginning) {
    if (!indexed())
        return true;
    const int last = blockFor(firstPosition - 1);
    for (int i = fromBeginning ? 0 : qMax(0, last - 1); i <= last; ++i)
        if (!loadPage(i))
            return false;
    return true;
}

bool TraceArchive::loadPage(int number) {
    if (cached == number)
        return true;
    const auto &block = blocks.at(number);
    const auto path = volumePath(root,block.volume);
    QFile file(path);
    failure = QString("第 %1 卷缺失或已改变，请核对录制文件").arg(block.volume);
    if (!plainFile(path) || !file.open(QIODevice::ReadOnly) || file.size()!=lengths.at(block.volume-1))
        return false;
    const auto header = QJsonDocument::fromJson(file.readLine(maxBlock+2)).object();
    if (header["series"]!=series || header["volume"]!=block.volume ||
        header["format"]!=WaveTraceRelease::recordingFormat || file.pos()>block.offset || !file.seek(block.offset))
        return false;
    auto raw = file.read(block.bytes);
    if (raw.size()!=block.bytes || QCryptographicHash::hash(raw,QCryptographicHash::Sha256)!=block.digest)
        return false;
    raw.prepend(jsonLine({{"format",WaveTraceRelease::recordingFormat}}));
    QBuffer input(&raw);
    input.open(QIODevice::ReadOnly);
    QJsonObject ignored;
    QString detail;
    QVector<Event> decoded;
    if (!loadCapture(input,CaptureFormat::Trace,decoded,ignored,detail) || decoded.size()!=block.count ||
        decoded.first().time!=block.first || decoded.last().time!=block.last)
        return false;
    page = std::move(decoded);
    cached = number;
    failure.clear();
    return true;
}

const Event *TraceArchive::at(int index) {
    if (index < 0 || index >= total)
        return nullptr;
    if (!indexed())
        return &page.at(index);
    if (cached < 0 || index < blocks[cached].base || index >= blocks[cached].base + blocks[cached].count)
        if (!loadPage(blockFor(index)))
            return nullptr;
    return &page.at(index - blocks[cached].base);
}

int TraceArchive::findTime(qint64 target) {
    int base = 0;
    if (indexed()) {
        const auto it = std::lower_bound(blocks.cbegin(),blocks.cend(),target,
                                         [](const TraceBlock &b,qint64 t) { return b.high < t; });
        if (it == blocks.cend())
            return total;
        if (!loadPage(int(it-blocks.cbegin())))
            return -1;
        base = it->base;
    }
    for (int i=0;i<page.size();++i)
        if (page[i].time >= target)
            return base + i + 1;
    return total;
}
