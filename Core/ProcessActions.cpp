#include "Core/ProcessActions.h"

#include <QCoreApplication>
#include <QHash>
#include <QSet>

#include <windows.h>

namespace Sn {

namespace {

const QStringList& criticalNameList()
{
    static const QStringList names = {
        QStringLiteral("system"),
        QStringLiteral("registry"),
        QStringLiteral("memory compression"),
        QStringLiteral("secure system"),
        QStringLiteral("smss.exe"),
        QStringLiteral("csrss.exe"),
        QStringLiteral("wininit.exe"),
        QStringLiteral("winlogon.exe"),
        QStringLiteral("services.exe"),
        QStringLiteral("lsass.exe"),
        QStringLiteral("lsaiso.exe"),
    };
    return names;
}

void appendPostOrder(quint32 pid,
                     const QHash<quint32, QVector<quint32>>& children,
                     QSet<quint32>& visited,
                     QVector<quint32>& out)
{
    if (visited.contains(pid))
        return;
    visited.insert(pid);
    const auto it = children.constFind(pid);
    if (it != children.constEnd()) {
        for (quint32 child : it.value())
            appendPostOrder(child, children, visited, out);
    }
    out.append(pid);
}

} // namespace

QString protectionReason(const ProcessSample& sample, quint32 selfPid)
{
    if (sample.pid == 0)
        return QStringLiteral("PID 0（System Idle Process）不可结束。");
    if (sample.pid == 4)
        return QStringLiteral("PID 4（System）是内核会话进程，不可结束。");
    if (sample.pid == selfPid)
        return QStringLiteral("不能结束 SudoNative 自身。");
    if (sample.isProtected)
        return QStringLiteral("目标为受保护进程（PPL），SudoNative 拒绝执行。");

    const QString name = sample.name.toLower();
    if (criticalNameList().contains(name))
        return QStringLiteral("目标为系统关键进程（%1），拒绝结束。").arg(sample.name);
    if (isProcessCritical(sample.pid))
        return QStringLiteral("目标被系统标记为关键进程，结束会导致蓝屏，拒绝。");
    return QString();
}

QString imageDeleteProtectionReason(const ProcessSample& sample, quint32 selfPid, bool kernelAvailable)
{
    if (sample.pid == 0)
        return QStringLiteral("PID 0（System Idle Process）没有主程序文件，不可删除。");
    if (sample.pid == 4)
        return QStringLiteral("PID 4（System）是内核会话进程，不可删除其映像。");
    if (sample.pid == selfPid && !kernelAvailable) {
        return QStringLiteral("SudoNative 正在运行，删除自己的主程序需要内核组件（Ring 0）已加载才放行。\n"
                              "当前内核组件未加载：请先在“稳定性 / 内核组件”里部署并启动 SudoNativeCore，"
                              "或改用“重启后删除”。");
    }
    if (sample.isProtected)
        return QStringLiteral("目标为受保护进程（PPL），其映像由系统保护，拒绝删除。");

    const QString name = sample.name.toLower();
    if (criticalNameList().contains(name))
        return QStringLiteral("目标为系统关键进程（%1），删除其映像会导致系统不可用，拒绝。").arg(sample.name);
    if (sample.pid != selfPid && isProcessCritical(sample.pid))
        return QStringLiteral("目标被系统标记为关键进程，删除其映像会导致蓝屏，拒绝。");
    return QString();
}

bool isProcessCritical(quint32 pid)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return false;
    BOOL critical = FALSE;
    const BOOL ok = IsProcessCritical(process, &critical);
    CloseHandle(process);
    if (!ok)
        return false;
    return critical != FALSE;
}

ActionResult terminateProcess(quint32 pid)
{
    ActionResult result;
    HANDLE process = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    if (!process) {
        result.errorCode = GetLastError();
        result.message = QStringLiteral("OpenProcess(PROCESS_TERMINATE) 失败：%1")
                             .arg(win32ErrorText(result.errorCode));
        return result;
    }

    if (!TerminateProcess(process, 1)) {
        result.errorCode = GetLastError();
        result.message = QStringLiteral("TerminateProcess 失败：%1").arg(win32ErrorText(result.errorCode));
        CloseHandle(process);
        return result;
    }
    CloseHandle(process);
    result.ok = true;
    result.message = QStringLiteral("已发出结束请求。");
    return result;
}

QVector<quint32> buildKillOrder(const QVector<ProcessSample>& all, quint32 rootPid)
{
    QHash<quint32, QVector<quint32>> children;
    for (const ProcessSample& sample : all) {
        if (sample.pid == 0)
            continue;
        children[sample.ppid].append(sample.pid);
    }

    QSet<quint32> visited;
    QVector<quint32> order;
    appendPostOrder(rootPid, children, visited, order);
    return order;
}

} // namespace Sn
