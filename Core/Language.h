#pragma once

#include <QObject>
#include <QString>

class QWidget;

namespace Sn {
namespace Language {

// 界面语言：中文为源语言（代码里写的就是中文原文），英文由词典查表得到。
// 走词典而不是 .ts 的原因：整个界面是硬编码中文 QStringLiteral，没有 tr()，
// 逐条改成 tr() 会牵动 700KB 的界面代码；词典 + 控件树遍历可以先把可见部分一次覆盖。
enum class Ui
{
    Chinese = 0,
    English = 1,
};

Ui current();
void setCurrent(Ui value);

// 中文原文 -> 当前语言（当前是中文时原样返回）
QString t(const QString& chinese);

// 按当前语言双向翻译一条界面文本：中文模式下把英文翻回中文，英文模式下把中文译成英文。
// 词典里没有的文本原样返回（动态拼接的状态文本属于这一类）。
QString retranslate(const QString& text);

// 遍历控件树套用词典：标签、按钮、分组、占位符、下拉项、页签、表头、菜单项、窗口标题。
// 只替换「与词典完全一致」的文本，所以路径、数值、运行时状态不会被误改。
void applyTo(QWidget* root);

// 语言切换时发 changed()，界面据此重新套用词典
class LanguageNotifier : public QObject
{
    Q_OBJECT

public:
    explicit LanguageNotifier(QObject* parent = nullptr)
        : QObject(parent)
    {
    }

signals:
    void changed();
};

LanguageNotifier* notifier();

} // namespace Language
} // namespace Sn
