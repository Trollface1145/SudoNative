#pragma once

#include <QWidget>

class QButtonGroup;
class QHBoxLayout;
class QPushButton;

namespace Sn {

// 顶部导航栏：标题 + 六个页面入口 + 右侧状态区（权限、透明度等）
class NavBar : public QWidget
{
    Q_OBJECT

public:
    explicit NavBar(QWidget* parent = nullptr);

    void addNavigationItem(int index, const QString& text);
    void setCurrentIndex(int index);
    int currentIndex() const;

    QWidget* rightArea() const { return m_rightArea; }

signals:
    void navigationChanged(int index);

private:
    QButtonGroup* m_group = nullptr;
    QHBoxLayout* m_navLayout = nullptr;
    QWidget* m_rightArea = nullptr;
    int m_currentIndex = 0;
};

} // namespace Sn
