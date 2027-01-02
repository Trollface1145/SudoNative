// 界面文案套用：把 Core/Language 的词典遍历到控件树上。
// 单独一个文件是为了让 Core/Language.cpp 只依赖 QtCore——SnSmoke / SnGroupTest 不链 Widgets。
#include "Core/Language.h"

#include <QAbstractButton>
#include <QAction>
#include <QComboBox>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QTabBar>
#include <QTableWidget>
#include <QTreeWidget>
#include <QWidget>

namespace Sn {
namespace Language {

namespace {

void translateButtons(QWidget* root)
{
    for (QAbstractButton* button : root->findChildren<QAbstractButton*>()) {
        const QString text = button->text();
        if (text.isEmpty())
            continue;
        const QString next = retranslate(text);
        if (next != text)
            button->setText(next);
    }
}

void translateCombo(QComboBox* combo)
{
    for (int index = 0; index < combo->count(); ++index) {
        const QString text = combo->itemText(index);
        const QString next = retranslate(text);
        if (next != text)
            combo->setItemText(index, next);
    }
}

void translateMenus(QWidget* root)
{
    for (QMenu* menu : root->findChildren<QMenu*>()) {
        for (QAction* action : menu->actions()) {
            if (action->isSeparator())
                continue;
            const QString text = action->text();
            if (text.isEmpty())
                continue;
            const QString next = retranslate(text);
            if (next != text)
                action->setText(next);
        }
    }
}

} // namespace

void applyTo(QWidget* root)
{
    if (!root)
        return;

    const QString title = root->windowTitle();
    if (!title.isEmpty()) {
        const QString next = retranslate(title);
        if (next != title)
            root->setWindowTitle(next);
    }

    for (QLabel* label : root->findChildren<QLabel*>()) {
        const QString text = label->text();
        if (text.isEmpty())
            continue;
        const QString next = retranslate(text);
        if (next != text)
            label->setText(next);
    }

    for (QGroupBox* group : root->findChildren<QGroupBox*>()) {
        const QString text = group->title();
        const QString next = retranslate(text);
        if (next != text)
            group->setTitle(next);
    }

    translateButtons(root);

    for (QComboBox* combo : root->findChildren<QComboBox*>())
        translateCombo(combo);

    for (QTabBar* bar : root->findChildren<QTabBar*>()) {
        for (int index = 0; index < bar->count(); ++index) {
            const QString text = bar->tabText(index);
            const QString next = retranslate(text);
            if (next != text)
                bar->setTabText(index, next);
        }
    }

    for (QTableWidget* table : root->findChildren<QTableWidget*>()) {
        for (int column = 0; column < table->columnCount(); ++column) {
            if (QTableWidgetItem* item = table->horizontalHeaderItem(column)) {
                const QString next = retranslate(item->text());
                if (next != item->text())
                    item->setText(next);
            }
        }
    }

    for (QTreeWidget* tree : root->findChildren<QTreeWidget*>()) {
        if (QTreeWidgetItem* header = tree->headerItem()) {
            for (int column = 0; column < header->columnCount(); ++column) {
                const QString text = header->text(column);
                const QString next = retranslate(text);
                if (next != text)
                    header->setText(column, next);
            }
        }
    }

    for (QLineEdit* edit : root->findChildren<QLineEdit*>()) {
        const QString placeholder = edit->placeholderText();
        if (placeholder.isEmpty())
            continue;
        const QString next = retranslate(placeholder);
        if (next != placeholder)
            edit->setPlaceholderText(next);
    }

    // 工具提示：只替换与词典完全一致的内容，路径/版本串之类保持原样
    for (QWidget* widget : root->findChildren<QWidget*>()) {
        const QString tip = widget->toolTip();
        if (tip.isEmpty())
            continue;
        const QString next = retranslate(tip);
        if (next != tip)
            widget->setToolTip(next);
    }

    translateMenus(root);
}

} // namespace Language
} // namespace Sn
