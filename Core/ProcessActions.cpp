#include "Core/ProcessActions.h"

#include "Core/KernelLink.h"
#include "Core/Privilege.h"

#include <QCoreApplication>
#include <QHash>
#include <QSet>

#include <windows.h>
#include <tlhelp32.h>

#include <iterator>

namespace Sn {

namespace {

constexpr quint64 kUnixEpochInFileTime = 116444736000000000ULL; // 1601 → 1970
constexpr qint64 kOneSecondInQuad = 10000000LL;                  // 100ns × 10^7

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
        // 这里只放“结束即蓝屏”的镜像。曾经把 dwm.exe 也写死进来，结果是任务管理器能结束它、
        // SudoNative 却报“系统关键进程，拒绝”，被当成工具能力不足；dwm 结束只会让桌面重建，
        // 真会蓝屏的镜像本来就有 IsProcessCritical 标记兜底。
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

// 创建时间原始值（100ns since 1601）；取不到返回 0。
qint64 processStartQuad(HANDLE process)
{
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user))
        return 0;
    ULARGE_INTEGER value{};
    value.LowPart = created.dwLowDateTime;
    value.HighPart = created.dwHighDateTime;
    if (value.QuadPart <= kUnixEpochInFileTime)
        return 0;
    return qint64(value.QuadPart);
}

// 进程创建时间换算成 Unix 秒（与 ProcessSample::startTimeSec 同口径）。
qint64 processStartSeconds(HANDLE process)
{
    const qint64 quad = processStartQuad(process);
    if (quad <= 0)
        return 0;
    return (quad - qint64(kUnixEpochInFileTime)) / 10000000LL;
}

QString processImagePath(HANDLE process)
{
    wchar_t buffer[MAX_PATH * 4] = {};
    DWORD size = DWORD(std::size(buffer));
    if (!QueryFullProcessImageNameW(process, 0, buffer, &size))
        return QString();
    return QString::fromWCharArray(buffer, int(size));
}

// PPL 判定：PS_PROTECTION 低 3 位是保护类型（0=未保护）。
// 未保护进程可能返回 0xFFFFFFFE/0xFFFFFFFF 哨兵值，不能只看 “!= 0”。
bool processIsProtected(HANDLE process)
{
    PROCESS_PROTECTION_LEVEL_INFORMATION protection{};
    if (!GetProcessInformation(process, ProcessProtectionLevelInfo, &protection, sizeof(protection)))
        return false;
    const DWORD level = protection.ProtectionLevel;
    const bool sentinel = (level == 0xFFFFFFFFu || level == 0xFFFFFFFEu);
    return !sentinel && (level & 0x7u) != 0;
}

QString shortName(const QString& path)
{
    if (path.isEmpty())
        return QString();
    return path.section(QLatin1Char('\\'), -1);
}

ActionResult blockedResult(const QString& message)
{
    ActionResult result;
    result.status = TerminateStatus::Blocked;
    result.errorCode = ERROR_ACCESS_DENIED;
    result.channel = QStringLiteral("准入规则");
    result.message = message;
    return result;
}

// 任务管理器能结束 SYSTEM 进程的前提是“已提权 + SeDebugPrivilege 已启用”。
// 这里做同样的准备：只尝试启用已有特权，不提权、不伪造身份；令牌里没有就继续，
// 由 OpenProcess 如实报“拒绝访问”，再由上层决定是否升级到 Ring 0。
void ensureDebugPrivilegeOnce()
{
    static const bool attempted = [] {
        QString error;
        enableDebugPrivilege(&error); // 失败不阻断：调用方按真实错误码分类
        return true;
    }();
    Q_UNUSED(attempted);
}

} // namespace

QString terminateStatusText(TerminateStatus status)
{
    switch (status) {
    case TerminateStatus::Terminated:
        return QStringLiteral("已终止");
    case TerminateStatus::AlreadyExited:
        return QStringLiteral("已退出（跳过）");
    case TerminateStatus::PidReused:
        return QStringLiteral("PID 已复用（取消）");
    case TerminateStatus::AccessDenied:
        return QStringLiteral("拒绝访问 / 保护锁定");
    case TerminateStatus::Blocked:
        return QStringLiteral("准入拒绝");
    case TerminateStatus::Failed:
        return QStringLiteral("失败");
    }
    return QStringLiteral("失败");
}

bool terminateStatusIsFailure(TerminateStatus status)
{
    return status == TerminateStatus::Failed;
}

QString ProcessIdentity::instanceId() const
{
    if (pid == 0)
        return QString();
    return QStringLiteral("%1-%2").arg(pid).arg(createTimeQuad > 0
                                                 ? QString::number(createTimeQuad)
                                                 : QStringLiteral("unknown"));
}

bool ProcessIdentity::sameProcess(const ProcessIdentity& other) const
{
    if (pid == 0 || pid != other.pid)
        return false;
    // 两边都有创建时间：以创建时间为准（同一个进程的创建时间不会变）
    if (createTimeQuad > 0 && other.createTimeQuad > 0)
        return qAbs(createTimeQuad - other.createTimeQuad) <= kOneSecondInQuad;
    // 有一边取不到创建时间：退化为映像名比较，名字也对不上就一定不是同一个进程
    if (!imageName.isEmpty() && !other.imageName.isEmpty())
        return imageName.compare(other.imageName, Qt::CaseInsensitive) == 0;
    return true;
}

ProcessIdentity identityOf(const ProcessSample& sample)
{
    ProcessIdentity identity;
    identity.pid = sample.pid;
    identity.createTimeQuad = sample.startTimeQuad;
    identity.imageName = sample.name.isEmpty() ? shortName(sample.path) : sample.name;
    identity.imagePath = sample.path;
    return identity;
}

ProcessIdentity queryProcessIdentity(quint32 pid)
{
    ProcessIdentity identity;
    if (pid == 0)
        return identity;
    identity.pid = pid;

    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) {
        // 取不到就留空：调用方必须如实显示“拒绝访问”，不能编造创建时间
        return identity;
    }
    identity.createTimeQuad = processStartQuad(process);
    identity.imagePath = processImagePath(process);
    identity.imageName = shortName(identity.imagePath);
    CloseHandle(process);
    return identity;
}

QVector<ProcessSample> sampleProcessTreeNow(quint32 rootPid)
{
    QVector<ProcessSample> result;
    if (rootPid == 0)
        return result;

    struct Entry {
        quint32 pid = 0;
        quint32 ppid = 0;
        QString name;
    };
    QHash<quint32, Entry> entries;
    QHash<quint32, QVector<quint32>> children;

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return result;

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            Entry item;
            item.pid = quint32(entry.th32ProcessID);
            item.ppid = quint32(entry.th32ParentProcessID);
            item.name = QString::fromWCharArray(entry.szExeFile);
            if (item.pid == 0)
                continue;
            entries.insert(item.pid, item);
            children[item.ppid].append(item.pid);
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);

    if (!entries.contains(rootPid))
        return result;

    // 广度优先收集根 + 全部后代（只按快照里的父子关系，不猜）
    QVector<quint32> tree;
    QSet<quint32> seen;
    QVector<quint32> queue{rootPid};
    seen.insert(rootPid);
    while (!queue.isEmpty()) {
        const quint32 pid = queue.takeFirst();
        tree.append(pid);
        const auto it = children.constFind(pid);
        if (it == children.constEnd())
            continue;
        for (quint32 child : it.value()) {
            if (seen.contains(child))
                continue;
            seen.insert(child);
            queue.append(child);
        }
    }

    for (quint32 pid : tree) {
        ProcessSample sample;
        const Entry item = entries.value(pid);
        sample.pid = pid;
        sample.ppid = item.ppid;
        sample.name = item.name;

        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) {
            sample.accessDenied = true;
            result.append(sample);
            continue;
        }
        sample.startTimeQuad = processStartQuad(process);
        sample.startTimeSec = sample.startTimeQuad > 0
                                  ? (sample.startTimeQuad - qint64(kUnixEpochInFileTime)) / 10000000LL
                                  : 0;
        sample.path = processImagePath(process);
        if (sample.name.isEmpty())
            sample.name = shortName(sample.path);
        sample.isProtected = processIsProtected(process);
        CloseHandle(process);
        result.append(sample);
    }
    return result;
}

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

ActionResult terminateIdentity(const ProcessIdentity& identity, quint32 selfPid)
{
    ActionResult result;
    result.channel = QStringLiteral("用户态");
    const quint32 pid = identity.pid;
    const quint32 self = selfPid != 0 ? selfPid : quint32(GetCurrentProcessId());

    ensureDebugPrivilegeOnce();

    if (pid == 0 || pid == 4)
        return blockedResult(QStringLiteral("PID %1 不可结束。").arg(pid));
    if (pid == self)
        return blockedResult(QStringLiteral("拒绝结束自身：目标 PID 就是 SudoNative。"));

    // 一次打开、一次校验、用同一个 HANDLE 终止：
    // 绝不“先查 PID 再按 PID 重新打开”，否则校验和终止之间目标可能被换掉（TOCTOU）。
    HANDLE process =
        OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
    if (!process) {
        const DWORD error = GetLastError();
        result.errorCode = error;
        if (error == ERROR_INVALID_PARAMETER) {
            // PID 已经不存在：目标本就退出了，这不是失败
            result.status = TerminateStatus::AlreadyExited;
            result.message = QStringLiteral("目标进程已退出（PID %1 已不存在），跳过。").arg(pid);
        } else if (error == ERROR_ACCESS_DENIED) {
            result.status = TerminateStatus::AccessDenied;
            result.message = QStringLiteral("拒绝访问：PID %1 需要更高权限或受系统保护，未执行。").arg(pid);
        } else {
            result.status = TerminateStatus::Failed;
            result.message = QStringLiteral("OpenProcess 失败：%1").arg(win32ErrorText(error));
        }
        return result;
    }

    result.createTimeQuad = processStartQuad(process);

    // 句柄已经 signaled：进程在我们打开它之前就退出了
    if (WaitForSingleObject(process, 0) == WAIT_OBJECT_0) {
        result.status = TerminateStatus::AlreadyExited;
        result.message = QStringLiteral("目标进程已退出，跳过。");
        CloseHandle(process);
        return result;
    }

    // 校验一：映像不能是自己（防止 PID 复用 / 复制路径把自己杀掉）
    const QString ownImage = selfImagePath();
    const QString targetImage = processImagePath(process);
    if (!ownImage.isEmpty() && !targetImage.isEmpty()
        && targetImage.compare(ownImage, Qt::CaseInsensitive) == 0) {
        CloseHandle(process);
        return blockedResult(QStringLiteral("拒绝结束自身映像：%1").arg(targetImage));
    }

    // 校验二：创建时间必须与界面里看到的一致，否则说明目标已退出、PID 已被复用。
    // 这种情况下 TerminateProcess 照样会“成功”，但杀的是别的进程 —— 必须取消。
    if (identity.createTimeQuad > 0 && result.createTimeQuad > 0
        && qAbs(result.createTimeQuad - identity.createTimeQuad) > kOneSecondInQuad) {
        result.status = TerminateStatus::PidReused;
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.message = QStringLiteral("PID 已复用：界面里的目标已退出，%1 现在属于 %2（创建时间不同），已取消。")
                             .arg(pid)
                             .arg(targetImage.isEmpty() ? QStringLiteral("其它进程") : targetImage);
        CloseHandle(process);
        return result;
    }
    // 校验三：映像名 / 路径也要对得上
    const QString fileName = shortName(targetImage);
    const QString expectedName =
        identity.imageName.isEmpty() ? shortName(identity.imagePath) : identity.imageName;
    if (!expectedName.isEmpty() && !fileName.isEmpty()
        && fileName.compare(expectedName, Qt::CaseInsensitive) != 0) {
        result.status = TerminateStatus::PidReused;
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.message = QStringLiteral("PID 已复用：界面里是 %1，PID %2 现在是 %3，已取消。")
                             .arg(expectedName)
                             .arg(pid)
                             .arg(fileName);
        CloseHandle(process);
        return result;
    }
    if (!identity.imagePath.isEmpty() && !targetImage.isEmpty()
        && targetImage.compare(identity.imagePath, Qt::CaseInsensitive) != 0
        && fileName.compare(shortName(identity.imagePath), Qt::CaseInsensitive) != 0) {
        result.status = TerminateStatus::PidReused;
        result.errorCode = ERROR_INVALID_PARAMETER;
        result.message = QStringLiteral("PID 已复用：界面里的路径是 %1，PID %2 现在是 %3，已取消。")
                             .arg(identity.imagePath)
                             .arg(pid)
                             .arg(targetImage);
        CloseHandle(process);
        return result;
    }

    if (!TerminateProcess(process, 1)) {
        const DWORD error = GetLastError();
        result.errorCode = error;
        result.status = error == ERROR_ACCESS_DENIED ? TerminateStatus::AccessDenied
                                                     : TerminateStatus::Failed;
        result.message = QStringLiteral("TerminateProcess 失败：%1").arg(win32ErrorText(error));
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
        result.status = TerminateStatus::Terminated;
        result.exitCode = exitCode;
        result.message = QStringLiteral("已终止（退出码 %1）。").arg(exitCode);
    } else if (waited == WAIT_TIMEOUT) {
        result.errorCode = ERROR_TIMEOUT;
        result.status = TerminateStatus::Failed;
        result.message = QStringLiteral(
            "结束请求已发出，但进程 5 秒内仍在运行（可能卡在内核态或受保护），未确认成功。");
    } else {
        result.errorCode = GetLastError();
        result.status = TerminateStatus::Failed;
        result.message = QStringLiteral("等待进程退出失败：%1").arg(win32ErrorText(result.errorCode));
    }
    CloseHandle(process);
    return result;
}

ActionResult terminateWithFallback(const ProcessIdentity& identity, quint32 selfPid, bool kernelAllowed)
{
    ActionResult result = terminateIdentity(identity, selfPid);

    const bool denied = result.status == TerminateStatus::AccessDenied
                        || (!result.ok && result.errorCode == ERROR_ACCESS_DENIED);
    if (!denied)
        return result;

    if (!kernelAllowed) {
        result.message += QStringLiteral(
            "\n\n内核通道不可用（内核组件未加载或策略未开放），本次只用用户态尝试。"
            "要让这类目标可结束，需要部署并启动 SudoNativeCore，或提升自身权限后重启。");
        return result;
    }

    // 升级到 Ring 0：仍然先认人。非提权时可能读不到创建时间，就从内核枚举视图里取。
    ProcessIdentity target = identity;
    if (target.createTimeQuad <= 0 || target.imageName.isEmpty()) {
        qint64 kernelCreateTime = 0;
        QString kernelName;
        if (kernelProcessIdentity(target.pid, &kernelCreateTime, &kernelName)) {
            if (target.createTimeQuad <= 0)
                target.createTimeQuad = kernelCreateTime;
            if (target.imageName.isEmpty())
                target.imageName = kernelName;
        }
    }
    if (target.createTimeQuad <= 0) {
        result.message += QStringLiteral(
            "\n\n内核通道也未动手：拿不到 PID %1 的创建时间，无法核对身份，"
            "按红线绝不裸按 PID 终止。")
                             .arg(target.pid);
        return result;
    }

    KernelTerminateTarget request;
    request.pid = target.pid;
    request.createTimeQuad = target.createTimeQuad;
    request.imageName = target.imageName;

    const KernelAction action = kernelTerminateProcess(request);

    result.channel = QStringLiteral("用户态 → 内核 Ring 0");
    result.ntstatus = action.ntstatus;
    result.errorCode = action.win32Error;
    result.createTimeQuad = target.createTimeQuad;
    result.message = QStringLiteral("用户态：%1\n内核通道：%2").arg(result.message, action.message);

    if (action.ok) {
        result.ok = true;
        result.status = TerminateStatus::Terminated;
        return result;
    }
    if ((action.verifyFlags & 0x4u) != 0 || action.win32Error == ERROR_INVALID_PARAMETER) {
        result.status = TerminateStatus::PidReused;
        return result;
    }
    if (action.win32Error == ERROR_ACCESS_DENIED) {
        result.status = TerminateStatus::AccessDenied;
        return result;
    }
    if (action.win32Error == ERROR_TIMEOUT) {
        result.ok = false;
        result.status = TerminateStatus::Failed;
        return result;
    }
    result.status = TerminateStatus::Failed;
    return result;
}

ActionResult terminateProcessChecked(const TerminateRequest& request)
{
    ProcessIdentity identity;
    identity.pid = request.pid;
    identity.createTimeQuad = request.expectedStartQuad;
    if (identity.createTimeQuad == 0 && request.expectedStartSec > 0) {
        // 旧调用只给了 Unix 秒：换算成 100ns 口径（比较时按 ±1 秒容差）
        identity.createTimeQuad = request.expectedStartSec * kOneSecondInQuad
                                  + qint64(kUnixEpochInFileTime);
    }
    identity.imageName = request.expectedName;
    identity.imagePath = request.expectedPath;
    return terminateIdentity(identity);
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

int TerminateTreeReport::count(TerminateStatus status) const
{
    int total = 0;
    for (const TerminateNodeResult& node : nodes) {
        if (node.result.status == status)
            ++total;
    }
    return total;
}

QString TerminateTreeReport::summary() const
{
    QStringList parts;
    parts << QStringLiteral("已终止 %1").arg(terminated());
    if (alreadyExited() > 0)
        parts << QStringLiteral("已退出（跳过） %1").arg(alreadyExited());
    if (pidReused() > 0)
        parts << QStringLiteral("PID 已复用（取消） %1").arg(pidReused());
    if (accessDenied() > 0)
        parts << QStringLiteral("拒绝访问 %1").arg(accessDenied());
    if (blocked() > 0)
        parts << QStringLiteral("准入拒绝 %1").arg(blocked());
    if (failed() > 0)
        parts << QStringLiteral("真正失败 %1").arg(failed());
    return parts.join(QStringLiteral(" · "));
}

TerminateTreeReport terminateTreeChecked(const ProcessIdentity& root, quint32 selfPid)
{
    TerminateTreeReport report;
    report.root = root;
    if (root.pid == 0)
        return report;

    // 执行前重采样整棵树：模型里那份样本可能已经过期（目标树在刷新间隔里退出/换 PID）
    const QVector<ProcessSample> fresh = sampleProcessTreeNow(root.pid);
    if (fresh.isEmpty()) {
        TerminateNodeResult node;
        node.identity = root;
        node.result.status = TerminateStatus::AlreadyExited;
        node.result.message = QStringLiteral("原进程已退出：重采样时 PID %1 已不存在，跳过。")
                                  .arg(root.pid);
        report.nodes.append(node);
        return report;
    }

    QHash<quint32, ProcessSample> byPid;
    for (const ProcessSample& sample : fresh)
        byPid.insert(sample.pid, sample);

    // 重新确认根节点身份：PID 相同但创建时间/名字变了 → 说明原进程已退出、PID 被复用
    const ProcessSample rootSample = byPid.value(root.pid);
    const ProcessIdentity rootNow = identityOf(rootSample);
    report.root = rootNow;
    const bool rootIdentityUnknown = root.createTimeQuad <= 0 && root.imageName.isEmpty();
    if (!rootIdentityUnknown && !rootNow.sameProcess(root)) {
        TerminateNodeResult node;
        node.identity = rootNow;
        node.result.status = TerminateStatus::PidReused;
        node.result.message =
            QStringLiteral("PID 已复用：界面里的 %1（%2）已退出，PID %3 现在是 %4，未执行任何结束操作。")
                .arg(root.imageName.isEmpty() ? QStringLiteral("目标") : root.imageName)
                .arg(root.instanceId())
                .arg(root.pid)
                .arg(rootNow.imageName);
        report.nodes.append(node);
        return report;
    }

    const QVector<quint32> order = buildKillOrder(fresh, root.pid);
    for (quint32 pid : order) {
        const ProcessSample sample = byPid.value(pid);
        TerminateNodeResult node;
        node.identity = identityOf(sample);

        // 已死节点（重采样里没有）直接剔除并标“已退出（跳过）”
        if (!byPid.contains(pid)) {
            node.result.status = TerminateStatus::AlreadyExited;
            node.result.message = QStringLiteral("已退出（跳过）。");
            report.nodes.append(node);
            continue;
        }

        const QString reason = protectionReason(sample, selfPid != 0 ? selfPid
                                                                    : quint32(GetCurrentProcessId()));
        if (!reason.isEmpty()) {
            node.result.status = TerminateStatus::Blocked;
            node.result.message = reason;
            report.nodes.append(node);
            continue;
        }
        if (sample.accessDenied && sample.startTimeQuad <= 0) {
            // 句柄打不开：仍然尝试一次（可能只是权限受限），由 terminateIdentity 如实报结果
            node.result = terminateIdentity(node.identity, selfPid);
            report.nodes.append(node);
            continue;
        }
        node.result = terminateIdentity(node.identity, selfPid);
        report.nodes.append(node);
    }
    return report;
}

} // namespace Sn
