#pragma once

#include <QPair>
#include <QVector>
#include <QWidget>

class QButtonGroup;
class QHBoxLayout;
class QPushButton;

namespace Sn {

// 顶部导航栏：标题 + 一级入口 + 右侧状态区（权限、透明度等）。
// 功能变多后一级栏放不下，因此支持「一级按钮 + 二级菜单」：
//   一级按钮对应一个分组（分组首页就是它的页面索引），二级菜单列出该组下所有页面。
class NavBar : public QWidget
{
    Q_OBJECT

public:
    explicit NavBar(QWidget* parent = nullptr);

    // 普通一级入口：一个按钮对应一个页面
    void addNavigationItem(int index, const QString& text);
    // 分组一级入口：第一次调用创建（或复用）该分组的按钮，后续调用往二级菜单里加页面
    void addSubNavigationItem(const QString& groupText, int pageIndex, const QString& text);

    // 传入页面索引即可：属于分组时自动高亮一级按钮并展开二级菜单
    void setCurrentIndex(int index);
    int currentIndex() const { return m_currentPage; }

    // 一级入口数量（不含二级）
    int topLevelCount() const { return m_topButtons.size(); }
    // 导航覆盖到的全部页面索引（一级 + 二级），用于自检「每个页面都有入口」
    QVector<int> mappedPages() const;

    QWidget* rightArea() const { return m_rightArea; }

    // 语言切换后重刷一级/二级按钮文案（内部存的是中文原文，显示时过词典）
    void applyLanguage();

signals:
    void navigationChanged(int index);

private:
    struct TopEntry
    {
        int page = 0;                 // 分组时等于分组首页
        QString text;
        QPushButton* button = nullptr;
        QVector<QPair<int, QString>> members;   // 二级菜单：页面索引 + 文案
    };

    int groupOf(int pageIndex) const;
    void rebuildSubBar(int pageIndex);

    QVector<TopEntry> m_topButtons;
    QHBoxLayout* m_navLayout = nullptr;
    QWidget* m_subBar = nullptr;
    QWidget* m_chipHost = nullptr;
    QHBoxLayout* m_chipLayout = nullptr;
    QButtonGroup* m_group = nullptr;
    QButtonGroup* m_subGroup = nullptr;
    QWidget* m_rightArea = nullptr;
    int m_currentPage = 0;
    int m_currentTop = 0;
};

} // namespace Sn
