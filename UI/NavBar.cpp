#include "UI/NavBar.h"

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace Sn {

NavBar::NavBar(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("TopBar"));
    setFixedHeight(64);

    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(14, 8, 14, 8);
    root->setSpacing(8);

    auto* titleBlock = new QVBoxLayout;
    titleBlock->setSpacing(1);
    auto* title = new QLabel(QStringLiteral("SudoNative"), this);
    title->setObjectName(QStringLiteral("AppTitle"));
    auto* subtitle = new QLabel(QStringLiteral("Sn v0.3.1-Assessment · 系统调试与诊断"), this);
    subtitle->setObjectName(QStringLiteral("AppSubtitle"));
    titleBlock->addWidget(title);
    titleBlock->addWidget(subtitle);

    auto* titleHolder = new QWidget(this);
    titleHolder->setLayout(titleBlock);
    titleHolder->setMinimumWidth(150);
    root->addWidget(titleHolder);

    auto* navHolder = new QWidget(this);
    m_navLayout = new QHBoxLayout(navHolder);
    m_navLayout->setContentsMargins(0, 0, 0, 0);
    m_navLayout->setSpacing(4);
    root->addWidget(navHolder);
    root->addStretch(1);

    m_group = new QButtonGroup(this);
    m_group->setExclusive(true);
    connect(m_group, &QButtonGroup::idClicked, this, [this](int id) {
        setCurrentIndex(id);
        emit navigationChanged(id);
    });

    m_rightArea = new QWidget(this);
    auto* rightLayout = new QHBoxLayout(m_rightArea);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(8);
    root->addWidget(m_rightArea);
}

void NavBar::addNavigationItem(int index, const QString& text)
{
    auto* button = new QPushButton(text, this);
    button->setCheckable(true);
    button->setCursor(Qt::PointingHandCursor);
    button->setProperty("nav", true);
    button->setFocusPolicy(Qt::NoFocus);
    button->setMinimumHeight(30);
    m_group->addButton(button, index);
    m_navLayout->addWidget(button);
}

void NavBar::setCurrentIndex(int index)
{
    m_currentIndex = index;
    if (auto* button = m_group->button(index)) {
        if (!button->isChecked())
            button->setChecked(true);
    }
}

int NavBar::currentIndex() const
{
    return m_currentIndex;
}

} // namespace Sn

