#include "Core/SystemCheck.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QSysInfo>
#include <QStringConverter>
#include <QTextStream>

#include <algorithm>

#include <windows.h>
#include <psapi.h>

#include "Core/Privilege.h"
#include "Core/ReadOnlyQueries.h"
#include "Core/SignatureCheck.h"
#include "Core/Snapshot.h"
#include "Core/Types.h"

namespace Sn {

namespace {

QString masked(bool redact, const QString& text)
{
    return redact ? maskPath(text) : text;
}

bool isUserWritablePath(const QString& path)
{
    const QString lower = path.toLower();
    if (lower.isEmpty())
        return false;
    return lower.contains(QStringLiteral("\\users\\")) || lower.contains(QStringLiteral("\\temp\\"))
           || lower.contains(QStringLiteral("\\appdata\\")) || lower.contains(QStringLiteral("\\downloads\\"))
           || lower.startsWith(QStringLiteral("c:\\windows\\temp"));
}

bool isSystemPath(const QString& path)
{
    wchar_t windowsDir[MAX_PATH] = { 0 };
    const UINT length = GetWindowsDirectoryW(windowsDir, MAX_PATH);
    if (length == 0)
        return false;
    return path.toLower().startsWith(QString::fromWCharArray(windowsDir, int(length)).toLower());
}

// ---------------- 服务：枚举 + 取二进制路径（只读）
struct ServiceEntry {
    QString name;
    QString displayName;
    QString binaryPath;
    QString startType;
    bool running = false;
};

QString startTypeText(DWORD startType)
{
    switch (startType) {
    case SERVICE_AUTO_START: return QStringLiteral("自动");
    case SERVICE_DEMAND_START: return QStringLiteral("手动");
    case SERVICE_DISABLED: return QStringLiteral("已禁用");
    case SERVICE_BOOT_START: return QStringLiteral("引导");
    case SERVICE_SYSTEM_START: return QStringLiteral("系统");
    default: return QStringLiteral("未知");
    }
}

QVector<ServiceEntry> enumerateServices(int maxCount, QStringList* notes, const std::atomic_bool* cancel)
{
    QVector<ServiceEntry> services;
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ENUMERATE_SERVICE);
    if (manager == nullptr) {
        notes->append(QStringLiteral("服务枚举跳过：OpenSCManager 失败（Win32 %1）").arg(GetLastError()));
        return services;
    }

    DWORD needed = 0;
    DWORD returned = 0;
    DWORD resume = 0;
    QByteArray buffer(256 * 1024, Qt::Uninitialized);
    const BOOL ok = EnumServicesStatusExW(manager, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL,
                                         reinterpret_cast<LPBYTE>(buffer.data()), DWORD(buffer.size()),
                                         &needed, &returned, &resume, nullptr);
    if (!ok) {
        notes->append(QStringLiteral("服务枚举失败（Win32 %1）").arg(GetLastError()));
        CloseServiceHandle(manager);
        return services;
    }

    const auto* entries = reinterpret_cast<const ENUM_SERVICE_STATUS_PROCESSW*>(buffer.constData());
    for (DWORD i = 0; i < returned; ++i) {
        if (cancel != nullptr && cancel->load())
            break;
        if (services.size() >= maxCount) {
            notes->append(QStringLiteral("服务只检查了前 %1 项（共 %2 项）").arg(maxCount).arg(returned));
            break;
        }
        ServiceEntry entry;
        entry.name = QString::fromWCharArray(entries[i].lpServiceName);
        entry.displayName = QString::fromWCharArray(entries[i].lpDisplayName);
        entry.running = entries[i].ServiceStatusProcess.dwCurrentState == SERVICE_RUNNING;

        SC_HANDLE service = OpenServiceW(manager, entries[i].lpServiceName, SERVICE_QUERY_CONFIG);
        if (service != nullptr) {
            DWORD bytesNeeded = 0;
            QueryServiceConfigW(service, nullptr, 0, &bytesNeeded);
            if (bytesNeeded > 0) {
                QByteArray config(bytesNeeded, Qt::Uninitialized);
                auto* configPtr = reinterpret_cast<LPQUERY_SERVICE_CONFIGW>(config.data());
                if (QueryServiceConfigW(service, configPtr, bytesNeeded, &bytesNeeded)) {
                    entry.startType = startTypeText(configPtr->dwStartType);
                    entry.binaryPath = QString::fromWCharArray(configPtr->lpBinaryPathName);
                }
            }
            CloseServiceHandle(service);
        }
        services.push_back(entry);
    }

    CloseServiceHandle(manager);
    return services;
}

// ---------------- 计划任务：只读目录 + 轻量 XML 解析
struct TaskEntry {
    QString name;
    QString command;
};

QVector<TaskEntry> enumerateTasks(int maxCount, QStringList* notes, const std::atomic_bool* cancel)
{
    QVector<TaskEntry> tasks;
    wchar_t windowsDir[MAX_PATH] = { 0 };
    const UINT length = GetWindowsDirectoryW(windowsDir, MAX_PATH);
    if (length == 0) {
        notes->append(QStringLiteral("计划任务跳过：取不到系统目录"));
        return tasks;
    }
    const QString root = QString::fromWCharArray(windowsDir, int(length)) + QStringLiteral("/System32/Tasks");
    QDir dir(root);
    if (!dir.exists()) {
        notes->append(QStringLiteral("计划任务跳过：目录不存在 %1").arg(root));
        return tasks;
    }

    const QFileInfoList files = dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot,
                                                  QDir::Name);
    QVector<QFileInfo> queue;
    for (const QFileInfo& info : files) {
        if (info.isDir()) {
            const QFileInfoList nested = QDir(info.absoluteFilePath())
                                             .entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
            for (const QFileInfo& child : nested)
                queue.push_back(child);
        } else {
            queue.push_back(info);
        }
    }

    for (const QFileInfo& file : queue) {
        if (cancel != nullptr && cancel->load())
            break;
        if (tasks.size() >= maxCount) {
            notes->append(QStringLiteral("计划任务只解析了前 %1 个文件").arg(maxCount));
            break;
        }
        TaskEntry entry;
        entry.name = QDir(root).relativeFilePath(file.absoluteFilePath());

        QFile content(file.absoluteFilePath());
        if (content.open(QIODevice::ReadOnly)) {
            const QByteArray raw = content.read(64 * 1024);
            content.close();
            if (!raw.startsWith("<?xml") && !raw.contains("<Task")) {
                // 老式 .job 或二进制，不猜测内容
                tasks.push_back(entry);
                continue;
            }
            const QString text = QString::fromUtf8(raw);
            const QRegularExpression commandPattern(
                QStringLiteral("<Command>(.*?)</Command>"), QRegularExpression::DotMatchesEverythingOption);
            const auto match = commandPattern.match(text);
            if (match.hasMatch())
                entry.command = match.captured(1).trimmed();
        }
        tasks.push_back(entry);
    }
    return tasks;
}

QString registryString(HKEY root, const wchar_t* subKey, const wchar_t* value)
{
    wchar_t buffer[1024] = { 0 };
    DWORD size = sizeof(buffer);
    DWORD type = 0;
    if (RegGetValueW(root, subKey, value, RRF_RT_REG_SZ, &type, buffer, &size) != ERROR_SUCCESS)
        return QString();
    return QString::fromWCharArray(buffer);
}

DWORD registryDword(HKEY root, const wchar_t* subKey, const wchar_t* value, DWORD fallback)
{
    DWORD data = 0;
    DWORD size = sizeof(data);
    DWORD type = 0;
    if (RegGetValueW(root, subKey, value, RRF_RT_REG_DWORD, &type, &data, &size) != ERROR_SUCCESS)
        return fallback;
    return data;
}

QStringList readHostsEntries(QStringList* notes)
{
    wchar_t windowsDir[MAX_PATH] = { 0 };
    const UINT length = GetWindowsDirectoryW(windowsDir, MAX_PATH);
    if (length == 0)
        return {};
    const QString path = QString::fromWCharArray(windowsDir, int(length))
                         + QStringLiteral("/System32/drivers/etc/hosts");

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        notes->append(QStringLiteral("Hosts 读取失败：%1").arg(path));
        return {};
    }
    QStringList entries;
    QTextStream stream(&file);
    while (!stream.atEnd()) {
        const QString line = stream.readLine().trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        entries << line;
    }
    return entries;
}

// ---------------- 未签名 / 可疑位置模块
struct ModuleProbe {
    quint32 pid = 0;
    QString processName;
    QString modulePath;
};

QVector<ModuleProbe> scanSuspiciousModules(const Snapshot& snapshot, const SystemCheckOptions& options,
                                           int* scannedModules, int* checkedSignatures, QStringList* notes,
                                           const std::atomic_bool* cancel)
{
    QVector<ModuleProbe> suspicious;
    QSet<QString> checkedPaths;
    int opened = 0;

    HMODULE modules[1024];
    for (const SnapshotProcess& process : snapshot.processes) {
        if (cancel != nullptr && cancel->load())
            break;
        if (opened >= options.moduleScanProcessLimit) {
            notes->append(QStringLiteral("模块扫描只覆盖前 %1 个可打开进程（共 %2 个进程）")
                              .arg(options.moduleScanProcessLimit)
                              .arg(snapshot.processes.size()));
            break;
        }
        if (process.pid == 0 || process.pid == 4 || process.accessDenied)
            continue;

        HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, process.pid);
        if (handle == nullptr)
            continue;
        ++opened;

        DWORD needed = 0;
        if (!K32EnumProcessModulesEx(handle, modules, sizeof(modules), &needed, LIST_MODULES_ALL)) {
            CloseHandle(handle);
            continue;
        }
        const DWORD count = qMin<DWORD>(needed / sizeof(HMODULE), DWORD(sizeof(modules) / sizeof(HMODULE)));
        for (DWORD i = 0; i < count; ++i) {
            wchar_t path[MAX_PATH] = { 0 };
            if (K32GetModuleFileNameExW(handle, modules[i], path, MAX_PATH) == 0)
                continue;
            const QString modulePath = QString::fromWCharArray(path);
            if (modulePath.isEmpty() || isSystemPath(modulePath))
                continue;
            ++(*scannedModules);

            const bool userWritable = isUserWritablePath(modulePath);
            if (!userWritable) {
                // 非系统目录但也不在用户可写位置：只按签名判断，且限量
                if (!options.includeUnsignedModules)
                    continue;
                if (checkedPaths.contains(modulePath) || checkedPaths.size() >= options.moduleSignatureLimit)
                    continue;
                checkedPaths.insert(modulePath);
                ++(*checkedSignatures);
                const SignatureResult signature = verifyFileSignature(modulePath);
                if (signature.checked && !signature.valid) {
                    ModuleProbe probe;
                    probe.pid = process.pid;
                    probe.processName = process.name;
                    probe.modulePath = modulePath;
                    suspicious.push_back(probe);
                }
                continue;
            }

            ModuleProbe probe;
            probe.pid = process.pid;
            probe.processName = process.name;
            probe.modulePath = modulePath;
            suspicious.push_back(probe);
        }
        CloseHandle(handle);
    }
    return suspicious;
}

QString latestBaselinePath()
{
    QDir dir(defaultSnapshotDirectory());
    if (!dir.exists())
        return QString();
    const QFileInfoList files = dir.entryInfoList({ QStringLiteral("*.jsonl") }, QDir::Files,
                                                  QDir::Time);
    return files.isEmpty() ? QString() : files.first().absoluteFilePath();
}

} // namespace

QString checkSeverityText(CheckSeverity severity)
{
    switch (severity) {
    case CheckSeverity::High: return QStringLiteral("高");
    case CheckSeverity::Warning: return QStringLiteral("中");
    case CheckSeverity::Info: return QStringLiteral("提示");
    }
    return QStringLiteral("提示");
}

int SystemCheckResult::highCount() const
{
    int count = 0;
    for (const CheckFinding& finding : findings)
        count += finding.severity == CheckSeverity::High ? 1 : 0;
    return count;
}

int SystemCheckResult::warningCount() const
{
    int count = 0;
    for (const CheckFinding& finding : findings)
        count += finding.severity == CheckSeverity::Warning ? 1 : 0;
    return count;
}

int SystemCheckResult::infoCount() const
{
    int count = 0;
    for (const CheckFinding& finding : findings)
        count += finding.severity == CheckSeverity::Info ? 1 : 0;
    return count;
}

QString defaultCheckDirectory()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    return (base.isEmpty() ? QStringLiteral(".") : base) + QStringLiteral("/reports");
}

SystemCheckResult runSystemCheck(const SystemCheckOptions& options, const std::atomic_bool* cancel)
{
    SystemCheckResult result;
    result.startedAtIso = QDateTime::currentDateTime().toString(Qt::ISODate);
    result.redacted = options.redact;

    const PrivilegeStatus privilege = queryPrivilegeStatus();
    result.elevated = privilege.isElevated;
    result.machine = QSysInfo::machineHostName();
    result.user = qEnvironmentVariable("USERNAME");

    SnapshotOptions snapshotOptions;
    snapshotOptions.redact = options.redact;
    snapshotOptions.includeSignatures = true;
    snapshotOptions.signatureLimit = options.signatureLimit;
    snapshotOptions.includeWindows = false;
    snapshotOptions.includeServices = true;
    snapshotOptions.includeStartup = true;
    snapshotOptions.includeEndpoints = true;

    QString error;
    std::atomic<bool> localCancel{ false };
    std::atomic<bool>* cancelPtr = const_cast<std::atomic<bool>*>(cancel);
    if (cancelPtr == nullptr)
        cancelPtr = &localCancel;

    const Snapshot snapshot = captureSnapshot(snapshotOptions, nullptr, cancelPtr, &error);
    if (!error.isEmpty() && snapshot.isEmpty()) {
        result.error = error;
        return result;
    }
    result.scannedProcesses = snapshot.processes.size();
    result.scannedStartup = snapshot.startupItems.size();
    result.scannedServices = snapshot.services.size();
    result.listenerCount = snapshot.listenerCount();
    result.baselinePath = options.compareBaseline ? latestBaselinePath() : QString();

    int sequence = 0;
    auto add = [&result, options](const QString& id, const QString& category, const QString& title,
                                  const QString& evidence, const QString& advice, CheckSeverity severity) {
        if (result.findings.size() >= options.maxFindings)
            return;
        CheckFinding finding;
        finding.id = id;
        finding.category = category;
        finding.title = title;
        finding.evidence = options.redact ? maskPath(evidence) : evidence;
        finding.advice = advice;
        finding.severity = severity;
        result.findings.push_back(finding);
    };
    Q_UNUSED(sequence);

    // ---------------- 启动项
    for (const SnapshotStartup& item : snapshot.startupItems) {
        const bool unsignedItem = item.signature.contains(QStringLiteral("未签名"))
                                  || item.signature.contains(QStringLiteral("校验失败"));
        const bool writable = isUserWritablePath(item.command);
        if (unsignedItem) {
            add(QStringLiteral("startup.unsigned"), QStringLiteral("启动项"),
                QStringLiteral("启动项未签名：%1").arg(item.name),
                QStringLiteral("%1 · %2 · 签名 %3").arg(item.scope, item.command, item.signature),
                QStringLiteral("确认来源后手工移除；本工具不会自动删除。"),
                CheckSeverity::Warning);
        } else if (writable) {
            add(QStringLiteral("startup.userwritable"), QStringLiteral("启动项"),
                QStringLiteral("启动项位于用户可写目录：%1").arg(item.name),
                QStringLiteral("%1 · %2").arg(item.scope, item.command),
                QStringLiteral("用户可写目录的启动项容易被替换，建议核实。"),
                CheckSeverity::Info);
        }
    }

    // ---------------- 服务
    {
        QStringList serviceNotes;
        const QVector<ServiceEntry> services = enumerateServices(150, &serviceNotes, cancelPtr);
        for (const QString& note : serviceNotes)
            result.notes << note;
        for (const ServiceEntry& service : services) {
            if (service.binaryPath.isEmpty())
                continue;
            if (isUserWritablePath(service.binaryPath)) {
                add(QStringLiteral("service.userwritable"), QStringLiteral("服务"),
                    QStringLiteral("服务二进制位于用户可写目录：%1").arg(service.displayName),
                    QStringLiteral("%1（%2，启动类型 %3）· %4")
                        .arg(service.name, service.running ? QStringLiteral("运行中") : QStringLiteral("未运行"),
                             service.startType, service.binaryPath),
                    QStringLiteral("服务路径可被普通用户改写等同于持久化后门，建议核实来源与签名。"),
                    CheckSeverity::High);
            } else if (service.startType == QStringLiteral("自动")) {
                const SignatureResult signature = verifyFileSignature(service.binaryPath);
                if (signature.checked && !signature.valid) {
                    add(QStringLiteral("service.unsigned"), QStringLiteral("服务"),
                        QStringLiteral("自动启动服务未签名：%1").arg(service.displayName),
                        QStringLiteral("%1 · 启动类型 %2 · %3").arg(service.name, service.startType,
                                                                 service.binaryPath),
                        QStringLiteral("非系统自动服务未签名时请确认是否为自己安装的软件。"),
                        CheckSeverity::Warning);
                }
            }
        }
    }

    // ---------------- 驱动签名
    for (const SnapshotDriver& driver : snapshot.drivers) {
        if (driver.signature.contains(QStringLiteral("未签名"))
            || driver.signature.contains(QStringLiteral("校验失败"))) {
            add(QStringLiteral("driver.unsigned"), QStringLiteral("驱动"),
                QStringLiteral("内核驱动未签名或校验失败：%1").arg(driver.name),
                QStringLiteral("基址 0x%1 · 大小 0x%2 · 签名 %3")
                    .arg(driver.baseAddress, 0, 16).arg(driver.imageSize, 0, 16).arg(driver.signature),
                QStringLiteral("未签名驱动是常见的 rootkit 载体；本工具只标注，不会卸载或禁用。"),
                CheckSeverity::High);
        }
    }

    // ---------------- 计划任务
    if (options.includeScheduledTasks) {
        QStringList taskNotes;
        const QVector<TaskEntry> tasks = enumerateTasks(400, &taskNotes, cancelPtr);
        result.scannedTasks = tasks.size();
        for (const QString& note : taskNotes)
            result.notes << note;
        for (const TaskEntry& task : tasks) {
            if (task.command.isEmpty())
                continue;
            if (isUserWritablePath(task.command)) {
                add(QStringLiteral("task.userwritable"), QStringLiteral("计划任务"),
                    QStringLiteral("计划任务指向用户可写目录：%1").arg(task.name),
                    task.command,
                    QStringLiteral("核实任务来源；本工具不删除、不禁用任何任务。"),
                    CheckSeverity::Warning);
            }
        }
    }

    // ---------------- 代理 / Hosts
    if (options.includeHostsProxy) {
        const wchar_t* internetSettings = L"Software\\Microsoft\\Windows\\CurrentVersion\\Internet Settings";
        const DWORD proxyEnable = registryDword(HKEY_CURRENT_USER, internetSettings, L"ProxyEnable", 0);
        const QString proxyServer = registryString(HKEY_CURRENT_USER, internetSettings, L"ProxyServer");
        const QString autoConfig = registryString(HKEY_CURRENT_USER, internetSettings, L"AutoConfigURL");
        if (proxyEnable == 1 && !proxyServer.isEmpty()) {
            add(QStringLiteral("proxy.enabled"), QStringLiteral("代理"),
                QStringLiteral("系统代理已启用"),
                QStringLiteral("ProxyServer = %1").arg(proxyServer),
                QStringLiteral("确认代理是你自己配置的；不明代理会截获全部 HTTP(S) 流量。"),
                CheckSeverity::Warning);
        }
        if (!autoConfig.isEmpty()) {
            add(QStringLiteral("proxy.pac"), QStringLiteral("代理"),
                QStringLiteral("已配置自动代理脚本（PAC）"),
                QStringLiteral("AutoConfigURL = %1").arg(autoConfig),
                QStringLiteral("PAC 可把流量导向任意地址，若不是自己配置的请检查。"),
                CheckSeverity::Warning);
        }

        QStringList hostNotes;
        const QStringList hosts = readHostsEntries(&hostNotes);
        for (const QString& note : hostNotes)
            result.notes << note;
        if (!hosts.isEmpty()) {
            add(QStringLiteral("hosts.entries"), QStringLiteral("Hosts"),
                QStringLiteral("Hosts 文件有 %1 条自定义记录").arg(hosts.size()),
                hosts.mid(0, 10).join(QStringLiteral(" | ")),
                QStringLiteral("非默认 hosts 记录可能用于劫持域名解析，请逐条核对。"),
                CheckSeverity::Info);
        }
    }

    // ---------------- 端口
    {
        QSet<quint16> ports;
        for (const SnapshotEndpoint& endpoint : snapshot.endpoints) {
            if (!endpoint.state.contains(QStringLiteral("监听")))
                continue;
            const QStringList parts = endpoint.local.split(QLatin1Char(':'));
            if (parts.size() >= 2)
                ports.insert(quint16(parts.last().toUInt()));
        }
        QList<quint16> sorted = ports.values();
        std::sort(sorted.begin(), sorted.end());
        QStringList textual;
        for (quint16 port : sorted)
            textual << QString::number(port);
        if (!sorted.isEmpty()) {
            add(QStringLiteral("ports.listeners"), QStringLiteral("端口"),
                QStringLiteral("本机共 %1 个监听端口").arg(sorted.size()),
                textual.join(QStringLiteral(", ")),
                QStringLiteral("对照进程页确认每个监听端口的属主进程；本工具不关闭任何端口。"),
                CheckSeverity::Info);
        }
    }

    // ---------------- 模块
    if (options.includeUnsignedModules) {
        int scannedModules = 0;
        int checkedSignatures = 0;
        const QVector<ModuleProbe> suspicious =
            scanSuspiciousModules(snapshot, options, &scannedModules, &checkedSignatures, &result.notes,
                                  cancelPtr);
        result.scannedModules = scannedModules;
        result.notes << QStringLiteral("模块扫描：检查 %1 个非系统模块，其中 %2 个做了签名校验")
                            .arg(scannedModules)
                            .arg(checkedSignatures);
        for (const ModuleProbe& probe : suspicious) {
            const bool writable = isUserWritablePath(probe.modulePath);
            add(writable ? QStringLiteral("module.userwritable") : QStringLiteral("module.unsigned"),
                QStringLiteral("模块"),
                writable ? QStringLiteral("进程从用户可写目录加载模块：%1")
                               .arg(probe.processName)
                         : QStringLiteral("进程加载未签名模块：%1").arg(probe.processName),
                QStringLiteral("PID %1 · %2").arg(probe.pid).arg(probe.modulePath),
                writable ? QStringLiteral("用户可写目录的 DLL 是常见注入载体；先确认该软件正常安装过。")
                         : QStringLiteral("未签名不等于恶意，但请核对来源。"),
                writable ? CheckSeverity::High : CheckSeverity::Warning);
        }
    }

    // ---------------- 异常权限
    for (const SnapshotProcess& process : snapshot.processes) {
        if (process.path.isEmpty() || process.accessDenied)
            continue;
        const bool highIntegrity = process.integrity.contains(QStringLiteral("高"))
                                   || process.integrity.contains(QStringLiteral("系统"));
        if (highIntegrity && isUserWritablePath(process.path)) {
            add(QStringLiteral("process.highint_userpath"), QStringLiteral("权限"),
                QStringLiteral("高完整性进程运行在用户可写目录：%1").arg(process.name),
                QStringLiteral("PID %1 · 完整性 %2 · %3").arg(process.pid).arg(process.integrity,
                                                                          process.path),
                QStringLiteral("正常软件很少以高完整性运行在用户目录；重点核对来源。"),
                CheckSeverity::Warning);
        }
        if (process.threadCount > 1000) {
            add(QStringLiteral("process.threads"), QStringLiteral("进程"),
                QStringLiteral("线程数异常偏高：%1").arg(process.name),
                QStringLiteral("PID %1 · 线程 %2").arg(process.pid).arg(process.threadCount),
                QStringLiteral("确认是否为数据库 / 浏览器等线程密集型程序。"),
                CheckSeverity::Info);
        }
        if (process.handleCountKnown && process.handleCount > 8000) {
            add(QStringLiteral("process.handles"), QStringLiteral("进程"),
                QStringLiteral("句柄数异常偏高：%1").arg(process.name),
                QStringLiteral("PID %1 · 句柄 %2").arg(process.pid).arg(process.handleCount),
                QStringLiteral("句柄持续增长通常是资源泄漏，可在时间线页录制确认趋势。"),
                CheckSeverity::Warning);
        }
    }

    // ---------------- 孤儿进程
    {
        QSet<quint32> pids;
        for (const SnapshotProcess& process : snapshot.processes)
            pids.insert(process.pid);
        QStringList orphans;
        for (const SnapshotProcess& process : snapshot.processes) {
            if (process.ppid == 0 || process.ppid == 4 || pids.contains(process.ppid))
                continue;
            orphans << QStringLiteral("%1 (PID %2, 父 PID %3)").arg(process.name).arg(process.pid).arg(process.ppid);
        }
        if (!orphans.isEmpty()) {
            add(QStringLiteral("process.orphan"), QStringLiteral("进程"),
                QStringLiteral("检测到 %1 个父进程已消失的进程").arg(orphans.size()),
                orphans.mid(0, 12).join(QStringLiteral(" | ")),
                QStringLiteral("父进程先退出是常见现象；若进程名陌生再进一步核查。"),
                CheckSeverity::Info);
        }
    }

    // ---------------- 与基线对比（句柄 / 线程增长）
    if (!result.baselinePath.isEmpty()) {
        Snapshot baseline;
        QString baselineError;
        if (loadSnapshot(result.baselinePath, &baseline, &baselineError)) {
            QHash<QString, const SnapshotProcess*> byKey;
            for (const SnapshotProcess& process : baseline.processes)
                byKey.insert(process.name.toLower() + QLatin1Char('|') + process.path, &process);
            int reported = 0;
            for (const SnapshotProcess& process : snapshot.processes) {
                if (reported >= 10)
                    break;
                const SnapshotProcess* before = byKey.value(process.name.toLower() + QLatin1Char('|')
                                                            + process.path);
                if (before == nullptr || !before->handleCountKnown || !process.handleCountKnown)
                    continue;
                const int growth = process.handleCount - before->handleCount;
                if (growth >= 500 && process.handleCount > before->handleCount * 3 / 2) {
                    add(QStringLiteral("process.handle_growth"), QStringLiteral("趋势"),
                        QStringLiteral("句柄明显增长：%1").arg(process.name),
                        QStringLiteral("PID %1 · %2 → %3（+%4）· 基线 %5")
                            .arg(process.pid).arg(before->handleCount).arg(process.handleCount).arg(growth)
                            .arg(QFileInfo(result.baselinePath).fileName()),
                        QStringLiteral("句柄单调增长常见于泄漏；可用时间线页录一段曲线确认。"),
                        CheckSeverity::Info);
                    ++reported;
                }
            }
            result.notes << QStringLiteral("基线对比：%1").arg(result.baselinePath);
        } else {
            result.notes << QStringLiteral("基线快照读取失败：%1").arg(baselineError);
        }
    } else if (options.compareBaseline) {
        result.notes << QStringLiteral("没有可用的基线快照，句柄/线程增长对比已跳过");
    }

    result.notes << QStringLiteral("只读体检：不自动清理、不结束进程、不修改任何配置");
    result.ok = true;
    return result;
}

namespace {

QString checkSeverityCssKey(CheckSeverity severity)
{
    switch (severity) {
    case CheckSeverity::High: return QStringLiteral("high");
    case CheckSeverity::Warning: return QStringLiteral("warn");
    case CheckSeverity::Info: return QStringLiteral("info");
    }
    return QStringLiteral("info");
}

QString severityCss(CheckSeverity severity)
{
    switch (severity) {
    case CheckSeverity::High: return QStringLiteral("high");
    case CheckSeverity::Warning: return QStringLiteral("warn");
    case CheckSeverity::Info: return QStringLiteral("info");
    }
    return QStringLiteral("info");
}

QString escapeHtml(const QString& text)
{
    QString out = text;
    out.replace(QLatin1Char('&'), QStringLiteral("&amp;"));
    out.replace(QLatin1Char('<'), QStringLiteral("&lt;"));
    out.replace(QLatin1Char('>'), QStringLiteral("&gt;"));
    out.replace(QLatin1Char('"'), QStringLiteral("&quot;"));
    return out;
}

QString escapeJson(const QString& text)
{
    QString out = text;
    out.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    out.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    out.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
    out.replace(QLatin1Char('\r'), QString());
    out.replace(QLatin1Char('\t'), QStringLiteral("\\t"));
    return out;
}

} // namespace

QString systemCheckToText(const SystemCheckResult& result)
{
    QString text;
    QTextStream out(&text);
    out << "SudoNative 系统体检报告（只读）\n";
    out << "时间：" << result.startedAtIso << "\n";
    out << "机器：" << result.machine << " · 用户：" << result.user
        << (result.elevated ? "（管理员）" : "（普通权限）") << "\n";
    out << QStringLiteral("扫描：进程 %1 · 启动项 %2 · 服务 %3 · 计划任务 %4 · 监听端口 %5 · 非系统模块 %6\n")
               .arg(result.scannedProcesses).arg(result.scannedStartup).arg(result.scannedServices)
               .arg(result.scannedTasks).arg(result.listenerCount).arg(result.scannedModules);
    out << QStringLiteral("风险点：高 %1 · 中 %2 · 提示 %3\n")
               .arg(result.highCount()).arg(result.warningCount()).arg(result.infoCount());
    out << "本报告只做提示，不执行任何清理动作。\n\n";

    for (const CheckFinding& finding : result.findings) {
        out << QStringLiteral("[%1] %2 · %3\n").arg(checkSeverityText(finding.severity),
                                                    finding.category, finding.title);
        out << "    证据：" << finding.evidence << "\n";
        out << "    建议：" << finding.advice << "\n";
    }

    if (!result.notes.isEmpty()) {
        out << "\n能力边界与跳过项：\n";
        for (const QString& note : result.notes)
            out << "  - " << note << "\n";
    }
    return text;
}

QString systemCheckToHtml(const SystemCheckResult& result)
{
    QString html;
    QTextStream out(&html);
    out << "<!DOCTYPE html>\n<html lang=\"zh-CN\"><head><meta charset=\"utf-8\">"
        << "<title>SudoNative 系统体检</title><style>"
        << "body{font-family:'Segoe UI','Microsoft YaHei',sans-serif;background:#f6f8fb;color:#1f2937;"
           "margin:0;padding:24px}h1{font-size:20px;margin:0 0 6px}"
        << ".meta{color:#4b5563;font-size:13px;margin-bottom:12px}"
        << ".stat{display:inline-block;margin:0 16px 12px 0;font-size:13px}"
        << "table{border-collapse:collapse;width:100%;background:#fff;font-size:13px}"
        << "th,td{border:1px solid #e5e7eb;padding:6px 8px;text-align:left;vertical-align:top}"
        << "th{background:#eef2ff;color:#1e3a8a}"
        << ".high{color:#b91c1c;font-weight:600}.warn{color:#b45309;font-weight:600}"
        << ".info{color:#0369a1}.note{padding:10px 12px;background:#f1f5f9;border-left:3px solid #2563eb;"
           "font-size:12px;color:#475569;margin-top:16px}</style></head><body>";
    out << "<h1>SudoNative 系统体检报告</h1>";
    out << QStringLiteral("<div class=\"meta\">%1 · %2 · %3</div>")
               .arg(escapeHtml(result.startedAtIso), escapeHtml(result.machine),
                    result.elevated ? QStringLiteral("管理员") : QStringLiteral("普通权限"));
    out << QStringLiteral("<div class=\"stat\">进程 %1</div><div class=\"stat\">启动项 %2</div>"
                          "<div class=\"stat\">服务 %3</div><div class=\"stat\">计划任务 %4</div>"
                          "<div class=\"stat\">监听端口 %5</div><div class=\"stat\">非系统模块 %6</div>")
               .arg(result.scannedProcesses).arg(result.scannedStartup).arg(result.scannedServices)
               .arg(result.scannedTasks).arg(result.listenerCount).arg(result.scannedModules);
    out << QStringLiteral("<div class=\"stat\">高 <span class=\"high\">%1</span> · 中 "
                          "<span class=\"warn\">%2</span> · 提示 <span class=\"info\">%3</span></div>")
               .arg(result.highCount()).arg(result.warningCount()).arg(result.infoCount());

    out << "<table><tr><th>级别</th><th>类别</th><th>问题</th><th>证据</th><th>建议</th></tr>";
    for (const CheckFinding& finding : result.findings) {
        out << QStringLiteral("<tr><td class=\"%1\">%2</td><td>%3</td><td>%4</td><td>%5</td>"
                              "<td>%6</td></tr>")
                   .arg(severityCss(finding.severity), checkSeverityText(finding.severity),
                        escapeHtml(finding.category), escapeHtml(finding.title),
                        escapeHtml(finding.evidence), escapeHtml(finding.advice));
    }
    out << "</table>";

    if (!result.notes.isEmpty()) {
        QStringList lines;
        for (const QString& note : result.notes)
            lines << QStringLiteral("• ") + escapeHtml(note);
        out << QStringLiteral("<div class=\"note\">%1</div>").arg(lines.join(QStringLiteral("<br>")));
    }
    out << "</body></html>";
    return html;
}

QString systemCheckToJson(const SystemCheckResult& result)
{
    QStringList findings;
    for (const CheckFinding& finding : result.findings) {
        findings << QStringLiteral("{\"id\":\"%1\",\"severity\":\"%2\",\"severityText\":\"%3\","
                                   "\"category\":\"%4\",\"title\":\"%5\",\"evidence\":\"%6\","
                                   "\"advice\":\"%7\"}")
                        .arg(escapeJson(finding.id), checkSeverityCssKey(finding.severity),
                             escapeJson(checkSeverityText(finding.severity)), escapeJson(finding.category),
                             escapeJson(finding.title), escapeJson(finding.evidence),
                             escapeJson(finding.advice));
    }
    QStringList notes;
    for (const QString& note : result.notes)
        notes << QStringLiteral("\"%1\"").arg(escapeJson(note));

    return QStringLiteral("{\"report\":\"system-check\",\"version\":1,\"startedAt\":\"%1\","
                          "\"machine\":\"%2\",\"user\":\"%3\",\"elevated\":%4,\"redacted\":%5,"
                          "\"scanned\":{\"processes\":%6,\"startup\":%7,\"services\":%8,"
                          "\"tasks\":%9,\"listeners\":%10,\"modules\":%11},"
                          "\"counts\":{\"high\":%12,\"warning\":%13,\"info\":%14},"
                          "\"findings\":[%15],\"notes\":[%16]}")
        .arg(escapeJson(result.startedAtIso), escapeJson(result.machine), escapeJson(result.user),
             result.elevated ? QStringLiteral("true") : QStringLiteral("false"),
             result.redacted ? QStringLiteral("true") : QStringLiteral("false"))
        .arg(result.scannedProcesses).arg(result.scannedStartup).arg(result.scannedServices)
        .arg(result.scannedTasks).arg(result.listenerCount).arg(result.scannedModules)
        .arg(result.highCount()).arg(result.warningCount()).arg(result.infoCount())
        .arg(findings.join(QStringLiteral(",")), notes.join(QStringLiteral(",")));
}

bool saveSystemCheckReport(const SystemCheckResult& result, const QString& path, QString* error)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    QString content;
    if (suffix == QStringLiteral("html") || suffix == QStringLiteral("htm"))
        content = systemCheckToHtml(result);
    else if (suffix == QStringLiteral("json"))
        content = systemCheckToJson(result);
    else
        content = systemCheckToText(result);

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error != nullptr)
            *error = QStringLiteral("无法写入报告：%1").arg(path);
        return false;
    }
    QTextStream stream(&file);
    stream.setEncoding(QStringConverter::Utf8);
    stream << content;
    file.close();
    return true;
}

} // namespace Sn
