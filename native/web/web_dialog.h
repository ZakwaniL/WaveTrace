#pragma once

#include <QDialog>
#include <QElapsedTimer>
#include <QLineEdit>
#include <memory>

class QHBoxLayout;
class QLabel;

// 一个工作台有独立的表单栈。表单始终隐藏，只向页面公开最上层的控件。
namespace WebDialog {
QDialog *current(QWidget *owner);
void cancel(QWidget *owner);
bool canClose(QWidget *owner);
void shutdown(QWidget *owner);
int exec(QDialog &box);
QHBoxLayout *actions(QDialog &box);

enum Button { Ok = 1, Yes = 2, No = 4, Cancel = 8 };
Button information(QWidget *parent, const QString &title, const QString &text);
Button warning(QWidget *parent, const QString &title, const QString &text, int buttons = Ok,
               Button fallback = No);
Button question(QWidget *parent, const QString &title, const QString &text, int buttons = Yes | No,
                Button fallback = No);
QString getText(QWidget *parent, const QString &title, const QString &label,
                QLineEdit::EchoMode mode = QLineEdit::Normal, const QString &value = {}, bool *ok = nullptr);
int getInt(QWidget *parent, const QString &title, const QString &label, int value, int min, int max, int step,
           bool *ok);
QString getItem(QWidget *parent, const QString &title, const QString &label, const QStringList &items,
                int index, bool editable, bool *ok);
int menu(QWidget *parent, const QString &title, const QStringList &labels, const QList<bool> &enabled);

// 批处理在每个分块间交还消息循环，可取消的任务由调用者决定何时安全返回。
class Progress final : public QDialog {
public:
    Progress(QWidget *parent, const QString &title, int total);
    ~Progress() override;
    void setValue(int value);
    void reject() override;
    bool wasCanceled() const { return cancelled; }

private:
    std::unique_ptr<class Registration> entry;
    QElapsedTimer lastUpdate;
    QLabel *status;
    int total;
    bool cancelled = false;
};
} // namespace WebDialog
