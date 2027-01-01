#include "UI/ProcessGroupModel.h"

#include <QBrush>
#include <QColor>
#include <QFont>
#include <QHash>

#include "Core/Types.h"
#include "UI/ProcessFilterProxy.h"
#include "UI/ProcessTableModel.h"
#include "UI/Theme.h"

namespace Sn {

namespace {

// QModelIndex::internalId 编码：低 16 位是行号，高位区分为分组行(0x10000)与子行(0x20000)
constexpr quintptr kGroupFlag = 0x10000;
constexpr quintptr kChildFlag = 0x20000;

} // namespace

ProcessGroupModel::ProcessGroupModel(ProcessFilterProxy* source, QObject* parent)
    : QAbstractItemModel(parent)
    , m_source(source)
{
    // 默认把“系统进程”和“挂起进程”折叠起来，页面一打开就是清爽的活跃视图
    m_collapsed.insert(static_cast<int>(ProcessCategory::System));
    m_collapsed.insert(static_cast<int>(ProcessCategory::Suspended));

    // 把源模型的增量信号接过来，避免每秒重建整棵树（保住选中行与展开状态）
    if (m_source) {
        connect(m_source, &QAbstractItemModel::dataChanged, this, &ProcessGroupModel::sourceDataChanged);
        connect(m_source, &QAbstractItemModel::rowsInserted, this, [this](const QModelIndex&, int, int) { rebuild(); });
        connect(m_source, &QAbstractItemModel::rowsRemoved, this, [this](const QModelIndex&, int, int) { rebuild(); });
        connect(m_source, &QAbstractItemModel::modelReset, this, [this]() { rebuild(); });
        connect(m_source, &QAbstractItemModel::layoutChanged, this, [this]() { rebuild(); });
    }
}

bool ProcessGroupModel::locate(int sourceRow, int* groupRow, int* childRow) const
{
    for (int g = 0; g < m_groups.size(); ++g) {
        const QVector<int>& rows = m_groups.at(g).sourceRows;
        for (int c = 0; c < rows.size(); ++c) {
            if (rows.at(c) == sourceRow) {
                if (groupRow)
                    *groupRow = g;
                if (childRow)
                    *childRow = c;
                return true;
            }
        }
    }
    return false;
}

void ProcessGroupModel::sourceDataChanged(const QModelIndex& topLeft, const QModelIndex& bottomRight,
                                          const QVector<int>& roles)
{
    if (!topLeft.isValid() || !bottomRight.isValid())
        return;
    int groupRow = -1;
    int childRow = -1;
    if (!locate(topLeft.row(), &groupRow, &childRow))
        return;  // 行号变了，交给 rowsInserted/Removed 去重建

    const int childEnd = childRow + (bottomRight.row() - topLeft.row());
    const int lastChild = qMin(childEnd, m_groups.at(groupRow).sourceRows.size() - 1);
    emit dataChanged(createIndex(childRow, topLeft.column(), kChildFlag | static_cast<quintptr>(groupRow)),
                     createIndex(lastChild, bottomRight.column(), kChildFlag | static_cast<quintptr>(groupRow)),
                     roles);
}

void ProcessGroupModel::rebuild()
{
    // 先算出新分桶，和现有结构一致时直接返回：不 reset，选中行与展开状态都不会丢
    QVector<Group> groups;
    int processRows = 0;

    if (m_source) {
        // 分类顺序：活跃 -> 后台 -> 运行 -> 挂起 -> 系统
        const QVector<int> order = {
            static_cast<int>(ProcessCategory::Active),
            static_cast<int>(ProcessCategory::Background),
            static_cast<int>(ProcessCategory::Running),
            static_cast<int>(ProcessCategory::Suspended),
            static_cast<int>(ProcessCategory::System),
        };

        QHash<int, QVector<int>> buckets;
        const int rows = m_source->rowCount();
        for (int row = 0; row < rows; ++row) {
            const QModelIndex categoryIndex = m_source->index(row, ProcessTableModel::CategoryColumn);
            const int category = categoryIndex.data(ProcessTableModel::SortValueRole).toInt();
            buckets[category].push_back(row);
        }

        for (int category : order) {
            const QVector<int> rowsInGroup = buckets.value(category);
            if (rowsInGroup.isEmpty())
                continue;
            Group group;
            group.category = category;
            group.title = processCategoryText(static_cast<ProcessCategory>(category));
            group.sourceRows = rowsInGroup;
            groups.push_back(group);
            processRows += rowsInGroup.size();
        }
    }

    if (groups.size() == m_groups.size() && processRows == m_processRows) {
        bool same = true;
        for (int i = 0; i < groups.size() && same; ++i) {
            same = groups.at(i).category == m_groups.at(i).category
                   && groups.at(i).sourceRows == m_groups.at(i).sourceRows;
        }
        if (same)
            return;
    }

    beginResetModel();
    m_groups = groups;
    m_processRows = processRows;
    endResetModel();
    emit rebuilt();
}

QModelIndex ProcessGroupModel::index(int row, int column, const QModelIndex& parent) const
{
    if (row < 0 || column < 0 || column >= columnCount())
        return QModelIndex();

    if (!parent.isValid()) {
        if (row >= m_groups.size())
            return QModelIndex();
        return createIndex(row, column, kGroupFlag);
    }

    if (parent.internalId() != kGroupFlag)
        return QModelIndex();
    const int groupRow = parent.row();
    if (groupRow < 0 || groupRow >= m_groups.size())
        return QModelIndex();
    if (row >= m_groups.at(groupRow).sourceRows.size())
        return QModelIndex();
    return createIndex(row, column, kChildFlag | static_cast<quintptr>(groupRow));
}

QModelIndex ProcessGroupModel::parent(const QModelIndex& child) const
{
    if (!child.isValid())
        return QModelIndex();
    const quintptr id = child.internalId();
    if (id == kGroupFlag)
        return QModelIndex();  // 分组行本身就是顶层
    const int groupRow = static_cast<int>(id & ~kChildFlag);
    if (groupRow < 0 || groupRow >= m_groups.size())
        return QModelIndex();
    return createIndex(groupRow, 0, kGroupFlag);
}

int ProcessGroupModel::rowCount(const QModelIndex& parent) const
{
    if (!parent.isValid())
        return m_groups.size();
    if (parent.internalId() != kGroupFlag)
        return 0;
    const int groupRow = parent.row();
    if (groupRow < 0 || groupRow >= m_groups.size())
        return 0;
    return m_groups.at(groupRow).sourceRows.size();
}

int ProcessGroupModel::columnCount(const QModelIndex& parent) const
{
    Q_UNUSED(parent);
    return m_source ? m_source->columnCount() : ProcessTableModel::ColumnCount;
}

int ProcessGroupModel::groupCategory(const QModelIndex& index) const
{
    if (!index.isValid() || index.internalId() != kGroupFlag)
        return -1;
    if (index.row() < 0 || index.row() >= m_groups.size())
        return -1;
    return m_groups.at(index.row()).category;
}

QVariant ProcessGroupModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid())
        return QVariant();

    // 分组行：只在第 0 列显示“名称（数量）”，其余列留空
    if (index.internalId() == kGroupFlag) {
        const int groupRow = index.row();
        if (groupRow < 0 || groupRow >= m_groups.size())
            return QVariant();
        const Group& group = m_groups.at(groupRow);

        switch (role) {
        case Qt::DisplayRole:
            return index.column() == 0
                       ? QStringLiteral("%1 · %2 个").arg(group.title).arg(group.sourceRows.size())
                       : QString();
        case Qt::ToolTipRole:
            return index.column() == 0
                       ? QStringLiteral("点击左侧箭头展开/折叠“%1”，共 %2 个进程")
                             .arg(group.title)
                             .arg(group.sourceRows.size())
                       : QString();
        case Qt::FontRole: {
            QFont font = Theme::applicationFont();
            font.setBold(true);
            return font;
        }
        case Qt::ForegroundRole:
            return QBrush(Theme::isDarkMode() ? QColor(0x93, 0xC5, 0xFD) : QColor(0x1D, 0x4E, 0xD8));
        case Qt::BackgroundRole:
            return QBrush(Theme::isDarkMode() ? QColor(0x1E, 0x29, 0x3B) : QColor(0xEF, 0xF4, 0xFF));
        case ProcessTableModel::SortValueRole:
            return group.category;
        case ProcessTableModel::PidRole:
            return 0;
        default:
            return QVariant();
        }
    }

    // 进程行：转发给过滤代理
    const int groupRow = static_cast<int>(index.internalId() & ~kChildFlag);
    if (groupRow < 0 || groupRow >= m_groups.size())
        return QVariant();
    const Group& group = m_groups.at(groupRow);
    if (index.row() < 0 || index.row() >= group.sourceRows.size())
        return QVariant();
    return m_source->index(group.sourceRows.at(index.row()), index.column()).data(role);
}

QVariant ProcessGroupModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (!m_source)
        return QVariant();
    return m_source->headerData(section, orientation, role);
}

Qt::ItemFlags ProcessGroupModel::flags(const QModelIndex& index) const
{
    if (!index.isValid())
        return Qt::NoItemFlags;

    if (index.internalId() == kGroupFlag)
        return Qt::ItemIsEnabled;  // 分组行不可选中，避免被当成进程

    const int groupRow = static_cast<int>(index.internalId() & ~kChildFlag);
    if (groupRow < 0 || groupRow >= m_groups.size())
        return Qt::NoItemFlags;
    const Group& group = m_groups.at(groupRow);
    if (index.row() < 0 || index.row() >= group.sourceRows.size())
        return Qt::NoItemFlags;
    return m_source->index(group.sourceRows.at(index.row()), index.column()).flags();
}

void ProcessGroupModel::sort(int column, Qt::SortOrder order)
{
    if (!m_source)
        return;
    m_source->sort(column, order);  // 排序交给过滤代理，分组内顺序跟着变
    rebuild();
}

void ProcessGroupModel::setCollapsed(int category, bool collapsed)
{
    if (collapsed)
        m_collapsed.insert(category);
    else
        m_collapsed.remove(category);
}

QModelIndex ProcessGroupModel::indexForPid(quint32 pid) const
{
    if (!m_source || pid == 0)
        return QModelIndex();

    for (int groupRow = 0; groupRow < m_groups.size(); ++groupRow) {
        const Group& group = m_groups.at(groupRow);
        for (int childRow = 0; childRow < group.sourceRows.size(); ++childRow) {
            const int sourceRow = group.sourceRows.at(childRow);
            if (m_source->index(sourceRow, ProcessTableModel::PidColumn)
                    .data(ProcessTableModel::PidRole)
                    .toUInt()
                == pid) {
                return createIndex(childRow, ProcessTableModel::PidColumn, kChildFlag | static_cast<quintptr>(groupRow));
            }
        }
    }
    return QModelIndex();
}

} // namespace Sn
