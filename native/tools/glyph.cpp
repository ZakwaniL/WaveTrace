#include "common_p.h"
#include "web/canvas_model.h"
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDialog>
#include <QFontComboBox>
#include <QFormLayout>
#include "web/web_dialog.h"
#include <QMap>
#include <QPainter>
#include <QSaveFile>
#include <QSet>
#include <QSignalBlocker>
#include <QStringDecoder>
#include <QTemporaryDir>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace wt::tools_private {

// 单色点阵逐像素编辑。只有在序列化时才应用扫描方向、位序和极性。
struct PixelLayout {
    int scan = 0;
    bool msb = false;
    bool inverted = false;
    int byteCount(int w, int h) const { return (scan & 1) ? ((w + 7) / 8) * h : ((h + 7) / 8) * w; }

    // 将屏幕坐标映射为字节偏移和单个位掩码，正向打包与反向导入共用这套坐标变换。
    std::pair<int, quint8> bit(int x, int y, int w, int h) const {
        int u = scan & 1 ? x / 8 : x, v = scan & 1 ? y : y / 8;
        int offset = (scan == 1 || scan == 2) ? v * (scan == 1 ? (w + 7) / 8 : w) + u
                                              : u * (scan == 0 ? (h + 7) / 8 : h) + v;
        int k = (scan & 1 ? x : y) & 7;
        return {offset, quint8(msb ? 128 >> k : 1 << k)};
    }
    QByteArray pack(const QImage &image) const {
        int w = image.width(), h = image.height();
        QByteArray data(byteCount(w, h), inverted ? char(255) : 0);
        for (int y = 0; y < h; ++y) {
            const uchar *row = image.constScanLine(y);
            for (int x = 0; x < w; ++x)
                if (row[x] == 0) {
                    auto [idx, mask] = bit(x, y, w, h);
                    data[idx] = char(data[idx] ^ mask);
                }
        }
        return data;
    }
    QJsonObject preview(bool color) const {
        QJsonArray order;
        if (!color) {
            // 固定 16 × 16 示意图，把真实打包映射反查为各字节 D0 到 D7 对应的像素。
            // 极性只影响位值，字形、画布尺寸和极性均不改变扫描路线。
            std::array<int, 256> position{};
            for (int y = 0; y < 16; ++y)
                for (int x = 0; x < 16; ++x) {
                    const auto [offset, mask] = bit(x, y, 16, 16);
                    position[offset * 8 + qCountTrailingZeroBits(mask)] = y * 16 + x;
                }
            for (int pixel : position)
                order.append(pixel);
        }
        return {{"color", color}, {"msb", msb}, {"inverted", inverted}, {"order", order}};
    }
    QImage unpack(const QByteArray &data, int w, int h) const {
        if (data.size() != byteCount(w, h))
            return {};
        QImage result(w, h, QImage::Format_Grayscale8);
        for (int y = 0; y < h; ++y) {
            auto *row = result.scanLine(y);
            for (int x = 0; x < w; ++x) {
                auto [idx, mask] = bit(x, y, w, h);
                row[x] = (bool(data[idx] & mask) ^ inverted) ? 0 : 255;
            }
        }
        return result;
    }
};

QImage raster(int w, int h, const QImage &image, bool fit, const QString &text, const QFont &font, bool half,
              int dx, int dy, int threshold) {
    if (half && !text.isEmpty() && text.front().unicode() < 128)
        w = qMax(1, w / 2);
    QImage result(w, h, QImage::Format_Grayscale8);
    result.fill(Qt::white);
    QPainter p(&result);
    if (!image.isNull()) {
        auto copy =
            image.scaled(w, h, fit ? Qt::KeepAspectRatio : Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        p.drawImage((w - copy.width()) / 2 + dx, (h - copy.height()) / 2 + dy, copy);
    } else if (!text.isEmpty() && QChar::isPrint(text.toUcs4().first())) {
        p.setFont(font);
        p.setPen(Qt::black);
        QRect b = QFontMetrics(font, &result).tightBoundingRect(text);
        p.drawText((w - b.width() + 1) / 2 - b.x() + dx, (h - b.height() + 1) / 2 - b.y() + dy, text);
    }
    p.end();
    for (int y = 0; y < h; ++y) {
        auto *row = result.scanLine(y);
        for (int x = 0; x < w; ++x)
            row[x] = row[x] < (threshold ? threshold : 128) ? 0 : 255;
    }
    return result;
}

using Frames = QVector<QImage>;
QImage sheetImage(const Frames &frames) {
    int w = 0, h = 0;
    for (const QImage &f : frames) {
        w += f.width();
        h = qMax(h, f.height());
    }
    QImage sheet(w, h, QImage::Format_Grayscale8);
    sheet.fill(Qt::white);
    int x = 0;
    for (const QImage &f : frames) {
        for (int y = 0; y < f.height(); ++y)
            std::memcpy(sheet.scanLine(y) + x, f.constScanLine(y), f.width());
        x += f.width();
    }
    return sheet;
}

class PixelCanvas final : public QWidget, public WebCanvas::Source {
    int fitRevision = 0;
    int lastSequence = 0;
    mutable QVector<qint64> cachedKeys;
    mutable QJsonArray cachedFrames;
    QSize extent() const {
        int w = 0, h = 1;
        for (const auto &f : *frames) {
            w += f.width() + 1;
            h = qMax(h, f.height());
        }
        return {qMax(w - 1, 1), h};
    }

public:
    Frames *frames = nullptr;
    std::function<void()> before, after;
    PixelCanvas() {
        setProperty("webCanvas", "glyph");
        setMinimumSize(220, 145);
    }
    void fit() { ++fitRevision; }

    QJsonObject plotData() const override {
        if (!frames)
            return {};
        // 仅传输字模数据。按行的单色位图与无损 RGBA 像素都由画布自行缩放和绘制网格。
        if (cachedKeys.size() != frames->size()) {
            cachedKeys.fill(0, frames->size());
            cachedFrames = {};
        }
        for (int i = 0; i < frames->size(); ++i) {
            const QImage &f = frames->at(i);
            if (cachedKeys[i] == f.cacheKey() && i < cachedFrames.size())
                continue;
            const bool mono = f.format() == QImage::Format_Grayscale8;
            QByteArray bytes;
            if (mono)
                bytes = PixelLayout{1, false, false}.pack(f);
            else {
                const auto rgba = f.convertToFormat(QImage::Format_RGBA8888);
                bytes = QByteArray(reinterpret_cast<const char *>(rgba.constBits()), rgba.sizeInBytes());
            }
            cachedKeys[i] = f.cacheKey();
            QJsonObject frame{{"w", f.width()},
                              {"h", f.height()},
                              {"mono", mono},
                              {"revision", QString::number(f.cacheKey())},
                              {"bytes", QString::fromLatin1(bytes.toBase64())}};
            if (i < cachedFrames.size())
                cachedFrames.replace(i, frame);
            else
                cachedFrames.append(frame);
        }
        const auto size = extent();
        return {{"frames", cachedFrames},
                {"fit", fitRevision},
                {"seq", lastSequence},
                {"width", size.width()},
                {"height", size.height()}};
    }

    bool plotAction(const QJsonObject &action) override {
        if (!frames || !before || !after || action["op"] != "stroke" ||
            action["fit"].toInt(-1) != fitRevision || !action["erase"].isBool())
            return false;
        const int sequence = action["seq"].toInt();
        const auto masks = action["masks"].toArray();
        if (sequence <= lastSequence || masks.isEmpty() || masks.size() > 32)
            return false;

        // 前端已将拖动轨迹栅格化。掩码与预览帧同为逐行低位在前，和导出的扫描方式无关。
        // 先验证整批再写入，错误的帧索引或尺寸不能留下半笔或破坏撤销历史。
        QMap<int, QPolygon> pixels;
        for (const auto &value : masks) {
            const auto mask = value.toObject();
            const int index = mask["index"].toInt(-1);
            if (index < 0 || index >= frames->size() || pixels.contains(index))
                return false;
            const auto &frame = frames->at(index);
            const int stride = (frame.width() + 7) / 8;
            const auto bits = QByteArray::fromBase64Encoding(mask["bits"].toString().toLatin1(),
                                                             QByteArray::AbortOnBase64DecodingErrors);
            if (!bits || bits.decoded.size() != stride * frame.height())
                return false;
            auto &points = pixels[index];
            for (int y = 0; y < frame.height(); ++y)
                for (int x = 0; x < frame.width(); ++x)
                    if (bits.decoded.at(y * stride + x / 8) & (1 << (x & 7)))
                        points << QPoint(x, y);
            if (points.isEmpty())
                return false;
        }
        // 横跨大量字模时分批传输，同一笔只保存一次撤销记录。
        if (!action["continued"].toBool() || !lastSequence || sequence != lastSequence + 1)
            before();
        for (auto it = pixels.cbegin(); it != pixels.cend(); ++it) {
            QPainter pen(&(*frames)[it.key()]);
            pen.setPen(action["erase"].toBool() ? Qt::white : Qt::black);
            pen.drawPoints(it.value());
        }
        lastSequence = sequence;
        after();
        return true;
    }
};
QString fromCodepage(const QByteArray &b, int cp) {
#ifdef Q_OS_WIN
    int n = MultiByteToWideChar(UINT(cp), MB_ERR_INVALID_CHARS, b.constData(), int(b.size()), nullptr, 0);
    if (!n)
        return {};
    std::wstring buffer(size_t(n), wchar_t{});
    MultiByteToWideChar(UINT(cp), MB_ERR_INVALID_CHARS, b.constData(), int(b.size()), buffer.data(), n);
    return QString::fromStdWString(buffer);
#else
    Q_UNUSED(cp)
    return QString::fromUtf8(b);
#endif
}
QString codeName(char32_t cp) {
    return "U+" + hx(cp, 4);
}
struct Slot {
    QString code, ch;
};
QVector<Slot> gridSlots(int page) {
    QVector<Slot> result;
    auto put = [&](QByteArray b, int cp) {
        QString ch = fromCodepage(b, cp);
        // Windows 码页可能把未分配的位置映射到 Unicode 私用区，字库应留空。
        if (ch.size() != 1 || ch.front().category() == QChar::Other_PrivateUse)
            ch.clear();
        result.push_back({"0x" + QString::fromLatin1(b.toHex().toUpper()), ch});
    };
    if (page == 1 || page == 2) {
        for (int n = (page == 1 ? 32 : 0); n < (page == 1 ? 127 : 128); ++n)
            result.push_back({"0x" + hx(n), QString(QChar(n))});
        return result;
    }
    static const int cps[] = {936,  936,  950,  932,  949,  874,  1250, 1251,
                              1252, 1253, 1254, 1255, 1256, 1257, 1258, 21866};
    if (page < 4 || page >= 4 + int(sizeof(cps) / sizeof(int)))
        return result;
    if (page >= 9) {
        for (int i = 0; i < 256; ++i)
            put(QByteArray(1, char(i)), cps[page - 4]);
        return result;
    }
    for (int lead = 0x81; lead <= 0xfe; ++lead)
        for (int trail = 0x40; trail <= 0xfe; ++trail) {
            if (page == 4 && (lead < 0xa1 || trail < 0xa1))
                continue;
            if (page == 5 && trail == 0x7f)
                continue;
            if (page == 6 && (lead < 0xa1 || lead > 0xf9 || (trail > 0x7e && trail < 0xa1)))
                continue;
            if (page == 7 && ((lead > 0x9f && lead < 0xe0) || lead > 0xee || trail > 0xfc))
                continue;
            if (page == 8 && trail < 0x41)
                continue;
            QByteArray bytes;
            bytes += char(lead);
            bytes += char(trail);
            put(bytes, cps[page - 4]);
            if (page == 4) {
                // 排除 CP936 额外分配的区位，保留 GB2312 的 94 × 94 索引和两个原标点。
                const auto between = [trail](int lo, int hi) { return trail >= lo && trail <= hi; };
                bool exists = lead <= 0xa9 || (lead >= 0xb0 && lead <= 0xf7);
                switch (lead) {
                case 0xa2:
                    exists = between(0xb1, 0xe2) || between(0xe5, 0xee) || between(0xf1, 0xfc);
                    break;
                case 0xa4:
                    exists = trail <= 0xf3;
                    break;
                case 0xa5:
                    exists = trail <= 0xf6;
                    break;
                case 0xa6:
                    exists = trail <= 0xb8 || between(0xc1, 0xd8);
                    break;
                case 0xa7:
                    exists = trail <= 0xc1 || between(0xd1, 0xf1);
                    break;
                case 0xa8:
                    exists = trail <= 0xba || between(0xc5, 0xe9);
                    break;
                case 0xa9:
                    exists = between(0xa4, 0xef);
                    break;
                case 0xd7:
                    exists = trail <= 0xf9;
                    break;
                }
                if (!exists)
                    result.last().ch.clear();
                if (lead == 0xa1 && trail == 0xa4)
                    result.last().ch = QChar(0x30fb);
                if (lead == 0xa1 && trail == 0xaa)
                    result.last().ch = QChar(0x2015);
            }
        }
    return result;
}
class GlyphPage final : public QWidget {
    friend bool testGlyph(QString *error);
    ToolsPanel *owner;
    QComboBox *source = choices({"文字", "图片", "手绘 / 导入"});
    QComboBox *preset = choices({"中文 12 × 12", "中文 16 × 16", "中文 24 × 24", "中文 32 × 32",
                                 "ASCII 半宽 8 × 16", "ASCII 半宽 12 × 24", "OLED 8 点分页",
                                 "逐列 · 高位先 · 阴码"});
    QLineEdit *text = new QLineEdit;
    QFontComboBox *font = new QFontComboBox;
    QSpinBox *w = integer(1, 256, 16), *h = integer(1, 256, 16), *size = integer(1, 512, 15);
    QSpinBox *dx = integer(-256, 256, 0), *dy = integer(-256, 256, 0), *threshold = integer(0, 255, 128);
    QCheckBox *bold = new QCheckBox("粗体"), *italic = new QCheckBox("斜体"),
              *half = new QCheckBox("ASCII 半宽");
    QCheckBox *aspect = new QCheckBox("等比");
    QComboBox *bitOrder = choices({"低位先  D0 → D7", "高位先  D7 → D0"});
    QComboBox *polarity = choices({"阴码 · 亮点 1", "阳码 · 亮点 0"});
    QComboBox *scan = choices({"逐列", "逐行", "列行", "行列"});
    QComboBox *output = choices({"C", "C51", "A51", "HEX", "DEC"});
    QComboBox *rgb = choices({"单色点阵", "RGB565 小端", "RGB565 大端"});
    QPlainTextEdit *code = terminal();
    PixelCanvas *canvas = new PixelCanvas;
    QLabel *summary = hint("");
    QImage image, resizeBase;
    QByteArray data;
    struct Draft {
        Frames frames;
        QVector<Frames> undo, redo;
        QSize extent;
        bool edited = false;
    };
    Draft drafts[3];
    Draft &draft() { return drafts[source->currentIndex()]; }
    PixelLayout packing() const {
        return {scan->currentIndex(), bitOrder->currentIndex() == 1, polarity->currentIndex() == 1};
    }
    bool colorMode() const { return source->currentIndex() == 1 && rgb->currentIndex() != 0; }
    QImage glyph(const QString &ch, const QImage &pic = {}) const {
        QFont face = font->currentFont();
        face.setBold(bold->isChecked());
        face.setItalic(italic->isChecked());
        face.setPixelSize(size->value());
        if (!threshold->value())
            face.setStyleStrategy(QFont::NoAntialias);
        return raster(w->value(), h->value(), pic, aspect->isChecked(), ch, face, half->isChecked(),
                      dx->value(), dy->value(), threshold->value());
    }
    void setExtent(QSize extent) {
        const QSignalBlocker x(w), y(h);
        w->setValue(extent.width());
        h->setValue(extent.height());
        draft().extent = extent;
    }
    void applyPreset(int index) {
        static constexpr int sizes[] = {12, 16, 24, 32, 16, 24};
        if (index < 0 || index >= preset->count())
            return;
        preset->setCurrentIndex(-1);
        const bool characters = index < 6;
        const bool pages = index == 6;
        // 图案预设仅改变打包方法。文字预设切换到独立的文字草稿，不重绘手绘帧。
        if (characters)
            source->setCurrentIndex(0);
        const QSignalBlocker a(scan), b(bitOrder), c(polarity);
        scan->setCurrentIndex(pages ? 2 : 0);
        bitOrder->setCurrentIndex(pages ? 0 : 1);
        polarity->setCurrentIndex(0);
        if (!characters) {
            updateOutput();
            return;
        }
        const int pixels = sizes[index];
        const QSignalBlocker s(size), f(half);
        setExtent({pixels, pixels});
        size->setValue(pixels - 1);
        half->setChecked(index >= 4);
        render();
    }
    void selectSource() {
        auto &d = draft();
        canvas->frames = &d.frames;
        const int mode = source->currentIndex();
        if (d.extent.isValid())
            setExtent(d.extent);
        rgb->setEnabled(mode == 1);
        aspect->setEnabled(mode == 1);
        font->setEnabled(mode == 0);
        size->setEnabled(mode == 0);
        for (auto *check : {bold, italic, half})
            check->setEnabled(mode == 0);
        dx->setEnabled(mode != 2);
        dy->setEnabled(mode != 2);
        if (d.frames.isEmpty())
            render();
        else
            updateOutput();
        canvas->fit();
    }
    void render() {
        auto &d = draft();
        const QSize extent(w->value(), h->value());
        if (source->currentIndex() == 2 && !d.frames.isEmpty()) {
            // 输入 24 时会短暂经过 2。连续改尺寸始终从第一笔修改前的底稿复制，避免中间值裁掉手绘。
            if (extent == d.frames.first().size())
                return;
            if (resizeBase.isNull()) {
                snapshot();
                resizeBase = d.frames.first();
            }
            QImage resized(extent, QImage::Format_Grayscale8);
            resized.fill(Qt::white);
            QPainter painter(&resized);
            painter.drawImage(0, 0, resizeBase);
            painter.end();
            d.frames = {resized};
            d.extent = extent;
            canvas->fit();
            updateOutput();
            return;
        }
        // 文字和图片也可直接手绘。重新栅格化前保留手绘结果，连续打字不逐键堆积快照。
        if (!d.frames.isEmpty() && (d.frames.first().format() == QImage::Format_RGB32) == colorMode()) {
            if (d.edited)
                snapshot();
            d.frames.clear();
            d.redo.clear();
            d.edited = false;
        } else
            d = {};
        d.extent = extent;
        if (source->currentIndex() == 0) {
            const auto symbols = text->text().toUcs4();
            for (char32_t point : symbols.mid(0, 128))
                d.frames << glyph(QString::fromUcs4(&point, 1));
            if (d.frames.isEmpty())
                d.frames << glyph("");
        } else if (colorMode()) {
            QImage p(w->value(), h->value(), QImage::Format_RGB32);
            p.fill(Qt::white);
            if (!image.isNull()) {
                auto s =
                    image.scaled(p.size(), aspect->isChecked() ? Qt::KeepAspectRatio : Qt::IgnoreAspectRatio,
                                 Qt::SmoothTransformation);
                QPainter painter(&p);
                painter.drawImage((p.width() - s.width()) / 2 + dx->value(),
                                  (p.height() - s.height()) / 2 + dy->value(), s);
            }
            d.frames << p;
        } else
            d.frames << glyph("", source->currentIndex() == 1 ? image : QImage{});
        canvas->fit();
        updateOutput();
    }
    void updateOutput() {
        data.clear();
        const auto &frames = draft().frames;
        const auto layout = packing();
        const bool color = colorMode();
        scan->setEnabled(!color);
        bitOrder->setEnabled(!color);
        polarity->setEnabled(!color);
        preset->setEnabled(!color);
        threshold->setEnabled(!color && source->currentIndex() != 2);
        if (color) {
            const auto &p = frames.first();
            for (int y = 0; y < p.height(); ++y)
                for (int x = 0; x < p.width(); ++x) {
                    quint16 n = rgb565(p.pixel(x, y));
                    data += char(rgb->currentIndex() == 1 ? n : n >> 8);
                    data += char(rgb->currentIndex() == 1 ? n >> 8 : n);
                }
        } else
            for (const auto &f : frames)
                data += layout.pack(f);
        const auto sz = frames.first().size();
        scan->setProperty("webScan", layout.preview(color));
        summary->setText(QString("取模结果   %1 幅  ·  首幅 %2 × %3  ·  %4 B%5")
                             .arg(frames.size())
                             .arg(sz.width())
                             .arg(sz.height())
                             .arg(data.size())
                             .arg(data.size() > 4096 ? "    预览前 4096 B" : ""));
        code->setPlainText(formatted(data.left(4096), output->currentIndex()));
    }
    void snapshot() {
        resizeBase = {};
        auto &d = draft();
        const int budget = 16 * 1024 * 1024;
        // 预设会改变画布大小和字数，各次快照的实际内存并不相同。
        const auto bytes = [](const Frames &frames) {
            qint64 total = 0;
            for (const auto &f : frames)
                total += f.sizeInBytes();
            return total;
        };
        qint64 total = bytes(d.frames);
        for (const auto &previous : d.undo)
            total += bytes(previous);
        while (!d.undo.isEmpty() && (d.undo.size() >= 32 || total > budget)) {
            total -= bytes(d.undo.first());
            d.undo.removeFirst();
        }
        d.undo << d.frames;
        d.redo.clear();
        d.edited = true;
    }
    void history(bool undo) {
        auto &d = draft();
        auto &from = undo ? d.undo : d.redo;
        auto &to = undo ? d.redo : d.undo;
        if (from.isEmpty())
            return;
        resizeBase = {};
        to << d.frames;
        d.frames = from.takeLast();
        d.edited = true;
        if (source->currentIndex() == 2)
            setExtent(d.frames.first().size());
        // 旋转、改字号和切换文本会改变字符间距和网格原点，此前的手绘坐标随之失效。
        const auto &previous = to.last();
        if (!std::equal(d.frames.cbegin(), d.frames.cend(), previous.cbegin(), previous.cend(),
                        [](const QImage &a, const QImage &b) { return a.size() == b.size(); }))
            canvas->fit();
        updateOutput();
    }
    void transform(int which) {
        snapshot();
        for (auto &f : draft().frames) {
            if (which == 0)
                f.invertPixels();
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
            if (which == 1 || which == 2)
                f = f.flipped(which == 1 ? Qt::Horizontal : Qt::Vertical);
#else
            if (which == 1 || which == 2)
                f = f.mirrored(which == 1, which == 2);
#endif
            if (which == 3)
                f = f.transformed(QTransform().rotate(90));
            if (which == 4)
                f.fill(Qt::white);
        }
        if (which == 3) {
            if (source->currentIndex() == 2)
                setExtent(draft().frames.first().size());
            canvas->fit();
        }
        updateOutput();
    }
    void loadImage() {
        auto file = QFileDialog::getOpenFileName(window(), "打开图片", {}, "图片 (*.png *.bmp *.jpg *.jpeg)");
        if (file.isEmpty())
            return;
        QImage pic(file);
        if (pic.isNull()) {
            warn(this, "图片无法读取。");
            return;
        }
        image = pic;
        source->setCurrentIndex(1);
        render();
    }
    void importBytes() {
        auto path = QFileDialog::getOpenFileName(
            window(), "导入单幅点阵", {}, "点阵 (*.bin *.h *.txt *.c *.a51 *.hex *.dec);;所有文件 (*)");
        if (path.isEmpty())
            return;
        QFile input(path);
        if (!input.open(QIODevice::ReadOnly) || input.size() > 1024 * 1024) {
            warn(this, "无法读取文件或文件超过 1 MiB。");
            return;
        }
        QByteArray raw = input.readAll();
        const QString ext = QFileInfo(path).suffix().toLower();
        if (ext != "bin")
            raw = parseBytes(QString::fromUtf8(raw),
                             ext == "dec" || (ext == "txt" && output->currentIndex() == 4) ? 10 : 16);
        QImage frame = packing().unpack(raw, w->value(), h->value());
        if (frame.isNull()) {
            warn(this, QString("当前宽高与扫描方式需要 %1 B，解析得到 %2 B。")
                           .arg(packing().byteCount(w->value(), h->value()))
                           .arg(raw.size()));
            return;
        }
        source->setCurrentIndex(2);
        snapshot();
        draft().frames = {frame};
        setExtent(frame.size());
        updateOutput();
        canvas->fit();
    }
    void save() {
        auto path =
            QFileDialog::getSaveFileName(window(), "导出图案", "bitmap.bin",
                                         "数据 (*.bin);;头文件 (*.h);;文本 (*.txt);;图像 (*.png *.bmp)");
        if (path.isEmpty())
            return;
        auto ext = QFileInfo(path).suffix().toLower();
        if (ext == "png" || ext == "bmp") {
            const QImage img = colorMode() ? draft().frames.first() : sheetImage(draft().frames);
            QSaveFile out(path);
            if (!out.open(QIODevice::WriteOnly) || !img.save(&out, ext.toLatin1().constData()) ||
                !out.commit())
                warn(this, "图像保存失败。");
        } else
            writeFile(this, path,
                      ext == "bin" ? data
                                   : formatted(data, ext == "h" ? 0 : output->currentIndex()).toUtf8());
    }
    void batch();

public:
    explicit GlyphPage(ToolsPanel *parent) : owner(parent) {
        font->setCurrentFont(QFont("Microsoft YaHei UI"));
        font->setMaximumWidth(214);
        font->setMinimumWidth(130);
        aspect->setChecked(true);
        half->setChecked(true);
        text->setMaxLength(128);
        text->setPlaceholderText("输入要取模的文字");
        preset->setPlaceholderText("选择常用参数");
        preset->setCurrentIndex(-1);
        preset->setObjectName("glyphPreset");
        preset->setToolTip("文字预设使用逐列、高位先、阴码。OLED 分页和逐列预设只调整输出格式。");
        w->setPrefix("宽 ");
        h->setPrefix("高 ");
        size->setPrefix("字号 ");
        threshold->setPrefix("阈值 ");
        threshold->setToolTip("低于阈值的像素为亮点。设为 0 时关闭字体抗锯齿并使用阈值 128。");
        bitOrder->setToolTip("每组的第一个点写入 D0 或 D7，扫描方向保持不变。");
        polarity->setToolTip("阴码用 1 表示亮点，阳码用 0 表示亮点。末组不足 8 点时按背景补齐。");
        summary->setObjectName("glyphSummary");
        auto *split = new QHBoxLayout(this);
        auto *form = new QFormLayout;
        form->addRow("预设", preset);
        form->addRow("来源", source);
        form->addRow("文本", text);
        form->addRow("字体", font);
        form->addRow(line({bold, italic, half}));
        form->addRow("点阵", line({w, h}));
        form->addRow("渲染", line({size, threshold}));
        form->addRow("偏移 X / Y", line({dx, dy}));
        form->addRow("图片", line({rgb, aspect}));
        form->addRow("扫描", scan);
        form->addRow(line({bitOrder, polarity}));
        form->addRow(line(
            {action("打开图片", [this] { loadImage(); }), action("导入点阵", [this] { importBytes(); })}));
        form->addRow(action("批量生成字库…", [this] { batch(); }));
        auto *fields = new QWidget;
        fields->setLayout(form);
        fields->setMaximumWidth(310);
        split->addWidget(fields);
        auto *box = new QVBoxLayout;
        split->addLayout(box, 1);
        auto *row =
            line({action("撤销", [this] { history(true); }), action("重做", [this] { history(false); }),
                  action("适配", [this] { canvas->fit(); }), action("重绘", [this] { render(); })},
                 true);
        int n = 0;
        for (QString t : {"反色", "水平翻转", "垂直翻转", "旋转", "清空"}) {
            row->addWidget(action(t, [this, n] { transform(n); }));
            ++n;
        }
        box->addLayout(row);
        box->addWidget(canvas, 2);
        auto *info = line({hint("左键绘制 · 右键擦除 · 滚轮缩放 · Shift 拖动平移")}, true);
        info->addWidget(summary);
        box->addLayout(info);
        box->addWidget(code, 1);
        box->addLayout(line(
            {output,
             action("复制",
                    [this] { QApplication::clipboard()->setText(formatted(data, output->currentIndex())); }),
             action("导出", [this] { save(); }),
             action("填入发送区", [this] { emit owner->prepareSend(data); })}));
        canvas->before = [this] { snapshot(); };
        canvas->after = [this] { updateOutput(); };
        connect(source, &QComboBox::currentIndexChanged, this, &GlyphPage::selectSource);
        connect(preset, &QComboBox::activated, this, &GlyphPage::applyPreset);
        for (auto *setting : {scan, bitOrder, polarity, output})
            connect(setting, &QComboBox::currentIndexChanged, this, &GlyphPage::updateOutput);
        for (auto *dim : {w, h, size, dx, dy, threshold})
            connect(dim, &QSpinBox::valueChanged, this, &GlyphPage::render);
        connect(rgb, &QComboBox::currentIndexChanged, this, &GlyphPage::render);
        connect(font, &QFontComboBox::currentFontChanged, this, &GlyphPage::render);
        connect(text, &QLineEdit::textEdited, this, [this] {
            source->setCurrentIndex(0);
            render();
        });
        for (auto *chk : {bold, italic, half, aspect})
            connect(chk, &QCheckBox::toggled, this, &GlyphPage::render);
        selectSource();
    }
};

void GlyphPage::batch() {
    QDialog dialog(this);
    dialog.setWindowTitle("生成字库");
    dialog.resize(560, 410);
    auto *box = new QVBoxLayout(&dialog);
    QStringList lists = {"自定义文本或文件", "ASCII · 20–7E", "ASCII · 00–7F", "Unicode 范围"};
#ifdef Q_OS_WIN
    lists << "GB2312 · 94 × 94" << "GBK · 126 × 190" << "Big5" << "Shift-JIS (932)" << "Hangul (949)"
          << "泰文 (874)";
    for (int n = 1250; n <= 1258; ++n)
        lists << QString("Windows-%1").arg(n);
    lists << "KOI8-U";
#endif
    auto *type = choices(lists);
    auto *chars = terminal(false);
    chars->setPlainText(text->text());
    auto *unique = new QCheckBox("文本去重");
    auto *index = new QCheckBox("同时生成 CSV 索引");
    auto *first = new QLineEdit("4E00"), *last = new QLineEdit("9FFF");
    unique->setChecked(true);
    index->setChecked(true);
    box->addLayout(line({new QLabel("字符来源"), type, index}));
    box->addLayout(line({new QLabel("Unicode 起始"), first, new QLabel("结束"), last}));
    box->addWidget(chars);
    box->addLayout(
        line({unique, action("导入 TXT",
                             [&] {
                                 auto path = QFileDialog::getOpenFileName(window(), "打开字符清单", {},
                                                                          "文本文件 (*.txt)");
                                 if (path.isEmpty())
                                     return;
                                 QFile file(path);
                                 if (!file.open(QIODevice::ReadOnly) || file.size() > 4 * 1024 * 1024) {
                                     warn(&dialog, "无法读取或文件超过 4 MiB。");
                                     return;
                                 }
                                 QByteArray b = file.readAll();
                                 QStringDecoder decode(
                                     QStringConverter::encodingForData(b).value_or(QStringConverter::Utf8));
                                 QString value = decode(b);
                                 if (decode.hasError())
                                     value = fromCodepage(b, 54936);
                                 chars->setPlainText(value);
                                 type->setCurrentIndex(0);
                             })},
             true));
    box->addWidget(hint(QString("沿用字体、字号、半宽、偏移、扫描和位序，逐字重新渲染为 %1 × %2 "
                                "单色点阵。固定码表保留空位；单字手绘修改请单独导出。")
                            .arg(w->value())
                            .arg(h->value())));
    auto enabled = [=] {
        bool custom = type->currentIndex() == 0;
        chars->setEnabled(custom);
        unique->setEnabled(custom);
        first->setEnabled(type->currentIndex() == 3);
        last->setEnabled(first->isEnabled());
    };
    connect(type, &QComboBox::currentIndexChanged, &dialog, enabled);
    enabled();
    box->addLayout(line(
        {action("关闭", [&] { dialog.reject(); }), action("生成 BIN…", [&] {
             auto mode = type->currentIndex();
             QVector<Slot> entries;
             uint start = 0, finish = 0;
             if (mode == 0) {
                 QSet<char32_t> seen;
                 const auto points = chars->toPlainText().toUcs4();
                 for (char32_t cp : points) {
                     if (cp == '\n' || cp == '\t' || cp == '\r' || cp == 0x2028 || cp == 0x2029 ||
                         (unique->isChecked() && seen.contains(cp)))
                         continue;
                     if (unique->isChecked())
                         seen.insert(cp);
                     entries.push_back({codeName(cp), QString::fromUcs4(&cp, 1)});
                 }
             } else if (mode == 3) {
                 auto number = [](QLineEdit *edit) {
                     bool ok = false;
                     QString v = edit->text().trimmed().toUpper();
                     if (v.startsWith("U+"))
                         v.remove(0, 2);
                     auto n = v.toUInt(&ok, 16);
                     return ok ? n : 0x110000u;
                 };
                 start = number(first);
                 finish = number(last);
                 if (start > finish || finish > 0x10ffff) {
                     warn(&dialog, "请输入按升序排列的 Unicode 码位 0000 到 10FFFF。");
                     return;
                 }
             } else
                 entries = gridSlots(mode);
             int n = mode == 3 ? int(finish - start + 1) : int(entries.size());
             if (!n) {
                 warn(&dialog, "请选择至少一个字符。");
                 return;
             }
             auto name = QFileDialog::getSaveFileName(window(), "保存字库", "font.bin", "字库文件 (*.bin)");
             if (name.isEmpty())
                 return;
             if (!name.endsWith(".bin", Qt::CaseInsensitive)) {
                 warn(&dialog, "字库使用 .bin 扩展名。");
                 return;
             }
             const bool csv = index->isChecked();
             QString indexName = name.chopped(4) + ".csv";
             if (csv && QFileInfo::exists(indexName) &&
                 WebDialog::question(&dialog, "CSV 已存在", "一并替换 " + indexName + "？",
                                     WebDialog::Yes | WebDialog::No, WebDialog::No) != WebDialog::Yes)
                 return;
             QSaveFile bin(name), meta(indexName);
             if (!bin.open(QIODevice::WriteOnly)) {
                 warn(&dialog, bin.errorString());
                 return;
             }
             if (csv && !meta.open(QIODevice::WriteOnly)) {
                 warn(&dialog, meta.errorString());
                 return;
             }
             if (csv)
                 meta.write("\xEF\xBB\xBF"
                            "index,code,unicode,character,offset,size,width,height\r\n");
             WebDialog::Progress progress(&dialog, "正在生成字库", n);
             const auto layout = packing();
             qint64 offset = 0;
             for (int i = 0; i < n; ++i) {
                 if ((i & 63) == 0) {
                     progress.setValue(i);
                     if (progress.wasCanceled())
                         return;
                 }
                 Slot entry;
                 if (mode == 3) {
                     char32_t cp = start + i;
                     entry = {codeName(cp),
                              cp >= 0xd800 && cp <= 0xdfff ? QString{} : QString::fromUcs4(&cp, 1)};
                 } else
                     entry = entries[i];
                 QImage image = glyph(entry.ch);
                 auto packed = layout.pack(image);
                 if (bin.write(packed) != packed.size()) {
                     warn(&dialog, bin.errorString());
                     return;
                 }
                 if (csv) {
                     QString ch = entry.ch;
                     auto ids = ch.toUcs4();
                     if (ch.size() == 1 && !ch.at(0).isPrint())
                         ch.clear();
                     ch.replace("\"", "\"\"");
                     QByteArray record =
                         QString("%1,%2,%3,\"%4\",%5,%6,%7,%8\r\n")
                             .arg(i)
                             .arg(entry.code, ids.isEmpty() ? QString() : codeName(ids.front()), ch)
                             .arg(offset)
                             .arg(packed.size())
                             .arg(image.width())
                             .arg(image.height())
                             .toUtf8();
                     if (meta.write(record) != record.size()) {
                         warn(&dialog, meta.errorString());
                         return;
                     }
                 }
                 offset += packed.size();
             }
             if (csv) {
                 const bool hadIndex = QFileInfo::exists(indexName);
                 QTemporaryDir rollback;
                 QString backup = rollback.filePath("previous.csv");
                 if (hadIndex && (!rollback.isValid() || !QFile::copy(indexName, backup))) {
                     warn(&dialog, "无法备份原索引，已取消保存。");
                     return;
                 }
                 if (!meta.commit()) {
                     warn(&dialog, meta.errorString());
                     return;
                 }
                 if (!bin.commit()) {
                     if (hadIndex) {
                         QFile old(backup);
                         if (!old.open(QIODevice::ReadOnly) ||
                             !writeFile(&dialog, indexName, old.readAll())) {
                             rollback.setAutoRemove(false);
                             warn(&dialog, "原索引备份保留在 " + backup);
                         }
                     } else if (!QFile::remove(indexName))
                         warn(&dialog, "索引文件未能回滚。");
                     warn(&dialog, bin.errorString());
                     return;
                 }
             } else if (!bin.commit()) {
                 warn(&dialog, bin.errorString());
                 return;
             }
             progress.setValue(n);
             WebDialog::information(&dialog, "字库生成完成",
                                    QString("%1 个字位 · %2 B\n%3").arg(n).arg(offset).arg(name));
             dialog.accept();
         })}));
    WebDialog::exec(dialog);
}

QWidget *makeGlyphPage(ToolsPanel *owner) {
    return new GlyphPage(owner);
}

bool testGlyph(QString *error) {
    auto fail = [&](QString message) {
        if (error)
            *error = message;
        return false;
    };
    const auto raw = QByteArray::fromHex("8161ce13b434862f4c2ced461e678ad79396cb2cff1c3fc7743db858cc702352");
    auto mask = PixelLayout{1, true, false}.unpack(raw, 16, 16);
    // 独立的 2 × 10 参考图。第一列点亮 0、2、8 行，第二列点亮 1、9 行。
    // 每列末组的六个空位必须补背景色，不能与下一列拼成一个字节。
    QImage sample(2, 10, QImage::Format_Grayscale8);
    sample.fill(Qt::white);
    sample.scanLine(0)[0] = sample.scanLine(2)[0] = sample.scanLine(8)[0] = 0;
    sample.scanLine(1)[1] = sample.scanLine(9)[1] = 0;
    if (PixelLayout{0, true, false}.pack(sample) != QByteArray::fromHex("a080 4040") ||
        PixelLayout{0, true, true}.pack(sample) != QByteArray::fromHex("5f7f bfbf") ||
        PixelLayout{2, false, false}.pack(sample) != QByteArray::fromHex("0502 0102"))
        return fail("非整字节点阵的逐列、极性与 OLED 分页导出");
    if (qobject_cast<QApplication *>(QCoreApplication::instance())) {
        QImage blank(10, 4, QImage::Format_Grayscale8);
        blank.fill(Qt::white);
        Frames frames{blank, blank};
        PixelCanvas pad;
        pad.frames = &frames;
        int snapshots = 0, outputs = 0;
        pad.before = [&] { ++snapshots; };
        pad.after = [&] { ++outputs; };
        auto fit = WebCanvas::describe(&pad).value("fit");
        const auto frameMask = [](int index, const QByteArray &bits) {
            return QJsonObject{{"index", index}, {"bits", QString::fromLatin1(bits.toBase64())}};
        };
        const auto stroke = [&](int seq, const QJsonArray &masks, bool erase = false) {
            return WebCanvas::apply(
                &pad, {{"op", "stroke"}, {"fit", fit}, {"erase", erase}, {"seq", seq}, {"masks", masks}});
        };
        const auto bits = QByteArray::fromHex("0000 0800 0000 0000");
        const auto dot = frameMask(0, bits);
        if (!stroke(1, {dot}) || frames.first().constScanLine(1)[3] != 0)
            return fail("网页手绘落点");
        const auto drawn = WebCanvas::describe(&pad);
        const auto frame = drawn["frames"].toArray().first().toObject();
        if (drawn["seq"] != 1 || QByteArray::fromBase64(frame["bytes"].toString().toLatin1()) != bits)
            return fail("网页手绘位序或笔划确认");
        if (!stroke(2, {dot}, true) || frames.first() != blank)
            return fail("网页擦除落点");

        // 宽 10 像素时每行独占两个字节。斜向稀疏掩码不应补画中间格。
        QImage expected = blank;
        expected.scanLine(0)[0] = expected.scanLine(2)[6] = expected.scanLine(3)[9] = 0;
        const auto diagonal = frameMask(0, QByteArray::fromHex("0100 0000 4000 0002"));
        if (!stroke(3, {diagonal}) || frames.first() != expected || frames.last() != blank)
            return fail("网页手绘改变了掩码外的像素");
        expected.scanLine(1)[3] = 0;
        if (!stroke(4, {dot, frameMask(1, bits)}) || frames.first() != expected ||
            frames.last().constScanLine(1)[3] != 0 || WebCanvas::describe(&pad)["seq"] != 4 ||
            snapshots != 4 || outputs != 4)
            return fail("跨帧笔划应只产生一次撤销和输出");

        // 第二帧无效时，第一帧也不能被擦除或产生撤销记录。
        const auto saved = frames;
        const auto rejected = [&](int seq, const QJsonArray &masks) {
            return !stroke(seq, masks, true) && frames == saved && snapshots == 4 && outputs == 4 &&
                   WebCanvas::describe(&pad)["seq"] == 4;
        };
        if (!rejected(4, {dot}))
            return fail("重复笔划不应再次写入");
        if (!rejected(5, {dot, frameMask(2, bits)}) || !rejected(6, {dot, frameMask(1, bits.left(7))}))
            return fail("无效帧索引或掩码长度应拒绝整笔");
        pad.fit();
        if (!rejected(7, {dot}))
            return fail("网页手绘过期指令");
        frames = {blank.convertToFormat(QImage::Format_RGB32)};
        fit = WebCanvas::describe(&pad).value("fit");
        if (!stroke(8, {dot}) || frames.first().pixel(3, 1) != qRgb(0, 0, 0) ||
            frames.first().pixel(2, 1) != qRgb(255, 255, 255) || !stroke(9, {dot}, true) ||
            frames.first().pixel(3, 1) != qRgb(255, 255, 255))
            return fail("彩色画布绘制或擦除");

        GlyphPage page(nullptr);
        const auto preview = [&] { return page.scan->property("webScan").toJsonObject(); };
        const auto initial = preview();
        if (!page.text->text().isEmpty() || page.draft().frames.size() != 1 ||
            page.data != QByteArray(32, char(0)))
            return fail("默认文字和点阵应为空白");
        page.text->setText("A中");
        page.render();
        if (page.draft().frames.first().width() != 8 || preview() != initial ||
            initial["order"].toArray().size() != 256)
            return fail("扫描示意图不应随首字尺寸变化");
        page.text->clear();
        page.render();
        if (page.data != QByteArray(32, char(0)) || preview() != initial)
            return fail("清空文字应保留独立的取模演示");
        page.source->setCurrentIndex(1);
        page.w->setValue(17);
        page.scan->setCurrentIndex(3);
        page.bitOrder->setCurrentIndex(1);
        page.polarity->setCurrentIndex(1);
        for (int mode : {1, 2}) {
            page.rgb->setCurrentIndex(mode);
            const auto state = preview();
            if (!state["color"].toBool() || !state["order"].isArray() ||
                !state["order"].toArray().isEmpty() || page.scan->isEnabled() || page.bitOrder->isEnabled() ||
                page.polarity->isEnabled())
                return fail("RGB565 应停用单色扫描设置");
        }
        page.rgb->setCurrentIndex(0);
        if (preview() != PixelLayout{3, true, true}.preview(false) || page.scan->currentIndex() != 3 ||
            !page.scan->isEnabled() || !page.bitOrder->isEnabled() || !page.polarity->isEnabled())
            return fail("恢复单色扫描方式和位序");
        page.source->setCurrentIndex(2);
        page.setExtent(sample.size());
        page.draft().frames = {sample};
        page.applyPreset(6);
        if (page.data != QByteArray::fromHex("0502 0102"))
            return fail("OLED 分页预设输出");
        page.applyPreset(7);
        if (page.data != QByteArray::fromHex("a080 4040"))
            return fail("逐列高位先阴码预设输出");
        page.h->setValue(1);
        page.h->setValue(12);
        if (page.draft().frames.first().copy(0, 0, 2, 10) != sample)
            return fail("连续输入高度不得丢失手绘点");
        page.history(true);
        page.text->setText("A中");
        page.applyPreset(4);
        if (page.draft().frames.first().size() != QSize(8, 16) ||
            page.draft().frames.last().size() != QSize(16, 16))
            return fail("半宽 ASCII 与全宽汉字预设");
        page.snapshot();
        page.draft().frames.first().scanLine(0)[0] ^= 255;
        const auto handEdited = page.draft().frames;
        page.text->setText("中");
        page.applyPreset(2);
        page.history(true);
        if (page.draft().frames != handEdited)
            return fail("更换文字和预设后仍可撤销恢复原手绘");
        page.source->setCurrentIndex(2);
        if (page.draft().frames.first() != sample || page.w->value() != 2 || page.h->value() != 10)
            return fail("切换文字预设不得覆盖手绘草稿");
    }
    QStringList references = {"af67325624bc443df26e7e5cca8f218f8009e1e85d5286f51836fc1fea89cb18",
                              "818673c82d2c61f43234b76278e651ebc969d334ff38fce32ebc1d1a330ec44a",
                              "af322444f27eca2180e15d8618fceacb6756bc3d6e5c8f8f09e852f5361f8918",
                              "81732d6132b77851c9d3fffc2e1d33c486c82cf43462e6eb693438e3bc1a0e4a"};
    // 低位在前时，第 2 和第 17 字节分别验证字节进位和整页换行/换列。
    constexpr int second[] = {128, 8, 1, 16};
    constexpr int seventeenth[] = {8, 128, 128, 8};
    for (int i = 0; i < 4; ++i) {
        if (PixelLayout{i, false, false}.pack(mask).toHex() != references.at(i).toLatin1())
            return fail("点阵顺序 " + QString::number(i));
        const auto forward = PixelLayout{i, false, false}.preview(false)["order"].toArray();
        if (forward.size() != 256 || forward.first() != 0 || forward.last() != 255 ||
            forward.at(8) != second[i] || forward.at(128) != seventeenth[i])
            return fail("扫描示意图字节边界 " + QString::number(i));
        for (bool msb : {true, false})
            for (bool inverted : {true, false}) {
                PixelLayout layout{i, msb, inverted};
                const auto odd = mask.copy(0, 0, 13, 11);
                const auto packed = layout.pack(odd);
                if (layout.unpack(packed, 13, 11) != odd)
                    return fail("奇数尺寸点阵");
                const auto state = layout.preview(false);
                const auto order = state["order"].toArray();
                if (order.size() != 256 || state["color"] != false || state["msb"] != msb ||
                    state["inverted"] != inverted)
                    return fail("扫描示意图参数");
                std::array<bool, 256> seen{};
                QImage single(16, 16, QImage::Format_Grayscale8);
                for (int n = 0; n < 256; ++n) {
                    const int pixel = order.at(n).toInt(-1);
                    if (pixel < 0 || pixel >= 256 || seen[pixel] ||
                        pixel != forward.at(msb ? n ^ 7 : n).toInt(-1))
                        return fail("扫描示意图位置或字节内位序");
                    seen[pixel] = true;
                    // 逐点点亮，确认导出只翻转示意图当前指向的那一位。
                    single.fill(Qt::white);
                    single.scanLine(pixel / 16)[pixel % 16] = 0;
                    QByteArray expected(32, inverted ? char(255) : 0);
                    expected[n / 8] = char(expected[n / 8] ^ (1 << (n % 8)));
                    if (layout.pack(single) != expected)
                        return fail("扫描示意图与单点打包结果不一致");
                }
            }
    }
#ifdef Q_OS_WIN
    auto cells = gridSlots(4);
    auto count = std::count_if(cells.cbegin(), cells.cend(), [](const Slot &s) { return !s.ch.isEmpty(); });
    if (cells.size() != 94 * 94 || count != 7445 || cells[(0xd6 - 0xa1) * 94 + 0xd0 - 0xa1].ch != "中" ||
        !cells.last().ch.isEmpty())
        return fail("GB2312 码位");
#endif
    return true;
}

} // namespace wt::tools_private
