// ProcessGroupModel 的纯数据层自检：不需要窗口系统，直接构造样本喂进模型。
// 覆盖：分桶、分组行标题/数量、默认折叠、indexForPid、分类迁移后重新分桶、排序与过滤转发。
#include <QCoreApplication>
#include <cstdio>
#include <iostream>

#include "Core/Types.h"
#include "UI/ProcessFilterProxy.h"
#include "UI/ProcessGroupModel.h"
#include "UI/ProcessTableModel.h"

namespace {

int g_failures = 0;

void check(bool condition, const QString& what)
{
    if (condition) {
        std::cout << "  ok    " << what.toStdString() << std::endl;
    } else {
        std::cout << "  FAIL  " << what.toStdString() << std::endl;
        ++g_failures;
    }
}

int cat(Sn::ProcessCategory category)
{
    return static_cast<int>(category);
}

// 按 classifyProcess 的口径构造样本：系统看名字，挂起看线程状态，活跃看前台，后台看是否有窗口
Sn::ProcessSample systemSample(quint32 pid, const QString& name)
{
    Sn::ProcessSample sample;
    sample.pid = pid;
    sample.name = name;
    return sample;
}

Sn::ProcessSample activeSample(quint32 pid, const QString& name)
{
    Sn::ProcessSample sample = systemSample(pid, name);
    sample.hasVisibleWindow = true;
    sample.isForeground = true;
    return sample;
}

Sn::ProcessSample backgroundSample(quint32 pid, const QString& name)
{
    Sn::ProcessSample sample = systemSample(pid, name);
    sample.hasVisibleWindow = true;
    return sample;
}

Sn::ProcessSample suspendedSample(quint32 pid, const QString& name)
{
    Sn::ProcessSample sample = systemSample(pid, name);
    sample.suspended = true;
    sample.threadStateKnown = true;
    return sample;
}

QString groupTitle(const Sn::ProcessGroupModel& groups, int row)
{
    return groups.data(groups.index(row, 0), Qt::DisplayRole).toString();
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);

    Sn::ProcessTableModel source;
    Sn::ProcessFilterProxy proxy;
    proxy.setSourceModel(&source);
    Sn::ProcessGroupModel groups(&proxy);

    QVector<Sn::ProcessSample> samples;
    samples << systemSample(4, QStringLiteral("System"))
            << activeSample(100, QStringLiteral("explorer"))
            << backgroundSample(200, QStringLiteral("notepad"))
            << suspendedSample(300, QStringLiteral("suspendedA"))
            << systemSample(400, QStringLiteral("worker"))
            << activeSample(500, QStringLiteral("chrome"));

    source.setSamples(samples);
    groups.rebuild();

    std::cout << "分组行数：" << groups.rowCount() << " 进程行数：" << groups.processRowCount() << std::endl;
    check(groups.rowCount() == 5, QStringLiteral("五个分类各一行"));
    check(groups.processRowCount() == samples.size(), QStringLiteral("进程行数与样本数一致"));

    // 分类顺序：活跃 -> 后台 -> 运行 -> 挂起 -> 系统
    QStringList order;
    for (int row = 0; row < groups.rowCount(); ++row)
        order << groupTitle(groups, row);
    std::cout << "分组标题：" << order.join(QStringLiteral(" / ")).toStdString() << std::endl;
    check(order.size() == 5 && order.at(0).startsWith(QStringLiteral("活跃")), QStringLiteral("第一组是活跃"));
    check(order.size() == 5 && order.at(1).startsWith(QStringLiteral("后台")), QStringLiteral("第二组是后台"));
    check(order.size() == 5 && order.at(2).startsWith(QStringLiteral("运行")), QStringLiteral("第三组是运行"));
    check(order.size() == 5 && order.at(3).startsWith(QStringLiteral("挂起")), QStringLiteral("第四组是挂起"));
    check(order.size() == 5 && order.at(4).startsWith(QStringLiteral("系统")), QStringLiteral("第五组是系统"));

    // 标题带数量，分组行不可选中、PID 角色为 0
    const QModelIndex activeGroup = groups.index(0, 0);
    check(groupTitle(groups, 0).contains(QStringLiteral("2")), QStringLiteral("活跃分组标题带数量 2"));
    check(!(groups.flags(activeGroup) & Qt::ItemIsSelectable), QStringLiteral("分组行不可选中"));
    check(activeGroup.data(Sn::ProcessTableModel::PidRole).toUInt() == 0,
          QStringLiteral("分组行 PID 角色为 0"));
    check(groups.groupCategory(activeGroup) == cat(Sn::ProcessCategory::Active),
          QStringLiteral("分组分类值正确"));
    check(groups.groupCategory(groups.index(0, 0, activeGroup)) == -1,
          QStringLiteral("子行的 groupCategory 为 -1"));

    // 默认折叠：系统、挂起
    check(groups.isCollapsed(cat(Sn::ProcessCategory::System)), QStringLiteral("系统分组默认折叠"));
    check(groups.isCollapsed(cat(Sn::ProcessCategory::Suspended)), QStringLiteral("挂起分组默认折叠"));
    check(!groups.isCollapsed(cat(Sn::ProcessCategory::Active)), QStringLiteral("活跃分组默认展开"));

    // indexForPid
    const QModelIndex chrome = groups.indexForPid(500);
    check(chrome.isValid(), QStringLiteral("能按 PID 找到 chrome"));
    check(chrome.parent().isValid(), QStringLiteral("chrome 是子行"));
    check(groups.data(chrome, Sn::ProcessTableModel::PidRole).toUInt() == 500,
          QStringLiteral("子行 PID 正确"));
    check(!groups.indexForPid(9999).isValid(), QStringLiteral("不存在的 PID 返回无效索引"));

    // 手动折叠/展开
    groups.setCollapsed(cat(Sn::ProcessCategory::Active), true);
    check(groups.isCollapsed(cat(Sn::ProcessCategory::Active)), QStringLiteral("可手动折叠活跃分组"));
    groups.setCollapsed(cat(Sn::ProcessCategory::Active), false);
    check(!groups.isCollapsed(cat(Sn::ProcessCategory::Active)), QStringLiteral("可再展开"));

    // 结构不变时 rebuild 不应打断选中：这里用信号计数验证没有多余的 reset
    int resetCount = 0;
    QObject::connect(&groups, &QAbstractItemModel::modelReset, [&resetCount]() { ++resetCount; });
    groups.rebuild();
    check(resetCount == 0, QStringLiteral("结构未变时不 reset"));

    // 分类迁移：chrome 从前台掉到挂起，活跃数量应降为 1
    QVector<Sn::ProcessSample> changed = samples;
    changed[5].isForeground = false;
    changed[5].hasVisibleWindow = false;
    changed[5].suspended = true;
    changed[5].threadStateKnown = true;
    source.setSamples(changed);
    groups.rebuild();
    check(groups.rowCount() == 5, QStringLiteral("分类迁移后分组行数仍为 5"));
    check(groupTitle(groups, 0).contains(QStringLiteral("1")), QStringLiteral("活跃分组数量降为 1"));
    const QModelIndex moved = groups.indexForPid(500);
    check(moved.isValid()
              && groups.groupCategory(moved.parent()) == cat(Sn::ProcessCategory::Suspended),
          QStringLiteral("chrome 已归到挂起分组"));

    // 排序转发：按 PID 降序，挂起组（500、300）首个子行应是 500
    groups.sort(Sn::ProcessTableModel::PidColumn, Qt::DescendingOrder);
    int suspendedGroupRow = -1;
    for (int row = 0; row < groups.rowCount(); ++row) {
        if (groups.groupCategory(groups.index(row, 0)) == cat(Sn::ProcessCategory::Suspended))
            suspendedGroupRow = row;
    }
    check(suspendedGroupRow >= 0, QStringLiteral("能找到挂起分组行"));
    if (suspendedGroupRow >= 0) {
        const QModelIndex group = groups.index(suspendedGroupRow, 0);
        const QModelIndex first = groups.index(0, Sn::ProcessTableModel::PidColumn, group);
        const QModelIndex second = groups.index(1, Sn::ProcessTableModel::PidColumn, group);
        check(first.isValid() && first.data(Sn::ProcessTableModel::PidRole).toUInt() == 500,
              QStringLiteral("降序排序生效，挂起组首行是 PID 500"));
        check(second.isValid() && second.data(Sn::ProcessTableModel::PidRole).toUInt() == 300,
              QStringLiteral("降序排序生效，挂起组次行是 PID 300"));
    }

    // 过滤转发
    proxy.setFilterText(QStringLiteral("explorer"));
    groups.rebuild();
    check(groups.processRowCount() == 1, QStringLiteral("搜索 explorer 后只剩 1 个进程"));
    proxy.setFilterText(QString());

    if (g_failures == 0)
        std::cout << "结果：分组模型自检全部通过" << std::endl;
    else
        std::cout << "结果：失败 " << g_failures << " 项" << std::endl;
    return g_failures == 0 ? 0 : 1;
}
