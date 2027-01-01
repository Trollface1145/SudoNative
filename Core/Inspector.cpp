#include "Core/Inspector.h"

#include <QHash>
#include <QSet>

#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include "Core/Injection.h"
#include "Core/ProcessActions.h"
#include "Core/ProcessIntrospect.h"
#include "Core/ReadOnlyQueries.h"
#include "Core/SignatureCheck.h"
#include "Core/Types.h"

namespace Sn {

namespace {

struct ToolhelpEntry {
    quint32 pid = 0;
    quint32 ppid = 0;
    quint32 threads = 0;
    QString name;
};

QVector<ToolhelpEntry> snapshotProcesses()
{
    QVector<ToolhelpEntry> items;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return items;

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            ToolhelpEntry item;
            item.pid = entry.th32ProcessID;
            item.ppid = entry.th32ParentProcessID;
            item.threads = entry.cntThreads;
            item.name = QString::fromWCharArray(entry.szExeFile);
            items.push_back(item);
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return items;
}

QString protectionText(HANDLE process)
{
    PROCESS_PROTECTION_LEVEL_INFORMATION info{};
    if (!GetProcessInformation(process, ProcessProtectionLevelInfo, &info, sizeof(info)))
        return QStringLiteral("无保护");
    const DWORD level = info.ProtectionLevel;
    if (level == 0 || level == 0xFFFFFFFFu || level == 0xFFFFFFFEu)
        return QStringLiteral("无保护");

    const DWORD type = level & 0x7u;
    if (type == 0)
        return QStringLiteral("无保护");

    static const char* kTypeText[] = { "无", "轻量级", "完全" };
    static const char* kSignerText[] = { "无", "Authenticode", "CodeGen", "反恶意软件",
                                         "LSA", "WinTcb", "WinSystem", "AppContainer" };
    const DWORD signer = (level >> 4) & 0x7u;
    const QString typeText = type < 3 ? QString::fromUtf8(kTypeText[type]) : QString::number(type);
    const QString signerText = signer < 8 ? QString::fromUtf8(kSignerText[signer]) : QString::number(signer);
    return QStringLiteral("PPL-%1（%2）").arg(typeText, signerText);
}

QStringList moduleNames(HANDLE process, int limit, int* total)
{
    QStringList names;
    if (total)
        *total = 0;

    HMODULE modules[512];
    DWORD needed = 0;
    if (!K32EnumProcessModulesEx(process, modules, sizeof(modules), &needed, LIST_MODULES_ALL))
        return names;
    const int count = int(needed / sizeof(HMODULE));
    if (total)
        *total = count;

    wchar_t buffer[MAX_PATH] = {};
    for (int index = 0; index < count && index < limit; ++index) {
        const DWORD length = K32GetModuleBaseNameW(process, modules[index], buffer,
                                                   DWORD(sizeof(buffer) / sizeof(wchar_t)));
        if (length == 0)
            continue;
        names << QString::fromWCharArray(buffer, int(length));
    }
    return names;
}

QString signatureText(const QString& path)
{
    if (path.isEmpty())
        return QStringLiteral("未校验（路径不可读）");
    const SignatureResult result = verifyFileSignature(path);
    if (!result.checked)
        return QStringLiteral("未校验");
    if (!result.hasSignature)
        return QStringLiteral("未签名");
    if (result.valid)
        return result.signer.isEmpty() ? QStringLiteral("已签名") : QStringLiteral("已签名（%1）").arg(result.signer);
    return QStringLiteral("签名无效：%1").arg(result.detail);
}

// 常见安全软件主进程名（只用于给出“只读展示”提示，不做任何对抗）
const QStringList& securityProductNames()
{
    static const QStringList names = {
        QStringLiteral("msmpeng.exe"), QStringLiteral("nissrv.exe"), QStringLiteral("mpcmdrun.exe"),
        QStringLiteral("avp.exe"), QStringLiteral("360tray.exe"), QStringLiteral("zhudongfangyu.exe"),
        QStringLiteral("qqpctray.exe"), QStringLiteral("huorong.exe"), QStringLiteral("hipsdaemon.exe"),
        QStringLiteral("usysdiag.exe"), QStringLiteral("ekrn.exe")
    };
    return names;
}

} // namespace

InspectorReport inspectProcess(quint32 pid)
{
    InspectorReport report;
    report.pid = pid;

    if (pid == 0 || pid == 4) {
        report.error = QStringLiteral("PID %1 是系统空闲/内核会话进程，没有可检查的用户态信息。").arg(pid);
        return report;
    }

    ToolhelpEntry entry;
    bool found = false;
    qint64 cpuTimesKnown = 0;
    Q_UNUSED(cpuTimesKnown);
    const QVector<ToolhelpEntry> all = snapshotProcesses();
    for (const ToolhelpEntry& item : all) {
        if (item.pid == pid) {
            entry = item;
            found = true;
            break;
        }
    }
    if (!found) {
        report.error = QStringLiteral("PID %1 已经不存在了。").arg(pid);
        return report;
    }

    report.processName = entry.name;
    report.ppid = entry.ppid;
    report.threadCount = entry.threads;
    for (const ToolhelpEntry& item : all) {
        if (item.pid == entry.ppid) {
            report.parentName = item.name;
            break;
        }
    }

    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!process) {
        report.error = QStringLiteral("OpenProcess 失败：%1（进程仍在，但权限不足）")
                           .arg(win32ErrorText(GetLastError()));
        // 即使打不开也把能拿到的窗口/名字交出去，别整张卡片作废
        report.ok = true;
        report.processPath = QStringLiteral("拒绝访问");
        report.user = QStringLiteral("拒绝访问");
        report.integrity = QStringLiteral("拒绝访问");
        report.protection = QStringLiteral("拒绝访问");
        report.signature = QStringLiteral("未校验");
        return report;
    }

    wchar_t pathBuffer[1024] = {};
    DWORD pathLength = DWORD(sizeof(pathBuffer) / sizeof(wchar_t));
    if (QueryFullProcessImageNameW(process, 0, pathBuffer, &pathLength))
        report.processPath = QString::fromWCharArray(pathBuffer, int(pathLength));

    DWORD handleCount = 0;
    if (GetProcessHandleCount(process, &handleCount)) {
        report.handleCount = handleCount;
        report.handleCountKnown = true;
    }

    PROCESS_MEMORY_COUNTERS_EX memory{};
    if (K32GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory)))
        report.workingSetBytes = memory.WorkingSetSize;

    report.protection = protectionText(process);

    int moduleTotal = 0;
    report.topModules = moduleNames(process, 8, &moduleTotal);
    report.moduleCount = moduleTotal;

    CloseHandle(process);

    // 令牌（用户 / 完整性）复用现成的只读查询
    const TokenInfo token = queryProcessToken(pid);
    report.user = token.user.isEmpty() ? QStringLiteral("未知") : token.user;
    report.integrity = token.integrity.isEmpty() ? QStringLiteral("未知") : token.integrity;

    // 命令行 / 架构：走 PEB 只读读取（读不到就留空，不伪造）
    const PebInfo peb = queryProcessPeb(pid);
    report.commandLine = peb.ok ? peb.commandLine : QString();
    report.architecture = remoteProcessArchitecture(pid);

    report.signature = signatureText(report.processPath);

    // 网络摘要
    QString netError;
    for (const TcpConnectionEntry& connection : queryTcpConnections(&netError)) {
        if (connection.pid != pid)
            continue;
        InspectorConnection item;
        item.protocol = connection.protocol;
        item.local = QStringLiteral("%1:%2").arg(connection.localAddress).arg(connection.localPort);
        item.remote = QStringLiteral("%1:%2").arg(connection.remoteAddress).arg(connection.remotePort);
        item.state = connection.state;
        report.connections.push_back(item);
        if (report.connections.size() >= 12)
            break;
    }

    // 子进程
    for (const ToolhelpEntry& item : all) {
        if (item.ppid != pid || item.pid == pid)
            continue;
        InspectorChild child;
        child.pid = item.pid;
        child.name = item.name;
        report.children.push_back(child);
        if (report.children.size() >= 12)
            break;
    }

    // 可操作性：复用结束进程的准入判断（只读判断，不执行）
    ProcessSample sample;
    sample.pid = pid;
    sample.name = report.processName;
    sample.path = report.processPath;
    sample.isProtected = !report.protection.startsWith(QStringLiteral("无保护"));
    const QString reason = protectionReason(sample, GetCurrentProcessId());
    report.operable = reason.isEmpty();
    report.operableReason = reason;

    if (securityProductNames().contains(report.processName.toLower()))
        report.riskNote = QStringLiteral("这是安全软件进程：只读展示，不做任何处置。");
    else if (!report.operable && reason.contains(QStringLiteral("PPL")))
        report.riskNote = QStringLiteral("受保护进程（PPL）：只能查看，不能操作。");

    report.ok = true;
    return report;
}

InspectorReport inspectWindow(quintptr window)
{
    InspectorReport report;
    report.window = window;

    if (!IsWindow(HWND(window))) {
        report.error = QStringLiteral("窗口句柄无效（窗口可能已关闭）。");
        return report;
    }

    wchar_t buffer[512] = {};
    if (GetWindowTextW(HWND(window), buffer, int(sizeof(buffer) / sizeof(wchar_t))) > 0)
        report.windowTitle = QString::fromWCharArray(buffer);
    if (GetClassNameW(HWND(window), buffer, int(sizeof(buffer) / sizeof(wchar_t))) > 0)
        report.className = QString::fromWCharArray(buffer);

    DWORD pid = 0;
    GetWindowThreadProcessId(HWND(window), &pid);
    if (pid == 0) {
        report.error = QStringLiteral("拿不到该窗口的 PID。");
        return report;
    }

    InspectorReport processReport = inspectProcess(pid);
    // 保留窗口信息
    processReport.window = window;
    processReport.windowTitle = report.windowTitle;
    processReport.className = report.className;
    if (!processReport.ok)
        processReport.error = report.error.isEmpty() ? processReport.error : report.error;
    return processReport;
}

} // namespace Sn
