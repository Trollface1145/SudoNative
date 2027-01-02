#include "Core/ProcessSampler.h"

#include <QDateTime>
#include <QMutexLocker>
#include <QPair>
#include <QSet>

#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <winver.h>

namespace Sn {

namespace {

using NtQueryInformationProcessFn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
using NtQuerySystemInformationFn = LONG(NTAPI*)(ULONG, PVOID, ULONG, PULONG);

constexpr ULONG kProcessBasicInformation = 0;
constexpr ULONG kProcessWow64Information = 26;
constexpr ULONG kProcessHandleCountInfo = 20;
constexpr ULONG kSystemProcessInformation = 5;

// 线程状态：ThreadState=Waiting(5) 且 WaitReason=Suspended(5) 即被挂起
constexpr ULONG kThreadStateWaiting = 5;
constexpr ULONG kWaitReasonSuspended = 5;

// 自备 NT 结构：winternl.h 里的同名结构只声明了部分字段，这里按 NT 实际布局重写
struct SnClientId {
    HANDLE UniqueProcess;
    HANDLE UniqueThread;
};

struct SnUnicodeString {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR Buffer;
};

struct SystemThreadInformation {
    LARGE_INTEGER KernelTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER CreateTime;
    ULONG WaitTime;
    PVOID StartAddress;
    SnClientId ClientId;
    LONG Priority;
    LONG BasePriority;
    ULONG ContextSwitches;
    ULONG ThreadState;
    ULONG WaitReason;
};

static_assert(sizeof(SystemThreadInformation) == 0x50, "SYSTEM_THREAD_INFORMATION 布局必须与 NT 一致");

struct SystemProcessInformation {
    ULONG NextEntryOffset;
    ULONG NumberOfThreads;
    LARGE_INTEGER WorkingSetPrivateSize;
    ULONG HardFaultCount;
    ULONG NumberOfThreadsHighWatermark;
    ULONGLONG CycleTime;
    LARGE_INTEGER CreateTime;
    LARGE_INTEGER UserTime;
    LARGE_INTEGER KernelTime;
    SnUnicodeString ImageName;
    LONG BasePriority;
    HANDLE UniqueProcessId;
    HANDLE InheritedFromUniqueProcessId;
    ULONG HandleCount;
    ULONG SessionId;
    ULONG_PTR UniqueProcessKey;
    SIZE_T PeakVirtualSize;
    SIZE_T VirtualSize;
    ULONG PageFaultCount;
    SIZE_T PeakWorkingSetSize;
    SIZE_T WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage;
    SIZE_T QuotaPagedPoolUsage;
    SIZE_T QuotaPeakNonPagedPoolUsage;
    SIZE_T QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage;
    SIZE_T PeakPagefileUsage;
    SIZE_T PrivatePageCount;
    LARGE_INTEGER ReadOperationCount;
    LARGE_INTEGER WriteOperationCount;
    LARGE_INTEGER OtherOperationCount;
    LARGE_INTEGER ReadTransferCount;
    LARGE_INTEGER WriteTransferCount;
    LARGE_INTEGER OtherTransferCount;
    SystemThreadInformation Threads[1];
};

struct ProcessBasicInfo {
    PVOID Reserved1;
    PVOID PebBaseAddress;
    PVOID Reserved2[2];
    ULONG_PTR UniqueProcessId;
    PVOID Reserved3;
};

NtQueryInformationProcessFn resolveNtQueryInformationProcess()
{
    static NtQueryInformationProcessFn fn = nullptr;
    static bool resolved = false;
    if (!resolved) {
        resolved = true;
        const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (ntdll) {
            fn = reinterpret_cast<NtQueryInformationProcessFn>(
                reinterpret_cast<void*>(GetProcAddress(ntdll, "NtQueryInformationProcess")));
        }
    }
    return fn;
}

NtQuerySystemInformationFn resolveNtQuerySystemInformation()
{
    static NtQuerySystemInformationFn fn = nullptr;
    static bool resolved = false;
    if (!resolved) {
        resolved = true;
        const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (ntdll) {
            fn = reinterpret_cast<NtQuerySystemInformationFn>(
                reinterpret_cast<void*>(GetProcAddress(ntdll, "NtQuerySystemInformation")));
        }
    }
    return fn;
}

// 一次 NtQuerySystemInformation 拿到全部进程的线程状态，用于判定“挂起进程”。
// 失败时返回空表，调用方按“未知”处理，不影响其他字段。
QHash<quint32, bool> querySuspendedProcesses()
{
    QHash<quint32, bool> result;
    const NtQuerySystemInformationFn fn = resolveNtQuerySystemInformation();
    if (!fn)
        return result;

    ULONG size = 512 * 1024;
    QByteArray buffer;
    LONG status = 0;
    for (int attempt = 0; attempt < 6; ++attempt) {
        buffer.resize(static_cast<int>(size));
        ULONG returned = 0;
        status = fn(kSystemProcessInformation, buffer.data(), size, &returned);
        if (status == 0)
            break;
        if (static_cast<ULONG>(status) != 0xC0000004UL) // STATUS_INFO_LENGTH_MISMATCH
            return result;
        size = qMax<ULONG>(size * 2, returned + 64 * 1024);
        if (size > 64 * 1024 * 1024)
            return result;
    }
    if (status != 0)
        return result;

    const auto* cursor = reinterpret_cast<const SystemProcessInformation*>(buffer.constData());
    const int total = buffer.size();
    while (true) {
        const auto* entry = cursor;
        const quint32 pid = static_cast<quint32>(reinterpret_cast<ULONG_PTR>(entry->UniqueProcessId));
        const ULONG threads = entry->NumberOfThreads;

        bool allSuspended = threads > 0;
        if (allSuspended) {
            const auto* threadArray = entry->Threads;
            for (ULONG index = 0; index < threads; ++index) {
                const SystemThreadInformation& thread = threadArray[index];
                if (!(thread.ThreadState == kThreadStateWaiting && thread.WaitReason == kWaitReasonSuspended)) {
                    allSuspended = false;
                    break;
                }
            }
        }
        if (threads > 0)
            result.insert(pid, allSuspended);

        if (entry->NextEntryOffset == 0)
            break;
        const auto* next = reinterpret_cast<const char*>(entry) + entry->NextEntryOffset;
        if (next <= reinterpret_cast<const char*>(entry)
            || next >= buffer.constData() + total)
            break;
        cursor = reinterpret_cast<const SystemProcessInformation*>(next);
    }
    return result;
}

BOOL __stdcall collectWindowProc(HWND window, LPARAM param)
{
    auto* context = reinterpret_cast<QPair<QSet<quint32>*, QSet<quint32>*>*>(param);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid == 0)
        return TRUE;
    // 顶层窗口里排除仅消息窗口：要求可见且带标题，避免把大量空壳窗口算成“有界面”
    if (IsWindowVisible(window) && GetWindowTextLengthW(window) > 0)
        context->first->insert(pid);
    return TRUE;
}

// 一次枚举得到“有可见窗口的进程集合”与“前台进程”，供进程归类使用
struct WindowSnapshot {
    QSet<quint32> pidsWithVisibleWindow;
    quint32 foregroundPid = 0;
};

WindowSnapshot collectWindowSnapshot()
{
    WindowSnapshot snapshot;
    QSet<quint32> unused;
    QPair<QSet<quint32>*, QSet<quint32>*> context(&snapshot.pidsWithVisibleWindow, &unused);
    EnumWindows(&collectWindowProc, reinterpret_cast<LPARAM>(&context));

    const HWND foreground = GetForegroundWindow();
    if (foreground) {
        DWORD pid = 0;
        GetWindowThreadProcessId(foreground, &pid);
        snapshot.foregroundPid = pid;
    }
    return snapshot;
}

quint64 filetimeToU64(const FILETIME& ft){
    ULARGE_INTEGER value;
    value.LowPart = ft.dwLowDateTime;
    value.HighPart = ft.dwHighDateTime;
    return value.QuadPart;
}

bool readRemote(HANDLE process, quint64 address, void* buffer, SIZE_T size)
{
    if (address == 0 || size == 0)
        return false;
    SIZE_T read = 0;
    if (!ReadProcessMemory(process, reinterpret_cast<LPCVOID>(static_cast<ULONG_PTR>(address)), buffer, size, &read))
        return false;
    return read == size;
}

bool readCommandLineNative64(HANDLE process, QString* out)
{
    const NtQueryInformationProcessFn fn = resolveNtQueryInformationProcess();
    if (!fn)
        return false;

    ProcessBasicInfo info{};
    if (fn(process, kProcessBasicInformation, &info, sizeof(info), nullptr) != 0)
        return false;
    if (!info.PebBaseAddress)
        return false;

    quint64 paramsAddress = 0;
    if (!readRemote(process, reinterpret_cast<quint64>(info.PebBaseAddress) + 0x20, &paramsAddress,
                    sizeof(paramsAddress)))
        return false;
    if (paramsAddress == 0)
        return false;

    struct UnicodeString64 {
        USHORT Length;
        USHORT MaximumLength;
        quint32 Padding;
        quint64 Buffer;
    };
    UnicodeString64 us{};
    if (!readRemote(process, paramsAddress + 0x70, &us, sizeof(us)))
        return false;
    if (us.Length == 0 || us.Buffer == 0 || us.Length > 0x7FFE)
        return false;

    QByteArray raw(static_cast<int>(us.Length) + 2, 0);
    if (!readRemote(process, us.Buffer, raw.data(), us.Length))
        return false;

    *out = QString::fromUtf16(reinterpret_cast<const char16_t*>(raw.constData()), us.Length / 2);
    return true;
}

bool readCommandLineWow64(HANDLE process, QString* out)
{
    const NtQueryInformationProcessFn fn = resolveNtQueryInformationProcess();
    if (!fn)
        return false;

    ULONG_PTR peb32 = 0;
    if (fn(process, kProcessWow64Information, &peb32, sizeof(peb32), nullptr) != 0 || peb32 == 0)
        return false;

    quint32 paramsAddress = 0;
    if (!readRemote(process, static_cast<quint64>(peb32) + 0x10, &paramsAddress, sizeof(paramsAddress)))
        return false;
    if (paramsAddress == 0)
        return false;

    struct UnicodeString32 {
        USHORT Length;
        USHORT MaximumLength;
        quint32 Buffer;
    };
    UnicodeString32 us{};
    if (!readRemote(process, static_cast<quint64>(paramsAddress) + 0x40, &us, sizeof(us)))
        return false;
    if (us.Length == 0 || us.Buffer == 0 || us.Length > 0x7FFE)
        return false;

    QByteArray raw(static_cast<int>(us.Length) + 2, 0);
    if (!readRemote(process, us.Buffer, raw.data(), us.Length))
        return false;

    *out = QString::fromUtf16(reinterpret_cast<const char16_t*>(raw.constData()), us.Length / 2);
    return true;
}

QString machineText(USHORT machine)
{
    switch (machine) {
    case IMAGE_FILE_MACHINE_I386:   return QStringLiteral("x86");
    case IMAGE_FILE_MACHINE_AMD64:  return QStringLiteral("x64");
    case IMAGE_FILE_MACHINE_ARM64:  return QStringLiteral("ARM64");
    case IMAGE_FILE_MACHINE_ARM:    return QStringLiteral("ARM");
    default:                        return QStringLiteral("未知");
    }
}

QString priorityClassText(DWORD priorityClass)
{
    switch (priorityClass) {
    case IDLE_PRIORITY_CLASS:          return QStringLiteral("空闲");
    case BELOW_NORMAL_PRIORITY_CLASS:  return QStringLiteral("低于正常");
    case NORMAL_PRIORITY_CLASS:        return QStringLiteral("普通");
    case ABOVE_NORMAL_PRIORITY_CLASS:  return QStringLiteral("高于正常");
    case HIGH_PRIORITY_CLASS:          return QStringLiteral("高");
    case REALTIME_PRIORITY_CLASS:      return QStringLiteral("实时");
    default:                           return QString();
    }
}

// 版本信息（文件说明 / 公司）按路径缓存，避免每次采样都读盘
struct VersionInfo {
    QString description;
    QString company;
};

VersionInfo readVersionInfo(const QString& path)
{
    VersionInfo info;
    if (path.isEmpty())
        return info;

    const std::wstring wide = path.toStdWString();
    DWORD handle = 0;
    const DWORD size = GetFileVersionInfoSizeW(wide.c_str(), &handle);
    if (size == 0)
        return info;

    QByteArray buffer(static_cast<int>(size), 0);
    if (!GetFileVersionInfoW(wide.c_str(), 0, size, buffer.data()))
        return info;

    struct Translation {
        WORD language;
        WORD codePage;
    };
    Translation* translation = nullptr;
    UINT translationSize = 0;
    if (!VerQueryValueW(buffer.data(), L"\\VarFileInfo\\Translation",
                        reinterpret_cast<void**>(&translation), &translationSize)
        || translationSize < sizeof(Translation) || !translation)
        return info;

    const QString block = QStringLiteral("\\StringFileInfo\\%1%2%3\\%4")
                              .arg(translation->language, 4, 16, QLatin1Char('0'))
                              .arg(translation->codePage, 4, 16, QLatin1Char('0'));
    auto query = [&](const QString& key) -> QString {
        wchar_t* value = nullptr;
        UINT length = 0;
        const std::wstring sub = (block + QLatin1Char('\\') + key).toStdWString();
        if (!VerQueryValueW(buffer.data(), sub.c_str(), reinterpret_cast<void**>(&value), &length) || !value)
            return QString();
        return QString::fromWCharArray(value).trimmed();
    };
    info.description = query(QStringLiteral("FileDescription"));
    info.company = query(QStringLiteral("CompanyName"));
    return info;
}


bool queryTokenInfo(HANDLE process, QString* userName, IntegrityLevel* level)
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token))
        return false;

    bool ok = false;

    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    if (size > 0) {
        QByteArray buffer(static_cast<int>(size), 0);
        if (GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
            const auto* user = reinterpret_cast<const TOKEN_USER*>(buffer.constData());
            wchar_t name[256] = {};
            wchar_t domain[256] = {};
            DWORD nameLen = 256;
            DWORD domainLen = 256;
            SID_NAME_USE use = SidTypeUnknown;
            if (LookupAccountSidW(nullptr, user->User.Sid, name, &nameLen, domain, &domainLen, &use)) {
                const QString account = QString::fromWCharArray(name);
                const QString accountDomain = QString::fromWCharArray(domain);
                if (accountDomain.isEmpty())
                    *userName = account;
                else
                    *userName = QStringLiteral("%1\\%2").arg(accountDomain, account);
                ok = true;
            }
        }
    }

    size = 0;
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &size);
    if (size > 0) {
        QByteArray buffer(static_cast<int>(size), 0);
        if (GetTokenInformation(token, TokenIntegrityLevel, buffer.data(), size, &size)) {
            const auto* label = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buffer.constData());
            const DWORD count = *GetSidSubAuthorityCount(label->Label.Sid);
            if (count > 0) {
                const DWORD rid = *GetSidSubAuthority(label->Label.Sid, count - 1);
                if (rid < SECURITY_MANDATORY_LOW_RID)
                    *level = IntegrityLevel::Untrusted;
                else if (rid < SECURITY_MANDATORY_MEDIUM_RID)
                    *level = IntegrityLevel::Low;
                else if (rid < SECURITY_MANDATORY_MEDIUM_PLUS_RID)
                    *level = IntegrityLevel::Medium;
                else if (rid < SECURITY_MANDATORY_HIGH_RID)
                    *level = IntegrityLevel::MediumPlus;
                else if (rid < SECURITY_MANDATORY_SYSTEM_RID)
                    *level = IntegrityLevel::High;
                else if (rid < SECURITY_MANDATORY_PROTECTED_PROCESS_RID)
                    *level = IntegrityLevel::System;
                else
                    *level = IntegrityLevel::Protected;
                ok = true;
            }
        }
    }

    CloseHandle(token);
    return ok;
}

bool queryHandleCount(HANDLE process, quint32* count)
{
    DWORD handles = 0;
    if (GetProcessHandleCount(process, &handles)) {
        *count = handles;
        return true;
    }
    const NtQueryInformationProcessFn fn = resolveNtQueryInformationProcess();
    if (fn) {
        ULONG value = 0;
        if (fn(process, kProcessHandleCountInfo, &value, sizeof(value), nullptr) == 0) {
            *count = value;
            return true;
        }
    }
    return false;
}

} // namespace

ProcessSampler::ProcessSampler(QObject* parent)
    : QThread(parent)
{
}

ProcessSampler::~ProcessSampler()
{
    stopSampling();
}

void ProcessSampler::startSampling(int intervalMs)
{
    {
        QMutexLocker locker(&m_mutex);
        m_intervalMs = intervalMs > 0 ? intervalMs : 1000;
        m_stop = false;
        m_paused = false;
        m_refreshRequested = false;
    }
    if (!isRunning())
        start();
    else
        m_wait.wakeAll();
}

void ProcessSampler::stopSampling()
{
    {
        QMutexLocker locker(&m_mutex);
        m_stop = true;
        m_paused = false;
    }
    m_wait.wakeAll();
    if (isRunning())
        wait(3000);
    m_prevCpu.clear();
    m_cmdLineCache.clear();
    m_userCache.clear();
    m_integrityCache.clear();
    m_pathCache.clear();
    m_firstSample = true;
    m_prevStamp = 0;
}

void ProcessSampler::setInterval(int intervalMs)
{
    QMutexLocker locker(&m_mutex);
    m_intervalMs = intervalMs > 0 ? intervalMs : 1000;
    m_wait.wakeAll();
}

int ProcessSampler::interval() const
{
    QMutexLocker locker(&m_mutex);
    return m_intervalMs;
}

void ProcessSampler::setPaused(bool paused)
{
    {
        QMutexLocker locker(&m_mutex);
        m_paused = paused;
    }
    m_wait.wakeAll();
}

bool ProcessSampler::isPaused() const
{
    QMutexLocker locker(&m_mutex);
    return m_paused;
}

void ProcessSampler::requestRefresh()
{
    {
        QMutexLocker locker(&m_mutex);
        m_refreshRequested = true;
    }
    m_wait.wakeAll();
}

void ProcessSampler::run()
{
    for (;;) {
        bool stop = false;
        bool paused = false;
        int intervalMs = 1000;
        {
            QMutexLocker locker(&m_mutex);
            stop = m_stop;
            paused = m_paused;
            intervalMs = m_intervalMs;
        }
        if (stop)
            break;

        if (!paused)
            collectOnce();

        QMutexLocker locker(&m_mutex);
        if (m_stop)
            break;
        bool immediate = m_refreshRequested;
        m_refreshRequested = false;
        if (!immediate)
            m_wait.wait(&m_mutex, static_cast<unsigned long>(intervalMs));
    }
}

void ProcessSampler::collectOnce()
{
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();

    SystemSample system;
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory)) {
        system.totalPhysBytes = memory.ullTotalPhys;
        system.usedPhysBytes = memory.ullTotalPhys - memory.ullAvailPhys;
        if (system.totalPhysBytes > 0)
            system.memPercent = static_cast<double>(system.usedPhysBytes) * 100.0
                                / static_cast<double>(system.totalPhysBytes);
    }

    FILETIME idleFt{}, kernelFt{}, userFt{};
    const bool systemTimesOk = GetSystemTimes(&idleFt, &kernelFt, &userFt) != 0;
    const quint64 idleTicks = systemTimesOk ? filetimeToU64(idleFt) : 0;
    const quint64 kernelTicks = systemTimesOk ? filetimeToU64(kernelFt) : 0;
    const quint64 userTicks = systemTimesOk ? filetimeToU64(userFt) : 0;

    if (systemTimesOk && m_prevStamp != 0) {
        const quint64 deltaTotal = (kernelTicks - m_prevKernel) + (userTicks - m_prevUserTicks);
        const quint64 deltaIdle = idleTicks - m_prevIdle;
        if (deltaTotal > 0) {
            const quint64 busy = deltaTotal > deltaIdle ? deltaTotal - deltaIdle : 0;
            system.cpuPercent = static_cast<double>(busy) * 100.0 / static_cast<double>(deltaTotal);
            system.cpuKnown = true;
        }
    }
    if (systemTimesOk) {
        m_prevIdle = idleTicks;
        m_prevKernel = kernelTicks;
        m_prevUserTicks = userTicks;
    }

    const qint64 elapsedMs = m_prevStamp != 0 ? (nowMs - m_prevStamp) : 0;
    const int cores = qMax(1, QThread::idealThreadCount());

    // 归类所需的两个一次性快照：线程挂起状态 + 窗口归属（每秒各一次，成本很低）
    const QHash<quint32, bool> suspendedMap = querySuspendedProcesses();
    const WindowSnapshot windows = collectWindowSnapshot();

    QVector<ProcessSample> list;
    QHash<quint32, bool> alive;

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        emit samplingError(QStringLiteral("枚举进程失败：%1").arg(win32ErrorText(GetLastError())));
        m_prevStamp = nowMs;
        emit snapshotReady(QVector<Sn::ProcessSample>(), system, m_firstSample);
        return;
    }

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            ProcessSample sample;
            sample.pid = entry.th32ProcessID;
            sample.ppid = entry.th32ParentProcessID;
            sample.name = QString::fromWCharArray(entry.szExeFile);
            sample.threadCount = entry.cntThreads;
            alive.insert(sample.pid, true);

            const auto suspendedIt = suspendedMap.constFind(sample.pid);
            if (suspendedIt != suspendedMap.constEnd()) {
                sample.suspended = suspendedIt.value();
                sample.threadStateKnown = true;
            }
            sample.hasVisibleWindow = windows.pidsWithVisibleWindow.contains(sample.pid);
            sample.isForeground = windows.foregroundPid != 0 && windows.foregroundPid == sample.pid;

            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, sample.pid);
            if (!process) {
                sample.accessDenied = true;
                sample.pathDenied = true;
                sample.commandLineDenied = true;
                sample.memoryKnown = false;
                sample.cpuKnown = false;
                sample.handleCountKnown = false;
                list.append(sample);
                continue;
            }

            const bool cachedPath = m_pathCache.contains(sample.pid);
            if (cachedPath) {
                sample.path = m_pathCache.value(sample.pid);
                sample.pathDenied = sample.path.isEmpty();
            } else {
                wchar_t imagePath[32768] = {};
                DWORD size = 32768;
                if (QueryFullProcessImageNameW(process, 0, imagePath, &size)) {
                    sample.path = QString::fromWCharArray(imagePath);
                    sample.pathDenied = false;
                    m_pathCache.insert(sample.pid, sample.path);
                } else {
                    sample.pathDenied = true;
                    m_pathCache.insert(sample.pid, QString());
                }
            }

            if (!sample.path.isEmpty()) {
                const auto cachedVersion = m_versionCache.constFind(sample.path);
                if (cachedVersion != m_versionCache.constEnd()) {
                    sample.description = cachedVersion->description;
                    sample.company = cachedVersion->company;
                } else {
                    const VersionInfo info = readVersionInfo(sample.path);
                    VersionInfoCache cache;
                    cache.description = info.description;
                    cache.company = info.company;
                    m_versionCache.insert(sample.path, cache);
                    sample.description = info.description;
                    sample.company = info.company;
                }
            }

            FILETIME creation{}, exitTime{}, kernel{}, userTime{};
            quint64 processTicks = 0;
            if (GetProcessTimes(process, &creation, &exitTime, &kernel, &userTime)) {
                processTicks = filetimeToU64(kernel) + filetimeToU64(userTime);
                ULARGE_INTEGER createValue;
                createValue.LowPart = creation.dwLowDateTime;
                createValue.HighPart = creation.dwHighDateTime;
                const quint64 unix100ns = createValue.QuadPart >= 116444736000000000ULL
                                              ? createValue.QuadPart - 116444736000000000ULL
                                              : 0;
                sample.startTimeSec = static_cast<qint64>(unix100ns / 10000000ULL);
                // 保留 100ns 精度：结束进程 / 树 / Ring 0 校验都靠它认“同一个进程”
                sample.startTimeQuad = static_cast<qint64>(createValue.QuadPart);

                const CpuState previous = m_prevCpu.value(sample.pid);
                if (m_prevStamp != 0 && previous.valid && elapsedMs > 0 && processTicks >= previous.ticks) {
                    const quint64 deltaTicks = processTicks - previous.ticks;
                    const double oneCoreFraction =
                        static_cast<double>(deltaTicks) / (static_cast<double>(elapsedMs) * 10000.0);
                    sample.cpuPercent = qBound(0.0, oneCoreFraction / static_cast<double>(cores) * 100.0, 100.0);
                    sample.cpuKnown = true;
                }
            }

            CpuState state;
            state.ticks = processTicks;
            state.valid = processTicks > 0;
            m_prevCpu.insert(sample.pid, state);

            if (queryHandleCount(process, &sample.handleCount))
                sample.handleCountKnown = true;

            DWORD session = 0;
            if (ProcessIdToSessionId(sample.pid, &session)) {
                sample.sessionId = session;
                sample.sessionKnown = true;
            }

            const DWORD priorityClass = GetPriorityClass(process);
            if (priorityClass != 0)
                sample.priorityText = priorityClassText(priorityClass);

            USHORT processMachine = IMAGE_FILE_MACHINE_UNKNOWN;
            USHORT nativeMachine = IMAGE_FILE_MACHINE_UNKNOWN;
            if (IsWow64Process2(process, &processMachine, &nativeMachine)) {
                if (processMachine != IMAGE_FILE_MACHINE_UNKNOWN)
                    sample.architecture = machineText(processMachine);
                else
                    sample.architecture = machineText(nativeMachine);
            }

            PROCESS_PROTECTION_LEVEL_INFORMATION protection{};
            if (GetProcessInformation(process, ProcessProtectionLevelInfo, &protection, sizeof(protection))) {
                // PS_PROTECTION：低 3 位是保护类型（0=未保护），4~7 位是签名者。
                // Win10 1809+ 对“未保护”进程返回 0xFFFFFFFE 之类的哨兵值，不能只看 “!= 0”。
                const DWORD level = protection.ProtectionLevel;
                const bool sentinel = (level == 0xFFFFFFFFu || level == 0xFFFFFFFEu);
                sample.isProtected = !sentinel && (level & 0x7u) != 0;
            }

            if (m_userCache.contains(sample.pid)) {
                sample.userName = m_userCache.value(sample.pid);
                sample.integrity = m_integrityCache.value(sample.pid, IntegrityLevel::Unknown);
            } else {
                QString user;
                IntegrityLevel level = IntegrityLevel::Unknown;
                if (queryTokenInfo(process, &user, &level)) {
                    sample.userName = user;
                    sample.integrity = level;
                    m_userCache.insert(sample.pid, user);
                    m_integrityCache.insert(sample.pid, level);
                }
            }

            // 内存与命令行需要更强的访问权限，单独尝试
            HANDLE full = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, sample.pid);
            if (full) {
                PROCESS_MEMORY_COUNTERS_EX counters{};
                if (GetProcessMemoryInfo(full, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                                         sizeof(counters))) {
                    sample.workingSetBytes = counters.WorkingSetSize;
                    sample.privateBytes = counters.PrivateUsage;
                    sample.peakWorkingSetBytes = counters.PeakWorkingSetSize;
                    sample.pageFaultCount = counters.PageFaultCount;
                    sample.memoryKnown = true;
                }

                // 虚拟地址空间大小：ProcessVmCounters（VM_COUNTERS_EX 的前三个字段）
                {
                    QByteArray vmBuffer(256, 0);
                    ULONG returned = 0;
                    const NtQueryInformationProcessFn fn = resolveNtQueryInformationProcess();
                    if (fn && fn(full, 3, vmBuffer.data(), static_cast<ULONG>(vmBuffer.size()), &returned) == 0) {
                        const auto* values = reinterpret_cast<const SIZE_T*>(vmBuffer.constData());
                        sample.virtualSizeBytes = values[1];
                        sample.vmKnown = sample.virtualSizeBytes > 0;
                        if (sample.peakWorkingSetBytes == 0)
                            sample.peakWorkingSetBytes = values[3];
                    }
                }

                IO_COUNTERS ioCounters{};
                if (GetProcessIoCounters(full, &ioCounters)) {
                    sample.ioReadBytes = ioCounters.ReadTransferCount;
                    sample.ioWriteBytes = ioCounters.WriteTransferCount;
                    sample.ioKnown = true;
                }

                const DWORD gdi = GetGuiResources(full, GR_GDIOBJECTS);                const DWORD userObjects = GetGuiResources(full, GR_USEROBJECTS);
                if (gdi != 0 || userObjects != 0) {
                    sample.gdiObjects = gdi;
                    sample.userObjects = userObjects;
                    sample.guiResourcesKnown = true;
                }
                if (m_cmdLineCache.contains(sample.pid)) {
                    const QString cached = m_cmdLineCache.value(sample.pid);
                    sample.commandLine = cached;
                    sample.commandLineDenied = cached.isEmpty();
                } else {
                    QString commandLine;
                    const bool wow64 = processMachine == IMAGE_FILE_MACHINE_I386;
                    const bool ok = wow64 ? readCommandLineWow64(full, &commandLine)
                                          : readCommandLineNative64(full, &commandLine);
                    if (ok && !commandLine.isEmpty()) {
                        sample.commandLine = commandLine;
                        m_cmdLineCache.insert(sample.pid, commandLine);
                    } else {
                        sample.commandLineDenied = true;
                        m_cmdLineCache.insert(sample.pid, QString());
                    }
                }
                CloseHandle(full);
            } else {
                sample.memoryKnown = false;
                sample.commandLineDenied = !m_cmdLineCache.contains(sample.pid)
                                              || m_cmdLineCache.value(sample.pid).isEmpty();
            }

            CloseHandle(process);
            list.append(sample);
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);

    // 补齐父进程名（PPID 反查，一次采样内完成）
    {
        QHash<quint32, QString> nameByPid;
        for (const ProcessSample& sample : list)
            nameByPid.insert(sample.pid, sample.name);
        for (ProcessSample& sample : list) {
            const auto it = nameByPid.constFind(sample.ppid);
            if (it != nameByPid.constEnd())
                sample.parentName = it.value();
        }
    }

    // 清理已消失进程的缓存，避免长时间运行后缓存膨胀
    QSet<quint32> aliveKeys;
    for (auto it = alive.constBegin(); it != alive.constEnd(); ++it)
        aliveKeys.insert(it.key());
    for (auto it = m_prevCpu.begin(); it != m_prevCpu.end();) {
        if (!aliveKeys.contains(it.key()))
            it = m_prevCpu.erase(it);
        else
            ++it;
    }

    m_prevStamp = nowMs;
    const bool first = m_firstSample;
    m_firstSample = false;

    emit snapshotReady(list, system, first);
}

} // namespace Sn
