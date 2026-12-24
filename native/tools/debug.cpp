#include "firmware_p.h"
#include <QCheckBox>
#include <QDialog>
#include "web/web_dialog.h"
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextStream>
#include <QTimer>
#include <limits>

namespace wt::tools_private {

// 统计 GNU ld 的输出段，跳过缩进的输入段，避免重复计入。
QString mapReport(const QByteArray &text) {
    QRegularExpression re(
        R"((?m)^(\.[\w.$-]+)[ \t]*(?:\r?\n[ \t]+)?0[xX]([0-9a-fA-F]+)[ \t]+0[xX]([0-9a-fA-F]+)\b)");
    QString report;
    QTextStream out(&report);
    out << "段名                         地址             大小 (B)\n";
    quint64 total = 0;
    int count = 0;
    auto it = re.globalMatch(QString::fromUtf8(text));
    while (it.hasNext()) {
        auto m = it.next();
        bool ok = false;
        auto n = m.captured(3).toULongLong(&ok, 16);
        if (!ok || !n)
            continue;
        if (++count <= 500)
            out << m.captured(1).leftJustified(28) << " 0x" << m.captured(2).toUpper().rightJustified(12, '0')
                << "   " << n << "\n";
        total += n;
    }
    if (!count)
        return "未找到 GNU ld 输出段，请检查 MAP 格式。";
    out << "\n" << count << " 个非空输出段，共 " << total << " B（含调试段，最多显示 500 项）。";
    return report;
}
QString elfReport(const QByteArray &bytes) {
    const QString invalid = "ELF 头或节表无效。";
    if (bytes.size() < 52 ||
        !bytes.startsWith("\x7f"
                          "ELF") ||
        (bytes[4] != 1 && bytes[4] != 2) || (bytes[5] != 1 && bytes[5] != 2))
        return invalid;
    const bool big = bytes[5] == 2, is64 = bytes[4] == 2;
    if (is64 && bytes.size() < 64)
        return invalid;
    auto read = [&](quint64 at, int n) -> quint64 {
        quint64 val = 0;
        for (int j = 0; j < n; ++j)
            val = (val << 8) | quint8(bytes.at(qsizetype(at) + (big ? j : n - 1 - j)));
        return val;
    };
    const int word = is64 ? 8 : 4;
    auto sh = read(is64 ? 40 : 32, word), width = read(is64 ? 58 : 46, 2), count = read(is64 ? 60 : 48, 2),
         strings = read(is64 ? 62 : 50, 2);
    auto len = quint64(bytes.size());
    if (width < (is64 ? 64u : 40u) || strings >= count || sh >= len || width * count > len - sh)
        return invalid;
    auto namesHdr = sh + strings * width;
    auto names = read(namesHdr + 8 + 3 * word, word), size = read(namesHdr + 8 + 4 * word, word);
    if (names >= len || size > len - names)
        return invalid;
    QString report;
    QTextStream out(&report);
    out << (is64 ? "ELF64" : "ELF32") << (big ? "  大端" : "  小端") << "   入口 0x"
        << hx(read(24, word), word * 2) << "\n\n";
    quint64 used = 0, zi = 0;
    int sections = 0;
    out << "已分配节                    地址              大小 (B)\n";
    for (quint64 i = 0; i < count; ++i) {
        auto row = sh + i * width;
        if (!(read(row + 8, word) & 2))
            continue;
        auto off = read(row, 4), n = read(row + 8 + 4 * word, word), addr = read(row + 8 + word, word);
        if (!n)
            continue;
        if (off >= size || n > std::numeric_limits<quint64>::max() - used)
            return invalid;
        if (++sections <= 500) {
            QByteArray name = bytes.mid(qsizetype(names + off), qsizetype(qMin<quint64>(size - off, 128)));
            out << QString::fromUtf8(name.constData()).leftJustified(27) << " 0x" << hx(addr, word * 2)
                << "      " << n << "\n";
        }
        used += n;
        if (read(row + 4, 4) == 8)
            zi += n;
    }
    out << "\n分配节合计 " << used << " B    其中 NOBITS " << zi << " B    文件映像中的分配节 " << used - zi
        << " B";
    if (sections > 500)
        out << "\n仅显示前 500 节。";
    return report;
}

class SymbolPage final : public QWidget {
    QLineEdit *path = new QLineEdit, *pc = new QLineEdit("08000100"), *tool = new QLineEdit;
    QPlainTextEdit *output = terminal();
    QProcess *runner = new QProcess(this);
    void report() {
        QFile file(path->text());
        if (!file.open(QIODevice::ReadOnly) || file.size() > 64 * 1024 * 1024) {
            warn(this, "无法打开或文件超过 64 MiB。");
            return;
        }
        auto bytes = file.readAll();
        output->setPlainText(bytes.startsWith("\x7f"
                                              "ELF")
                                 ? elfReport(bytes)
                                 : mapReport(bytes));
    }
    void locate() {
        if (runner->state() != QProcess::NotRunning)
            return;
        bool ok;
        quint64 address = pc->text().toULongLong(&ok, 16);
        if (!ok || !QFileInfo(path->text()).isFile()) {
            warn(this, "请选择 ELF 并填写十六进制地址。");
            return;
        }
        if (!QFileInfo(tool->text()).isExecutable()) {
            warn(this, "请从交叉编译工具链中选择 addr2line 可执行文件。");
            return;
        }
        output->clear();
        runner->start(tool->text(), {"-a", "-C", "-f", "-i", "-e", QFileInfo(path->text()).absoluteFilePath(),
                                     "0x" + hx(address, 8)});
    }

public:
    SymbolPage() {
        auto *box = new QVBoxLayout(this);
        box->addWidget(hint("直接查看 ELF 分配节或 GNU ld MAP 输出段。定位源文件需要带调试信息的 ELF "
                            "和对应工具链的 addr2line。"));
        box->addLayout(pathLine(this, "ELF / MAP", path, "编译输出 (*.elf *.axf *.map);;所有文件 (*)"));
        tool->setText(QStandardPaths::findExecutable("arm-none-eabi-addr2line"));
        box->addLayout(pathLine(this, "addr2line", tool, "addr2line (*addr2line.exe *addr2line)"));
        box->addLayout(line({action("分析空间占用", [this] { report(); }), new QLabel("PC 地址 0x"), pc,
                             action("定位代码行", [this] { locate(); })}));
        box->addWidget(output, 1);
        runner->setProcessChannelMode(QProcess::MergedChannels);
        connect(runner, &QProcess::readyReadStandardOutput, this,
                [this] { output->appendPlainText(QString::fromLocal8Bit(runner->readAllStandardOutput())); });
        connect(runner, &QProcess::errorOccurred, this,
                [this] { output->appendPlainText(runner->errorString()); });
        connect(runner, &QProcess::finished, this, [this](int status, QProcess::ExitStatus) {
            output->appendPlainText(QString("退出码 %1").arg(status));
        });
    }
};

class FlashPage final : public QWidget {
    QLineEdit *program = new QLineEdit, *firmware = new QLineEdit, *base = new QLineEdit("08000000"),
              *serial = new QLineEdit;
    QComboBox *port = choices({"SWD", "JTAG"});
    QCheckBox *reset = new QCheckBox("校验后复位");
    QPlainTextEdit *log = terminal();
    QLabel *target = hint("选择 STM32CubeProgrammer CLI，连接 ST-LINK 后识别目标。");
    QString probe, device;
    bool running = false;
    void invalidate() {
        probe.clear();
        device.clear();
        target->setText("目标待识别");
    }
    void run(bool write) {
        if (running)
            return;
        QFileInfo exe(program->text());
        if (!exe.isFile() || !exe.isExecutable() ||
            exe.completeBaseName().compare("STM32_Programmer_CLI", Qt::CaseInsensitive)) {
            warn(this, "请指定 ST 官方安装目录中的 STM32_Programmer_CLI。");
            return;
        }
        QString sn = serial->text().trimmed();
        static const QRegularExpression validSn("^[0-9A-Za-z]+$");
        if (!sn.isEmpty() && !validSn.match(sn).hasMatch()) {
            warn(this, "请检查探针序列号。");
            return;
        }
        if (write && (probe.isEmpty() || device.isEmpty())) {
            warn(this, "请先识别探针和目标设备。");
            return;
        }
        QTemporaryDir staging;
        QStringList args = {"-c", "port=" + port->currentText()};
        if (!write)
            invalidate();
        if (write)
            sn = probe;
        if (!sn.isEmpty())
            args << "sn=" + sn;
        if (write) {
            Firmware fw;
            QString error;
            QFileInfo file(firmware->text());
            if (!loadFirmware(file.absoluteFilePath(), base->text(), fw, error)) {
                warn(this, error);
                return;
            }
            const bool bin = file.suffix().compare("bin", Qt::CaseInsensitive) == 0;
            const auto name = staging.filePath(bin ? "image.bin" : "image.hex");
            if (!staging.isValid() || !writeFile(this, name, bin ? fw.segments.first() : asIntelHex(fw)))
                return;
            args << "-w" << name;
            if (bin)
                args << "0x" + hx(fw.low(), 8);
            args << "-v";
            if (reset->isChecked())
                args << "-rst";
            auto summary =
                QString("目标 %1   ·   ST-LINK %2\n固件 "
                        "%3\n%4\n\n受影响扇区会被擦写。请确认设备、地址范围和备份，操作期间不要断电。\n\n%5")
                    .arg(device, probe, file.absoluteFilePath(), firmwareSummary(fw), args.join(' '));
            if (WebDialog::warning(this, "确认写入并校验", summary, WebDialog::Yes | WebDialog::No,
                                   WebDialog::No) != WebDialog::Yes)
                return;
        }
        running = true;
        // 烧录器只读取确认时生成的副本。等待进程退出后再销毁副本，避免提前清理。
        class TaskDialog final : public QDialog {
        public:
            using QDialog::QDialog;
            void reject() override {}
        } dialog(this);
        dialog.setProperty("webLocked", true);
        dialog.setWindowTitle(write ? "写入和校验中 · 请勿断电" : "正在识别目标");
        dialog.resize(660, 350);
        auto *live = terminal();
        (new QVBoxLayout(&dialog))->addWidget(live);
        QProcess process;
        process.setProcessChannelMode(QProcess::MergedChannels);
        log->appendPlainText("\n" + exe.absoluteFilePath() + " " + args.join(' '));
        auto read = [&] {
            auto chunk = QString::fromLocal8Bit(process.readAllStandardOutput());
            if (!chunk.isEmpty())
                live->appendPlainText(chunk);
        };
        connect(&process, &QProcess::readyReadStandardOutput, &dialog, read);
        connect(&process, &QProcess::finished, &dialog, &QDialog::accept);
        connect(&process, &QProcess::errorOccurred, &dialog, [&](QProcess::ProcessError err) {
            live->appendPlainText(process.errorString());
            if (err == QProcess::FailedToStart)
                dialog.accept();
        });
        if (!write) {
            auto *stop = action("停止识别", [&] { process.kill(); });
            dialog.layout()->addWidget(stop);
        }
        QTimer::singleShot(0, &dialog, [&] { process.start(exe.absoluteFilePath(), args); });
        WebDialog::exec(dialog);
        // 如应用消息循环已进入退出流程，也必须等烧录器完成，避免销毁仍在使用的临时固件。
        if (process.state() != QProcess::NotRunning)
            process.waitForFinished(-1);
        running = false;
        read();
        QString result = live->toPlainText();
        log->appendPlainText(result);
        bool ok = process.error() != QProcess::FailedToStart &&
                  process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0 &&
                  !result.contains("Error:", Qt::CaseInsensitive);
        if (ok && !write) {
            QRegularExpression id(R"(ST-?LINK\s+SN\s*:\s*([0-9A-Za-z]+))",
                                  QRegularExpression::CaseInsensitiveOption);
            QRegularExpression chip(R"(Device\s+(?:ID|name)\s*:\s*([^\r\n]+))",
                                    QRegularExpression::CaseInsensitiveOption);
            probe = id.match(result).captured(1);
            device = chip.match(result).captured(1).trimmed();
            if (!sn.isEmpty() && sn.compare(probe, Qt::CaseInsensitive))
                probe.clear();
            if (probe.isEmpty() || device.isEmpty())
                target->setText("未能核实设备或探针序列号，请检查日志。");
            else
                target->setText("目标 " + device + "    ST-LINK " + probe);
        } else {
            invalidate();
            target->setText((ok ? "CLI 已完成写入与校验，请核对日志。" : "CLI 执行失败，请核对日志。"));
        }
        log->appendPlainText(QString("CLI 退出码 %1").arg(process.exitCode()));
    }

public:
    FlashPage() {
        auto *box = new QVBoxLayout(this);
        auto exe = QStandardPaths::findExecutable("STM32_Programmer_CLI");
#ifdef Q_OS_WIN
        if (exe.isEmpty()) {
            QString guess = qEnvironmentVariable("ProgramFiles") +
                            "/STMicroelectronics/STM32Cube/STM32CubeProgrammer/bin/STM32_Programmer_CLI.exe";
            if (QFileInfo(guess).isFile())
                exe = guess;
        }
#endif
        program->setText(exe);
        serial->setPlaceholderText("留空自动识别单个探针");
        box->addLayout(
            pathLine(this, "烧录程序", program, "ST CLI (STM32_Programmer_CLI.exe STM32_Programmer_CLI)"));
        box->addLayout(line({new QLabel("接口"), port, new QLabel("ST-LINK SN"), serial,
                             action("识别目标", [this] { run(false); })}));
        box->addLayout(pathLine(this, "固件文件", firmware, firmwareFilter));
        base->setMaximumWidth(120);
        box->addLayout(line(
            {new QLabel("BIN 地址 0x"), base, reset, action("写入并校验…", [this] { run(true); }),
             action("导出日志",
                    [this] {
                        writeFile(this, QFileDialog::getSaveFileName(window(), "保存日志", "programmer.log"),
                                  log->toPlainText().toUtf8());
                    })},
            true));
        box->addWidget(target);
        box->addWidget(log, 1);
        for (auto *edit : {serial, program})
            connect(edit, &QLineEdit::textChanged, this, &FlashPage::invalidate);
        connect(port, &QComboBox::currentIndexChanged, this, &FlashPage::invalidate);
    }
};
class TracePage final : public QWidget {
public:
    TracePage() {
        auto *box = new QVBoxLayout(this);
        auto *socket = new QTcpSocket(this);
        auto *port = integer(1, 65535, 19021);
        auto *log = terminal();
        auto *state = new QLabel("未连接");
        auto *mode = choices({"UTF-8", "HEX"});
        log->setMaximumBlockCount(4000);
        box->addWidget(
            hint("从本机调试探针的 RTT 或 SWO TCP 输出读取数据。请先启动对应的探针服务并核对端口。"));
        box->addLayout(line({new QLabel("127.0.0.1"), port, mode,
                             action("连接",
                                    [=] {
                                        socket->abort();
                                        socket->connectToHost("127.0.0.1", quint16(port->value()));
                                    }),
                             action("断开", [=] { socket->abort(); }), state},
                            true));
        box->addWidget(log, 1);
        box->addLayout(
            line({action("清空", [=] { log->clear(); }),
                  action("保存日志",
                         [=] {
                             writeFile(this, QFileDialog::getSaveFileName(window(), "保存日志", "trace.log"),
                                       log->toPlainText().toUtf8());
                         })},
                 true));
        connect(socket, &QTcpSocket::connected, this, [=] { state->setText("已连接"); });
        connect(socket, &QTcpSocket::disconnected, this, [=] { state->setText("已断开"); });
        connect(socket, &QTcpSocket::errorOccurred, this,
                [=] { log->appendPlainText(socket->errorString()); });
        connect(socket, &QTcpSocket::readyRead, this, [=] {
            const auto bytes = socket->readAll();
            log->moveCursor(QTextCursor::End);
            if (mode->currentIndex())
                log->appendPlainText(bytes.toHex(' ').toUpper());
            else
                log->insertPlainText(QString::fromUtf8(bytes));
        });
    }
};

QWidget *makeSymbolPage() {
    return new SymbolPage;
}
QWidget *makeFlashPage() {
    return new FlashPage;
}
QWidget *makeTracePage() {
    return new TracePage;
}

bool testDebug(QString *error) {
    auto fail = [&](QString message) {
        if (error)
            *error = message;
        return false;
    };
    if (!mapReport(".text 0x08000000 0x20\n .text.foo 0x08000000 0x10\n").contains("32 B"))
        return fail("MAP 区段");
    return true;
}

} // namespace wt::tools_private
