#include "UI/NavBar.h"

#include <QAbstractButton>
#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include "Core/Language.h"

namespace Sn {

NavBar::NavBar(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("TopBar"));

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto* topRow = new QWidget(this);
    auto* root = new QHBoxLayout(topRow);
    root->setContentsMargins(14, 8, 14, 8);
    root->setSpacing(8);

    auto* titleBlock = new QVBoxLayout;
    titleBlock->setSpacing(1);
    auto* title = new QLabel(QStringLiteral("SudoNative"), topRow);
    title->setObjectName(QStringLiteral("AppTitle"));
    // 副标题只留一句话：完整版本串太长，会把整条顶栏的 sizeHint 顶过小屏可用宽度
    auto* subtitle = new QLabel(QStringLiteral("系统调试与诊断"), topRow);
    subtitle->setToolTip(QStringLiteral(SN_VERSION_STRING));
    subtitle->setObjectName(QStringLiteral("AppSubtitle"));
    titleBlock->addWidget(title);
    titleBlock->addWidget(subtitle);

    auto* titleHolder = new QWidget(topRow);
    titleHolder->setLayout(titleBlock);
    titleHolder->setMinimumWidth(112);
    root->addWidget(titleHolder);

    auto* navHolder = new QWidget(topRow);
    m_navLayout = new QHBoxLayout(navHolder);
    m_navLayout->setContentsMargins(0, 0, 0, 0);
    m_navLayout->setSpacing(3);
    root->addWidget(navHolder);
    root->addStretch(1);

    m_group = new QButtonGroup(this);
    m_group->setExclusive(true);
    connect(m_group, &QButtonGroup::idClicked, this, [this](int id) {
        setCurrentIndex(id);
        emit navigationChanged(id);
    });

    m_rightArea = new QWidget(topRow);
    auto* rightLayout = new QHBoxLayout(m_rightArea);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(8);
    root->addWidget(m_rightArea);

    outer->addWidget(topRow);

    // 二级菜单行：只有当前页面属于某个多页分组时才出现，平时不占顶栏高度
    m_subBar = new QWidget(this);
    m_subBar->setObjectName(QStringLiteral("SubNavBar"));
    auto* subRow = new QHBoxLayout(m_subBar);
    subRow->setContentsMargins(14, 0, 14, 8);
    subRow->setSpacing(6);
    subRow->addSpacing(156);   // 与一级栏的标题块对齐，二级菜单从导航列开始
    m_chipHost = new QWidget(m_subBar);
    m_chipLayout = new QHBoxLayout(m_chipHost);
    m_chipLayout->setContentsMargins(0, 0, 0, 0);
    m_chipLayout->setSpacing(6);
    subRow->addWidget(m_chipHost);
    subRow->addStretch(1);
    m_subBar->setVisible(false);
    outer->addWidget(m_subBar);

    m_subGroup = new QButtonGroup(this);
    m_subGroup->setExclusive(true);
    connect(m_subGroup, &QButtonGroup::idClicked, this, [this](int id) {
        setCurrentIndex(id);
        emit navigationChanged(id);
    });
}

void NavBar::addNavigationItem(int index, const QString& text)
{
    TopEntry entry;
    entry.page = index;
    entry.text = text;

    auto* button = new QPushButton(Language::t(text), this);
    button->setCheckable(true);
    button->setCursor(Qt::PointingHandCursor);
    button->setProperty("nav", true);
    button->setFocusPolicy(Qt::NoFocus);
    button->setMinimumHeight(30);
    m_group->addButton(button, index);
    m_navLayout->addWidget(button);

    entry.button = button;
    m_topButtons.push_back(entry);
}

void NavBar::addSubNavigationItem(const QString& groupText, int pageIndex, const QString& text)
{
    int topIndex = -1;
    for (int i = 0; i < m_topButtons.size(); ++i) {
        if (m_topButtons.at(i).text == groupText) {
            topIndex = i;
            break;
        }
    }
    if (topIndex < 0) {
        // 分组第一次出现：一级按钮的 id 就是分组首页的页面索引
        addNavigationItem(pageIndex, groupText);
        m_topButtons.last().members.push_back({ pageIndex, text });
        return;
    }
    m_topButtons[topIndex].members.push_back({ pageIndex, text });
}

int NavBar::groupOf(int pageIndex) const
{
    for (int i = 0; i < m_topButtons.size(); ++i) {
        for (const auto& member : m_topButtons.at(i).members) {
            if (member.first == pageIndex)
                return i;
        }
    }
    return -1;
}

QVector<int> NavBar::mappedPages() const
{
    QVector<int> pages;
    for (const TopEntry& entry : m_topButtons) {
        if (entry.members.isEmpty())
            pages.push_back(entry.page);
        else
            for (const auto& member : entry.members)
                pages.push_back(member.first);
    }
    return pages;
}

void NavBar::rebuildSubBar(int pageIndex)
{
    while (QLayoutItem* item = m_chipLayout->takeAt(0)) {
        if (QWidget* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
    for (QAbstractButton* button : m_subGroup->buttons())
        m_subGroup->removeButton(button);

    const int topIndex = groupOf(pageIndex);
    const bool grouped = topIndex >= 0 && m_topButtons.at(topIndex).members.size() > 1;
    if (!grouped) {
        m_subBar->setVisible(false);
        return;
    }

    for (const auto& member : m_topButtons.at(topIndex).members) {
        auto* button = new QPushButton(Language::t(member.second), m_chipHost);
        button->setCheckable(true);
        button->setCursor(Qt::PointingHandCursor);
        button->setProperty("subnav", true);
        button->setFocusPolicy(Qt::NoFocus);
        button->setMinimumHeight(24);
        m_subGroup->addButton(button, member.first);
        m_chipLayout->addWidget(button);
        if (member.first == pageIndex)
            button->setChecked(true);
    }
    m_subBar->setVisible(true);
}

void NavBar::setCurrentIndex(int index)
{
    m_currentPage = index;
    const int topIndex = groupOf(index);
    m_currentTop = topIndex;
    const int topPage = topIndex >= 0 ? m_topButtons.at(topIndex).page : index;
    if (QAbstractButton* button = m_group->button(topPage)) {
        if (!button->isChecked())
            button->setChecked(true);
    }
    rebuildSubBar(index);
}

void NavBar::applyLanguage()
{
    for (TopEntry& entry : m_topButtons) {
        if (entry.button)
            entry.button->setText(Language::t(entry.text));
    }
    rebuildSubBar(m_currentPage);
}

} // namespace Sn
