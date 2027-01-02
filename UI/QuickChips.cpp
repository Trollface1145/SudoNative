#include "UI/QuickChips.h"

#include <QHBoxLayout>
#include <QToolButton>

#include "Core/Language.h"
#include "Core/Personalization.h"

namespace Sn {

QuickChips::QuickChips(QWidget* parent)
    : QWidget(parent)
{
    m_layout = new QHBoxLayout(this);
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(4);
}

void QuickChips::setChips(const QStringList& ids)
{
    while (QLayoutItem* item = m_layout->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            // 必须立刻 hide + 脱离父级：只 deleteLater 的话旧按钮在当前事件轮里还算"可见"，
            // 界面上会短暂出现两组控件，统计可见按钮数量也会翻倍
            widget->hide();
            widget->setParent(nullptr);
            widget->deleteLater();
        }
        delete item;
    }
    m_ids = ids;

    for (const QString& id : ids) {
        const QString label = Language::t(Personalization::quickChipLabel(id));
        if (label.isEmpty())
            continue;
        auto* button = new QToolButton(this);
        button->setText(label);
        button->setProperty("quick", true);
        button->setProperty("chipId", id);
        button->setToolTip(Language::t(QStringLiteral("自定义控件：%1")).arg(label));
        button->setCursor(Qt::PointingHandCursor);
        button->setAutoRaise(true);
        connect(button, &QToolButton::clicked, this, [this, id]() { emit chipTriggered(id); });
        m_layout->addWidget(button);
    }
    setVisible(!m_ids.isEmpty() && m_layout->count() > 0);
}

} // namespace Sn
