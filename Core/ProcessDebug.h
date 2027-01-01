#pragma once

#include <QString>
#include <QVector>

namespace Sn {

// 句柄表条目（NtQuerySystemInformation SystemExtendedHandleInformation）
struct HandleEntry {
    quint32 pid = 0;
    quint32 processId = 0;   // 句柄表所属进程
    quint64 handleValue = 0;
    quint32 grantedAccess = 0;
    QString typeName;
    QString objectName;
    bool objectNameDenied = false;
};

// 线程条目（Toolhelp32）
struct ThreadEntry {
    quint32 tid = 0;
    quint32 ownerPid = 0;
    qint32 basePriority = 0;
    qint32 priority = 0;
    QString state;          // 运行 / 等待 / 挂起 …（按内核 KTHREAD 状态推断）
    QString startAddress;
    bool viaKernel = false;
};

// 调试事件（来自真实 DebugActiveProcess 会话）
struct DebugEventEntry {
    QString type;           // CREATE_PROCESS / LOAD_DLL / CREATE_THREAD / EXIT_PROCESS …
    quint32 pid = 0;
    quint32 tid = 0;
    QString detail;
    qint64 epochMs = 0;
};

// 枚举全系统句柄；pidFilter 为 0 时枚举所有进程，最多返回 limit 条
QVector<HandleEntry> enumerateHandles(quint32 pidFilter, int limit, QString* error);

// 枚举指定进程的线程
QVector<ThreadEntry> enumerateThreads(quint32 pid, QString* error);

// 真正的调试附加：附加 → 收集一段时间的调试事件 → 分离（目标进程继续运行）
QVector<DebugEventEntry> probeDebugEvents(quint32 pid, int milliseconds, QString* error);

// 挂起 / 恢复整个进程（NtSuspendProcess / NtResumeProcess，需要 SeDebugPrivilege）
bool suspendProcess(quint32 pid, QString* error);
bool resumeProcess(quint32 pid, QString* error);

// 查询某个进程是否处于挂起状态（用线程起始地址 + 状态做粗略判断）
QString describeProcessThreadState(quint32 pid);

} // namespace Sn
