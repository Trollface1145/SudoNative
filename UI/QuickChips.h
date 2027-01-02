#pragma once

#include <QStringList>
#include <QWidget>

class QButtonGroup;
class QHBoxLayout;
class QToolButton;

namespace Sn {

// 顶栏「自定义控件」：用户自己挑、自己排的一组快捷入口，主窗口负责把它们接上实际动作。
class QuickChips : public QWidget
{
    Q_OBJECT

public:
    explicit QuickChips(QWidget* parent = nullptr);

    void setChips(const QStringList& ids);
    QStringList chips() const { return m_ids; }

signals:
    void chipTriggered(const QString& id);

private:
    QHBoxLayout* m_layout = nullptr;
    QStringList m_ids;
};

} // namespace Sn
