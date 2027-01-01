#include "Core/Injection.h"

#include <QDir>
#include <QFileInfo>

#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include "Core/Privilege.h"
#include "Core/Types.h"

namespace Sn {

namespace {

using IsWow64Process2Fn = BOOL(WINAPI*)(HANDLE, USHORT*, USHORT*);

QString archOfHandle(HANDLE process)
{
    static auto isWow64Process2 = reinterpret_cast<IsWow64Process2Fn>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process2"));

    if (isWow64Process2) {
        USHORT processMachine = 0;
        USHORT nativeMachine = 0;
        if (isWow64Process2(process, &processMachine, &nativeMachine)) {
            if (processMachine == IMAGE_FILE_MACHINE_UNKNOWN) {
                switch (nativeMachine) {
                case IMAGE_FILE_MACHINE_AMD64: return QStringLiteral("x64");
                case IMAGE_FILE_MACHINE_ARM64: return QStringLiteral("ARM64");
                case IMAGE_FILE_MACHINE_I386:  return QStringLiteral("x86");
                default: return QStringLiteral("未知");
                }
            }
            switch (processMachine) {
            case IMAGE_FILE_MACHINE_I386: return QStringLiteral("x86");
            case IMAGE_FILE_MACHINE_ARM64: return QStringLiteral("ARM64");
            default: return QStringLiteral("未知");
            }
        }
    }

    BOOL wow64 = FALSE;
    if (IsWow64Process(process, &wow64))
        return wow64 ? QStringLiteral("x86") : QStringLiteral("x64");
    return QStringLiteral("未知");
}

QString selfArchitecture()
{
#ifdef _M_X64
    return QStringLiteral("x64");
#elif defined(_M_IX86)
    return QStringLiteral("x86");
#elif defined(_M_ARM64)
    return QStringLiteral("ARM64");
#else
    return QStringLiteral("未知");
#endif
}

// 远程线程的入口：kernel32!LoadLibraryW / kernel32!FreeLibrary
// 只有目标与宿主位数一致时，kernel32 的地址在目标进程里才有效
quint64 remoteKernel32Routine(const char* name)
{
    HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    if (!kernel32)
        return 0;
    return reinterpret_cast<quint64>(GetProcAddress(kernel32, name));
}

InjectResult runRemoteRoutine(quint32 pid, quint64 routine, const QString& wideArgument,
                              const QString& what)
{
    InjectResult result;

    QString privilegeError;
    if (!enableDebugPrivilege(&privilegeError)) {
        result.message = privilegeError;
        return result;
    }

    HANDLE process = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION
                                     | PROCESS_VM_WRITE | PROCESS_VM_READ,
                                 FALSE, pid);
    if (!process) {
        result.message = QStringLiteral("OpenProcess(%1) 失败：%2")
                             .arg(pid)
                             .arg(win32ErrorText(GetLastError()));
        return result;
    }

    const QString targetArch = archOfHandle(process);
    if (targetArch != selfArchitecture()) {
        result.message = QStringLiteral("目标为 %1 进程，本程序是 %2，位数不一致无法注入 kernel32 例程。")
                             .arg(targetArch, selfArchitecture());
        CloseHandle(process);
        return result;
    }

    const QByteArray argumentBytes = wideArgument.toUtf8();
    const SIZE_T bytes = static_cast<SIZE_T>((wideArgument.size() + 1) * sizeof(wchar_t));
    void* remoteBuffer = VirtualAllocEx(process, nullptr, bytes, MEM_COMMIT | MEM_RESERVE,
                                        PAGE_READWRITE);
    if (!remoteBuffer) {
        result.message = QStringLiteral("VirtualAllocEx 失败：%1").arg(win32ErrorText(GetLastError()));
        CloseHandle(process);
        return result;
    }

    QByteArray wide(bytes, 0);
    memcpy(wide.data(), wideArgument.utf16(), static_cast<size_t>(bytes));
    if (!WriteProcessMemory(process, remoteBuffer, wide.constData(), bytes, nullptr)) {
        result.message = QStringLiteral("WriteProcessMemory 失败：%1").arg(win32ErrorText(GetLastError()));
        VirtualFreeEx(process, remoteBuffer, 0, MEM_RELEASE);
        CloseHandle(process);
        return result;
    }

    HANDLE thread = CreateRemoteThread(
        process, nullptr, 0, reinterpret_cast<LPTHREAD_START_ROUTINE>(routine), remoteBuffer, 0,
        reinterpret_cast<LPDWORD>(&result.remoteThreadId));
    if (!thread) {
        result.message = QStringLiteral("CreateRemoteThread 失败：%1").arg(win32ErrorText(GetLastError()));
        VirtualFreeEx(process, remoteBuffer, 0, MEM_RELEASE);
        CloseHandle(process);
        return result;
    }

    WaitForSingleObject(thread, 5000);
    DWORD exitCode = 0;
    GetExitCodeThread(thread, &exitCode);
    CloseHandle(thread);
    VirtualFreeEx(process, remoteBuffer, 0, MEM_RELEASE);
    CloseHandle(process);

    result.ok = exitCode != 0;
    result.moduleBase = exitCode;
    if (result.ok)
        result.message = QStringLiteral("%1成功：返回 0x%2").arg(what).arg(exitCode, 0, 16);
    else
        result.message = QStringLiteral("%1失败：远程线程返回 0（多半是位数不匹配或路径无效）。").arg(what);
    return result;
}

} // namespace

QString remoteProcessArchitecture(quint32 pid)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return QStringLiteral("未知");
    const QString arch = archOfHandle(process);
    CloseHandle(process);
    return arch;
}

InjectResult injectDll(quint32 pid, const QString& dllPath)
{
    InjectResult result;
    const QString native = QDir::toNativeSeparators(dllPath);
    if (!QFileInfo::exists(native)) {
        result.message = QStringLiteral("DLL 不存在：%1").arg(native);
        return result;
    }

    const quint64 loadLibraryW = remoteKernel32Routine("LoadLibraryW");
    if (loadLibraryW == 0) {
        result.message = QStringLiteral("取不到 kernel32!LoadLibraryW 地址");
        return result;
    }
    return runRemoteRoutine(pid, loadLibraryW, native, QStringLiteral("注入 DLL"));
}

InjectResult ejectDll(quint32 pid, const QString& dllPath)
{
    InjectResult result;
    const quint64 freeLibrary = remoteKernel32Routine("FreeLibrary");
    if (freeLibrary == 0) {
        result.message = QStringLiteral("取不到 kernel32!FreeLibrary 地址");
        return result;
    }

    // 先找到该 DLL 在目标进程里的模块句柄
    QString privilegeError;
    if (!enableDebugPrivilege(&privilegeError)) {
        result.message = privilegeError;
        return result;
    }

    HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!process) {
        result.message = QStringLiteral("OpenProcess(%1) 失败：%2").arg(pid).arg(win32ErrorText(GetLastError()));
        return result;
    }

    HMODULE modules[1024]{};
    DWORD needed = 0;
    if (!EnumProcessModulesEx(process, modules, sizeof(modules), &needed, LIST_MODULES_ALL)) {
        result.message = QStringLiteral("EnumProcessModulesEx 失败：%1").arg(win32ErrorText(GetLastError()));
        CloseHandle(process);
        return result;
    }

    const QString native = QDir::toNativeSeparators(dllPath);
    const int count = static_cast<int>(needed / sizeof(HMODULE));
    quint64 targetBase = 0;
    for (int i = 0; i < count; ++i) {
        wchar_t path[MAX_PATH * 2]{};
        if (GetModuleFileNameExW(process, modules[i], path, MAX_PATH * 2) == 0)
            continue;
        if (QString::fromWCharArray(path).compare(native, Qt::CaseInsensitive) == 0) {
            targetBase = reinterpret_cast<quint64>(modules[i]);
            break;
        }
    }
    CloseHandle(process);

    if (targetBase == 0) {
        result.message = QStringLiteral("目标进程里没有加载 %1").arg(native);
        return result;
    }

    // FreeLibrary 需要一个参数（模块基址），借 runRemoteRoutine 的路径传整数不方便，
    // 这里直接内联一次：把基址写到远程内存，CreateRemoteThread(FreeLibrary, 基址)
    HANDLE target = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION
                                    | PROCESS_VM_WRITE | PROCESS_VM_READ,
                                FALSE, pid);
    if (!target) {
        result.message = QStringLiteral("OpenProcess(%1) 失败：%2").arg(pid).arg(win32ErrorText(GetLastError()));
        return result;
    }

    HANDLE thread = CreateRemoteThread(
        target, nullptr, 0, reinterpret_cast<LPTHREAD_START_ROUTINE>(freeLibrary),
        reinterpret_cast<void*>(targetBase), 0, reinterpret_cast<LPDWORD>(&result.remoteThreadId));
    if (!thread) {
        result.message = QStringLiteral("CreateRemoteThread 失败：%1").arg(win32ErrorText(GetLastError()));
        CloseHandle(target);
        return result;
    }

    WaitForSingleObject(thread, 5000);
    DWORD exitCode = 0;
    GetExitCodeThread(thread, &exitCode);
    CloseHandle(thread);
    CloseHandle(target);

    result.ok = exitCode != 0;
    result.message = result.ok ? QStringLiteral("已卸载模块 0x%1").arg(targetBase, 0, 16)
                               : QStringLiteral("FreeLibrary 返回 0，模块可能被占用或已卸载。");
    return result;
}

} // namespace Sn
