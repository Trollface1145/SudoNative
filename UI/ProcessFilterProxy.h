#pragma once

#include <QSortFilterProxyModel>

namespace Sn {

// 搜索过滤 + 数值排序（客户区只重绘可见行）
class ProcessFilterProxy : public QSortFilterProxyModel
{
    Q_OBJECT

public:
    explicit ProcessFilterProxy(QObject* parent = nullptr);

    void setFilterText(const QString& text);
    QString filterText() const { return m_filter; }

    // -1 表示全部；否则只保留该分类（对应 Sn::ProcessCategory 的整数值）
    void setCategoryFilter(int category);
    int categoryFilter() const { return m_category; }

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const override;
    bool lessThan(const QModelIndex& left, const QModelIndex& right) const override;

private:
    QString m_filter;
    int m_category = -1;
};

} // namespace Sn
