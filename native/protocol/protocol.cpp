#include "protocol_p.h"
#include "checksum.h"

#include <QHeaderView>
#include <QJsonArray>

namespace WaveProtocol {
const QStringList checksumLabels = {"无校验",         "CRC16 MODBUS · LE", "CRC16 CCITT · BE",
                                    "CRC32 ISO · LE", "CRC8 SMBUS",        "LRC"};
const QStringList types = {"u8",   "i8",   "u16",  "i16",  "u32",  "i32",  "f32",  "f64",
                           "bit0", "bit1", "bit2", "bit3", "bit4", "bit5", "bit6", "bit7"};

QComboBox *combo(const QStringList &items) {
    auto box = new QComboBox;
    box->addItems(items);
    return box;
}
QSpinBox *spin(int lo, int hi, int initial) {
    auto box = new QSpinBox;
    box->setRange(lo, hi);
    box->setValue(initial);
    return box;
}
QLabel *note(const QString &text) {
    auto label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    label->setObjectName("secondary");
    return label;
}
QHBoxLayout *row(QVBoxLayout *layout) {
    auto result = new QHBoxLayout;
    result->setSpacing(8);
    layout->addLayout(result);
    return result;
}
void labeled(QHBoxLayout *layout, const QString &label, QWidget *control, int stretch) {
    layout->addWidget(note(label));
    layout->addWidget(control, stretch);
}
QPushButton *action(QBoxLayout *layout, const QString &label, bool primary) {
    auto button = new QPushButton(label);
    if (primary)
        button->setObjectName("primary");
    layout->addWidget(button);
    return button;
}
QTableWidget *table(const QStringList &labels) {
    auto t = new QTableWidget(0, int(labels.size()));
    t->setAlternatingRowColors(true);
    t->setHorizontalHeaderLabels(labels);
    t->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    t->verticalHeader()->hide();
    t->verticalHeader()->setDefaultSectionSize(34);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    return t;
}
void cell(QTableWidget *t, int i, int j, const QString &text, bool editable) {
    auto item = t->item(i, j);
    if (!item) {
        item = new QTableWidgetItem;
        if (!editable)
            item->setFlags(item->flags() & ~Qt::ItemIsEditable);
        t->setItem(i, j, item);
    }
    item->setText(text);
    item->setToolTip(text);
    item->setTextAlignment(Qt::AlignCenter);
}
QPlainTextEdit *output() {
    auto text = new QPlainTextEdit;
    text->setReadOnly(true);
    text->setObjectName("protocolResult");
    return text;
}
} // namespace WaveProtocol

using namespace WaveProtocol;

ProtocolPanel::Impl::Impl(ProtocolPanel *owner)
    : q(owner), pollTimer(new QTimer(owner)), deadline(new QTimer(owner)) {}

void ProtocolPanel::Impl::init() {
    auto root = new QVBoxLayout(q);
    root->setContentsMargins(0, 0, 0, 0);
    root->addWidget(pages);
    setupEditor();
    setupCrc();
    setupModbus();
    chooseMode(false);
}

QVBoxLayout *ProtocolPanel::Impl::page() {
    auto widget = new QWidget;
    auto layout = new QVBoxLayout(widget);
    layout->setContentsMargins(12, 10, 12, 10);
    layout->setSpacing(8);
    pages->addWidget(widget);
    return layout;
}

// 工程文件只保存协议参数和编辑内容，不保存连接、定时器或挂起的请求。
QJsonObject ProtocolPanel::Impl::save() const {
    QJsonArray rows;
    for (int i = 0; i < fields->rowCount(); ++i) {
        QJsonArray row;
        for (int j = 0; j < 6; ++j)
            row << (j == 2 ? static_cast<QComboBox *>(fields->cellWidget(i, 2))->currentText()
                           : fields->item(i, j)->text());
        rows << row;
    }
    QJsonObject binary{{"sync", sync->text()},
                       {"order", order->currentIndex()},
                       {"lengthType", lengthType->currentIndex()},
                       {"fixed", fixed->value()},
                       {"lengthAt", lengthAt->value()},
                       {"extra", extra->value()},
                       {"check", check->currentIndex()},
                       {"checkAt", checkAt->value()},
                       {"fields", rows}};
    QJsonObject crc{{"preset", preset->currentIndex()}, {"order", crcOrder->currentIndex()},
                    {"width", width->value()},          {"poly", poly->text()},
                    {"initial", initial->text()},       {"xor", xorOut->text()},
                    {"refin", refin->isChecked()},      {"refout", refout->isChecked()}};
    QJsonArray args;
    for (auto edit : inputs)
        args << edit->text();
    QJsonObject mb{{"transport", link->currentIndex()},
                   {"unit", unit->value()},
                   {"tid", tid->value()},
                   {"function", function->currentData().toInt()},
                   {"base", base->currentIndex()},
                   {"period", period->value()},
                   {"timeout", timeout->value()},
                   {"regOrder", regOrder->currentIndex()},
                   {"args", args}};
    return {
        {"mode", q->mode()}, {"template", pattern->text()}, {"binary", binary}, {"crc", crc}, {"modbus", mb}};
}

void ProtocolPanel::Impl::restore(const QJsonObject &obj) {
    q->stopModbus();
    clearStats();
    renderBank();
    loading = true;
    updating = true;
    auto select = [](QComboBox *box, int index) {
        box->setCurrentIndex(index >= 0 && index < box->count() ? index : 0);
    };
    const auto fmt = obj.value("binary").toObject();
    sample->clear();
    pattern->setText(obj.value("template").toString());
    sync->setText(fmt.value("sync").toString());
    select(order, fmt.value("order").toInt());
    select(lengthType, fmt.value("lengthType").toInt());
    fixed->setValue(fmt.value("fixed").toInt(1));
    lengthAt->setValue(fmt.value("lengthAt").toInt());
    extra->setValue(fmt.value("extra").toInt());
    select(check, fmt.value("check").toInt());
    checkAt->setValue(fmt.value("checkAt").toInt());
    fields->setRowCount(0);
    for (const auto &v : fmt.value("fields").toArray()) {
        if (fields->rowCount() >= 32)
            break;
        QStringList a;
        for (const auto &item : v.toArray())
            a << item.toString();
        if (a.size() == 6)
            addField(a);
    }
    const auto crc = obj.value("crc").toObject();
    select(preset, crc.value("preset").toInt());
    select(crcOrder, crc.value("order").toInt(1));
    if (preset->currentIndex() == int(wt_crc_count) + 1) {
        width->setValue(crc.value("width").toInt(16));
        poly->setText(crc.value("poly").toString("8005"));
        initial->setText(crc.value("initial").toString("FFFF"));
        xorOut->setText(crc.value("xor").toString("0000"));
        refin->setChecked(crc.value("refin").toBool(true));
        refout->setChecked(crc.value("refout").toBool(true));
    }
    crcInputMode->setCurrentIndex(0);
    crcInput->clear();
    const auto mb = obj.value("modbus").toObject();
    select(link, mb.value("transport").toInt());
    unit->setMaximum(link->currentIndex() == TCP ? 255 : 247);
    unit->setValue(mb.value("unit").toInt(1));
    tid->setValue(mb.value("tid").toInt(1));
    select(base, mb.value("base").toInt());
    select(regOrder, mb.value("regOrder").toInt());
    period->setValue(mb.value("period").toInt(1000));
    timeout->setValue(mb.value("timeout").toInt(1000));
    int index = function->findData(mb.value("function").toInt(3));
    if (index == function->currentIndex())
        resetParams();
    else
        select(function, index);
    const auto args = mb.value("args").toArray();
    if (args.size() == inputs.size()) {
        for (int i = 0; i < inputs.size(); ++i)
            inputs[i]->setText(args[i].toString());
    }
    sent = good = bad = expired = 0;
    status->clear();
    inspect->clear();
    info->clear();
    select(selection, int(modes.indexOf(obj.value("mode").toString())));
    loading = false;
    updating = false;
    build();
    chooseMode();
}

ProtocolPanel::ProtocolPanel(QWidget *parent) : QWidget(parent), d(std::make_unique<Impl>(this)) {
    d->init();
}
ProtocolPanel::~ProtocolPanel() = default;
void ProtocolPanel::setPage(int page) {
    d->pages->setCurrentIndex(qBound(0, page, 2));
}
bool ProtocolPanel::selectModbusTab(int tab) {
    if (tab < 0 || tab >= d->modbusTabs->count() || !d->modbusTabs->isTabEnabled(tab))
        return false;
    d->modbusTabs->setCurrentIndex(tab);
    return true;
}
WaveProtocol::Stream ProtocolPanel::independentStream() const {
    auto copy = d->stream;
    copy.pending.clear();
    return copy;
}

Frames ProtocolPanel::feed(const Bytes &data, bool messageBoundary) {
    auto frames = d->stream.feed(data, messageBoundary);
    if (mode().startsWith("modbus")) {
        for (auto &frame : frames)
            d->accept(frame);
    }
    return frames;
}
const QByteArray &ProtocolPanel::pendingBytes() const {
    return d->stream.pending;
}
void ProtocolPanel::restorePending(const QByteArray &bytes) {
    d->stream.pending = bytes;
}
void ProtocolPanel::resetStream() {
    d->stream.pending.clear();
}
void ProtocolPanel::setMode(const QString &value) {
    int index = int(modes.indexOf(value));
    d->selection->setCurrentIndex(qMax(index, 0));
}
QString ProtocolPanel::mode() const {
    return modes.value(d->selection->currentIndex(), "auto");
}
void ProtocolPanel::inspectBytes(const QByteArray &data) {
    if (data.isEmpty())
        return;
    d->loading = true;
    d->sampleType->setCurrentIndex(0);
    d->sample->setText(hex(data));
    d->sample->setCursorPosition(0);
    d->loading = false;
    d->showSample();
    d->crcInputMode->setCurrentIndex(0);
    d->crcInput->setPlainText(hex(data));
    d->inspect->setText(hex(data));
    if (d->pages->currentIndex() == 2)
        d->showPacket(
            decodeModbus(data, d->link->currentIndex(), d->startAddress, d->direction->currentIndex()));
}
QJsonObject ProtocolPanel::settings() const {
    return d->save();
}
void ProtocolPanel::setSettings(const QJsonObject &obj) {
    d->slave.clearValues();
    d->restore(obj);
}
void ProtocolPanel::setPlaybackSettings(const QJsonObject &obj) {
    d->restore(obj);
}
void ProtocolPanel::stopPolling() {
    bool busy = d->pollTimer->isActive() || !d->waiting.isEmpty();
    if (!d->waiting.isEmpty()) d->lastResult["state"] = "cancelled";
    d->pollTimer->stop();
    d->deadline->stop();
    d->waiting.clear();
    if (d->poll)
        d->poll->setText("开始轮询");
    if (d->once)
        d->once->setEnabled(!d->outgoing.isEmpty());
    if (busy)
        d->updateStats("已停止");
}
