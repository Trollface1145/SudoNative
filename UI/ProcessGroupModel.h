#pragma once

#include <QAbstractItemModel>
#include <QSet>
#include <QVector>

namespace Sn {

class ProcessFilterProxy;

// 进程页的两层树：父行是分类（活跃 / 挂起 / 后台 / 运行 / 系统），子行是进程。
// 只做“分组 + 转发”，过滤与排序仍由 ProcessFilterProxy 负责，所以数据链条不变。
class ProcessGroupModel : public QAbstractItemModel
{
    Q_OBJECT

public:
    explicit ProcessGroupModel(ProcessFilterProxy* source, QObject* parent = nullptr);

    // 重新分桶；折叠状态由外部通过 setCollapsed 维护，视图在 rebuilt 后自行恢复
    void rebuild();

    int processRowCount() const { return m_processRows; }
    QModelIndex indexForPid(quint32 pid) const;

    bool isCollapsed(int category) const { return m_collapsed.contains(category); }
    void setCollapsed(int category, bool collapsed);

    // 分组行的分类值；普通进程行返回 -1
    int groupCategory(const QModelIndex& index) const;

    QModelIndex index(int row, int column, const QModelIndex& parent = QModelIndex()) const override;
    QModelIndex parent(const QModelIndex& child) const override;
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;

signals:
    void rebuilt();

private:
    struct Group {
        int category = 0;
        QString title;
        QVector<int> sourceRows;  // 指向 ProcessFilterProxy 的行号
    };

    void sourceDataChanged(const QModelIndex& topLeft, const QModelIndex& bottomRight,
                           const QVector<int>& roles);
    bool locate(int sourceRow, int* groupRow, int* childRow) const;

    ProcessFilterProxy* m_source = nullptr;
    QVector<Group> m_groups;
    QSet<int> m_collapsed;
    int m_processRows = 0;
};

} // namespace Sn
