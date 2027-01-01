#include "Core/ProcessActions.h"

#include <QCoreApplication>
#include <QHash>
#include <QSet>

#include <windows.h>

#include <iterator>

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
        // 桌面窗口管理器：结束它会让整个桌面会话重建（全屏黑一下、所有窗口重绘），
        // 观感上等同于“SudoNative 自己退出了”，因此按关键进程拦下。
        QStringLiteral("dwm.exe"),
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

QString selfImagePath()
{
    static const QString cached = [] {
        wchar_t buffer[MAX_PATH * 4] = {};
        const DWORD length = GetModuleFileNameW(nullptr, buffer, DWORD(std::size(buffer)));
        return length ? QString::fromWCharArray(buffer, int(length)) : QString();
    }();
    return cached;
}

// 进程创建时间换算成 Unix 秒（与 ProcessSample::startTimeSec 同口径）。
qint64 processStartSeconds(HANDLE process)
{
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user))
        return 0;
    ULARGE_INTEGER value{};
    value.LowPart = created.dwLowDateTime;
    value.HighPart = created.dwHighDateTime;
    constexpr quint64 kUnixEpochInFileTime = 116444736000000000ULL; // 1601 → 1970
    if (value.QuadPart <= kUnixEpochInFileTime)
        return 0;
    return qint64((value.QuadPart - kUnixEpochInFileTime) / 10000000ULL);
}

QString processImagePath(HANDLE process)
{
    wchar_t buffer[MAX_PATH * 4] = {};
    DWORD size = DWORD(std::size(buffer));
    if (!QueryFullProcessImageNameW(process, 0, buffer, &size))
        return QString();
    return QString::fromWCharArray(buffer, int(size));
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

ActionResult terminateProcessChecked(const TerminateRequest& request)
{
    ActionResult result;
    const quint32 pid = request.pid;

    // 兜底自保护：任何调用路径都不许结束自己（界面里的 self 检查会被过滤/折叠后的
    // 列表绕过，PID 复用也会让“看起来是别人”的 PID 落到自己身上，所以必须在核心层拦）
    if (pid == 0 || pid == 4) {
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.message = QStringLiteral("PID %1 不可结束。").arg(pid);
        return result;
    }
    if (pid == GetCurrentProcessId()) {
        result.errorCode = ERROR_ACCESS_DENIED;
        result.message = QStringLiteral("拒绝结束自身：目标 PID 就是 SudoNative。");
        return result;
    }

    HANDLE process = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!process) {
        result.errorCode = GetLastError();
        result.message = QStringLiteral("OpenProcess 失败：%1").arg(win32ErrorText(result.errorCode));
        return result;
    }

    // 身份校验一：映像不能是自己（防止 PID 复用 / 复制路径把自己杀掉）
    const QString ownImage = selfImagePath();
    const QString targetImage = processImagePath(process);
    if (!ownImage.isEmpty() && !targetImage.isEmpty()
        && targetImage.compare(ownImage, Qt::CaseInsensitive) == 0) {
        result.errorCode = ERROR_ACCESS_DENIED;
        result.message = QStringLiteral("拒绝结束自身映像：%1").arg(targetImage);
        CloseHandle(process);
        return result;
    }

    // 身份校验二：创建时间必须与界面里看到的一致，否则说明目标已退出、PID 已被复用。
    // 这种情况下 TerminateProcess 照样会“成功”，但杀的是别的进程 —— 必须拒绝。
    if (request.expectedStartSec > 0) {
        const qint64 actualStart = processStartSeconds(process);
        if (actualStart > 0 && qAbs(actualStart - request.expectedStartSec) > 1) {
            result.errorCode = ERROR_INVALID_PARAMETER;
            result.message = QStringLiteral("PID 已易主：界面里的目标已退出，%1 现在属于 %2（启动时间不同），已取消。")
                                 .arg(pid)
                                 .arg(targetImage.isEmpty() ? QStringLiteral("其它进程") : targetImage);
            CloseHandle(process);
            return result;
        }
    }
    if (!request.expectedName.isEmpty() && !targetImage.isEmpty()) {
        const QString fileName = targetImage.section(QLatin1Char('\\'), -1);
        if (fileName.compare(request.expectedName, Qt::CaseInsensitive) != 0) {
            result.errorCode = ERROR_INVALID_PARAMETER;
            result.message = QStringLiteral("PID 已易主：界面里是 %1，PID %2 现在是 %3，已取消。")
                                 .arg(request.expectedName)
                                 .arg(pid)
                                 .arg(fileName);
            CloseHandle(process);
            return result;
        }
    }

    if (!TerminateProcess(process, 1)) {
        result.errorCode = GetLastError();
        result.message = QStringLiteral("TerminateProcess 失败：%1").arg(win32ErrorText(result.errorCode));
        CloseHandle(process);
        return result;
    }

    // TerminateProcess 返回 TRUE 只代表“请求已接受”。这里等它真的退出，
    // 避免出现“提示成功但进程窗口还在”的假成功。
    const DWORD waited = WaitForSingleObject(process, 5000);
    if (waited == WAIT_OBJECT_0) {
        DWORD exitCode = 0;
        GetExitCodeProcess(process, &exitCode);
        result.ok = true;
        result.message = QStringLiteral("已结束（退出码 %1）。").arg(exitCode);
    } else if (waited == WAIT_TIMEOUT) {
        result.errorCode = ERROR_TIMEOUT;
        result.message = QStringLiteral("结束请求已发出，但进程 5 秒内仍在运行（可能卡在内核态或受保护），未确认成功。");
    } else {
        result.errorCode = GetLastError();
        result.message = QStringLiteral("等待进程退出失败：%1").arg(win32ErrorText(result.errorCode));
    }
    CloseHandle(process);
    return result;
}

ActionResult terminateProcess(quint32 pid)
{
    TerminateRequest request;
    request.pid = pid;
    return terminateProcessChecked(request);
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
