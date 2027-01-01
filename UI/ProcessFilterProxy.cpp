#include "UI/ProcessFilterProxy.h"

#include "UI/ProcessTableModel.h"

namespace Sn {

ProcessFilterProxy::ProcessFilterProxy(QObject* parent)
    : QSortFilterProxyModel(parent)
{
    setDynamicSortFilter(true);
    setSortCaseSensitivity(Qt::CaseInsensitive);
}

void ProcessFilterProxy::setFilterText(const QString& text)
{
    const QString trimmed = text.trimmed();
    if (trimmed == m_filter)
        return;
    m_filter = trimmed;
    invalidateFilter();
}

void ProcessFilterProxy::setCategoryFilter(int category)
{
    if (category == m_category)
        return;
    m_category = category;
    invalidateFilter();
}

bool ProcessFilterProxy::filterAcceptsRow(int sourceRow, const QModelIndex& sourceParent) const
{
    const QAbstractItemModel* source = sourceModel();
    if (!source)
        return true;

    if (m_category >= 0) {
        const QModelIndex categoryIndex = source->index(sourceRow, ProcessTableModel::CategoryColumn, sourceParent);
        if (source->data(categoryIndex, ProcessTableModel::SortValueRole).toInt() != m_category)
            return false;
    }

    if (m_filter.isEmpty())
        return true;

    auto value = [&](int column) {
        const QModelIndex index = source->index(sourceRow, column, sourceParent);
        return source->data(index, Qt::DisplayRole).toString();
    };

    const QString pid = value(ProcessTableModel::PidColumn);
    if (pid == m_filter)
        return true;

    return value(ProcessTableModel::NameColumn).contains(m_filter, Qt::CaseInsensitive)
           || value(ProcessTableModel::PathColumn).contains(m_filter, Qt::CaseInsensitive)
           || value(ProcessTableModel::CommandLineColumn).contains(m_filter, Qt::CaseInsensitive)
           || value(ProcessTableModel::UserColumn).contains(m_filter, Qt::CaseInsensitive);
}

bool ProcessFilterProxy::lessThan(const QModelIndex& left, const QModelIndex& right) const
{
    const QVariant leftValue = left.data(ProcessTableModel::SortValueRole);
    const QVariant rightValue = right.data(ProcessTableModel::SortValueRole);

    if (leftValue.typeId() == QMetaType::QString || rightValue.typeId() == QMetaType::QString)
        return QString::localeAwareCompare(leftValue.toString(), rightValue.toString()) < 0;

    const double leftNumber = leftValue.toDouble();
    const double rightNumber = rightValue.toDouble();
    if (leftNumber == rightNumber)
        return left.row() < right.row();
    return leftNumber < rightNumber;
}

} // namespace Sn
