#include "Core/ProcessDebug.h"

#include <QDateTime>

#include <windows.h>
#include <winternl.h>
#include <psapi.h>
#include <tlhelp32.h>

#include "Core/NativeApi.h"
#include "Core/Privilege.h"
#include "Core/Types.h"

namespace Sn {

namespace {

#ifndef SystemExtendedHandleInformation
#define SystemExtendedHandleInformation 64
#endif

struct SnHandleEntryInfo {
    PVOID Object;
    ULONG_PTR UniqueProcessId;
    ULONG_PTR HandleValue;
    ULONG GrantedAccess;
    USHORT CreatorBackTraceIndex;
    USHORT ObjectTypeIndex;
    ULONG HandleAttributes;
    ULONG Reserved;
};

struct SnHandleInfoEx {
    ULONG_PTR NumberOfHandles;
    ULONG_PTR Reserved;
    SnHandleEntryInfo Handles[1];
};

using NtQuerySystemInformationFn = LONG(WINAPI*)(ULONG, PVOID, ULONG, PULONG);
using NtSuspendProcessFn = LONG(WINAPI*)(HANDLE);
using NtResumeProcessFn = LONG(WINAPI*)(HANDLE);

NtQuerySystemInformationFn ntQuerySystemInformation()
{
    static NtQuerySystemInformationFn fn = reinterpret_cast<NtQuerySystemInformationFn>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation"));
    return fn;
}

template <typename T>
T ntProc(const char* name)
{
    static QHash<QString, void*> cache;
    const QString key = QString::fromLatin1(name);
    if (!cache.contains(key))
        cache.insert(key, reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), name)));
    return reinterpret_cast<T>(cache.value(key));
}

QString ntstatusText(long status)
{
    return NativeApi::ntstatusText(status);
}

// 把对象类型索引映射成可读名字：用一次采样里的 Device/Event 等名字反查代价太大，
// 这里用公开的常见类型集合做映射，取不到就显示 “类型 #N”。
QString typeNameForIndex(USHORT index)
{
    switch (index) {
    case 2:  return QStringLiteral("Type");
    case 3:  return QStringLiteral("Directory");
    case 4:  return QStringLiteral("SymbolicLink");
    case 5:  return QStringLiteral("Token");
    case 6:  return QStringLiteral("Process");
    case 7:  return QStringLiteral("Thread");
    case 8:  return QStringLiteral("Job");
    case 9:  return QStringLiteral("Section");
    case 10: return QStringLiteral("Event");
    case 11: return QStringLiteral("Mutant");
    case 12: return QStringLiteral("Semaphore");
    case 13: return QStringLiteral("Timer");
    case 14: return QStringLiteral("Key");
    case 15: return QStringLiteral("File");
    case 16: return QStringLiteral("IoCompletion");
    case 17: return QStringLiteral("KeyedEvent");
    default: return QStringLiteral("类型 #%1").arg(index);
    }
}

QString queryObjectName(HANDLE process, quint64 handleValue)
{
    // NtQueryObject 在部分句柄上会阻塞（同步管道），因此只对命名对象类型尝试
    using NtQueryObjectFn = LONG(WINAPI*)(HANDLE, int, PVOID, ULONG, PULONG);
    static auto fn = reinterpret_cast<NtQueryObjectFn>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryObject"));
    if (!fn)
        return QString();

    HANDLE duplicated = nullptr;
    if (!DuplicateHandle(process, reinterpret_cast<HANDLE>(handleValue), GetCurrentProcess(),
                         &duplicated, 0, FALSE, DUPLICATE_SAME_ACCESS))
        return QString();

    QByteArray buffer(4096, Qt::Uninitialized);
    ULONG needed = 0;
    const LONG status = fn(duplicated, 1 /*ObjectNameInformation*/, buffer.data(),
                           static_cast<ULONG>(buffer.size()), &needed);
    CloseHandle(duplicated);
    if (status < 0)
        return QString();

    // 返回结构：UNICODE_STRING
    const auto* name = reinterpret_cast<const UNICODE_STRING*>(buffer.constData());
    if (!name->Buffer || name->Length == 0)
        return QString();
    return QString::fromWCharArray(name->Buffer, name->Length / sizeof(wchar_t));
}

} // namespace

QVector<HandleEntry> enumerateHandles(quint32 pidFilter, int limit, QString* error)
{
    QVector<HandleEntry> result;
    if (error)
        error->clear();

    auto query = ntQuerySystemInformation();
    if (!query) {
        if (error)
            *error = QStringLiteral("取不到 NtQuerySystemInformation");
        return result;
    }

    ULONG size = 1 << 20;
    QByteArray buffer(static_cast<int>(size), Qt::Uninitialized);
    ULONG needed = 0;
    LONG status = 0;
    for (int attempt = 0; attempt < 6; ++attempt) {
        status = query(SystemExtendedHandleInformation, buffer.data(), size, &needed);
        if (status == 0xC0000004L /*STATUS_INFO_LENGTH_MISMATCH*/) {
            size = needed + (1 << 20);
            buffer.resize(static_cast<int>(size));
            continue;
        }
        break;
    }
    if (status < 0) {
        if (error)
            *error = QStringLiteral("枚举句柄失败：%1").arg(ntstatusText(status));
        return result;
    }

    const auto* info = reinterpret_cast<const SnHandleInfoEx*>(buffer.constData());
    const ULONG_PTR count = info->NumberOfHandles;

    QHash<quint32, HANDLE> processHandles;
    auto openProcess = [&processHandles](quint32 pid) -> HANDLE {
        if (processHandles.contains(pid))
            return processHandles.value(pid);
        HANDLE handle = OpenProcess(PROCESS_DUP_HANDLE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        processHandles.insert(pid, handle);
        return handle;
    };

    for (ULONG_PTR i = 0; i < count; ++i) {
        const SnHandleEntryInfo& entry = info->Handles[i];
        const quint32 ownerPid = static_cast<quint32>(entry.UniqueProcessId);
        if (pidFilter != 0 && ownerPid != pidFilter)
            continue;

        HandleEntry row;
        row.pid = static_cast<quint32>(entry.UniqueProcessId);
        row.processId = row.pid;
        row.handleValue = static_cast<quint64>(entry.HandleValue);
        row.grantedAccess = entry.GrantedAccess;
        row.typeName = typeNameForIndex(entry.ObjectTypeIndex);

        // 对象名只对少数类型尝试，避免同步对象查询卡死
        const bool nameCandidate = entry.ObjectTypeIndex == 4 /*SymbolicLink*/
                                   || entry.ObjectTypeIndex == 13 /*Timer*/
                                   || entry.ObjectTypeIndex == 14 /*Key*/
                                   || entry.ObjectTypeIndex == 8 /*Job*/;
        if (nameCandidate) {
            HANDLE process = openProcess(row.pid);
            if (process) {
                row.objectName = queryObjectName(process, row.handleValue);
                if (row.objectName.isEmpty())
                    row.objectNameDenied = true;
            }
        }

        result.push_back(row);
        if (result.size() >= limit)
            break;
    }

    for (HANDLE handle : processHandles) {
        if (handle)
            CloseHandle(handle);
    }
    return result;
}

QVector<ThreadEntry> enumerateThreads(quint32 pid, QString* error)
{
    QVector<ThreadEntry> result;
    if (error)
        error->clear();

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        if (error)
            *error = QStringLiteral("CreateToolhelp32Snapshot 失败：%1")
                         .arg(win32ErrorText(GetLastError()));
        return result;
    }

    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    if (Thread32First(snapshot, &entry)) {
        do {
            if (entry.th32OwnerProcessID != pid)
                continue;
            ThreadEntry row;
            row.tid = entry.th32ThreadID;
            row.ownerPid = entry.th32OwnerProcessID;
            row.basePriority = entry.tpBasePri;
            row.priority = entry.tpBasePri + entry.tpDeltaPri;
            row.state = QStringLiteral("未知（用户态快照）");

            HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID);
            if (thread) {
                // 挂起计数 > 0 说明线程被挂起
                const DWORD previous = SuspendThread(thread);
                if (previous != static_cast<DWORD>(-1)) {
                    ResumeThread(thread);
                    row.state = previous > 0 ? QStringLiteral("挂起（挂起计数 %1）").arg(previous)
                                             : QStringLiteral("运行 / 等待");
                    row.viaKernel = true;
                }
                FILETIME creation{}, exit{}, kernel{}, user{};
                if (GetThreadTimes(thread, &creation, &exit, &kernel, &user)) {
                    ULARGE_INTEGER start;
                    start.LowPart = creation.dwLowDateTime;
                    start.HighPart = creation.dwHighDateTime;
                    row.startAddress = formatDateTime(static_cast<qint64>(start.QuadPart / 10000000ULL
                                                                          - 11644473600ULL));
                }
                CloseHandle(thread);
            }
            result.push_back(row);
        } while (Thread32Next(snapshot, &entry));
    }

    CloseHandle(snapshot);
    return result;
}

QVector<DebugEventEntry> probeDebugEvents(quint32 pid, int milliseconds, QString* error)
{
    QVector<DebugEventEntry> events;
    if (error)
        error->clear();

    QString privilegeError;
    if (!enableDebugPrivilege(&privilegeError)) {
        if (error)
            *error = privilegeError;
        return events;
    }

    if (!DebugActiveProcess(pid)) {
        if (error)
            *error = QStringLiteral("DebugActiveProcess(%1) 失败：%2")
                         .arg(pid)
                         .arg(win32ErrorText(GetLastError()));
        return events;
    }

    DebugSetProcessKillOnExit(FALSE);

    const qint64 deadline = QDateTime::currentMSecsSinceEpoch() + milliseconds;
    while (QDateTime::currentMSecsSinceEpoch() < deadline) {
        DEBUG_EVENT event{};
        if (!WaitForDebugEvent(&event, 120))
            continue;

        DebugEventEntry row;
        row.pid = event.dwProcessId;
        row.tid = event.dwThreadId;
        row.epochMs = QDateTime::currentMSecsSinceEpoch();

        switch (event.dwDebugEventCode) {
        case CREATE_PROCESS_DEBUG_EVENT:
            row.type = QStringLiteral("CREATE_PROCESS");
            row.detail = QStringLiteral("进程 %1 的调试对象已建立").arg(event.dwProcessId);
            if (event.u.CreateProcessInfo.hFile)
                CloseHandle(event.u.CreateProcessInfo.hFile);
            if (event.u.CreateProcessInfo.hProcess)
                CloseHandle(event.u.CreateProcessInfo.hProcess);
            if (event.u.CreateProcessInfo.hThread)
                CloseHandle(event.u.CreateProcessInfo.hThread);
            break;
        case EXIT_PROCESS_DEBUG_EVENT:
            row.type = QStringLiteral("EXIT_PROCESS");
            row.detail = QStringLiteral("退出码 %1").arg(event.u.ExitProcess.dwExitCode);
            break;
        case CREATE_THREAD_DEBUG_EVENT:
            row.type = QStringLiteral("CREATE_THREAD");
            row.detail = QStringLiteral("新线程 TID %1").arg(event.dwThreadId);
            if (event.u.CreateThread.hThread)
                CloseHandle(event.u.CreateThread.hThread);
            break;
        case EXIT_THREAD_DEBUG_EVENT:
            row.type = QStringLiteral("EXIT_THREAD");
            row.detail = QStringLiteral("线程退出码 %1").arg(event.u.ExitThread.dwExitCode);
            break;
        case LOAD_DLL_DEBUG_EVENT: {
            row.type = QStringLiteral("LOAD_DLL");
            QByteArray path(MAX_PATH * 4, 0);
            if (event.u.LoadDll.hFile) {
                GetFinalPathNameByHandleA(event.u.LoadDll.hFile, path.data(),
                                          static_cast<DWORD>(path.size()), FILE_NAME_NORMALIZED);
                CloseHandle(event.u.LoadDll.hFile);
            }
            row.detail = QString::fromLocal8Bit(path.constData());
            break;
        }
        case UNLOAD_DLL_DEBUG_EVENT:
            row.type = QStringLiteral("UNLOAD_DLL");
            row.detail = QStringLiteral("模块卸载");
            break;
        case OUTPUT_DEBUG_STRING_EVENT: {
            row.type = QStringLiteral("OUTPUT_DEBUG_STRING");
            const auto& info = event.u.DebugString;
            QByteArray text(info.nDebugStringLength + 2, 0);
            SIZE_T read = 0;
            // 只有附加到目标进程内存才能读字符串；这里给出长度信息即可
            row.detail = QStringLiteral("%1 字节的调试字符串").arg(info.nDebugStringLength);
            break;
        }
        case EXCEPTION_DEBUG_EVENT:
            row.type = QStringLiteral("EXCEPTION");
            row.detail = QStringLiteral("异常码 0x%1，地址 0x%2")
                             .arg(event.u.Exception.ExceptionRecord.ExceptionCode, 0, 16)
                             .arg(reinterpret_cast<quintptr>(
                                      event.u.Exception.ExceptionRecord.ExceptionAddress),
                                  0, 16);
            break;
        default:
            row.type = QStringLiteral("EVENT_%1").arg(event.dwDebugEventCode);
            break;
        }

        events.push_back(row);

        // 除第一次断点外一律继续运行；第一次断点也继续，避免目标卡死
        DWORD continueStatus = DBG_CONTINUE;
        if (event.dwDebugEventCode == EXCEPTION_DEBUG_EVENT)
            continueStatus = DBG_EXCEPTION_NOT_HANDLED;
        ContinueDebugEvent(event.dwProcessId, event.dwThreadId, continueStatus);

        // 目标已退出就结束
        if (event.dwDebugEventCode == EXIT_PROCESS_DEBUG_EVENT)
            break;
    }

    DebugActiveProcessStop(pid);
    return events;
}

bool suspendProcess(quint32 pid, QString* error)
{
    auto fn = ntProc<NtSuspendProcessFn>("NtSuspendProcess");
    if (!fn) {
        if (error)
            *error = QStringLiteral("找不到 NtSuspendProcess");
        return false;
    }
    QString privilegeError;
    if (!enableDebugPrivilege(&privilegeError)) {
        if (error)
            *error = privilegeError;
        return false;
    }
    HANDLE process = OpenProcess(PROCESS_SUSPEND_RESUME | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) {
        if (error)
            *error = QStringLiteral("OpenProcess(%1) 失败：%2").arg(pid).arg(win32ErrorText(GetLastError()));
        return false;
    }
    const LONG status = fn(process);
    CloseHandle(process);
    if (status < 0) {
        if (error)
            *error = QStringLiteral("NtSuspendProcess 返回 %1").arg(ntstatusText(status));
        return false;
    }
    return true;
}

bool resumeProcess(quint32 pid, QString* error)
{
    auto fn = ntProc<NtResumeProcessFn>("NtResumeProcess");
    if (!fn) {
        if (error)
            *error = QStringLiteral("找不到 NtResumeProcess");
        return false;
    }
    QString privilegeError;
    if (!enableDebugPrivilege(&privilegeError)) {
        if (error)
            *error = privilegeError;
        return false;
    }
    HANDLE process = OpenProcess(PROCESS_SUSPEND_RESUME | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) {
        if (error)
            *error = QStringLiteral("OpenProcess(%1) 失败：%2").arg(pid).arg(win32ErrorText(GetLastError()));
        return false;
    }
    const LONG status = fn(process);
    CloseHandle(process);
    if (status < 0) {
        if (error)
            *error = QStringLiteral("NtResumeProcess 返回 %1").arg(ntstatusText(status));
        return false;
    }
    return true;
}

QString describeProcessThreadState(quint32 pid)
{
    const QVector<ThreadEntry> threads = enumerateThreads(pid, nullptr);
    if (threads.isEmpty())
        return QStringLiteral("无可见线程");
    int suspended = 0;
    for (const ThreadEntry& thread : threads) {
        if (thread.state.startsWith(QStringLiteral("挂起")))
            ++suspended;
    }
    if (suspended == threads.size())
        return QStringLiteral("全部 %1 个线程已挂起").arg(threads.size());
    return QStringLiteral("%1 个线程中有 %2 个挂起").arg(threads.size()).arg(suspended);
}

} // namespace Sn
