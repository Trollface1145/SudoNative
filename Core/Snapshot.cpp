#include "Core/Snapshot.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStandardPaths>
#include <QStringList>

#include <algorithm>

#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <shlobj.h>

#include "Core/Privilege.h"
#include "Core/ProcessIntrospect.h"
#include "Core/ReadOnlyQueries.h"
#include "Core/SignatureCheck.h"
#include "Core/WindowManager.h"

namespace Sn {

namespace {

// ---------------------------------------------------------------- 基础信息
QString machineName()
{
    wchar_t buffer[MAX_COMPUTERNAME_LENGTH + 1] = {};
    DWORD size = MAX_COMPUTERNAME_LENGTH + 1;
    if (GetComputerNameW(buffer, &size))
        return QString::fromWCharArray(buffer, int(size));
    return QStringLiteral("未知");
}

QString currentUserName()
{
    wchar_t buffer[256] = {};
    DWORD size = 256;
    if (GetUserNameW(buffer, &size))
        return QString::fromWCharArray(buffer, int(size > 0 ? size - 1 : 0));
    return QStringLiteral("未知");
}

QString tokenUserName(HANDLE process)
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token))
        return QString();
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    QString result;
    if (size > 0) {
        QVector<quint64> storage(int((size + 7) / 8) + 1, 0);
        if (GetTokenInformation(token, TokenUser, storage.data(), size, &size)) {
            auto* user = reinterpret_cast<TOKEN_USER*>(storage.data());
            wchar_t name[256] = {};
            wchar_t domain[256] = {};
            DWORD nameLength = 256;
            DWORD domainLength = 256;
            SID_NAME_USE use = SidTypeUnknown;
            if (LookupAccountSidW(nullptr, user->User.Sid, name, &nameLength, domain, &domainLength, &use)) {
                const QString domainText = QString::fromWCharArray(domain, int(domainLength));
                const QString nameText = QString::fromWCharArray(name, int(nameLength));
                result = domainText.isEmpty() ? nameText : domainText + QLatin1Char('\\') + nameText;
            }
        }
    }
    CloseHandle(token);
    return result;
}

IntegrityLevel tokenIntegrity(HANDLE process)
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token))
        return IntegrityLevel::Unknown;
    DWORD size = 0;
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &size);
    IntegrityLevel level = IntegrityLevel::Unknown;
    if (size > 0) {
        QVector<quint64> storage(int((size + 7) / 8) + 1, 0);
        if (GetTokenInformation(token, TokenIntegrityLevel, storage.data(), size, &size)) {
            auto* label = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(storage.data());
            if (label->Label.Sid) {
                const DWORD count = *GetSidSubAuthorityCount(label->Label.Sid);
                if (count > 0) {
                    const DWORD rid = *GetSidSubAuthority(label->Label.Sid, count - 1);
                    if (rid >= SECURITY_MANDATORY_PROTECTED_PROCESS_RID)
                        level = IntegrityLevel::Protected;
                    else if (rid >= SECURITY_MANDATORY_SYSTEM_RID)
                        level = IntegrityLevel::System;
                    else if (rid >= SECURITY_MANDATORY_HIGH_RID)
                        level = IntegrityLevel::High;
                    else if (rid >= SECURITY_MANDATORY_MEDIUM_PLUS_RID)
                        level = IntegrityLevel::MediumPlus;
                    else if (rid >= SECURITY_MANDATORY_MEDIUM_RID)
                        level = IntegrityLevel::Medium;
                    else if (rid >= SECURITY_MANDATORY_LOW_RID)
                        level = IntegrityLevel::Low;
                    else
                        level = IntegrityLevel::Untrusted;
                }
            }
        }
    }
    CloseHandle(token);
    return level;
}

QString protectionText(HANDLE process)
{
    PROCESS_PROTECTION_LEVEL_INFORMATION protection{};
    if (!GetProcessInformation(process, ProcessProtectionLevelInfo, &protection, sizeof(protection)))
        return QStringLiteral("无保护");
    const DWORD level = protection.ProtectionLevel;
    if (level == 0xFFFFFFFFu || level == 0xFFFFFFFEu || level == 0)
        return QStringLiteral("无保护");
    const DWORD type = level & 0x7u;
    if (type == 0)
        return QStringLiteral("无保护");
    const DWORD signer = (level >> 4) & 0x7u;
    static const char* kTypeText[] = { "无", "轻量级", "完全" };
    static const char* kSignerText[] = { "无", "Authenticode", "CodeGen", "反恶意软件",
                                          "LSA", "WinTcb", "WinSystem", "AppContainer" };
    const QString typeText = type < 3 ? QString::fromUtf8(kTypeText[type]) : QString::number(type);
    const QString signerText = signer < 8 ? QString::fromUtf8(kSignerText[signer]) : QString::number(signer);
    return QStringLiteral("PPL-%1（%2）").arg(typeText, signerText);
}

QString moduleCountText(HANDLE process)
{
    HMODULE modules[1];
    DWORD needed = 0;
    if (!K32EnumProcessModulesEx(process, modules, sizeof(modules), &needed, LIST_MODULES_ALL))
        return QString();
    return QString::number(int(needed / sizeof(HMODULE)));
}

QString lookupSignature(const QString& path, QHash<QString, QString>* cache, int limit, int* checked)
{
    if (path.isEmpty() || path == QStringLiteral("拒绝访问"))
        return QStringLiteral("未校验");
    if (cache->contains(path))
        return cache->value(path);
    if (*checked >= limit)
        return QStringLiteral("超出校验上限");
    ++(*checked);
    const SignatureResult result = verifyFileSignature(path);
    QString text;
    if (!result.checked)
        text = QStringLiteral("无法校验");
    else if (!result.hasSignature)
        text = QStringLiteral("未签名");
    else if (result.valid)
        text = QStringLiteral("已签名：%1").arg(result.signer.isEmpty() ? QStringLiteral("证书未知") : result.signer);
    else
        text = QStringLiteral("签名无效");
    cache->insert(path, text);
    return text;
}

QString stateTextForService(DWORD state)
{
    switch (state) {
    case SERVICE_RUNNING: return QStringLiteral("运行中");
    case SERVICE_STOPPED: return QStringLiteral("已停止");
    case SERVICE_PAUSED: return QStringLiteral("已暂停");
    case SERVICE_START_PENDING: return QStringLiteral("正在启动");
    case SERVICE_STOP_PENDING: return QStringLiteral("正在停止");
    case SERVICE_CONTINUE_PENDING: return QStringLiteral("正在恢复");
    case SERVICE_PAUSE_PENDING: return QStringLiteral("正在暂停");
    default: return QStringLiteral("状态 %1").arg(quint32(state));
    }
}

QString startupFolder(int csidl)
{
    wchar_t buffer[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, csidl, nullptr, SHGFP_TYPE_CURRENT, buffer)))
        return QString::fromWCharArray(buffer);
    return QString();
}

// 从启动命令里取可执行文件路径（带引号取引号内，否则取到 .exe 为止）
QString commandExecutablePath(const QString& command)
{
    const QString trimmed = command.trimmed();
    if (trimmed.isEmpty())
        return QString();
    if (trimmed.startsWith(QLatin1Char('"'))) {
        const int end = trimmed.indexOf(QLatin1Char('"'), 1);
        if (end > 1)
            return trimmed.mid(1, end - 1);
        return QString();
    }
    const int exe = trimmed.toLower().indexOf(QStringLiteral(".exe"));
    if (exe > 0)
        return trimmed.left(exe + 4);
    return QString();
}

void appendStartupRegistry(QVector<SnapshotStartup>* items, const QString& scope, HKEY root, const QString& subKey,
                           QHash<QString, QString>* cache, int limit, int* checked, std::atomic<bool>* cancel)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, reinterpret_cast<LPCWSTR>(subKey.utf16()), 0, KEY_READ, &key) != ERROR_SUCCESS)
        return;
    for (DWORD index = 0;; ++index) {
        if (cancel && cancel->load())
            break;
        wchar_t name[512] = {};
        DWORD nameSize = 512;
        wchar_t data[2048] = {};
        DWORD dataSize = sizeof(data);
        DWORD type = 0;
        const LSTATUS status = RegEnumValueW(key, index, name, &nameSize, nullptr, &type,
                                             reinterpret_cast<LPBYTE>(data), &dataSize);
        if (status == ERROR_NO_MORE_ITEMS)
            break;
        if (status != ERROR_SUCCESS)
            continue;
        if (type != REG_SZ && type != REG_EXPAND_SZ)
            continue;
        SnapshotStartup item;
        item.scope = scope;
        item.name = QString::fromWCharArray(name, int(nameSize));
        item.command = QString::fromWCharArray(data, int(dataSize / sizeof(wchar_t))).trimmed();
        item.signature = lookupSignature(commandExecutablePath(item.command), cache, limit, checked);
        items->push_back(item);
    }
    RegCloseKey(key);
}

void appendStartupFolder(QVector<SnapshotStartup>* items, const QString& scope, const QString& folder,
                         QHash<QString, QString>* cache, int limit, int* checked)
{
    if (folder.isEmpty())
        return;
    const QDir dir(folder);
    if (!dir.exists())
        return;
    const QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name);
    for (const QFileInfo& entry : entries) {
        SnapshotStartup item;
        item.scope = scope;
        item.name = entry.fileName();
        item.command = entry.absoluteFilePath();
        item.signature = lookupSignature(item.command, cache, limit, checked);
        items->push_back(item);
    }
}

QJsonObject processJson(const SnapshotProcess& item)
{
    QJsonObject object;
    object.insert(QStringLiteral("record"), QStringLiteral("process"));
    object.insert(QStringLiteral("pid"), qint64(item.pid));
    object.insert(QStringLiteral("ppid"), qint64(item.ppid));
    object.insert(QStringLiteral("name"), item.name);
    object.insert(QStringLiteral("path"), item.path);
    object.insert(QStringLiteral("cmd"), item.commandLine);
    object.insert(QStringLiteral("user"), item.user);
    object.insert(QStringLiteral("integrity"), item.integrity);
    object.insert(QStringLiteral("protection"), item.protection);
    object.insert(QStringLiteral("threads"), item.threadCount);
    object.insert(QStringLiteral("handles"), item.handleCount);
    object.insert(QStringLiteral("handles_known"), item.handleCountKnown);
    object.insert(QStringLiteral("ws"), qint64(item.workingSetBytes));
    object.insert(QStringLiteral("modules"), item.moduleCount);
    object.insert(QStringLiteral("modules_known"), item.moduleCountKnown);
    object.insert(QStringLiteral("denied"), item.accessDenied);
    object.insert(QStringLiteral("signature"), item.signature);
    return object;
}

} // namespace

// ============================================================ 统计
int Snapshot::listenerCount() const
{
    int count = 0;
    for (const SnapshotEndpoint& entry : endpoints) {
        if (entry.state.contains(QStringLiteral("监听")) || entry.state.contains(QStringLiteral("LISTEN")))
            ++count;
    }
    return count;
}

int Snapshot::deniedProcessCount() const
{
    int count = 0;
    for (const SnapshotProcess& entry : processes) {
        if (entry.accessDenied)
            ++count;
    }
    return count;
}

// ============================================================ 采集
Snapshot captureSnapshot(const SnapshotOptions& options, const SnapshotProgress& progress,
                         std::atomic<bool>* cancel, QString* error)
{
    Snapshot snapshot;
    const auto cancelled = [cancel]() { return cancel && cancel->load(); };
    const auto report = [&progress](int percent, const QString& stage) {
        if (progress)
            progress(percent, stage);
    };

    if (error)
        error->clear();

    const PrivilegeStatus privilege = queryPrivilegeStatus();
    snapshot.meta.version = kSnapshotVersion;
    snapshot.meta.takenAtIso = QDateTime::currentDateTime().toString(Qt::ISODate);
    snapshot.meta.machine = machineName();
    snapshot.meta.user = currentUserName();
    snapshot.meta.elevated = privilege.isElevated;
    snapshot.meta.readOnlyMode = !privilege.debugPrivilegeEnabled;
    snapshot.meta.selfIntegrity = integrityLevelText(privilege.integrity);
    snapshot.meta.redacted = options.redact;

    QHash<QString, QString> signatureCache;
    int signatureChecks = 0;
    const int signatureLimit = options.includeSignatures ? qMax(0, options.signatureLimit) : 0;

    // ---------------- 进程 / 线程
    report(5, QStringLiteral("枚举进程与线程…"));
    struct RawProcess {
        quint32 pid = 0;
        quint32 ppid = 0;
        QString name;
    };
    QVector<RawProcess> raw;
    HANDLE processSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (processSnapshot == INVALID_HANDLE_VALUE) {
        if (error)
            *error = QStringLiteral("CreateToolhelp32Snapshot 失败：%1").arg(win32ErrorText(GetLastError()));
        return snapshot;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(processSnapshot, &entry)) {
        do {
            RawProcess item;
            item.pid = entry.th32ProcessID;
            item.ppid = entry.th32ParentProcessID;
            item.name = QString::fromWCharArray(entry.szExeFile);
            raw.push_back(item);
        } while (Process32NextW(processSnapshot, &entry));
    }
    CloseHandle(processSnapshot);

    // 每个 PID 的线程数：一次线程快照统计，避免逐进程枚举
    QHash<quint32, int> threadCounts;
    HANDLE threadSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (threadSnapshot != INVALID_HANDLE_VALUE) {
        THREADENTRY32 thread{};
        thread.dwSize = sizeof(thread);
        if (Thread32First(threadSnapshot, &thread)) {
            do {
                threadCounts[thread.th32OwnerProcessID] += 1;
            } while (Thread32Next(threadSnapshot, &thread));
        }
        CloseHandle(threadSnapshot);
    }

    report(20, QStringLiteral("读取进程属性…"));
    int index = 0;
    for (const RawProcess& item : raw) {
        if (cancelled()) {
            if (error)
                *error = QStringLiteral("采集已取消。");
            return Snapshot();
        }
        if ((index % 20) == 0)
            report(20 + (raw.isEmpty() ? 0 : int(50.0 * index / raw.size())), QStringLiteral("读取进程属性…"));
        ++index;

        SnapshotProcess process;
        process.pid = item.pid;
        process.ppid = item.ppid;
        process.name = item.name;
        process.threadCount = threadCounts.value(item.pid, 0);

        HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, item.pid);
        if (!handle) {
            process.accessDenied = true;
            process.path = QStringLiteral("拒绝访问");
            process.user = QStringLiteral("拒绝访问");
            process.integrity = QStringLiteral("未知");
            process.protection = QStringLiteral("未知");
            process.signature = QStringLiteral("拒绝访问");
            snapshot.processes.push_back(process);
            continue;
        }

        wchar_t pathBuffer[1024] = {};
        DWORD pathLength = 1024;
        if (QueryFullProcessImageNameW(handle, 0, pathBuffer, &pathLength))
            process.path = QString::fromWCharArray(pathBuffer, int(pathLength));
        else
            process.path = QStringLiteral("拒绝访问");

        process.user = tokenUserName(handle);
        if (process.user.isEmpty())
            process.user = QStringLiteral("拒绝访问");
        process.integrity = integrityLevelText(tokenIntegrity(handle));
        process.protection = protectionText(handle);

        DWORD handleCount = 0;
        if (GetProcessHandleCount(handle, &handleCount)) {
            process.handleCount = int(handleCount);
            process.handleCountKnown = true;
        }

        PROCESS_MEMORY_COUNTERS_EX counters{};
        if (K32GetProcessMemoryInfo(handle, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)))
            process.workingSetBytes = quint64(counters.WorkingSetSize);

        const QString moduleCount = moduleCountText(handle);
        if (!moduleCount.isEmpty()) {
            process.moduleCount = moduleCount.toInt();
            process.moduleCountKnown = true;
        }

        CloseHandle(handle);

        // 命令行走 PEB 读取，读不到就留空（不猜）
        const PebInfo peb = queryProcessPeb(item.pid);
        if (peb.ok)
            process.commandLine = peb.commandLine;

        process.signature = lookupSignature(process.path, &signatureCache, signatureLimit, &signatureChecks);
        snapshot.processes.push_back(process);
    }

    // ---------------- 驱动 / 内核模块
    report(58, QStringLiteral("枚举内核模块…"));
    if (cancelled()) {
        if (error)
            *error = QStringLiteral("采集已取消。");
        return Snapshot();
    }
    const QVector<KernelModuleEntry> kernelModules = queryKernelModules();
    for (const KernelModuleEntry& module : kernelModules) {
        SnapshotDriver driver;
        driver.name = module.baseName;
        driver.baseAddress = module.baseAddress;
        driver.imageSize = module.imageSize;
        driver.signature = module.fullPath.isEmpty()
                              ? QStringLiteral("未校验")
                              : lookupSignature(module.fullPath, &signatureCache, signatureLimit, &signatureChecks);
        snapshot.drivers.push_back(driver);
    }

    // ---------------- 服务
    if (options.includeServices) {
        report(66, QStringLiteral("枚举服务…"));
        SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ENUMERATE_SERVICE);
        if (manager) {
            DWORD bytesNeeded = 0;
            DWORD serviceCount = 0;
            DWORD resume = 0;
            EnumServicesStatusExW(manager, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL, nullptr, 0,
                                  &bytesNeeded, &serviceCount, &resume, nullptr);
            if (bytesNeeded > 0) {
                QVector<quint64> storage(int((bytesNeeded + 7) / 8) + 1, 0);
                resume = 0;
                if (EnumServicesStatusExW(manager, SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_STATE_ALL,
                                          reinterpret_cast<LPBYTE>(storage.data()), bytesNeeded, &bytesNeeded,
                                          &serviceCount, &resume, nullptr)) {
                    auto* services = reinterpret_cast<ENUM_SERVICE_STATUS_PROCESSW*>(storage.data());
                    for (DWORD i = 0; i < serviceCount; ++i) {
                        SnapshotService service;
                        service.name = QString::fromWCharArray(services[i].lpServiceName);
                        service.displayName = QString::fromWCharArray(services[i].lpDisplayName);
                        service.state = stateTextForService(services[i].ServiceStatusProcess.dwCurrentState);
                        service.pid = quint32(services[i].ServiceStatusProcess.dwProcessId);
                        snapshot.services.push_back(service);
                    }
                }
            }
            CloseServiceHandle(manager);
        }
    }

    // ---------------- 启动项
    if (options.includeStartup) {
        report(74, QStringLiteral("枚举启动项…"));
        appendStartupRegistry(&snapshot.startupItems, QStringLiteral("机器"),
                              HKEY_LOCAL_MACHINE, QStringLiteral("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run"),
                              &signatureCache, signatureLimit, &signatureChecks, cancel);
        appendStartupRegistry(&snapshot.startupItems, QStringLiteral("机器(32 位)"),
                              HKEY_LOCAL_MACHINE,
                              QStringLiteral("SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Run"),
                              &signatureCache, signatureLimit, &signatureChecks, cancel);
        appendStartupRegistry(&snapshot.startupItems, QStringLiteral("用户"),
                              HKEY_CURRENT_USER, QStringLiteral("Software\\Microsoft\\Windows\\CurrentVersion\\Run"),
                              &signatureCache, signatureLimit, &signatureChecks, cancel);
        appendStartupFolder(&snapshot.startupItems, QStringLiteral("用户启动文件夹"),
                            startupFolder(CSIDL_STARTUP), &signatureCache, signatureLimit, &signatureChecks);
        appendStartupFolder(&snapshot.startupItems, QStringLiteral("公共启动文件夹"),
                            startupFolder(CSIDL_COMMON_STARTUP), &signatureCache, signatureLimit, &signatureChecks);
    }

    // ---------------- 网络端点
    if (options.includeEndpoints) {
        report(82, QStringLiteral("读取网络端点…"));
        const QVector<TcpConnectionEntry> connections = queryTcpConnections();
        for (const TcpConnectionEntry& connection : connections) {
            SnapshotEndpoint endpoint;
            endpoint.protocol = connection.protocol;
            endpoint.local = QStringLiteral("%1:%2").arg(connection.localAddress).arg(connection.localPort);
            endpoint.remote = QStringLiteral("%1:%2").arg(connection.remoteAddress).arg(connection.remotePort);
            endpoint.state = connection.state;
            endpoint.pid = connection.pid;
            endpoint.processName = connection.processName;
            snapshot.endpoints.push_back(endpoint);
        }
    }

    // ---------------- 窗口摘要
    if (options.includeWindows) {
        report(88, QStringLiteral("枚举窗口…"));
        const QVector<WindowEntry> windows = enumerateTopLevelWindows();
        for (const WindowEntry& window : windows) {
            SnapshotWindow item;
            item.handle = window.handle;
            item.pid = window.pid;
            item.processName = window.processName;
            item.title = window.title;
            item.className = window.className;
            item.stateText = window.stateText;
            item.visible = window.visible;
            snapshot.windows.push_back(item);
        }
    }

    // ---------------- 脱敏
    if (options.redact) {
        report(94, QStringLiteral("脱敏…"));
        for (SnapshotProcess& process : snapshot.processes) {
            process.path = maskPath(process.path);
            process.user = maskUser(process.user);
            if (!process.commandLine.isEmpty())
                process.commandLine = maskPath(process.commandLine);
        }
        for (SnapshotStartup& startup : snapshot.startupItems) {
            startup.command = maskPath(startup.command);
            startup.name = maskUser(startup.name);
        }
        for (SnapshotWindow& window : snapshot.windows) {
            if (!window.title.isEmpty())
                window.title = QStringLiteral("<标题已脱敏>");
        }
        for (SnapshotEndpoint& endpoint : snapshot.endpoints) {
            endpoint.processName = maskUser(endpoint.processName);
        }
        snapshot.meta.user = maskUser(snapshot.meta.user);
        snapshot.meta.machine = QStringLiteral("<机器名已脱敏>");
    }

    report(100, QStringLiteral("完成"));
    return snapshot;
}

// ============================================================ 序列化
QString defaultSnapshotDirectory()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const QString directory = QDir(base).filePath(QStringLiteral("snapshots"));
    QDir().mkpath(directory);
    return directory;
}

bool saveSnapshot(const Snapshot& snapshot, const QString& path, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = QStringLiteral("无法写入 %1：%2").arg(path, file.errorString());
        return false;
    }

    QJsonObject meta;
    meta.insert(QStringLiteral("record"), QStringLiteral("meta"));
    meta.insert(QStringLiteral("snapshot_version"), snapshot.meta.version);
    meta.insert(QStringLiteral("taken_at"), snapshot.meta.takenAtIso);
    meta.insert(QStringLiteral("machine"), snapshot.meta.machine);
    meta.insert(QStringLiteral("user"), snapshot.meta.user);
    meta.insert(QStringLiteral("elevated"), snapshot.meta.elevated);
    meta.insert(QStringLiteral("read_only"), snapshot.meta.readOnlyMode);
    meta.insert(QStringLiteral("self_integrity"), snapshot.meta.selfIntegrity);
    meta.insert(QStringLiteral("redacted"), snapshot.meta.redacted);
    meta.insert(QStringLiteral("processes"), snapshot.processes.size());
    meta.insert(QStringLiteral("drivers"), snapshot.drivers.size());
    meta.insert(QStringLiteral("services"), snapshot.services.size());
    meta.insert(QStringLiteral("startup"), snapshot.startupItems.size());
    meta.insert(QStringLiteral("endpoints"), snapshot.endpoints.size());
    meta.insert(QStringLiteral("windows"), snapshot.windows.size());
    file.write(QJsonDocument(meta).toJson(QJsonDocument::Compact));
    file.write("\n");

    for (const SnapshotProcess& item : snapshot.processes)
        file.write(QJsonDocument(processJson(item)).toJson(QJsonDocument::Compact) + '\n');

    for (const SnapshotDriver& item : snapshot.drivers) {
        QJsonObject object;
        object.insert(QStringLiteral("record"), QStringLiteral("driver"));
        object.insert(QStringLiteral("name"), item.name);
        object.insert(QStringLiteral("base"), qint64(item.baseAddress));
        object.insert(QStringLiteral("size"), qint64(item.imageSize));
        object.insert(QStringLiteral("signature"), item.signature);
        file.write(QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n');
    }

    for (const SnapshotService& item : snapshot.services) {
        QJsonObject object;
        object.insert(QStringLiteral("record"), QStringLiteral("service"));
        object.insert(QStringLiteral("name"), item.name);
        object.insert(QStringLiteral("display"), item.displayName);
        object.insert(QStringLiteral("state"), item.state);
        object.insert(QStringLiteral("pid"), qint64(item.pid));
        file.write(QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n');
    }

    for (const SnapshotStartup& item : snapshot.startupItems) {
        QJsonObject object;
        object.insert(QStringLiteral("record"), QStringLiteral("startup"));
        object.insert(QStringLiteral("scope"), item.scope);
        object.insert(QStringLiteral("name"), item.name);
        object.insert(QStringLiteral("command"), item.command);
        object.insert(QStringLiteral("signature"), item.signature);
        file.write(QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n');
    }

    for (const SnapshotEndpoint& item : snapshot.endpoints) {
        QJsonObject object;
        object.insert(QStringLiteral("record"), QStringLiteral("endpoint"));
        object.insert(QStringLiteral("proto"), item.protocol);
        object.insert(QStringLiteral("local"), item.local);
        object.insert(QStringLiteral("remote"), item.remote);
        object.insert(QStringLiteral("state"), item.state);
        object.insert(QStringLiteral("pid"), qint64(item.pid));
        object.insert(QStringLiteral("process"), item.processName);
        file.write(QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n');
    }

    for (const SnapshotWindow& item : snapshot.windows) {
        QJsonObject object;
        object.insert(QStringLiteral("record"), QStringLiteral("window"));
        object.insert(QStringLiteral("hwnd"), qint64(quint64(item.handle)));
        object.insert(QStringLiteral("pid"), qint64(item.pid));
        object.insert(QStringLiteral("process"), item.processName);
        object.insert(QStringLiteral("title"), item.title);
        object.insert(QStringLiteral("class"), item.className);
        object.insert(QStringLiteral("state"), item.stateText);
        object.insert(QStringLiteral("visible"), item.visible);
        file.write(QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n');
    }

    file.close();
    if (file.error() != QFileDevice::NoError) {
        if (error)
            *error = QStringLiteral("写入快照失败：%1").arg(file.errorString());
        return false;
    }
    return true;
}

bool loadSnapshot(const QString& path, Snapshot* out, QString* error)
{
    if (!out) {
        if (error)
            *error = QStringLiteral("输出对象为空。");
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("无法读取 %1：%2").arg(path, file.errorString());
        return false;
    }

    Snapshot snapshot;
    bool metaRead = false;
    int lineNumber = 0;
    while (!file.atEnd()) {
        const QByteArray line = file.readLine().trimmed();
        ++lineNumber;
        if (line.isEmpty())
            continue;
        QJsonParseError parseError{};
        const QJsonDocument document = QJsonDocument::fromJson(line, &parseError);
        if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
            if (error)
                *error = QStringLiteral("第 %1 行不是合法 JSON：%2").arg(lineNumber).arg(parseError.errorString());
            return false;
        }
        const QJsonObject object = document.object();
        const QString record = object.value(QStringLiteral("record")).toString();

        if (record == QStringLiteral("meta")) {
            snapshot.meta.version = object.value(QStringLiteral("snapshot_version")).toInt(kSnapshotVersion);
            snapshot.meta.takenAtIso = object.value(QStringLiteral("taken_at")).toString();
            snapshot.meta.machine = object.value(QStringLiteral("machine")).toString();
            snapshot.meta.user = object.value(QStringLiteral("user")).toString();
            snapshot.meta.elevated = object.value(QStringLiteral("elevated")).toBool();
            snapshot.meta.readOnlyMode = object.value(QStringLiteral("read_only")).toBool(true);
            snapshot.meta.selfIntegrity = object.value(QStringLiteral("self_integrity")).toString();
            snapshot.meta.redacted = object.value(QStringLiteral("redacted")).toBool();
            metaRead = true;
            continue;
        }
        if (record == QStringLiteral("process")) {
            SnapshotProcess item;
            item.pid = quint32(object.value(QStringLiteral("pid")).toInteger());
            item.ppid = quint32(object.value(QStringLiteral("ppid")).toInteger());
            item.name = object.value(QStringLiteral("name")).toString();
            item.path = object.value(QStringLiteral("path")).toString();
            item.commandLine = object.value(QStringLiteral("cmd")).toString();
            item.user = object.value(QStringLiteral("user")).toString();
            item.integrity = object.value(QStringLiteral("integrity")).toString();
            item.protection = object.value(QStringLiteral("protection")).toString();
            item.threadCount = object.value(QStringLiteral("threads")).toInt();
            item.handleCount = object.value(QStringLiteral("handles")).toInt();
            item.handleCountKnown = object.value(QStringLiteral("handles_known")).toBool();
            item.workingSetBytes = quint64(object.value(QStringLiteral("ws")).toInteger());
            item.moduleCount = object.value(QStringLiteral("modules")).toInt();
            item.moduleCountKnown = object.value(QStringLiteral("modules_known")).toBool();
            item.accessDenied = object.value(QStringLiteral("denied")).toBool();
            item.signature = object.value(QStringLiteral("signature")).toString();
            snapshot.processes.push_back(item);
            continue;
        }
        if (record == QStringLiteral("driver")) {
            SnapshotDriver item;
            item.name = object.value(QStringLiteral("name")).toString();
            item.baseAddress = quint64(object.value(QStringLiteral("base")).toInteger());
            item.imageSize = quint64(object.value(QStringLiteral("size")).toInteger());
            item.signature = object.value(QStringLiteral("signature")).toString();
            snapshot.drivers.push_back(item);
            continue;
        }
        if (record == QStringLiteral("service")) {
            SnapshotService item;
            item.name = object.value(QStringLiteral("name")).toString();
            item.displayName = object.value(QStringLiteral("display")).toString();
            item.state = object.value(QStringLiteral("state")).toString();
            item.pid = quint32(object.value(QStringLiteral("pid")).toInteger());
            snapshot.services.push_back(item);
            continue;
        }
        if (record == QStringLiteral("startup")) {
            SnapshotStartup item;
            item.scope = object.value(QStringLiteral("scope")).toString();
            item.name = object.value(QStringLiteral("name")).toString();
            item.command = object.value(QStringLiteral("command")).toString();
            item.signature = object.value(QStringLiteral("signature")).toString();
            snapshot.startupItems.push_back(item);
            continue;
        }
        if (record == QStringLiteral("endpoint")) {
            SnapshotEndpoint item;
            item.protocol = object.value(QStringLiteral("proto")).toString();
            item.local = object.value(QStringLiteral("local")).toString();
            item.remote = object.value(QStringLiteral("remote")).toString();
            item.state = object.value(QStringLiteral("state")).toString();
            item.pid = quint32(object.value(QStringLiteral("pid")).toInteger());
            item.processName = object.value(QStringLiteral("process")).toString();
            snapshot.endpoints.push_back(item);
            continue;
        }
        if (record == QStringLiteral("window")) {
            SnapshotWindow item;
            item.handle = quintptr(quint64(object.value(QStringLiteral("hwnd")).toInteger()));
            item.pid = quint32(object.value(QStringLiteral("pid")).toInteger());
            item.processName = object.value(QStringLiteral("process")).toString();
            item.title = object.value(QStringLiteral("title")).toString();
            item.className = object.value(QStringLiteral("class")).toString();
            item.stateText = object.value(QStringLiteral("state")).toString();
            item.visible = object.value(QStringLiteral("visible")).toBool();
            snapshot.windows.push_back(item);
            continue;
        }
        // 未知记录类型：忽略（向前兼容），但 meta 缺失视为坏文件
    }

    if (!metaRead) {
        if (error)
            *error = QStringLiteral("%1 缺少 meta 行，不是 SudoNative 快照文件。").arg(path);
        return false;
    }
    if (snapshot.meta.version != kSnapshotVersion && error) {
        *error = QStringLiteral("注意：快照版本 %1 与当前版本 %2 不一致，按兼容方式加载。")
                     .arg(snapshot.meta.version)
                     .arg(kSnapshotVersion);
    }
    *out = snapshot;
    return true;
}

QString snapshotSummaryText(const Snapshot& snapshot)
{
    if (snapshot.isEmpty())
        return QStringLiteral("（空快照）");
    const QString taken = snapshot.meta.takenAtIso.isEmpty()
                              ? QStringLiteral("时间未知")
                              : QDateTime::fromString(snapshot.meta.takenAtIso, Qt::ISODate)
                                    .toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    return QStringLiteral("%1 · 进程 %2（拒绝访问 %3）· 服务 %4 · 驱动 %5 · 启动项 %6 · 监听 %7 · 窗口 %8%9")
        .arg(taken)
        .arg(snapshot.processes.size())
        .arg(snapshot.deniedProcessCount())
        .arg(snapshot.services.size())
        .arg(snapshot.drivers.size())
        .arg(snapshot.startupItems.size())
        .arg(snapshot.listenerCount())
        .arg(snapshot.windows.size())
        .arg(snapshot.meta.redacted ? QStringLiteral(" · 已脱敏") : QString());
}

// ============================================================ 脱敏
QString maskPath(const QString& path)
{
    if (path.isEmpty() || path == QStringLiteral("拒绝访问"))
        return path;
    // 命令行为整串时只保留可执行文件名，避免泄露参数里的路径
    const QString fileName = QFileInfo(path.trimmed()).fileName();
    if (fileName.isEmpty())
        return QStringLiteral("<路径已脱敏>");
    if (path.startsWith(QStringLiteral("\\\\")))
        return QStringLiteral("\\\\…\\%1").arg(fileName);
    if (path.size() >= 2 && path.at(1) == QLatin1Char(':'))
        return QStringLiteral("%1:\\…\\%2").arg(path.left(1).toUpper(), fileName);
    return QStringLiteral("…\\%1").arg(fileName);
}

QString maskUser(const QString& user)
{
    if (user.isEmpty())
        return user;
    return QStringLiteral("<user>");
}

} // namespace Sn
